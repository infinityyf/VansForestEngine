#pragma once

#include <cstdint>
#include <string>

namespace Vans
{
struct VansAssetMeta;

struct VansTextureMipSettings
{
    std::string filter = "box";
    int atlasColumns = 1;
    int atlasRows = 1;
};

struct VansTextureAssetImportSettings
{
	bool available = false;
	bool linear = false;
	bool compressed = true;
	bool mipmapped = true;
	int channelCount = 4;
	std::string precision = "low8";
	std::uint32_t maxResidentDimension = 0;
	VansTextureMipSettings mips;
	std::string addressMode = "repeat";
	std::string usage = "custom";
};

bool ReadTextureImportSettings(const VansAssetMeta& meta, VansTextureAssetImportSettings& settings,
    std::string& error);
}
