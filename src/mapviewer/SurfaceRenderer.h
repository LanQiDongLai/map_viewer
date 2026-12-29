#pragma once

#include "core/nbt.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>

// 纯 C++（不依赖 Qt）的俯视地表着色，风格对齐游戏内地图 / 小地图 mod：
//   * 常见方块使用精确的 Minecraft 地图色；
//   * 未知方块从 Minecraft MapColor 调色板取色（保证整体协调）；
//   * 水体按深度做浅蓝 -> 深蓝渐变。
namespace mcvc {

struct ChunkSurface {
	std::array<uint32_t, 256> colors{}; // ARGB
	std::array<int16_t, 256> heights{}; // 最高方块的世界 Y
	std::array<std::string, 256> names{}; // 最高方块的完整状态名
};

// Minecraft MapColor 基础调色板（前 52 色），未知方块的确定性回退色源。
inline constexpr std::array<uint32_t, 52> kMapPalette = {
    0xFF000000, // 0  none
    0xFF7FB238, // 1  grass
    0xFFF7E9A3, // 2  sand
    0xFFC7C7C7, // 3  wool
    0xFFFF0000, // 4  fire
    0xFFA0A0FF, // 5  ice
    0xFFA7A7A7, // 6  metal
    0xFF007C00, // 7  plant
    0xFFFFFFFF, // 8  snow
    0xFFA4A8B8, // 9  clay
    0xFF976D4D, // 10 dirt
    0xFF707070, // 11 stone
    0xFF4040FF, // 12 water
    0xFF8F7748, // 13 wood
    0xFFFFFCF5, // 14 quartz
    0xFFD87F33, // 15 orange
    0xFFB24CD8, // 16 magenta
    0xFF6699D8, // 17 light blue
    0xFFE5E533, // 18 yellow
    0xFF7FCC19, // 19 light green
    0xFFF27FA5, // 20 pink
    0xFF4C4C4C, // 21 gray
    0xFF999999, // 22 light gray
    0xFF4C7F99, // 23 cyan
    0xFF7F3FB2, // 24 purple
    0xFF334CB2, // 25 blue
    0xFF664C33, // 26 brown
    0xFF667F33, // 27 green
    0xFF993333, // 28 red
    0xFF191919, // 29 black
    0xFFFAEE4D, // 30 gold
    0xFF5CDBD5, // 31 diamond
    0xFF4A80FF, // 32 lapis
    0xFF004C33, // 33 emerald
    0xFF573B0C, // 34 podzol
    0xFF323232, // 35 nether
    0xFFBE7D64, // 36 terracotta white
    0xFFCA7F66, // 37 terracotta orange
    0xFFBF557E, // 38 terracotta magenta
    0xFF637EA5, // 39 terracotta light blue
    0xFFE0C74C, // 40 terracotta yellow
    0xFF7F993E, // 41 terracotta light green
    0xFFD89097, // 42 terracotta pink
    0xFF444444, // 43 terracotta gray
    0xFF9B9FA4, // 44 terracotta light gray
    0xFF4E8BA0, // 45 terracotta cyan
    0xFF7E4796, // 46 terracotta purple
    0xFF4D5B9C, // 47 terracotta blue
    0xFF6F5B46, // 48 terracotta brown
    0xFF5C753A, // 49 terracotta green
    0xFF974544, // 50 terracotta red
    0xFF23201F, // 51 terracotta black
};

// 去掉方块状态属性（"minecraft:oak_log[axis=y]" -> "minecraft:oak_log"）。
inline std::string_view blockId(std::string_view name)
{
	if (const auto pos = name.find('['); pos != std::string_view::npos)
		return name.substr(0, pos);
	return name;
}

inline bool isWater(std::string_view name)
{
	const std::string_view id = blockId(name);
	return id == "minecraft:water" || id == "minecraft:flowing_water";
}

// 水体按深度着色：越浅越亮。
inline uint32_t waterDepthColor(int depth)
{
	if (depth <= 1)
		return 0xFF9DB8FF;
	if (depth <= 3)
		return 0xFF7C9CFF;
	if (depth <= 6)
		return 0xFF5E80F0;
	if (depth <= 10)
		return 0xFF4A66D8;
	return 0xFF3B52B8;
}

inline uint32_t surfaceColor(std::string_view name)
{
	const std::string_view id = blockId(name);

	static const std::unordered_map<std::string, uint32_t> table = {
	    // 地形
	    {"minecraft:grass_block", 0xFF7FB238},
	    {"minecraft:grass", 0xFF7FB238},
	    {"minecraft:short_grass", 0xFF7FB238},
	    {"minecraft:tall_grass", 0xFF7FB238},
	    {"minecraft:fern", 0xFF7FB238},
	    {"minecraft:large_fern", 0xFF7FB238},
	    {"minecraft:dirt", 0xFF976D4D},
	    {"minecraft:coarse_dirt", 0xFF7F5E42},
	    {"minecraft:rooted_dirt", 0xFF8F6749},
	    {"minecraft:podzol", 0xFF573B0C},
	    {"minecraft:mycelium", 0xFF7F6B5A},
	    {"minecraft:stone", 0xFF707070},
	    {"minecraft:cobblestone", 0xFF707070},
	    {"minecraft:mossy_cobblestone", 0xFF6B7A5A},
	    {"minecraft:bedrock", 0xFF191919},
	    {"minecraft:deepslate", 0xFF505052},
	    {"minecraft:cobbled_deepslate", 0xFF4C4C4E},
	    {"minecraft:tuff", 0xFF6B6B62},
	    {"minecraft:gravel", 0xFF7F7870},
	    {"minecraft:sand", 0xFFF7E9A3},
	    {"minecraft:red_sand", 0xFFD9AE57},
	    {"minecraft:sandstone", 0xFFE9DCB0},
	    {"minecraft:red_sandstone", 0xFFC4784A},
	    {"minecraft:clay", 0xFF9BA4B0},
	    {"minecraft:terracotta", 0xFF985F3D},
	    // 水 / 冰 / 雪
	    {"minecraft:water", 0xFF5E80F0},
	    {"minecraft:ice", 0xFFA0A0FF},
	    {"minecraft:packed_ice", 0xFF9090FF},
	    {"minecraft:blue_ice", 0xFF7474FF},
	    {"minecraft:snow", 0xFFF0F5F5},
	    {"minecraft:snow_block", 0xFFFFFFFF},
	    // 树木
	    {"minecraft:oak_log", 0xFF8F7748},
	    {"minecraft:spruce_log", 0xFF4A3822},
	    {"minecraft:birch_log", 0xFFC8C0B0},
	    {"minecraft:jungle_log", 0xFF5A432A},
	    {"minecraft:acacia_log", 0xFF6B5A45},
	    {"minecraft:dark_oak_log", 0xFF3E2E1A},
	    {"minecraft:mangrove_log", 0xFF5A4028},
	    {"minecraft:cherry_log", 0xFFC8A09A},
	    {"minecraft:oak_leaves", 0xFF3B8F3B},
	    {"minecraft:spruce_leaves", 0xFF2E6B3A},
	    {"minecraft:birch_leaves", 0xFF5B8F4B},
	    {"minecraft:jungle_leaves", 0xFF2E7A2E},
	    {"minecraft:acacia_leaves", 0xFF3B8F3B},
	    {"minecraft:dark_oak_leaves", 0xFF2E6B3A},
	    {"minecraft:oak_planks", 0xFFA8823F},
	    {"minecraft:spruce_planks", 0xFF7A5A35},
	    {"minecraft:birch_planks", 0xFFC8B078},
	    // 石类 / 结构
	    {"minecraft:granite", 0xFF9A6A5A},
	    {"minecraft:diorite", 0xFFBDBDBD},
	    {"minecraft:andesite", 0xFF8A8A88},
	    {"minecraft:obsidian", 0xFF1A1026},
	    {"minecraft:moss_block", 0xFF5C6B3C},
	    // 下界 / 末地
	    {"minecraft:netherrack", 0xFF6E3A3A},
	    {"minecraft:basalt", 0xFF4F4F55},
	    {"minecraft:blackstone", 0xFF2A2A32},
	    {"minecraft:magma_block", 0xFF8A3A1A},
	    {"minecraft:soul_sand", 0xFF4A352A},
	    {"minecraft:soul_soil", 0xFF3A2A22},
	    {"minecraft:crimson_nylium", 0xFF876B62},
	    {"minecraft:warped_nylium", 0xFF4C3E5C},
	    {"minecraft:crimson_stem", 0xFF575C5C},
	    {"minecraft:warped_stem", 0xFF167E86},
	    {"minecraft:end_stone", 0xFFDBDE9C},
	    // 矿石
	    {"minecraft:coal_ore", 0xFF707070},
	    {"minecraft:deepslate_coal_ore", 0xFF505052},
	    {"minecraft:iron_ore", 0xFFB0A098},
	    {"minecraft:deepslate_iron_ore", 0xFF806A58},
	    {"minecraft:copper_ore", 0xFFB8735A},
	    {"minecraft:gold_ore", 0xFFD0B040},
	    {"minecraft:diamond_ore", 0xFF5CDDD5},
	    {"minecraft:redstone_ore", 0xFFA03030},
	    {"minecraft:lapis_ore", 0xFF4A80FF},
	    {"minecraft:emerald_ore", 0xFF00A060},
	    // 花朵/作物
	    {"minecraft:dandelion", 0xFFFFD84D},
	    {"minecraft:poppy", 0xFFE03434},
	    {"minecraft:blue_orchid", 0xFF2FA0E0},
	    {"minecraft:allium", 0xFFB878E0},
	    {"minecraft:azure_bluet", 0xFFE0E0E0},
	    {"minecraft:tulip", 0xFFE05A5A},
	    {"minecraft:oxeye_daisy", 0xFFF0F0D0},
	    {"minecraft:cornflower", 0xFF5A80E0},
	    {"minecraft:lily_of_the_valley", 0xFFF0F0F0},
	    {"minecraft:wither_rose", 0xFF202020},
	    {"minecraft:sunflower", 0xFFFFE040},
	    {"minecraft:wildflowers", 0xFFE0D060},
	    {"minecraft:wheat", 0xFFD8C040},
	};

	if (const auto it = table.find(std::string(id)); it != table.end())
		return it->second;

	// 回退：从调色板取确定性颜色（跳过 0 号黑色），保证整体风格协调。
	const size_t hash = std::hash<std::string>{}(std::string(id));
	return kMapPalette[1 + hash % (kMapPalette.size() - 1)];
}

// 在某列水面以下找海底（第一个既非水也非空气的方块）的世界 Y；找不到返回 -32000。
inline int seafloorBelow(const ChunkBlocks& blocks, int localX, int localZ, int surfaceY)
{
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

	if (blocks.sections.empty())
		return -32000;

	const int surfaceSection = floorDiv(surfaceY, 16);
	const int surfaceLocalY = floorMod(surfaceY, 16);
	const int minSection = blocks.sections.begin()->first;

	for (int sy = surfaceSection; sy >= minSection; --sy) {
		const auto it = blocks.sections.find(sy);
		if (it == blocks.sections.end())
			continue;
		const SectionBlocks& section = it->second;
		const int startLocalY = (sy == surfaceSection) ? surfaceLocalY - 1 : 15;
		for (int ly = startLocalY; ly >= 0; --ly) {
			const size_t idx = size_t(ly) * 256 + size_t(localZ) * 16 + size_t(localX);
			const uint16_t p = section.indices[idx];
			if (p >= section.palette.size())
				continue;
			const std::string& state = section.palette[p];
			if (!isWater(state) && state != "minecraft:air")
				return sy * 16 + ly;
		}
	}
	return -32000;
}

inline ChunkSurface computeChunkSurface(const ChunkBlocks& blocks, uint32_t voidColor)
{
	ChunkSurface surface;
	surface.colors.fill(voidColor);
	surface.heights.fill(-32000);
	surface.names.fill("minecraft:air");

	std::array<bool, 256> filled{};

	for (auto it = blocks.sections.rbegin(); it != blocks.sections.rend(); ++it) {
		const SectionBlocks& section = it->second;
		const int baseY = section.y * 16;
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
					const std::string& name = section.palette[paletteIndex];
					if (name == "minecraft:air")
						continue;

					filled[column] = true;
					const int worldY = baseY + localY;
					surface.heights[column] = static_cast<int16_t>(worldY);
					surface.names[column] = name;
					surface.colors[column] = surfaceColor(name);
				}
			}
		}
	}

	// 水体二次着色：按水深渐变。
	for (int localZ = 0; localZ < 16; ++localZ) {
		for (int localX = 0; localX < 16; ++localX) {
			const size_t column = size_t(localZ) * 16 + size_t(localX);
			if (!isWater(surface.names[column]))
				continue;

			const int surfaceY = surface.heights[column];
			const int floorY = seafloorBelow(blocks, localX, localZ, surfaceY);
			const int depth = (floorY == -32000) ? 16 : (surfaceY - floorY);
			surface.colors[column] = waterDepthColor(depth);
		}
	}

	return surface;
}

} // namespace mcvc
