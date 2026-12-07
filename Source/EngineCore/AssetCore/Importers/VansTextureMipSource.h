#pragma once

#include "VansTextureArtifact.h"
#include "../Storage/VansFileStorage.h"
#include "../../IOCore/VansAsyncIO.h"

namespace Vans
{
struct VansTextureMipReadSlice
{
    std::uint32_t mip;
    std::uint64_t mipOffset;
    std::size_t bufferOffset;
    VansTextureMipSlice slice;
};

// 一个异步纹理读取事务。调用者拥有共享 service、channel 和完成轮询。
class VansTextureMipSource
{
public:
    enum class State
    {
        Opening,
        ReadingHeader,
        ReadingTable,
        Ready,
        ReadingPayload,
        PayloadReady,
        Failed
    };

    VansTextureMipSource(VansAsyncIO& io, VansIOChannel channel, VansContentLocator location,
        std::filesystem::path diagnosticPath);
    ~VansTextureMipSource();
    VansTextureMipSource(const VansTextureMipSource&) = delete;
    VansTextureMipSource& operator=(const VansTextureMipSource&) = delete;

    State GetState() const { return m_State; }
    const VansTextureArtifact::Header& Header() const { return m_Header; }
    VansReadFileMetadata FileMetadata() const { return m_File.Metadata(); }
    const std::vector<VansCookedTextureMip>& Mips() const { return m_Mips; }
    const std::string& Error() const { return m_Error; }

    // 饱和时留在原阶段，等下一次调用。一个事务最多占用一个在途请求。
    void Advance(VansIOPriority priority);
    bool Accept(VansIOCompletion& completion);
    // 同一文件范围内合并连续小 mip；含文件对齐空隙的总读取量仍受 budget 约束。
    bool RequestMipSlices(std::size_t mip, std::uint64_t mipOffset, std::size_t budget,
        std::vector<VansTextureMipReadSlice>& slices);
    VansReadBufferLease TakePayload();

private:
    void Fail(const std::string& message);

    VansAsyncIO& m_IO;
    VansIOChannel m_Channel;
    VansContentLocator m_Location;
    std::filesystem::path m_Path;
    VansIOContext m_Audit;
    VansReadFileLease m_File;
    VansIORequestId m_Pending;
    State m_State = State::Opening;
    VansTextureArtifact::Header m_Header;
    std::vector<VansCookedTextureMip> m_Mips;
    std::uint64_t m_Offset = 0;
    std::size_t m_Size = 0;
    VansReadBufferLease m_Payload;
    std::string m_Error;
};
}
