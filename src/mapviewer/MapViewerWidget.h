#pragma once

#include <QImage>
#include <QPoint>
#include <QTimer>
#include <QWidget>

#include <algorithm>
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

// 基于区块的渐进式俯视地图查看器：
//   * 每个区块解码后立即以 16x16 图像显示，已解码的先显示、未解码的转圈等待；
//   * 缩放范围 [1/16, 16]（像素/方块）；
//   * 区块读取/解码全部在后台线程，UI 线程只做绘制。
class MapViewerWidget : public QWidget {
	Q_OBJECT

public:
	explicit MapViewerWidget(QWidget* parent = nullptr);
	~MapViewerWidget() override;

	bool setWorld(const std::filesystem::path& worldRoot, std::string* error = nullptr);
	bool hasWorld() const { return !regionDir_.empty(); }

	void centerOn(int blockX, int blockZ);
	void setZoom(double z) { zoom_ = std::clamp(z, kMinZoom, kMaxZoom); update(); }
	double zoom() const { return zoom_; }

	// 世界方块坐标处的方块名（悬停用；按需同步解码一个区块）。
	std::string blockNameAt(int blockX, int blockZ);

	// 尚未完成的后台区块数。
	size_t pendingChunkCount() const;

signals:
	void hovered(int blockX, int blockZ);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;

private:
	struct ChunkEntry {
		std::shared_ptr<mcvc::ChunkSurface> surface;
		std::shared_ptr<QImage> image; // 16x16
	};
	using ChunkEntryPtr = std::shared_ptr<ChunkEntry>;

	static constexpr int kChunkPx = 16;
	static constexpr double kMinZoom = 1.0 / 16.0;
	static constexpr double kMaxZoom = 16.0;
	static constexpr uint32_t kVoidColor = 0xFF1A1E26;

	ChunkEntryPtr ensureChunk(int chunkX, int chunkZ);
	static std::shared_ptr<mcvc::ChunkSurface> voidSurface();
	bool chunkExistsInRegion(int regionX, int regionZ, int localX, int localZ);
	void buildChunkIndex();

	// 后台线程。
	void workerLoop();
	std::pair<int, int> popBestChunkLocked();
	void clearCachesLocked();
	uint64_t chunkKey(int cx, int cz) const;

	std::filesystem::path regionDir_;
	double centerX_ = 0.0;
	double centerZ_ = 0.0;
	double zoom_ = 2.0;
	bool dragging_ = false;
	QPoint lastPos_;

	// ---- 并发状态（由 mtx_ 保护）----
	mutable std::mutex mtx_;
	std::condition_variable cv_;
	std::thread worker_;
	bool shutdown_ = false;
	double workerCx_ = 0.0;
	double workerCz_ = 0.0;

	std::vector<std::pair<int, int>> allChunks_; // 全部已生成区块（区块坐标）
	std::vector<std::pair<int, int>> chunkRequests_;
	std::unordered_map<uint64_t, bool> chunkInFlight_;
	std::unordered_map<uint64_t, ChunkEntryPtr> chunkCache_;
	std::list<uint64_t> chunkLru_;
	size_t maxChunks_ = 8192;

	std::unordered_map<uint64_t, std::vector<mcvc::ChunkEntry>> regionChunks_;
	std::unordered_map<uint64_t, bool> regionKnown_;

	QTimer* spinnerTimer_ = nullptr;
	std::function<void()> readyCallback_;
};
