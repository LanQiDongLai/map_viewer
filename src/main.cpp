#include "mapviewer/MapViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QFileDialog>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPixmap>
#include <QStatusBar>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

int main(int argc, char* argv[])
{
	QApplication app(argc, argv);

	QMainWindow window;
	window.setWindowTitle(QStringLiteral("mcvc 地图查看器"));

	auto* viewer = new MapViewerWidget(&window);
	window.setCentralWidget(viewer);
	window.resize(1100, 760);

	auto* status = new QLabel(QStringLiteral("就绪"));
	window.statusBar()->addWidget(status);

	QMenu* fileMenu = window.menuBar()->addMenu(QStringLiteral("文件(&F)"));
	QAction* openAction = fileMenu->addAction(QStringLiteral("打开存档…"));
	openAction->setShortcut(QKeySequence::Open);
	QObject::connect(openAction, &QAction::triggered, [&window, viewer, status]() {
		const QString dir = QFileDialog::getExistingDirectory(&window, QStringLiteral("选择存档根目录"));
		if (dir.isEmpty())
			return;
		std::string error;
		if (!viewer->setWorld(dir.toStdString(), &error))
			status->setText(QStringLiteral("打开失败：") + QString::fromStdString(error));
		else
			status->setText(QStringLiteral("已加载：") + dir);
	});
	fileMenu->addSeparator();
	QAction* quitAction = fileMenu->addAction(QStringLiteral("退出"));
	quitAction->setShortcut(QKeySequence::Quit);
	QObject::connect(quitAction, &QAction::triggered, &app, &QApplication::quit);

	QMenu* viewMenu = window.menuBar()->addMenu(QStringLiteral("视图(&V)"));
	QAction* gridAction = viewMenu->addAction(QStringLiteral("显示网格"));
	gridAction->setCheckable(true);
	gridAction->setChecked(viewer->showGrid());
	gridAction->setShortcut(QKeySequence(QStringLiteral("G")));
	QObject::connect(gridAction, &QAction::toggled, viewer, [viewer](bool on) {
		viewer->setShowGrid(on);
	});

	QObject::connect(viewer, &MapViewerWidget::hovered, [viewer, status](int blockX, int blockZ) {
		if (!viewer->hasWorld())
			return;
		const QString name = QString::fromStdString(viewer->blockNameAt(blockX, blockZ));
		status->setText(QStringLiteral("(%1, %2)  %3").arg(blockX).arg(blockZ).arg(name));
	});

	// 默认尝试打开 MCVC_SAVE 或 ./saves。
	const char* save = std::getenv("MCVC_SAVE");
	const std::string defaultSave = save && *save ? save : "saves";
	std::string error;
	if (viewer->setWorld(defaultSave, &error))
		status->setText(QStringLiteral("已加载：") + QString::fromStdString(defaultSave));

	window.show();

	// 便于无头验证/导出：设置 MCVC_SCREENSHOT=/path/out.png 时，渲染一帧后保存并退出。
	const char* screenshot = std::getenv("MCVC_SCREENSHOT");
	if (screenshot && *screenshot) {
		// 可选：MCVC_ZOOM（缩放倍数）、MCVC_CENTER（"x,z" 中心方块坐标）、MCVC_CACHE（缓存上限）。
		if (const char* zenv = std::getenv("MCVC_ZOOM"))
			viewer->setZoom(std::atof(zenv));
		if (const char* cenv = std::getenv("MCVC_CENTER")) {
			const QString center = QString::fromUtf8(cenv);
			const int comma = center.indexOf(',');
			if (comma > 0)
				viewer->centerOn(center.left(comma).toInt(), center.mid(comma + 1).toInt());
		}
		if (const char* cacheEnv = std::getenv("MCVC_CACHE"))
			viewer->setMaxChunks(static_cast<size_t>(std::atoi(cacheEnv)));
		// 可选：MCVC_PAN="x,z;x,z;..." 依次平移并等每帧加载完（验证视野外剪枝与缓存淘汰）。
		if (const char* panEnv = std::getenv("MCVC_PAN")) {
			for (const QString& part : QString::fromUtf8(panEnv).split(';', Qt::SkipEmptyParts)) {
				const int comma = part.indexOf(',');
				if (comma > 0)
					viewer->centerOn(part.left(comma).toInt(), part.mid(comma + 1).toInt());
				app.processEvents();
				for (int i = 0; i < 1200 && viewer->pendingChunkCount() > 0; ++i) {
					app.processEvents();
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				}
			}
			std::fprintf(stderr, "平移结束：已缓存 %zu 块，待加载 %zu\n",
			             viewer->cachedChunkCount(), viewer->pendingChunkCount());
		}
		// 先触发首次绘制并请求区块，再等待后台加载（最多 12 秒）。
		app.processEvents();
		for (int i = 0; i < 1200 && viewer->pendingChunkCount() > 0; ++i) {
			app.processEvents();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		app.processEvents();
		const QImage image = window.grab().toImage();
		image.save(QString::fromUtf8(screenshot));
		return 0;
	}

	return app.exec();
}
