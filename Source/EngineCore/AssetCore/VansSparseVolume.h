#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

namespace Vans
{
// Forest SVT v1, little endian. See Tools/Volumes/ImportSparseVolume.py.
// First chunk per frame is the dense quarter-resolution fallback. The next
// starts with page indices and 4x4x2 occupancy masks, followed by RG8 bricks.
struct VansSparseVolumeHeader
{
    char magic[8];
    uint32_t version, frames, extent[3], auxiliary;
    float fps, voxelSize, peaks[2], firstCenter[3];
    uint32_t blocks, directoryCrc, bricksPerBlock, reserved[2];
};
struct VansSparseVolumeFrame
{
    uint32_t first, blocks, bricks, tableBytes, minimum[3], end[3];
};
struct VansSparseVolumeBlock
{
    uint64_t offset;
    uint32_t bytes, unpacked, checksum, rawChecksum;
};
static_assert(sizeof(VansSparseVolumeHeader)==80 && sizeof(VansSparseVolumeFrame)==40 &&
    sizeof(VansSparseVolumeBlock)==24);

class VansSparseVolumeClip
{
public:
    static constexpr uint32_t BrickEdge=8, BrickBytes=9*9*9*2, BricksPerBlock=256;
    static constexpr uint32_t MaxBlockBytes=512*1024, MaxDirectoryBytes=4*1024*1024;

    // Zero on error. Callers cannot allocate from unvalidated header counts.
    static size_t DirectoryBytes(const VansSparseVolumeHeader& header);
    bool Parse(const VansSparseVolumeHeader& header,const void* table,size_t size,uint64_t fileSize);
    const VansSparseVolumeHeader& Header() const { return m_Header; }
    const VansSparseVolumeFrame& Frame(uint32_t i) const { return m_Frames.at(i); }
    const VansSparseVolumeBlock& Block(uint32_t i) const { return m_Blocks.at(i); }
    static bool Decode(const VansSparseVolumeBlock& desc,const void* compressed,size_t size,
        void* output,size_t capacity);
    bool ValidatePages(uint32_t frame,const void* payload,size_t size) const;
private:
    VansSparseVolumeHeader m_Header{};
    std::vector<VansSparseVolumeFrame> m_Frames;
    std::vector<VansSparseVolumeBlock> m_Blocks;
};
}
