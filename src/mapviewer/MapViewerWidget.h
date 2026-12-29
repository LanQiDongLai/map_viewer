#pragma once

#include <QImage>
#include <QPoint>
#include <QWidget>

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/region_io.h"
#include "mapviewer/SurfaceRenderer.h"

// 基于瓦片金字塔（LOD）的俯视地图查看器：
//   * 固定 256x256 瓦片；LOD L 的瓦片覆盖 256*2^L 个方块；
//   * 缩放范围 [1/16, 16]（像素/方块），LOD 随缩放自动选择；
//   * 方块读取、解码、瓦片生成全部在后台线程进行，UI 线程只做绘制。
class MapViewerWidget : public QWidget {
	Q_OBJECT

public:
	explicit MapViewerWidget(QWidget* parent = nullptr);
	~MapViewerWidget() override;

	bool setWorld(const std::filesystem::path& worldRoot, std::string* error = nullptr);
	bool hasWorld() const { return !regionDir_.empty(); }

	void centerOn(int blockX, int blockZ);
	double zoom() const { return zoom_; }

	// 世界方块坐标处的方块名（悬停用；会按需同步读取一个区块）。
	std::string blockNameAt(int blockX, int blockZ);

	// 尚未完成的后台瓦片数（供截图/测试等待空闲）。
	size_t pendingTileCount() const;

signals:
	void hovered(int blockX, int blockZ);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;

private:
	struct TileKey {
		int lod = 0;
		int tx = 0;
		int ty = 0;
		bool operator==(const TileKey& other) const = default;
	};
	struct TileKeyHash {
		size_t operator()(const TileKey& k) const
		{
			size_t h = std::hash<int>{}(k.lod);
			h = h * 31 + std::hash<int>{}(k.tx);
			h = h * 31 + std::hash<int>{}(k.ty);
			return h;
		}
	};

	using Surface = mcvc::ChunkSurface;
	using SurfacePtr = std::shared_ptr<Surface>;
	using TilePtr = std::shared_ptr<QImage>;

	static constexpr int kTileSize = 256;
	static constexpr int kMaxLod = 4;
	static constexpr double kMinZoom = 1.0 / 16.0;
	static constexpr double kMaxZoom = 16.0;
	static constexpr uint32_t kVoidColor = 0xFF1A1E26;

	int lodForZoom(double z) const;

	// 读取瓦片（已缓存则返回，否则入队请求并返回空）。
	TilePtr tileImage(int lod, int tx, int ty);
	// 读取区块表面（共享缓存，worker 与悬停共用）。
	SurfacePtr chunkSurface(int chunkX, int chunkZ);
	// 判断区域里某区块是否存在（区域扫描结果会被缓存）。
	bool chunkExistsInRegion(int regionX, int regionZ, int localX, int localZ);

	// 后台线程。
	void workerLoop();
	TilePtr computeTile(int lod, int tx, int ty);
	TileKey popBestLocked();

	void clearCachesLocked();
	uint64_t chunkKey(int cx, int cz) const;

	std::filesystem::path regionDir_;
	double centerX_ = 0.0;
	double centerZ_ = 0.0;
	double zoom_ = 2.0;
	bool dragging_ = false;
	QPoint lastPos_;
	int lastLod_ = -1;

	// ---- 并发状态（由 mtx_ 保护）----
	mutable std::mutex mtx_;
	std::condition_variable cv_;
	std::thread worker_;
	bool shutdown_ = false;
	double workerCx_ = 0.0;
	double workerCz_ = 0.0;
	int workerLod_ = 0;

	std::vector<TileKey> requests_;
	std::unordered_map<TileKey, bool, TileKeyHash> inFlight_;
	std::unordered_map<TileKey, TilePtr, TileKeyHash> tileCache_;
	std::list<TileKey> tileLru_;
	size_t maxTiles_ = 1024;

	std::unordered_map<uint64_t, SurfacePtr> chunkCache_;
	std::list<uint64_t> chunkLru_;
	size_t maxChunks_ = 8192;

	std::unordered_map<uint64_t, std::vector<mcvc::ChunkEntry>> regionChunks_;
	std::unordered_map<uint64_t, bool> regionKnown_;

	std::function<void()> readyCallback_;
};
