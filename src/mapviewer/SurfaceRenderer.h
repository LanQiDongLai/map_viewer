#pragma once

#include "core/nbt.h"
#include "mapviewer/MapColorData.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// 俯视地表着色，忠实复刻游戏内地图（MapItem）的算法：
//   1. 每列自上而下找第一个「非 NONE 颜色」的方块（空气/玻璃等无色方块会被跳过）；
//   2. 基础色来自 MapColor 数据（从客户端 jar 提取）；
//   3. 水按深度加亮度（浅=亮，深=暗）；其余方块按地形起伏加亮度（上坡=亮，下坡=暗）。
namespace mcvc {

struct ChunkSurface {
	std::array<uint32_t, 256> colors{}; // ARGB
	std::array<int16_t, 256> heights{}; // 最高可见方块的世界 Y
	std::array<std::string, 256> names{}; // 最高可见方块的完整状态名
};

// 去掉方块状态属性（"minecraft:oak_log[axis=y]" -> "minecraft:oak_log"）。
inline std::string_view blockId(std::string_view name)
{
	if (const auto pos = name.find('['); pos != std::string_view::npos)
		return name.substr(0, pos);
	return name;
}

// 方块 -> MapColor 基础色索引（缺省 0 = NONE，透明跳过，与游戏默认一致）。
inline uint8_t mapColorIndexForBlock(std::string_view name)
{
	std::string_view id = blockId(name);
	if (id.rfind("minecraft:", 0) == 0)
		id = id.substr(10);
	const auto it = kBlockMapColor.find(std::string(id));
	return it == kBlockMapColor.end() ? 0 : it->second;
}

// 方块的基础色（未加亮度）。
inline uint32_t surfaceColor(std::string_view name)
{
	return kMapBaseColors[mapColorIndexForBlock(name)];
}

// MapColor.Brightness：LOW=180, NORMAL=220, HIGH=255, LOWEST=135。
inline uint32_t applyBrightness(uint32_t argb, int modifier)
{
	const int r = ((argb >> 16) & 0xFF) * modifier / 255;
	const int g = ((argb >> 8) & 0xFF) * modifier / 255;
	const int b = (argb & 0xFF) * modifier / 255;
	return 0xFF000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
}

inline bool isWaterId(std::string_view name)
{
	const std::string_view id = blockId(name);
	return id == "minecraft:water";
}

// 水的深度亮度（对应 MapItem：diff = depth*0.1，<0.5 亮，>0.9 暗）。
inline uint32_t waterDepthColor(int depth)
{
	const double diff = static_cast<double>(depth) * 0.1;
	const int modifier = diff < 0.5 ? 255 : (diff > 0.9 ? 180 : 220);
	return applyBrightness(kMapBaseColors[12], modifier); // 12 = WATER
}

inline ChunkSurface computeChunkSurface(const ChunkBlocks& blocks, uint32_t voidColor)
{
	ChunkSurface surface;
	surface.colors.fill(voidColor);
	surface.heights.fill(-32000);
	surface.names.fill("minecraft:air");

	std::array<uint8_t, 256> baseIndex{}; // 0 = NONE
	std::array<int, 256> topY{};
	std::array<bool, 256> filled{};

	// 1. 每列找最上方的非 NONE 方块。
	for (auto it = blocks.sections.rbegin(); it != blocks.sections.rend(); ++it) {
		const SectionBlocks& section = it->second;
		const int baseY = section.y * 16;

		// 预先把 palette 转成基础色索引（每个条目只查一次，避免逐方块构造字符串）。
		std::vector<uint8_t> paletteColorIndex(section.palette.size());
		for (size_t i = 0; i < section.palette.size(); ++i)
			paletteColorIndex[i] = mapColorIndexForBlock(section.palette[i]);

		for (int localY = 15; localY >= 0; --localY) {
			const size_t row = size_t(localY) * 256;
			for (int localZ = 0; localZ < 16; ++localZ) {
				for (int localX = 0; localX < 16; ++localX) {
					const size_t column = size_t(localZ) * 16 + size_t(localX);
					if (filled[column])
						continue;

					const uint16_t paletteIndex = section.indices[row + column];
					if (paletteIndex >= section.palette.size())
						continue;
					const uint8_t colorIndex = paletteColorIndex[paletteIndex];
					if (colorIndex == 0) // NONE：透明，继续向下
						continue;

					filled[column] = true;
					const int worldY = baseY + localY;
					baseIndex[column] = colorIndex;
					topY[column] = worldY;
					surface.names[column] = section.palette[paletteIndex];
					surface.heights[column] = static_cast<int16_t>(worldY);
				}
			}
		}
	}

	// 2. 着色。
	for (int localZ = 0; localZ < 16; ++localZ) {
		for (int localX = 0; localX < 16; ++localX) {
			const size_t column = size_t(localZ) * 16 + size_t(localX);
			if (!filled[column])
				continue;

			int modifier = 220; // NORMAL
			if (isWaterId(surface.names[column])) {
				// 数水面以下连续的水方块深度。
				int depth = 0;
				const int surfaceY = topY[column];
				auto floorDiv = [](int v, int d) {
					int q = v / d;
					if ((v % d) < 0)
						--q;
					return q;
				};
				auto floorMod = [](int v, int d) {
					int r = v % d;
					if (r < 0)
						r += d;
					return r;
				};
				const int surfaceSection = floorDiv(surfaceY, 16);
				const int surfaceLocalY = floorMod(surfaceY, 16);
				const int minSection = blocks.sections.empty() ? surfaceSection : blocks.sections.begin()->first;
				for (int sy = surfaceSection; sy >= minSection; --sy) {
					const auto secIt = blocks.sections.find(sy);
					if (secIt == blocks.sections.end())
						continue;
					const SectionBlocks& sec = secIt->second;
					const int startLocalY = (sy == surfaceSection) ? surfaceLocalY - 1 : 15;
					for (int ly = startLocalY; ly >= 0; --ly) {
						const size_t idx = size_t(ly) * 256 + column;
						const uint16_t p = sec.indices[idx];
						if (p >= sec.palette.size())
							continue;
						if (isWaterId(sec.palette[p]))
							++depth;
						else
							goto water_done;
					}
				}
			water_done:
				modifier = (depth <= 4) ? 255 : (depth >= 10) ? 180 : 220;
			} else {
				// 地形起伏：与左邻列的高度差。最左列（localX=0）的左邻在区块外，
				// 此处先保持 NORMAL，待跨区块邻居就绪后由 relightLeftBorder 重算。
				if (localX > 0) {
					const size_t left = size_t(localZ) * 16 + size_t(localX - 1);
					if (filled[left]) {
						const int dh = topY[column] - topY[left];
						if (dh >= 1)
							modifier = 255; // 上坡亮
						else if (dh <= -1)
							modifier = 180; // 下坡暗
					}
				}
			}

			surface.colors[column] = applyBrightness(kMapBaseColors[baseIndex[column]], modifier);
		}
	}

	return surface;
}

// 重算区块最左列（localX=0）的地形起伏明暗，用于跨区块取真实左邻高度。
// leftHeights[z] = 左邻区块最右列（localX=15）在 localZ=z 处的最高可见方块高度；
// -32000 表示该列无可见方块（空气/虚空/区块未生成）。
inline void relightLeftBorder(ChunkSurface& surface, const std::array<int16_t, 16>& leftHeights)
{
	for (int localZ = 0; localZ < 16; ++localZ) {
		const size_t column = size_t(localZ) * 16;
		const int16_t h = surface.heights[column];
		if (h == -32000)
			continue; // 本列无可见方块
		if (isWaterId(surface.names[column]))
			continue; // 水的明暗由深度决定，不参与地形起伏

		int modifier = 220; // NORMAL（左邻不存在时保持普通亮度）
		const int16_t lh = leftHeights[size_t(localZ)];
		if (lh != -32000) {
			const int dh = static_cast<int>(h) - static_cast<int>(lh);
			if (dh >= 1)
				modifier = 255; // 上坡亮
			else if (dh <= -1)
				modifier = 180; // 下坡暗
		}
		surface.colors[column] = applyBrightness(surfaceColor(surface.names[column]), modifier);
	}
}

} // namespace mcvc
