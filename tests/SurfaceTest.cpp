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

void testSurfaceRenderer()
{
	NbtWriter writer;
	writer.u8(10);
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 2);

	// Section Y=0：column 0 在 (0,0,0) 放石头；column 1 在 (1,15,0) 放石头（浅水海底）。
	{
		writer.byteTag("Y", 0);
		writer.tag(10, "block_states");
		std::vector<uint16_t> indices(4096, 0);
		indices[0] = 1;          // (0,0,0) stone
		indices[15 * 256 + 1] = 1; // (1,15,0) stone
		writer.longArrayTag("data", packIndices(indices, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:stone");
		writer.end(); // block_states
		writer.end(); // section
	}
	// Section Y=1：column 0 与 column 1 在 localY=0 放水（水面 y=16）。
	{
		writer.byteTag("Y", 1);
		writer.tag(10, "block_states");
		std::vector<uint16_t> indices(4096, 0);
		indices[0] = 1; // (0,0,0) water
		indices[1] = 1; // (1,0,0) water
		writer.longArrayTag("data", packIndices(indices, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:water");
		writer.end(); // block_states
		writer.end(); // section
	}
	writer.end(); // root

	mcvc::ChunkBlocks blocks;
	std::string error;
	check(mcvc::decodeChunkBlocks(writer.data.data(), writer.data.size(), blocks, error),
	      "surface: decode");

	const uint32_t voidColor = 0x001A1E26u;
	const mcvc::ChunkSurface surface = mcvc::computeChunkSurface(blocks, voidColor);

	check(surface.names[0] == "minecraft:water", "surface: topmost block is water");
	check(surface.heights[0] == 16, "surface: water height is 16");
	check(surface.colors[0] == mcvc::waterDepthColor(16), "surface: deep water color");

	check(surface.names[1] == "minecraft:water", "surface: shallow column is water");
	check(surface.colors[1] == mcvc::waterDepthColor(1), "surface: shallow water is lighter");

	check(surface.names[2] == "minecraft:air" && surface.colors[2] == voidColor,
	      "surface: empty column stays void");
	check(mcvc::surfaceColor("minecraft:grass_block") == 0xFF7FB238u,
	      "surface: grass uses map color");
	check(mcvc::waterDepthColor(1) != mcvc::waterDepthColor(16),
	      "surface: water gradient changes with depth");
}

} // namespace

int main()
{
	testSurfaceRenderer();

	if (failures == 0)
		std::printf("all map_viewer tests passed\n");
	return failures == 0 ? 0 : 1;
}
