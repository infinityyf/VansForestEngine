#include "VansSparseVolume.h"
#include <zstd.h>
#include <array>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <utility>

namespace Vans
{
namespace
{
uint32_t Crc32(const void* bytes,size_t count)
{
    static constexpr auto table=[] {
        std::array<uint32_t,256> values{};
        for (uint32_t i=0;i<256;++i)
        {
            uint32_t c=i;
            for (unsigned j=0;j<8;++j) c=(c>>1)^((c&1)?0xedb88320u:0u);
            values[i]=c;
        }
        return values;
    }();
    uint32_t crc=~0u;
    auto data=static_cast<const uint8_t*>(bytes);
    for (size_t i=0;i<count;++i) crc=table[(crc^data[i])&255u]^(crc>>8);
    return ~crc;
}
}

size_t VansSparseVolumeClip::DirectoryBytes(const VansSparseVolumeHeader& h)
{
    if (std::memcmp(h.magic,"FORESTV1",8) || h.version!=1 || !h.frames || h.frames>16384 ||
        h.blocks<2*h.frames || h.blocks>MaxDirectoryBytes/sizeof(VansSparseVolumeBlock) ||
        h.bricksPerBlock!=BricksPerBlock || h.auxiliary>2 || h.reserved[0] || h.reserved[1] ||
        !(h.fps>0 && h.fps<=240) || !(h.voxelSize>0 && std::isfinite(h.voxelSize))) return 0;
    for (unsigned i=0;i<3;++i)
        if (!h.extent[i] || h.extent[i]>256 || h.extent[i]%32 || !std::isfinite(h.firstCenter[i])) return 0;
    for (float p:h.peaks) if (!std::isfinite(p) || p<0) return 0;
    if ((!h.peaks[0] && !h.peaks[1]) || (!h.auxiliary && h.peaks[1])) return 0;
    const auto bytes=h.frames*sizeof(VansSparseVolumeFrame)+h.blocks*sizeof(VansSparseVolumeBlock);
    return bytes<=MaxDirectoryBytes ? bytes : 0;
}

bool VansSparseVolumeClip::Parse(const VansSparseVolumeHeader& h,const void* table,size_t size,uint64_t fileSize)
{
    if (!table || !size || size!=DirectoryBytes(h) || Crc32(table,size)!=h.directoryCrc) return false;
    std::vector<VansSparseVolumeFrame> frames(h.frames);
    std::vector<VansSparseVolumeBlock> blocks(h.blocks);
    const auto directorySize=frames.size()*sizeof(frames[0]);
    std::memcpy(frames.data(),table,directorySize);
    std::memcpy(blocks.data(),static_cast<const char*>(table)+directorySize,size-directorySize);
    uint64_t offset=sizeof(h)+size;
    for (const auto& b:blocks)
    {
        if (b.offset!=offset || !b.unpacked || b.unpacked>MaxBlockBytes ||
            !b.bytes || b.bytes>ZSTD_compressBound(b.unpacked)) return false;
        offset+=b.bytes;
    }
    if (offset!=fileSize) return false;
    const uint32_t cells=h.extent[0]*h.extent[1]*h.extent[2];
    const uint32_t pages=cells/(BrickEdge*BrickEdge*BrickEdge);
    uint32_t first=0;
    for (const auto& f:frames)
    {
        if (f.first!=first || f.bricks>pages || f.tableBytes!=4*(pages+pages/32) ||
            f.blocks!=1+std::max(1u,(f.bricks+BricksPerBlock-1)/BricksPerBlock) ||
            f.blocks>h.blocks-first || blocks[first].unpacked!=cells/32) return false;
        for (unsigned k=0;k<3;++k)
            if (f.minimum[k]>f.end[k] || f.end[k]>h.extent[k]) return false;
        uint32_t remaining=f.bricks;
        for (uint32_t j=1;j<f.blocks;++j)
        {
            const auto count=std::min(remaining,BricksPerBlock);
            if (blocks[first+j].unpacked!=(j==1?f.tableBytes:0u)+count*BrickBytes) return false;
            remaining-=count;
        }
        first+=f.blocks;
    }
    if (first!=h.blocks) return false;
    m_Header=h;
    m_Frames=std::move(frames);
    m_Blocks=std::move(blocks);
    return true;
}

bool VansSparseVolumeClip::Decode(const VansSparseVolumeBlock& b,const void* src,size_t size,
    void* output,size_t capacity)
{
    if (!src || !output || size!=b.bytes || !b.unpacked || b.unpacked>MaxBlockBytes ||
        b.unpacked>capacity || Crc32(src,size)!=b.checksum) return false;
    return ZSTD_decompress(output,b.unpacked,src,size)==b.unpacked &&
        Crc32(output,b.unpacked)==b.rawChecksum;
}

bool VansSparseVolumeClip::ValidatePages(uint32_t frame,const void* payload,size_t size) const
{
    const auto& f=Frame(frame);
    if (!payload || size!=f.tableBytes+size_t(f.bricks)*BrickBytes) return false;
    const auto word=[payload](uint32_t i){
        uint32_t value;
        std::memcpy(&value,static_cast<const char*>(payload)+4*i,4);
        return value;
    };
    const uint32_t nx=m_Header.extent[0]/8, ny=m_Header.extent[1]/8, nz=m_Header.extent[2]/8;
    uint32_t ordinal=0;
    for (uint32_t z=0;z<nz;++z)
    for (uint32_t y=0;y<ny;++y)
    for (uint32_t x=0;x<nx;++x)
    {
        const auto page=word((z*ny+y)*nx+x);
        const auto mask=word(nx*ny*nz+((z/2)*(ny/4)+y/4)*(nx/4)+x/4);
        const bool active=(mask & (1u<<((z%2)*16+(y%4)*4+x%4)))!=0;
        if (page!=(active ? ordinal++ : UINT32_MAX)) return false;
    }
    return ordinal==f.bricks;
}
}
