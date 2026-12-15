#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Vans
{
enum class VansCookedTextureFormat : std::uint32_t
{
    Unknown = 0,
    BC3 = 1,
    RGBA8 = 2,
    R8 = 3,
    RG8 = 4,
    BC1 = 5,
    BC4 = 6,
    BC5 = 7
};

struct VansCookedTextureMip
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct VansTextureMipSlice
{
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t bytes = 0;
};

namespace VansTextureArtifact
{
inline constexpr std::size_t HeaderBytes = 64;
inline constexpr std::size_t MipEntryBytes = 24;
inline constexpr std::uint64_t MaxPayloadBytes = 2ull * 1024 * 1024 * 1024;

struct Header
{
    VansCookedTextureFormat format = VansCookedTextureFormat::Unknown;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t mipCount = 0;
    std::uint64_t inputKey = 0;
    std::uint64_t tableOffset = 0;
    std::uint64_t dataOffset = 0;
    std::uint64_t dataSize = 0;
};

// The fourth channel may be discarded only after verifying every alpha sample.
VansCookedTextureFormat SelectFormat(int channels, bool srgb, bool compress, bool opaque = false);
std::uint32_t CountMips(std::uint32_t width, std::uint32_t height);
std::uint64_t AlignMipOffset(std::uint64_t offset);
// 按文件顺序选择紧密排列的一个块矩形。整行超预算时切分列，尾部保留真实尺寸。
bool PlanMipSlice(VansCookedTextureFormat format, const VansCookedTextureMip& mip,
    std::uint64_t offset, std::size_t budget, VansTextureMipSlice& slice);

// 头和表可从同一文件租约分开读取。表中的 mip 偏移相对于 payload 起点。
const char* DecodeHeader(const void* bytes, std::size_t size, std::uint64_t fileSize, Header& result);
const char* DecodeMipTable(const Header& header, const void* bytes, std::size_t size,
    std::vector<VansCookedTextureMip>& result);
void AppendMetadata(std::string& bytes, const Header& header, const std::vector<VansCookedTextureMip>& mips);
}
}
