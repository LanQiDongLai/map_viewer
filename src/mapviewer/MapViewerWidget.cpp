#include "mapviewer/MapViewerWidget.h"

#include "core/nbt.h"
#include "core/region_io.h"

#include <QColor>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

int floorDiv(int value, int divisor)
{
	int quotient = value / divisor;
	if ((value % divisor) < 0)
		--quotient;
	return quotient;
}

int floorMod(int value, int divisor)
{
	int remainder = value % divisor;
	if (remainder < 0)
		remainder += divisor;
	return remainder;
}

uint64_t pairKey(int a, int b)
{
	return (uint64_t(uint32_t(a)) << 32) | uint32_t(b);
}

} // namespace

MapViewerWidget::MapViewerWidget(QWidget* parent)
    : QWidget(parent)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);

	readyCallback_ = [this] {
		QMetaObject::invokeMethod(this, [this] { update(); }, Qt::QueuedConnection);
	};

	worker_ = std::thread(&MapViewerWidget::workerLoop, this);
}

MapViewerWidget::~MapViewerWidget()
{
	{
		std::lock_guard<std::mutex> lock(mtx_);
		shutdown_ = true;
	}
	cv_.notify_all();
	if (worker_.joinable())
		worker_.join();
}

uint64_t MapViewerWidget::chunkKey(int cx, int cz) const
{
	return pairKey(cx, cz);
}

void MapViewerWidget::clearCachesLocked()
{
	requests_.clear();
	inFlight_.clear();
	tileCache_.clear();
	tileLru_.clear();
	chunkCache_.clear();
	chunkLru_.clear();
	regionChunks_.clear();
	regionKnown_.clear();
}

int MapViewerWidget::lodForZoom(double z) const
{
	if (z >= 1.0)
		return 0;
	const int lod = static_cast<int>(std::round(std::log2(1.0 / z)));
	return std::clamp(lod, 0, kMaxLod);
}

bool MapViewerWidget::setWorld(const std::filesystem::path& worldRoot, std::string* error)
{
	std::vector<mcvc::Dimension> dimensions;
	std::string err;
	if (!mcvc::discoverDimensions(worldRoot, dimensions, err)) {
		if (error)
			*error = err;
		return false;
	}

	const mcvc::Dimension* chosen = nullptr;
	for (const mcvc::Dimension& dim : dimensions) {
		if (dim.name == "minecraft:overworld") {
			chosen = &dim;
			break;
		}
	}
	if (!chosen)
		chosen = &dimensions.front();

	{
		std::lock_guard<std::mutex> lock(mtx_);
		regionDir_ = chosen->regionDir;
		clearCachesLocked();
	}
	centerX_ = 0.0;
	centerZ_ = 0.0;
	zoom_ = 2.0;
	update();
	return true;
}

void MapViewerWidget::centerOn(int blockX, int blockZ)
{
	centerX_ = blockX;
	centerZ_ = blockZ;
	update();
}

std::shared_ptr<mcvc::ChunkSurface> MapViewerWidget::chunkSurface(int chunkX, int chunkZ)
{
	const uint64_t key = chunkKey(chunkX, chunkZ);
	{
		std::lock_guard<std::mutex> lock(mtx_);
		const auto it = chunkCache_.find(key);
		if (it != chunkCache_.end()) {
			chunkLru_.remove(key);
			chunkLru_.push_front(key);
			return it->second;
		}
	}

	const int regionX = floorDiv(chunkX, 32);
	const int regionZ = floorDiv(chunkZ, 32);
	const int localX = floorMod(chunkX, 32);
	const int localZ = floorMod(chunkZ, 32);

	// 虚空区块：不读盘，直接返回共享的虚空表面。
	if (!chunkExistsInRegion(regionX, regionZ, localX, localZ)) {
		static const SurfacePtr kVoidSurface = [] {
			auto s = std::make_shared<Surface>();
			s->colors.fill(kVoidColor);
			s->heights.fill(-32000);
			s->names.fill("minecraft:air");
			return s;
		}();
		return kVoidSurface;
	}

	std::filesystem::path regionDir;
	{
		std::lock_guard<std::mutex> lock(mtx_);
		regionDir = regionDir_;
	}
	auto surface = std::make_shared<Surface>();
	surface->colors.fill(kVoidColor);
	surface->heights.fill(-32000);
	surface->names.fill("minecraft:air");
	if (!regionDir.empty()) {
		const std::filesystem::path regionFile = regionDir / mcvc::regionFileName(regionX, regionZ);
		std::vector<uint8_t> nbt;
		std::string error;
		if (mcvc::readChunk(regionFile, localX, localZ, nbt, error) && !nbt.empty()) {
			mcvc::ChunkBlocks blocks;
			if (mcvc::decodeChunkBlocks(nbt.data(), nbt.size(), blocks, error))
				*surface = mcvc::computeChunkSurface(blocks, kVoidColor);
		}
	}

	{
		std::lock_guard<std::mutex> lock(mtx_);
		chunkCache_[key] = surface;
		chunkLru_.push_front(key);
		while (chunkLru_.size() > maxChunks_) {
			const uint64_t victim = chunkLru_.back();
			chunkLru_.pop_back();
			chunkCache_.erase(victim);
		}
	}
	return surface;
}

bool MapViewerWidget::chunkExistsInRegion(int regionX, int regionZ, int localX, int localZ)
{
	const uint64_t rkey = pairKey(regionX, regionZ);
	{
		std::lock_guard<std::mutex> lock(mtx_);
		const auto it = regionKnown_.find(rkey);
		if (it != regionKnown_.end()) {
			for (const mcvc::ChunkEntry& entry : regionChunks_[rkey]) {
				if (entry.localX == localX && entry.localZ == localZ)
					return true;
			}
			return false;
		}
	}

	std::filesystem::path regionDir;
	{
		std::lock_guard<std::mutex> lock(mtx_);
		regionDir = regionDir_;
	}
	std::vector<mcvc::ChunkEntry> entries;
	std::string error;
	mcvc::listRegionChunkEntries(regionDir / mcvc::regionFileName(regionX, regionZ), entries, error);

	bool exists = false;
	{
		std::lock_guard<std::mutex> lock(mtx_);
		regionChunks_[rkey] = std::move(entries);
		regionKnown_[rkey] = true;
		for (const mcvc::ChunkEntry& entry : regionChunks_[rkey]) {
			if (entry.localX == localX && entry.localZ == localZ)
				exists = true;
		}
	}
	return exists;
}

std::shared_ptr<QImage> MapViewerWidget::tileImage(int lod, int tx, int ty)
{
	const TileKey key{lod, tx, ty};
	{
		std::lock_guard<std::mutex> lock(mtx_);
		const auto it = tileCache_.find(key);
		if (it != tileCache_.end()) {
			tileLru_.remove(key);
			tileLru_.push_front(key);
			return it->second;
		}
		if (!inFlight_.count(key)) {
			inFlight_[key] = true;
			requests_.push_back(key);
		}
	}
	return nullptr;
}

std::shared_ptr<QImage> MapViewerWidget::computeTile(int lod, int tx, int ty)
{
	auto image = std::make_shared<QImage>(kTileSize, kTileSize, QImage::Format_RGB32);

	const int step = 1 << lod; // 每个瓦片像素代表的方块数
	const int originX = tx * kTileSize * step;
	const int originZ = ty * kTileSize * step;

	for (int py = 0; py < kTileSize; ++py) {
		const int blockZ = originZ + py * step;
		const int chunkZ = floorDiv(blockZ, 16);
		const size_t rowBase = size_t(floorMod(blockZ, 16)) * 16;
		QRgb* line = reinterpret_cast<QRgb*>(image->scanLine(py));
		for (int px = 0; px < kTileSize; ++px) {
			const int blockX = originX + px * step;
			const int chunkX = floorDiv(blockX, 16);
			const auto surface = chunkSurface(chunkX, chunkZ);
			line[px] = surface->colors[rowBase + size_t(floorMod(blockX, 16))];
		}
	}
	return image;
}

MapViewerWidget::TileKey MapViewerWidget::popBestLocked()
{
	size_t best = 0;
	double bestScore = std::numeric_limits<double>::infinity();
	for (size_t i = 0; i < requests_.size(); ++i) {
		const TileKey& k = requests_[i];
		const double tileBlocks = double(kTileSize) * double(uint64_t(1) << k.lod);
		const double cx = (double(k.tx) + 0.5) * tileBlocks;
		const double cz = (double(k.ty) + 0.5) * tileBlocks;
		const double dx = cx - workerCx_;
		const double dz = cz - workerCz_;
		// 块空间距离越小越优先：低 LOD 的小瓦片离中心更近，天然先算。
		const double score = dx * dx + dz * dz;
		if (score < bestScore) {
			bestScore = score;
			best = i;
		}
	}
	const TileKey key = requests_[best];
	requests_.erase(requests_.begin() + static_cast<std::ptrdiff_t>(best));
	return key;
}

void MapViewerWidget::workerLoop()
{
	for (;;) {
		TileKey job;
		{
			std::unique_lock<std::mutex> lock(mtx_);
			cv_.wait(lock, [this] { return shutdown_ || !requests_.empty(); });
			if (shutdown_)
				return;
			job = popBestLocked();
		}

		TilePtr image = computeTile(job.lod, job.tx, job.ty);

		{
			std::lock_guard<std::mutex> lock(mtx_);
			tileCache_[job] = image;
			inFlight_.erase(job);
			tileLru_.push_front(job);
			while (tileLru_.size() > maxTiles_) {
				const TileKey victim = tileLru_.back();
				tileLru_.pop_back();
				if (!inFlight_.count(victim))
					tileCache_.erase(victim);
			}
		}
		readyCallback_();
		cv_.notify_all();
	}
}

size_t MapViewerWidget::pendingTileCount() const
{
	std::lock_guard<std::mutex> lock(mtx_);
	return requests_.size() + inFlight_.size();
}

std::string MapViewerWidget::blockNameAt(int blockX, int blockZ)
{
	if (!hasWorld())
		return {};
	const auto surface = chunkSurface(floorDiv(blockX, 16), floorDiv(blockZ, 16));
	const size_t column = size_t(floorMod(blockZ, 16)) * 16 + size_t(floorMod(blockX, 16));
	return surface->names[column];
}

void MapViewerWidget::paintEvent(QPaintEvent*)
{
	QPainter painter(this);
	painter.fillRect(rect(), QColor(kVoidColor));

	if (!hasWorld()) {
		painter.setPen(Qt::white);
		painter.drawText(rect(), Qt::AlignCenter,
		                 QStringLiteral("尚未加载存档，请通过「文件 → 打开存档…」选择存档根目录"));
		return;
	}

	const int width = this->width();
	const int height = this->height();
	if (width <= 0 || height <= 0)
		return;

	const double z = zoom_;
	const int lod = lodForZoom(z);
	const double tileBlocks = double(kTileSize) * double(uint64_t(1) << lod);

	const double viewLeft = centerX_ - double(width) / (2.0 * z);
	const double viewTop = centerZ_ - double(height) / (2.0 * z);
	const double viewRight = centerX_ + double(width) / (2.0 * z);
	const double viewBottom = centerZ_ + double(height) / (2.0 * z);

	const int tx0 = int(std::floor(viewLeft / tileBlocks));
	const int tx1 = int(std::floor(viewRight / tileBlocks));
	const int ty0 = int(std::floor(viewTop / tileBlocks));
	const int ty1 = int(std::floor(viewBottom / tileBlocks));

	{
		std::lock_guard<std::mutex> lock(mtx_);
		if (lod != lastLod_) {
			requests_.clear();
			lastLod_ = lod;
		}
		workerCx_ = centerX_;
		workerCz_ = centerZ_;
		workerLod_ = lod;
	}

	bool missing = false;
	for (int ty = ty0; ty <= ty1; ++ty) {
		for (int tx = tx0; tx <= tx1; ++tx) {
			const double sx = (double(tx) * tileBlocks - viewLeft) * z;
			const double sy = (double(ty) * tileBlocks - viewTop) * z;
			const QRectF target(sx, sy, tileBlocks * z, tileBlocks * z);

			const TilePtr image = tileImage(lod, tx, ty);
			if (image) {
				painter.drawImage(target, *image);
			} else {
				painter.fillRect(target, QColor(kVoidColor));
				missing = true;
			}
		}
	}

	if (missing)
		cv_.notify_all();
}

void MapViewerWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) {
		dragging_ = true;
		lastPos_ = event->pos();
	}
}

void MapViewerWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (dragging_) {
		const QPoint delta = event->pos() - lastPos_;
		lastPos_ = event->pos();
		centerX_ -= double(delta.x()) / zoom_;
		centerZ_ -= double(delta.y()) / zoom_;
		update();
		return;
	}

	const double z = zoom_;
	const double viewLeft = centerX_ - double(width()) / (2.0 * z);
	const double viewTop = centerZ_ - double(height()) / (2.0 * z);
	const int blockX = int(std::floor(viewLeft + double(event->pos().x()) / z));
	const int blockZ = int(std::floor(viewTop + double(event->pos().y()) / z));
	emit hovered(blockX, blockZ);
}

void MapViewerWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
		dragging_ = false;
}

void MapViewerWidget::wheelEvent(QWheelEvent* event)
{
	if (!hasWorld())
		return;

	const double factor = event->angleDelta().y() > 0 ? 1.2 : 1.0 / 1.2;
	zoom_ = std::clamp(zoom_ * factor, kMinZoom, kMaxZoom);
	update();
}
