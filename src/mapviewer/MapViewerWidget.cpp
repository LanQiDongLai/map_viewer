#include "mapviewer/MapViewerWidget.h"

#include "core/region_io.h"

#include <QColor>
#include <QDateTime>
#include <QLineF>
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

	spinnerTimer_ = new QTimer(this);
	spinnerTimer_->setInterval(80);
	connect(spinnerTimer_, &QTimer::timeout, this, [this] { update(); });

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
	allChunks_.clear();
	chunkRequests_.clear();
	chunkInFlight_.clear();
	chunkCache_.clear();
	chunkLru_.clear();
	regionChunks_.clear();
	regionKnown_.clear();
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
	buildChunkIndex();

	centerX_ = 0.0;
	centerZ_ = 0.0;
	zoom_ = 2.0;
	update();
	return true;
}

// 扫描所有区域文件，建立「已生成区块」索引（快：只读区域头部时间戳表，不读区块数据）。
void MapViewerWidget::buildChunkIndex()
{
	std::vector<std::pair<int, int>> chunks;
	std::unordered_map<uint64_t, std::vector<mcvc::ChunkEntry>> regionChunks;
	std::unordered_map<uint64_t, bool> regionKnown;

	std::filesystem::path regionDir;
	{
		std::lock_guard<std::mutex> lock(mtx_);
		regionDir = regionDir_;
	}

	std::error_code ec;
	for (const auto& entry : std::filesystem::directory_iterator(regionDir, ec)) {
		if (ec || !entry.is_regular_file())
			continue;
		int regionX = 0;
		int regionZ = 0;
		if (!mcvc::parseRegionFileName(entry.path().filename().string(), regionX, regionZ))
			continue;

		std::vector<mcvc::ChunkEntry> entries;
		std::string error;
		mcvc::listRegionChunkEntries(entry.path(), entries, error);

		const uint64_t rkey = pairKey(regionX, regionZ);
		for (const mcvc::ChunkEntry& c : entries)
			chunks.emplace_back(regionX * 32 + c.localX, regionZ * 32 + c.localZ);
		regionChunks[rkey] = std::move(entries);
		regionKnown[rkey] = true;
	}

	{
		std::lock_guard<std::mutex> lock(mtx_);
		allChunks_ = std::move(chunks);
		regionChunks_ = std::move(regionChunks);
		regionKnown_ = std::move(regionKnown);
	}
}

void MapViewerWidget::centerOn(int blockX, int blockZ)
{
	centerX_ = blockX;
	centerZ_ = blockZ;
	update();
}

std::shared_ptr<mcvc::ChunkSurface> MapViewerWidget::voidSurface()
{
	static const std::shared_ptr<mcvc::ChunkSurface> kSurface = [] {
		auto s = std::make_shared<mcvc::ChunkSurface>();
		s->colors.fill(kVoidColor);
		s->heights.fill(-32000);
		s->names.fill("minecraft:air");
		return s;
	}();
	return kSurface;
}

bool MapViewerWidget::chunkExistsInRegion(int regionX, int regionZ, int localX, int localZ)
{
	std::lock_guard<std::mutex> lock(mtx_);
	const auto it = regionKnown_.find(pairKey(regionX, regionZ));
	if (it == regionKnown_.end() || !it->second)
		return false;
	for (const mcvc::ChunkEntry& entry : regionChunks_[pairKey(regionX, regionZ)]) {
		if (entry.localX == localX && entry.localZ == localZ)
			return true;
	}
	return false;
}

void MapViewerWidget::rebuildImage(const ChunkEntryPtr& entry)
{
	entry->image = std::make_shared<QImage>(kChunkPx, kChunkPx, QImage::Format_RGB32);
	for (int py = 0; py < kChunkPx; ++py) {
		QRgb* line = reinterpret_cast<QRgb*>(entry->image->scanLine(py));
		for (int px = 0; px < kChunkPx; ++px)
			line[px] = entry->surface->colors[size_t(py) * kChunkPx + size_t(px)];
	}
}

MapViewerWidget::ChunkEntryPtr MapViewerWidget::ensureChunk(int chunkX, int chunkZ)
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

	// 虚空区块：共享的空表面（不缓存、不绘图）。
	if (!chunkExistsInRegion(regionX, regionZ, localX, localZ)) {
		static const ChunkEntryPtr kVoid = [] {
			auto e = std::make_shared<ChunkEntry>();
			e->surface = voidSurface();
			return e;
		}();
		return kVoid;
	}

	std::filesystem::path regionDir;
	{
		std::lock_guard<std::mutex> lock(mtx_);
		regionDir = regionDir_;
	}

	auto entry = std::make_shared<ChunkEntry>();
	entry->surface = std::make_shared<mcvc::ChunkSurface>();
	entry->surface->colors.fill(kVoidColor);
	entry->surface->heights.fill(-32000);
	entry->surface->names.fill("minecraft:air");

	if (!regionDir.empty()) {
		const std::filesystem::path regionFile = regionDir / mcvc::regionFileName(regionX, regionZ);
		std::vector<uint8_t> nbt;
		std::string error;
		if (mcvc::readChunk(regionFile, localX, localZ, nbt, error) && !nbt.empty()) {
			mcvc::ChunkBlocks blocks;
			if (mcvc::decodeChunkBlocks(nbt.data(), nbt.size(), blocks, error))
				*entry->surface = mcvc::computeChunkSurface(blocks, kVoidColor);
		}
	}

	// 16x16 位图：直接把 ARGB 颜色写进 QImage（Format_RGB32 用 0xFFRRGGBB）。
	rebuildImage(entry);

	{
		std::lock_guard<std::mutex> lock(mtx_);
		const auto it = chunkCache_.find(key);
		if (it != chunkCache_.end()) {
			// 另一个线程已抢先解码完成：复用它的结果，避免 LRU 出现重复键。
			chunkLru_.remove(key);
			chunkLru_.push_front(key);
			return it->second;
		}

		// 本区块补光：左邻区块已解码，则用其最右列真实高度重算本区块最左列。
		const auto leftIt = chunkCache_.find(chunkKey(chunkX - 1, chunkZ));
		if (leftIt != chunkCache_.end()) {
			std::array<int16_t, 16> leftHeights{};
			for (int z = 0; z < 16; ++z)
				leftHeights[size_t(z)] = leftIt->second->surface->heights[size_t(z) * 16 + 15];
			mcvc::relightLeftBorder(*entry->surface, leftHeights);
			rebuildImage(entry);
		}

		chunkCache_[key] = entry;
		chunkLru_.push_front(key);
		// 超出上限时从最久未用开始淘汰，但跳过当前视野内的区块（视野优先于上限，
		// 否则最小缩放且视野 > 上限时会陷入「解出即被淘汰、又重解」的死循环）。
		while (chunkLru_.size() > maxChunks_) {
			bool evicted = false;
			for (auto fit = chunkLru_.end(); fit != chunkLru_.begin();) {
				--fit;
				const uint64_t victim = *fit;
				const int cx = int(int32_t(victim >> 32));
				const int cz = int(int32_t(victim & 0xFFFFFFFFu));
				if (cx >= visX0_ && cx <= visX1_ && cz >= visZ0_ && cz <= visZ1_)
					continue; // 视野内：保留
				chunkCache_.erase(victim);
				chunkLru_.erase(fit);
				evicted = true;
				break;
			}
			if (!evicted)
				break; // 剩余都在视野内，停止淘汰
		}

		// 右邻补光：右邻区块已解码，则本区块正是它等待的左邻，给它重算最左列。
		// 复制一份新 surface 改完再替换，避免原地修改已发布给 GUI 的图像。
		const auto rightIt = chunkCache_.find(chunkKey(chunkX + 1, chunkZ));
		if (rightIt != chunkCache_.end()) {
			auto newSurf = std::make_shared<mcvc::ChunkSurface>(*rightIt->second->surface);
			std::array<int16_t, 16> leftHeights{};
			for (int z = 0; z < 16; ++z)
				leftHeights[size_t(z)] = entry->surface->heights[size_t(z) * 16 + 15];
			mcvc::relightLeftBorder(*newSurf, leftHeights);
			auto newRight = std::make_shared<ChunkEntry>();
			newRight->surface = newSurf;
			rebuildImage(newRight);
			chunkCache_[chunkKey(chunkX + 1, chunkZ)] = newRight;
		}
	}
	return entry;
}

void MapViewerWidget::pruneOffscreenRequestsLocked(int cx0, int cx1, int cz0, int cz1)
{
	// 视野变化后，丢弃「还在排队、但已不在可视范围（含缓冲圈）」的请求，
	// 让后台线程只解码当前屏幕真正需要的区块。
	const int x0 = cx0 - kPruneMarginChunks;
	const int x1 = cx1 + kPruneMarginChunks;
	const int z0 = cz0 - kPruneMarginChunks;
	const int z1 = cz1 + kPruneMarginChunks;

	auto it = std::remove_if(
	    chunkRequests_.begin(), chunkRequests_.end(),
	    [&](const std::pair<int, int>& c) {
		    if (c.first >= x0 && c.first <= x1 && c.second >= z0 && c.second <= z1)
			    return false; // 仍在视野内（含缓冲），保留
		    chunkInFlight_.erase(chunkKey(c.first, c.second));
		    return true;
	    });
	chunkRequests_.erase(it, chunkRequests_.end());
}

std::pair<int, int> MapViewerWidget::popBestChunkLocked()
{
	// 离视口中心最近的区块优先。
	size_t best = 0;
	double bestScore = std::numeric_limits<double>::infinity();
	for (size_t i = 0; i < chunkRequests_.size(); ++i) {
		const auto [cx, cz] = chunkRequests_[i];
		const double dx = (double(cx) * 16.0 + 8.0) - workerCx_;
		const double dz = (double(cz) * 16.0 + 8.0) - workerCz_;
		const double score = dx * dx + dz * dz;
		if (score < bestScore) {
			bestScore = score;
			best = i;
		}
	}
	const auto job = chunkRequests_[best];
	chunkRequests_.erase(chunkRequests_.begin() + static_cast<std::ptrdiff_t>(best));
	return job;
}

void MapViewerWidget::workerLoop()
{
	for (;;) {
		std::pair<int, int> job;
		{
			std::unique_lock<std::mutex> lock(mtx_);
			cv_.wait(lock, [this] { return shutdown_ || !chunkRequests_.empty(); });
			if (shutdown_)
				return;
			job = popBestChunkLocked();
		}

		// 读盘 + 解码（不持锁，GUI 不被阻塞）。
		ensureChunk(job.first, job.second);

		{
			std::lock_guard<std::mutex> lock(mtx_);
			chunkInFlight_.erase(chunkKey(job.first, job.second));
		}
		readyCallback_();
	}
}

size_t MapViewerWidget::pendingChunkCount() const
{
	std::lock_guard<std::mutex> lock(mtx_);
	return chunkRequests_.size() + chunkInFlight_.size();
}

size_t MapViewerWidget::cachedChunkCount() const
{
	std::lock_guard<std::mutex> lock(mtx_);
	return chunkCache_.size();
}

std::string MapViewerWidget::blockNameAt(int blockX, int blockZ)
{
	if (!hasWorld())
		return {};
	const ChunkEntryPtr entry = ensureChunk(floorDiv(blockX, 16), floorDiv(blockZ, 16));
	const size_t column = size_t(floorMod(blockZ, 16)) * 16 + size_t(floorMod(blockX, 16));
	return entry->surface->names[column];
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
	const double viewLeft = centerX_ - double(width) / (2.0 * z);
	const double viewTop = centerZ_ - double(height) / (2.0 * z);
	const double viewRight = centerX_ + double(width) / (2.0 * z);
	const double viewBottom = centerZ_ + double(height) / (2.0 * z);

	const int cx0 = floorDiv(int(std::floor(viewLeft)), 16);
	const int cx1 = floorDiv(int(std::floor(viewRight)), 16);
	const int cz0 = floorDiv(int(std::floor(viewTop)), 16);
	const int cz1 = floorDiv(int(std::floor(viewBottom)), 16);

	{
		std::lock_guard<std::mutex> lock(mtx_);
		workerCx_ = centerX_;
		workerCz_ = centerZ_;
		visX0_ = cx0 - kPruneMarginChunks;
		visX1_ = cx1 + kPruneMarginChunks;
		visZ0_ = cz0 - kPruneMarginChunks;
		visZ1_ = cz1 + kPruneMarginChunks;
		pruneOffscreenRequestsLocked(cx0, cx1, cz0, cz1);
	}

	bool anyMissing = false;
	bool anyLoading = false;
	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	const double spinnerAngle = double(nowMs % 720) / 720.0 * 360.0;

	std::vector<std::pair<int, int>> visible;
	visible.reserve(4096);
	{
		std::lock_guard<std::mutex> lock(mtx_);
		for (const auto [cx, cz] : allChunks_) {
			if (cx < cx0 || cx > cx1 || cz < cz0 || cz > cz1)
				continue;
			visible.emplace_back(cx, cz);
		}
	}

	for (const auto [cx, cz] : visible) {
		const double sx = (double(cx) * 16.0 - viewLeft) * z;
		const double sy = (double(cz) * 16.0 - viewTop) * z;
		const QRectF target(sx, sy, 16.0 * z, 16.0 * z);

		ChunkEntryPtr entry;
		bool inflight = false;
		{
			std::lock_guard<std::mutex> lock(mtx_);
			const uint64_t key = chunkKey(cx, cz);
			const auto it = chunkCache_.find(key);
			if (it != chunkCache_.end()) {
				entry = it->second;
			} else {
				inflight = chunkInFlight_.count(key) != 0;
				if (!inflight) {
					chunkInFlight_[key] = true;
					chunkRequests_.push_back({cx, cz});
					inflight = true;
				}
			}
		}

		if (entry && entry->image) {
			painter.drawImage(target, *entry->image);
		} else {
			anyMissing = true;
			if (inflight)
				anyLoading = true;

			// 转圈小动画：只在放大到能看清区块时绘制。
			if (inflight && z >= 0.5) {
				painter.save();
				painter.setClipRect(target);
				painter.translate(target.center());
				painter.rotate(spinnerAngle);
				QPen pen(QColor(255, 255, 255, 170));
				pen.setWidthF(std::max(1.0, z * 0.6));
				pen.setCapStyle(Qt::RoundCap);
				painter.setPen(pen);
				const double radius = std::min(target.width(), target.height()) * 0.28;
				painter.drawLine(QPointF(0, 0), QPointF(radius, 0));
				painter.restore();
			}
		}
	}

	if (anyMissing)
		cv_.notify_all();

	// —— 网格线 ——
	// 大网格：Region 边界（512 方块）；小网格：区块边界（16 方块）。
	// 小网格在屏幕间距 < 4px 时自动隐藏，避免缩放太小时糊成一片。
	if (showGrid_) {
		const double chunkSpacing = 16.0 * z;
		const bool drawChunkGrid = chunkSpacing >= 4.0;
		const auto snap = [](double v) { return std::floor(v) + 0.5; }; // 对齐像素，保证 1px 线清晰

		if (drawChunkGrid) {
			painter.setPen(QPen(QColor(0, 0, 0, 64), 1.0));
			for (int cx = cx0; cx <= cx1 + 1; ++cx) {
				const double sx = snap((double(cx) * 16.0 - viewLeft) * z);
				painter.drawLine(QLineF(sx, 0.0, sx, double(height)));
			}
			for (int cz = cz0; cz <= cz1 + 1; ++cz) {
				const double sy = snap((double(cz) * 16.0 - viewTop) * z);
				painter.drawLine(QLineF(0.0, sy, double(width), sy));
			}
		}

		const int rx0 = floorDiv(cx0, 32);
		const int rx1 = floorDiv(cx1, 32);
		const int rz0 = floorDiv(cz0, 32);
		const int rz1 = floorDiv(cz1, 32);
		painter.setPen(QPen(QColor(0, 0, 0, 150), 2.0));
		for (int rx = rx0; rx <= rx1 + 1; ++rx) {
			const double sx = snap((double(rx) * 512.0 - viewLeft) * z);
			painter.drawLine(QLineF(sx, 0.0, sx, double(height)));
		}
		for (int rz = rz0; rz <= rz1 + 1; ++rz) {
			const double sy = snap((double(rz) * 512.0 - viewTop) * z);
			painter.drawLine(QLineF(0.0, sy, double(width), sy));
		}
	}

	// 转圈动画期间持续重绘。
	if (anyLoading && !spinnerTimer_->isActive())
		spinnerTimer_->start();
	else if (!anyLoading && spinnerTimer_->isActive())
		spinnerTimer_->stop();

	// 调试信息（测试用，确认后可移除）。
	const size_t cached = [this] {
		std::lock_guard<std::mutex> lock(mtx_);
		return chunkCache_.size();
	}();
	const QString hud = QStringLiteral("缩放 %1x  待加载 %2  已缓存 %3")
	                        .arg(zoom_, 0, 'f', 3)
	                        .arg(pendingChunkCount())
	                        .arg(cached);
	painter.setPen(Qt::black);
	painter.drawText(QPointF(9, height - 14), hud);
	painter.setPen(Qt::yellow);
	painter.drawText(QPointF(8, height - 15), hud);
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
