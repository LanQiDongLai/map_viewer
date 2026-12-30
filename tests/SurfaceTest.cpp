#include "mapviewer/SurfaceRenderer.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const std::string& message)
{
	if (!condition) {
		std::fprintf(stderr, "FAIL: %s\n", message.c_str());
		++failures;
	}
}

class NbtWriter {
public:
	void u8(uint8_t value) { data.push_back(value); }
	void i16(uint16_t value)
	{
		u8(uint8_t(value >> 8));
		u8(uint8_t(value));
	}
	void i32(int32_t value)
	{
		u8(uint8_t(value >> 24));
		u8(uint8_t(value >> 16));
		u8(uint8_t(value >> 8));
		u8(uint8_t(value));
	}
	void i64(uint64_t value)
	{
		i32(static_cast<int32_t>(value >> 32));
		i32(static_cast<int32_t>(value));
	}
	void str(std::string_view value)
	{
		i16(static_cast<uint16_t>(value.size()));
		data.insert(data.end(), value.begin(), value.end());
	}
	void tag(uint8_t type, std::string_view name)
	{
		u8(type);
		str(name);
	}
	void end() { u8(0); }
	void byteTag(std::string_view name, int8_t value)
	{
		tag(1, name);
		u8(static_cast<uint8_t>(value));
	}
	void intTag(std::string_view name, int32_t value)
	{
		tag(3, name);
		i32(value);
	}
	void longArrayTag(std::string_view name, const std::vector<uint64_t>& values)
	{
		tag(12, name);
		i32(static_cast<int32_t>(values.size()));
		for (uint64_t value : values)
			i64(value);
	}
	void listHeader(std::string_view name, uint8_t elementType, int32_t count)
	{
		tag(9, name);
		u8(elementType);
		i32(count);
	}
	std::vector<uint8_t> data;
};

std::vector<uint64_t> packIndices(const std::vector<uint16_t>& values, unsigned bits)
{
	const unsigned perLong = 64 / bits;
	const size_t longCount = (values.size() + perLong - 1) / perLong;
	std::vector<uint64_t> packed(longCount, 0);
	const uint64_t mask = (uint64_t(1) << bits) - 1;
	for (size_t i = 0; i < values.size(); ++i)
		packed[i / perLong] |= (uint64_t(values[i]) & mask) << ((i % perLong) * bits);
	return packed;
}

// 构造一个单 section 的区块：palette 为 [air, block]，indices 指定哪些格子放 block。
std::vector<uint8_t> makeSectionChunk(int sectionY, const std::string& block,
                                      const std::vector<uint16_t>& indices)
{
	NbtWriter writer;
	writer.u8(10);
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 1);
	writer.byteTag("Y", static_cast<int8_t>(sectionY));
	writer.tag(10, "block_states");
	writer.longArrayTag("data", packIndices(indices, 4));
	writer.listHeader("palette", 8, 2);
	writer.str("minecraft:air");
	writer.str(block);
	writer.end(); // block_states
	writer.end(); // section
	writer.end(); // root
	return writer.data;
}

mcvc::ChunkSurface compute(const std::vector<uint8_t>& nbt)
{
	mcvc::ChunkBlocks blocks;
	std::string error;
	if (!mcvc::decodeChunkBlocks(nbt.data(), nbt.size(), blocks, error))
		std::fprintf(stderr, "decode error: %s\n", error.c_str());
	return mcvc::computeChunkSurface(blocks, 0xFF1A1E26u);
}

void testBaseColors()
{
	check(mcvc::surfaceColor("minecraft:grass_block") == 0xFF7FB238u, "grass_block 是 GRASS 亮绿");
	check(mcvc::surfaceColor("minecraft:short_grass") == 0xFF007C00u, "short_grass 是 PLANT 深绿");
	check(mcvc::surfaceColor("minecraft:oak_leaves") == 0xFF007C00u, "树叶是 PLANT 深绿");
	check(mcvc::surfaceColor("minecraft:dandelion") == 0xFF007C00u, "蒲公英是 PLANT 深绿");
	check(mcvc::surfaceColor("minecraft:stone") == 0xFF707070u, "石头灰色");
	check(mcvc::surfaceColor("minecraft:water") == 0xFF4040FFu, "水蓝色");
	check(mcvc::surfaceColor("minecraft:coal_ore") == 0xFF707070u, "煤矿在地图上是 STONE 灰");
	check(mcvc::surfaceColor("minecraft:glass") == 0xFF000000u, "玻璃是 NONE（无色）");
	check(mcvc::surfaceColor("minecraft:short_grass") != mcvc::surfaceColor("minecraft:grass_block"),
	      "草植物与草方块颜色可区分");
}

void testWaterDepth()
{
	const uint32_t water = mcvc::surfaceColor("minecraft:water");
	check(mcvc::waterDepthColor(1) == mcvc::applyBrightness(water, 255), "浅水=HIGH");
	check(mcvc::waterDepthColor(7) == mcvc::applyBrightness(water, 220), "中水=NORMAL");
	check(mcvc::waterDepthColor(16) == mcvc::applyBrightness(water, 180), "深水=LOW");
	check(mcvc::waterDepthColor(1) != mcvc::waterDepthColor(16), "水深渐变有差异");
}

void testGlassSkip()
{
	// section Y=0: stone 在 (0,0,0)；section Y=1: glass 在 (0,0,0)。玻璃应被跳过，透出石头。
	NbtWriter writer;
	writer.u8(10);
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 2);
	{
		writer.byteTag("Y", 0);
		writer.tag(10, "block_states");
		std::vector<uint16_t> idx(4096, 0);
		idx[0] = 1;
		writer.longArrayTag("data", packIndices(idx, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:stone");
		writer.end();
		writer.end();
	}
	{
		writer.byteTag("Y", 1);
		writer.tag(10, "block_states");
		std::vector<uint16_t> idx(4096, 0);
		idx[0] = 1;
		writer.longArrayTag("data", packIndices(idx, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:glass");
		writer.end();
		writer.end();
	}
	writer.end();

	const mcvc::ChunkSurface surface = compute(writer.data);
	check(surface.names[0] == "minecraft:stone", "玻璃被跳过，透出石头");
	check(surface.colors[0] == mcvc::applyBrightness(mcvc::surfaceColor("minecraft:stone"), 220),
	      "石头按 NORMAL 亮度着色");
}

void testPlantTop()
{
	// section Y=0: grass_block；section Y=1: short_grass 盖在上面。
	std::vector<uint16_t> ground(4096, 0);
	ground[0] = 1;
	std::vector<uint16_t> plant(4096, 0);
	plant[0] = 1;

	NbtWriter writer;
	writer.u8(10);
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 2);
	{
		writer.byteTag("Y", 0);
		writer.tag(10, "block_states");
		writer.longArrayTag("data", packIndices(ground, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:grass_block");
		writer.end();
		writer.end();
	}
	{
		writer.byteTag("Y", 1);
		writer.tag(10, "block_states");
		writer.longArrayTag("data", packIndices(plant, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:short_grass");
		writer.end();
		writer.end();
	}
	writer.end();

	const mcvc::ChunkSurface surface = compute(writer.data);
	check(surface.names[0] == "minecraft:short_grass", "顶部透明方块被保留");
	check(surface.colors[0] == mcvc::applyBrightness(mcvc::surfaceColor("minecraft:short_grass"), 220),
	      "草植物用 PLANT 深绿（NORMAL 亮度）");
}

void testReliefShading()
{
	// section Y=0: col0 石头在 y=0，col1 石头在 y=15。col1 比 col0 高 -> HIGH 亮度。
	std::vector<uint16_t> idx(4096, 0);
	idx[0] = 1;             // (0,0,0)
	idx[15 * 256 + 1] = 1;  // (1,15,0)
	const std::vector<uint8_t> nbt = makeSectionChunk(0, "minecraft:stone", idx);

	const mcvc::ChunkSurface surface = compute(nbt);
	const uint32_t stone = mcvc::surfaceColor("minecraft:stone");
	check(surface.colors[1] == mcvc::applyBrightness(stone, 255), "上坡列更亮（HIGH）");
	// 最左列的左邻在区块外，单区块计算时先保持 NORMAL，由 relightLeftBorder 跨区块补光。
	check(surface.colors[0] == mcvc::applyBrightness(stone, 220), "最左列等待左邻时默认 NORMAL");
}

void testRelightLeftBorder()
{
	// col0 石头在 y=0；col1..15 用 y=0 的石头垫满，保证这些列 filled 且高度已知。
	std::vector<uint16_t> idx(4096, 0);
	for (int localX = 0; localX < 16; ++localX)
		idx[size_t(localX)] = 1; // (localX, 0, 0) 石头
	const std::vector<uint8_t> nbt = makeSectionChunk(0, "minecraft:stone", idx);
	mcvc::ChunkSurface surface = compute(nbt);
	const uint32_t stone = mcvc::surfaceColor("minecraft:stone");

	// 左邻（世界 x=-1 那列）高度为 15：本区块最左列 y=0 比左邻低 -> 下坡暗（LOW）。
	std::array<int16_t, 16> leftHeights{};
	leftHeights.fill(15);
	mcvc::relightLeftBorder(surface, leftHeights);
	check(surface.colors[0] == mcvc::applyBrightness(stone, 180), "左邻更高时最左列为下坡暗（LOW）");

	// 左邻不存在（无可见方块）：最左列保持 NORMAL。
	std::array<int16_t, 16> none{};
	none.fill(-32000);
	mcvc::relightLeftBorder(surface, none);
	check(surface.colors[0] == mcvc::applyBrightness(stone, 220), "左邻不存在时最左列保持 NORMAL");
}

} // namespace

int main()
{
	testBaseColors();
	testWaterDepth();
	testGlassSkip();
	testPlantTop();
	testReliefShading();
	testRelightLeftBorder();

	if (failures == 0)
		std::printf("all map_viewer tests passed\n");
	return failures == 0 ? 0 : 1;
}
