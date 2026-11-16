#pragma once

#include "VansReadFile.h"

#include <vector>

namespace Vans
{
struct VansIOChannelState;
struct VansIOQuotaState;
struct VansReadBufferState;

struct VansIOQuotaLimits
{
    std::size_t requests;
    std::size_t openFiles;
    std::size_t bufferBytes;
};

class VansIOQuota
{
public:
    explicit operator bool() const noexcept { return static_cast<bool>(m_State); }

private:
    friend class VansAsyncIO;
    std::shared_ptr<VansIOQuotaState> m_State;
};

class VansIOChannel
{
public:
    explicit operator bool() const noexcept { return static_cast<bool>(m_State); }

private:
    friend class VansAsyncIO;
    friend struct VansAsyncIOState;
    std::shared_ptr<VansIOChannelState> m_State;
};

class VansReadBufferLease
{
public:
    VansReadBufferLease() = default;
    VansReadBufferLease(VansReadBufferLease&&) noexcept = default;
    VansReadBufferLease& operator=(VansReadBufferLease&&) noexcept = default;

    explicit operator bool() const noexcept { return static_cast<bool>(m_State); }
    const char* Data() const noexcept;
    std::size_t Size() const noexcept;

private:
    friend class VansAsyncIO;
    friend struct VansAsyncIOState;
    std::shared_ptr<VansReadBufferState> m_State;
};

struct VansIORequestId
{
    std::uint64_t service = 0;
    std::uint64_t sequence = 0;
};

enum class VansIOPriority
{
    Normal,
    High
};

struct VansAsyncIOLimits
{
    std::size_t requests = 128;
    std::size_t requestsPerChannel = 32;
    std::size_t inFlight = 2;
    std::size_t openFiles = 128;
    std::size_t bufferBytes = 64 * 1024 * 1024;
    std::size_t openFilesPerChannel = 32;
    std::size_t bufferBytesPerChannel = 32 * 1024 * 1024;
};

struct VansIOCompletion
{
    VansIORequestId id;
    VansIOError error;
    std::size_t bytesRead = 0;
    VansReadFileLease file;
    VansReadBufferLease buffer;
};

struct VansAsyncIOStats
{
    std::size_t queued = 0;
    std::size_t inFlight = 0;
    std::size_t completed = 0;
    std::size_t openFiles = 0;
    std::size_t bufferBytes = 0;
    std::size_t peakBufferBytes = 0;
    std::uint64_t requestedBytes = 0;
    std::uint64_t actualBytes = 0;
    std::uint64_t shortReads = 0;
    std::uint64_t failures = 0;
    std::uint64_t cancellations = 0;
    std::uint64_t queueNanoseconds = 0;
    std::uint64_t ioNanoseconds = 0;
};

class VansAsyncIO
{
public:
    explicit VansAsyncIO(VansAsyncIOLimits limits = {});
    ~VansAsyncIO();
    VansAsyncIO(const VansAsyncIO&) = delete;
    VansAsyncIO& operator=(const VansAsyncIO&) = delete;

    // 多个独立关闭的 channel 可共享请求、文件和读缓冲额度。
    VansIOQuota CreateQuota(VansIOQuotaLimits limits);
    VansIOChannel CreateChannel(const VansIOQuota& quota = {});
    // 拒绝此 channel 的新请求，取消已有请求。仍可取走终态。
    void CloseChannel(const VansIOChannel& channel);
    // 消费者销毁时关闭并放弃终态；底层操作实际结束后自动归还请求槽。
    void AbandonChannel(const VansIOChannel& channel);
    // 关闭后，所有终态已收割，文件实际关闭，缓冲租约已归还。
    bool IsChannelDrained(const VansIOChannel& channel) const;
    VansIOError AllocateBuffer(const VansIOChannel& channel, std::size_t size, VansReadBufferLease& buffer);
    VansIOError OpenReadAsync(const VansIOChannel& channel, const VansContentLocator& locator,
        VansIORequestId& id, VansIOPriority priority = VansIOPriority::Normal);
    VansIOError OpenReadAsync(const VansIOChannel& channel, const std::filesystem::path& path,
        VansIORequestId& id, VansIOPriority priority = VansIOPriority::Normal);
    // 成功受理后移交 buffer。完成时归还，只有成功范围可用于发布。
    VansIOError ReadAtAsync(const VansIOChannel& channel, const VansReadFileLease& file,
        std::uint64_t offset, std::size_t size, VansReadBufferLease& buffer,
        VansIORequestId& id, VansIOPriority priority = VansIOPriority::Normal);
    bool Cancel(VansIORequestId id);
    std::vector<VansIOCompletion> PollCompletions(const VansIOChannel& channel, std::size_t maxCount);
    VansAsyncIOStats Stats() const;
    // 停止受理并收束底层请求。由组合根在停止消费者后调用。
    void Shutdown();

private:
    std::unique_ptr<VansAsyncIOState> m_State;
};
}
