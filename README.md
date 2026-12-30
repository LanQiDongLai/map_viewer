# mcvc_map_viewer —— 基于 Qt 的 2D 俯视地图查看器

读取 Minecraft 存档（解析由 [save_parser](../save_parser) 提供），渲染 2D 俯视地图。

## 构建

```bash
cmake -S . -B build        # 需要 ../save_parser（或 -DMCVC_SAVEPARSER_DIR=...）
cmake --build build -j
```

## 使用

```bash
./build/mcvc_map_viewer                    # 默认打开 ./saves 或 $MCVC_SAVE
MCVC_SAVE=/path/to/world ./build/mcvc_map_viewer
```

- 滚轮缩放（1/16～16 倍）、左键拖拽平移、悬停显示方块坐标与名称
- 「文件 → 打开存档…」切换存档
- 网格线：大网格 = Region 边界（512 方块），小网格 = 区块边界（16 方块）；小网格在缩放太小时自动隐藏
- 网格开关：「视图 → 显示网格」或按 `G` 键
- 渲染规则：每列取最高非空气方块，按方块类型着色
- 渐进式加载：以区块为单位，已解码的立即显示，未解码的显示转圈动画；读取/解码在后台线程
- 无头导出：`MCVC_SCREENSHOT=/tmp/map.png QT_QPA_PLATFORM=offscreen ./build/mcvc_map_viewer`
  - 可加 `MCVC_ZOOM=0.0625`（缩放倍数）、`MCVC_CENTER=0,0`（中心方块坐标）

## 测试

```bash
ctest --test-dir build --output-on-failure
```
