#include "VansTextureMipSource.h"

#include <utility>

namespace Vans
{
VansTextureMipSource::VansTextureMipSource(VansAsyncIO& io, VansIOChannel channel,
    VansContentLocator location, std::filesystem::path diagnosticPath)
    : m_IO(io)
    , m_Channel(std::move(channel))
    , m_Location(std::move(location))
    , m_Path(std::move(diagnosticPath))
    , m_Audit(VansIOAudit::CurrentContext())
{
}

VansTextureMipSource::~VansTextureMipSource()
{
    if (m_Pending.sequence)
        m_IO.Cancel(m_Pending);
}

void VansTextureMipSource::Fail(const std::string& message)
{
    m_State = State::Failed;
    m_Error = message + ": " + m_Path.u8string();
    m_File = {};
}

void VansTextureMipSource::Advance(VansIOPriority priority)
{
    if (m_Pending.sequence)
        return;

    VansIOError error;
    switch (m_State)
    {
    case State::Opening:
        error = m_IO.OpenReadAsync(m_Channel, m_Location, m_Pending, priority);
        break;
    case State::ReadingHeader:
    case State::ReadingTable:
    case State::ReadingPayload:
    {
        VansReadBufferLease buffer;
        error = m_IO.AllocateBuffer(m_Channel, m_Size, buffer);
        if (!error)
            error = m_IO.ReadAtAsync(m_Channel, m_File, m_Offset, m_Size, buffer, m_Pending, priority);
        break;
    }
    default:
        return;
    }

    if (error && error.code != VansIOErrorCode::WouldBlock)
    {
        VansIOAudit::Record(m_Audit, VansIOOperation::ReadRange, m_Path, false);
        Fail(error.Message());
    }
}

bool VansTextureMipSource::Accept(VansIOCompletion& completion)
{
    if (!m_Pending.sequence || completion.id.sequence != m_Pending.sequence ||
        completion.id.service != m_Pending.service)
        return false;

    m_Pending = {};
    // 后端也可能在异步完成时报告容量不足，保留当前阶段供下一帧重试。
    if (completion.error.code == VansIOErrorCode::WouldBlock)
        return true;

    if (m_State != State::Opening || completion.error)
    {
        const bool success = !completion.error && completion.bytesRead == m_Size && completion.buffer;
        VansIOAudit::Record(m_Audit, VansIOOperation::ReadRange, m_Path, success);
    }
    if (completion.error)
    {
        Fail(completion.error.Message());
        return true;
    }

    if (m_State == State::Opening)
    {
        m_File = std::move(completion.file);
        if (!m_File || m_File.Size() < VansTextureArtifact::HeaderBytes)
            Fail("Cooked texture header is truncated");
        else
        {
            m_State = State::ReadingHeader;
            m_Size = VansTextureArtifact::HeaderBytes;
        }
        return true;
    }
    if (completion.bytesRead != m_Size || !completion.buffer)
    {
        Fail("Cooked texture read returned an incomplete range");
        return true;
    }

    switch (m_State)
    {
    case State::ReadingHeader:
        if (const char* error = VansTextureArtifact::DecodeHeader(
            completion.buffer.Data(), completion.bytesRead, m_File.Size(), m_Header))
            Fail(error);
        else
        {
            m_Offset = m_Header.tableOffset;
            m_Size = m_Header.mipCount * VansTextureArtifact::MipEntryBytes;
            m_State = State::ReadingTable;
        }
        break;
    case State::ReadingTable:
        if (const char* error = VansTextureArtifact::DecodeMipTable(
            m_Header, completion.buffer.Data(), completion.bytesRead, m_Mips))
            Fail(error);
        else
            m_State = State::Ready;
        break;
    case State::ReadingPayload:
        m_Payload = std::move(completion.buffer);
        m_State = State::PayloadReady;
        break;
    default:
        break;
    }
    return true;
}

bool VansTextureMipSource::RequestMipSlices(std::size_t mip, std::uint64_t mipOffset,
    std::size_t budget, std::vector<VansTextureMipReadSlice>& slices)
{
    VansTextureMipSlice slice;
    if (m_State != State::Ready || mip >= m_Mips.size() ||
        !VansTextureArtifact::PlanMipSlice(m_Header.format, m_Mips[mip], mipOffset, budget, slice))
        return false;

    const auto start = m_Mips[mip].offset + mipOffset;
    slices.clear();
    slices.push_back({static_cast<std::uint32_t>(mip), mipOffset, 0, slice});
    std::uint64_t end = start + slice.bytes;
    if (mipOffset + slice.bytes == m_Mips[mip].size)
        for (auto next = mip + 1; next < m_Mips.size(); ++next)
        {
            const auto& entry = m_Mips[next];
            const auto nextEnd = entry.offset + entry.size;
            if (nextEnd - start > budget) break;
            slices.push_back({static_cast<std::uint32_t>(next), 0,
                static_cast<std::size_t>(entry.offset - start),
                {0, 0, entry.width, entry.height, static_cast<std::size_t>(entry.size)}});
            end = nextEnd;
        }
    m_Offset = m_Header.dataOffset + start;
    m_Size = static_cast<std::size_t>(end - start);
    m_State = State::ReadingPayload;
    return true;
}

VansReadBufferLease VansTextureMipSource::TakePayload()
{
    if (m_State != State::PayloadReady)
        return {};
    m_State = State::Ready;
    return std::move(m_Payload);
}
}
