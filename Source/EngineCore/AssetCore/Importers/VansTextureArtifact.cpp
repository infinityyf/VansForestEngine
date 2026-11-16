#include "VansTextureArtifact.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace Vans::VansTextureArtifact
{
namespace
{
constexpr char Magic[8] = "VANSTEX";
// 保持现有产物的磁盘标识和小端布局。
constexpr std::uint32_t FormatVersion = 1;
constexpr std::uint64_t MipOffsetAlignment = 4;

template <class UInt>
UInt ReadLittleEndian(const std::uint8_t* bytes)
{
    UInt value = 0;
    for (std::size_t i = 0; i < sizeof(UInt); ++i)
        value |= static_cast<UInt>(bytes[i]) << (i * 8);
    return value;
}

template <class UInt>
void AppendLittleEndian(std::string& output, UInt value)
{
    char bytes[sizeof(UInt)];
    for (std::size_t i = 0; i < sizeof(UInt); ++i)
    {
        const auto byte = static_cast<std::uint8_t>(value >> (i * 8));
        std::memcpy(bytes + i, &byte, 1);
    }
    output.append(bytes, sizeof(bytes));
}

std::int64_t DecodeTimestamp(const std::uint8_t* bytes)
{
    const auto bits = ReadLittleEndian<std::uint64_t>(bytes);
    if (bits <= static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()))
        return static_cast<std::int64_t>(bits);
    return -1 - static_cast<std::int64_t>(~bits);
}

struct TexelBlock
{
    std::uint64_t extent;
    std::uint64_t bytes;
};

TexelBlock GetTexelBlock(VansCookedTextureFormat format)
{
    switch (format)
    {
    case VansCookedTextureFormat::BC3: return {4, 16};
    case VansCookedTextureFormat::RGBA8: return {1, 4};
    case VansCookedTextureFormat::R8: return {1, 1};
    case VansCookedTextureFormat::RG8: return {1, 2};
    default: return {};
    }
}

bool CalculateMipSize(VansCookedTextureFormat format, std::uint32_t width,
    std::uint32_t height, std::uint64_t& size)
{
    const auto block = GetTexelBlock(format);
    if (block.bytes == 0 || width == 0 || height == 0)
        return false;
    const std::uint64_t blocksX = (width + block.extent - 1) / block.extent;
    const std::uint64_t blocksY = (height + block.extent - 1) / block.extent;
    if (blocksX > MaxPayloadBytes / block.bytes / blocksY)
        return false;
    size = blocksX * blocksY * block.bytes;
    return true;
}
}

std::uint32_t CountMips(std::uint32_t width, std::uint32_t height)
{
    std::uint32_t count = 1;
    while (width > 1 || height > 1)
    {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
        ++count;
    }
    return count;
}

std::uint64_t AlignMipOffset(std::uint64_t offset)
{
    return (offset + MipOffsetAlignment - 1) & ~(MipOffsetAlignment - 1);
}

bool PlanMipSlice(VansCookedTextureFormat format, const VansCookedTextureMip& mip,
    std::uint64_t offset, std::size_t budget, VansTextureMipSlice& slice)
{
    std::uint64_t size = 0;
    if (!CalculateMipSize(format, mip.width, mip.height, size) || size != mip.size || offset >= size)
        return false;

    const auto block = GetTexelBlock(format);
    if (offset % block.bytes != 0 || budget < block.bytes)
        return false;

    const std::uint64_t rowBlocks = (mip.width + block.extent - 1) / block.extent;
    const std::uint64_t firstBlock = offset / block.bytes;
    const std::uint64_t column = firstBlock % rowBlocks;
    const std::uint64_t row = firstBlock / rowBlocks;
    const std::uint64_t available = std::min<std::uint64_t>(budget, size - offset) / block.bytes;

    const bool wholeRows = column == 0 && available >= rowBlocks;
    const std::uint64_t columns = wholeRows ? rowBlocks : std::min(available, rowBlocks - column);
    const std::uint64_t rows = wholeRows ? available / rowBlocks : 1;
    const std::uint64_t x = column * block.extent;
    const std::uint64_t y = row * block.extent;
    slice = { static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y),
        static_cast<std::uint32_t>(std::min(mip.width - x, columns * block.extent)),
        static_cast<std::uint32_t>(std::min(mip.height - y, rows * block.extent)),
        static_cast<std::size_t>(columns * rows * block.bytes) };
    return true;
}

const char* DecodeHeader(const void* data, std::size_t size, std::uint64_t fileSize, Header& result)
{
    if (!data || size != HeaderBytes || fileSize < HeaderBytes ||
        std::memcmp(data, Magic, sizeof(Magic)) != 0)
        return "Cooked texture has an invalid header";

    const auto* bytes = static_cast<const std::uint8_t*>(data);
    const auto version = ReadLittleEndian<std::uint32_t>(bytes + 8);
    Header header;
    header.format = static_cast<VansCookedTextureFormat>(ReadLittleEndian<std::uint32_t>(bytes + 12));
    header.width = ReadLittleEndian<std::uint32_t>(bytes + 16);
    header.height = ReadLittleEndian<std::uint32_t>(bytes + 20);
    header.mipCount = ReadLittleEndian<std::uint32_t>(bytes + 24);
    header.sourceSize = ReadLittleEndian<std::uint64_t>(bytes + 32);
    header.sourceWriteTime = DecodeTimestamp(bytes + 40);
    header.metaSize = ReadLittleEndian<std::uint64_t>(bytes + 48);
    header.metaWriteTime = DecodeTimestamp(bytes + 56);
    header.tableOffset = ReadLittleEndian<std::uint64_t>(bytes + 64);
    header.dataOffset = ReadLittleEndian<std::uint64_t>(bytes + 72);
    header.dataSize = ReadLittleEndian<std::uint64_t>(bytes + 80);
    if (version != FormatVersion || GetTexelBlock(header.format).bytes == 0 ||
        header.width == 0 || header.height == 0 || header.mipCount == 0 ||
        header.mipCount > CountMips(header.width, header.height) ||
        header.dataSize == 0 || header.dataSize > MaxPayloadBytes)
        return "Cooked texture header is unsupported or corrupt";

    if (header.tableOffset < HeaderBytes || header.tableOffset > header.dataOffset ||
        header.mipCount * MipEntryBytes > header.dataOffset - header.tableOffset)
        return "Cooked texture offsets are invalid";

    if (header.dataOffset > fileSize || header.dataSize > fileSize - header.dataOffset)
        return "Cooked texture payload is truncated";

    result = header;
    return nullptr;
}

const char* DecodeMipTable(const Header& header, const void* data, std::size_t size,
    std::vector<VansCookedTextureMip>& result)
{
    if (!data || header.mipCount == 0 || header.mipCount > 32 ||
        header.dataSize == 0 || header.dataSize > MaxPayloadBytes ||
        size != header.mipCount * MipEntryBytes)
        return "Cooked texture mip table size is invalid";

    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::vector<VansCookedTextureMip> mips;
    mips.reserve(header.mipCount);
    auto width = header.width;
    auto height = header.height;
    std::uint64_t expectedOffset = 0;
    for (std::uint32_t level = 0; level < header.mipCount; ++level, bytes += MipEntryBytes)
    {
        const VansCookedTextureMip mip{
            ReadLittleEndian<std::uint32_t>(bytes),
            ReadLittleEndian<std::uint32_t>(bytes + 4),
            ReadLittleEndian<std::uint64_t>(bytes + 8),
            ReadLittleEndian<std::uint64_t>(bytes + 16)
        };

        expectedOffset = AlignMipOffset(expectedOffset);
        std::uint64_t expectedSize = 0;
        if (!CalculateMipSize(header.format, width, height, expectedSize) ||
            mip.width != width || mip.height != height ||
            mip.offset != expectedOffset || mip.size != expectedSize ||
            expectedOffset > header.dataSize || expectedSize > header.dataSize - expectedOffset)
            return "Cooked texture mip table is corrupt";

        mips.push_back(mip);
        expectedOffset += expectedSize;
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    if (expectedOffset != header.dataSize)
        return "Cooked texture payload size does not match its mip table";

    result = std::move(mips);
    return nullptr;
}

void AppendMetadata(std::string& bytes, const Header& header, const std::vector<VansCookedTextureMip>& mips)
{
    bytes.append(Magic, sizeof(Magic));
    AppendLittleEndian(bytes, FormatVersion);
    AppendLittleEndian(bytes, static_cast<std::uint32_t>(header.format));
    AppendLittleEndian(bytes, header.width);
    AppendLittleEndian(bytes, header.height);
    AppendLittleEndian(bytes, header.mipCount);
    AppendLittleEndian(bytes, std::uint32_t{0});
    AppendLittleEndian(bytes, header.sourceSize);
    AppendLittleEndian(bytes, static_cast<std::uint64_t>(header.sourceWriteTime));
    AppendLittleEndian(bytes, header.metaSize);
    AppendLittleEndian(bytes, static_cast<std::uint64_t>(header.metaWriteTime));
    AppendLittleEndian(bytes, header.tableOffset);
    AppendLittleEndian(bytes, header.dataOffset);
    AppendLittleEndian(bytes, header.dataSize);

    for (const auto& mip : mips)
    {
        AppendLittleEndian(bytes, mip.width);
        AppendLittleEndian(bytes, mip.height);
        AppendLittleEndian(bytes, mip.offset);
        AppendLittleEndian(bytes, mip.size);
    }
}
}
