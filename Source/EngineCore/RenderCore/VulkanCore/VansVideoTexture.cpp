#include "VansVideoTexture.h"
#include "../BRDFData/VansTextureRadianceChange.h"
#include "../../MediaCore/VansMediaDecodeSession.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <cmath>
#include <cstring>
#include <utility>

namespace VansGraphics
{

VansVideoTexture::VansVideoTexture() = default;

// ===========================================================================
// 析构函数
// ===========================================================================
VansVideoTexture::~VansVideoTexture()
{
    Close();
}

// ===========================================================================
// Open — 打开视频文件，初始化解码上下文，创建 GPU 纹理，启动解码线程
// ===========================================================================
bool VansVideoTexture::Open(VansVKDevice* device,
                             const std::string& filePath,
                             bool loop,
                             bool autoPlay,
                             bool isSrgb, const Vans::VansReadFileLease& input)
{
    if (!device || filePath.empty())
    {
        VANS_LOG_ERROR("[VansVideoTexture] Open 失败：device 为空或 filePath 为空");
        return false;
    }

    Close();
    m_VkDevice = device;
    m_Loop = loop;
    m_AutoPlay = autoPlay;
    m_IsSrgb = isSrgb;
    m_PlayTime = 0.0;
    m_ShouldStop.store(false);

    auto decodeSession = std::make_unique<VansEngine::VansMediaDecodeSession>();
    std::string error;
    if (!decodeSession->OpenVideo(filePath, error, &m_ShouldStop, input))
    {
        VANS_LOG_ERROR("[VansVideoTexture] 打开视频失败: " << filePath << " (" << error << ")");
        return false;
    }

    m_Width = decodeSession->GetWidth();
    m_Height = decodeSession->GetHeight();
    m_VideoDuration = decodeSession->GetDuration();

    // ── 1. 解码首帧，初始化 GPU 纹理 ──────────────────────────────────────────
    // 首帧解码完成后用于 LoadFromMemory 创建 VkImage；
    // 解码完成后立即 seek 回起点，保证后台线程从头开始。
    const int firstFrameSize = m_Width * m_Height * 4;
    std::vector<uint8_t> firstPixels(static_cast<size_t>(firstFrameSize), 0);

    {
        VANS_PROFILE_SCOPE("Video::Open.FirstFrameDecode", Vans::ProfileCategory::Video);
        double firstFrameTime = 0.0;
        const VansEngine::VansMediaDecodeStatus status = decodeSession->DecodeVideoFrame(
            firstPixels,
            firstFrameTime,
            VansEngine::VansMediaEndPolicy::StopAtInputEnd,
            error);
        if (status == VansEngine::VansMediaDecodeStatus::Failed)
        {
            VANS_LOG_WARN("[VansVideoTexture] 首帧解码失败，使用黑色初始帧: "
                << filePath << " (" << error << ")");
            firstPixels.assign(static_cast<size_t>(firstFrameSize), 0);
        }
    }

    error.clear();
    if (!decodeSession->Reset(error))
    {
        VANS_LOG_ERROR("[VansVideoTexture] 视频复位失败: " << filePath << " (" << error << ")");
        return false;
    }
    m_DecodeSession = std::move(decodeSession);

    // ── 2. 在 GPU 上创建纹理 ───────────────────────────────────────────────────
    VkFormat gpuFormat = m_IsSrgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    {
        VANS_PROFILE_SCOPE("Video::Open.InitialTextureUpload", Vans::ProfileCategory::Video);
        m_GpuTexture.LoadFromMemory(
            m_VkDevice->GetCommandBuffer(),
            firstPixels.data(), static_cast<size_t>(firstFrameSize),
            m_Width, m_Height, gpuFormat,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    }

    if (m_GpuTexture.GetImage().GetImageView() == VK_NULL_HANDLE)
        return false;
    CreateFrameUploadBuffer(firstFrameSize);

    m_IsReady.store(true);

    // ── 3. 启动后台解码线程 ──────────────────────────────────────────────────
    m_Transport.store(autoPlay ? Transport::Playing : Transport::Paused);

    m_DecodeThread = std::thread(&VansVideoTexture::DecodeThreadFunc, this);

    VANS_LOG("[VansVideoTexture] 打开视频: " << filePath
             << " (" << m_Width << "x" << m_Height
             << ", duration=" << m_VideoDuration << "s)");
    return true;
}

// ===========================================================================
// Close — 停止后台线程，释放媒体会话和 GPU 资源
// ===========================================================================
void VansVideoTexture::Close()
{
    // 通知后台线程退出
    {
        std::lock_guard lock(m_QueueMutex);
        m_ShouldStop.store(true);
        m_Transport.store(Transport::Paused);
    }
    m_ProducerCv.notify_all();

    if (m_DecodeThread.joinable())
        m_DecodeThread.join();

	std::lock_guard<std::mutex> pendingLock(m_PendingFrameMutex);

    // 清空帧队列
    {
        std::lock_guard<std::mutex> lock(m_QueueMutex);
        QueueSeekLocked(0.0);
        m_SeekRequest.reset();
        RecycleFramePixelsLocked(m_LastFramePixels);
        ClearFramePixelPoolLocked();
    }

    m_DecodeSession.reset();

    m_IsReady.store(false);
    m_Width        = 0;
    m_Height       = 0;
    m_VideoDuration = 0.0;
    m_PlayTime     = 0.0;
    m_PlaybackRate = 1.0;
    m_HasPendingUpload = false;
    m_UploadRecorded = false; m_PendingRadianceChange = m_RecordedRadianceChange = 0.0f;
    std::vector<uint8_t>().swap(m_LastFramePixels);

    if (m_FrameUploadBufferReady && m_VkDevice)
    {
        m_FrameUploadBuffer.DestroyVulkanBuffer(m_VkDevice->GetLogicDevice());
        m_FrameUploadBufferReady = false;
    }
}

double VansVideoTexture::GetSourcePosition() const
{
    if (m_Loop && m_VideoDuration > 0.0 && m_PlayTime > m_VideoDuration)
        return std::fmod(m_PlayTime, m_VideoDuration);
    return ClampPosition(m_PlayTime);
}

double VansVideoTexture::ClampPosition(double seconds) const
{
    return std::clamp(seconds, 0.0, std::max(0.0, m_VideoDuration));
}

void VansVideoTexture::QueueSeekLocked(double seconds)
{
    ++m_TransportEpoch;
    m_SeekRequest = seconds;
    m_DecodeEnded = false;
    m_DecodeFailed = false;
    m_Finished = false;
    m_SamplePresentedTime.reset();
    RecycleFramePixelsLocked(m_SampleFrame.pixels);
    while (!m_FrameQueue.empty())
    {
        RecycleFramePixelsLocked(m_FrameQueue.front().pixels);
        m_FrameQueue.pop();
    }
    m_HasPendingUpload = false;
    m_PendingRadianceChange = 0.0f;
}

void VansVideoTexture::Play()
{
    if (!IsReady() || IsPlaying())
        return;
    {
        std::lock_guard pendingLock(m_PendingFrameMutex);
        std::lock_guard queueLock(m_QueueMutex);
        if (m_Transport.load() == Transport::Sampling || m_Finished || m_DecodeFailed)
        {
            m_PlayTime = m_Finished ? 0.0 : GetSourcePosition();
            QueueSeekLocked(m_PlayTime);
        }
        m_Transport.store(Transport::Playing);
    }
    m_ProducerCv.notify_one();
}

void VansVideoTexture::Pause()
{
    if (m_Transport.load() == Transport::Paused)
        return;
    {
        std::lock_guard pendingLock(m_PendingFrameMutex);
        std::lock_guard queueLock(m_QueueMutex);
        if (m_Transport.load() == Transport::Sampling)
            QueueSeekLocked(GetSourcePosition());
        m_Transport.store(Transport::Paused);
    }
    m_ProducerCv.notify_one();
}

void VansVideoTexture::Stop()
{
    if (!IsReady())
        return;
    {
        std::lock_guard pendingLock(m_PendingFrameMutex);
        std::lock_guard queueLock(m_QueueMutex);
        m_Transport.store(Transport::Paused);
        m_PlayTime = 0.0;
        QueueSeekLocked(m_PlayTime);
    }
    m_ProducerCv.notify_one();
}

bool VansVideoTexture::Seek(double seconds)
{
    if (!IsReady() || !std::isfinite(seconds))
        return false;
    {
        std::lock_guard pendingLock(m_PendingFrameMutex);
        std::lock_guard queueLock(m_QueueMutex);
        if (m_Transport.load() == Transport::Sampling)
            m_Transport.store(Transport::Paused);
        m_PlayTime = ClampPosition(seconds);
        QueueSeekLocked(m_PlayTime);
    }
    m_ProducerCv.notify_one();
    return true;
}

bool VansVideoTexture::RequestSampleAt(double seconds)
{
    if (!IsReady() || !std::isfinite(seconds))
        return false;

    // Consecutive clock samples reuse decoded frames. Scrubs that overtake
    // the cursor by a large interval or move before its cached frame seek.
    constexpr double SequentialWindowSeconds = 0.5;
    const double target = ClampPosition(seconds);
    if (m_Transport.load() == Transport::Sampling)
    {
        std::lock_guard queueLock(m_QueueMutex);
        if (target == m_SampleTarget)
            return !m_DecodeFailed;
        const double earliest = m_SampleFrame.pixels.empty()
            ? m_SamplePresentedTime.value_or(m_SampleTarget)
            : m_SampleFrame.pts;
        if (!m_DecodeFailed && target >= earliest &&
            target - m_SampleTarget <= SequentialWindowSeconds)
        {
            m_PlayTime = m_SampleTarget = target;
            m_ProducerCv.notify_one();
            return true;
        }
    }
    {
        std::lock_guard pendingLock(m_PendingFrameMutex);
        std::lock_guard queueLock(m_QueueMutex);
        m_PlayTime = m_SampleTarget = target;
        QueueSeekLocked(target);
        m_Transport.store(Transport::Sampling);
    }
    m_ProducerCv.notify_one();
    return true;
}

bool VansVideoTexture::Tick(double deltaTime)
{
    const auto transport = m_Transport.load();
    if (!IsReady() || transport == Transport::Paused)
        return false;

    const bool sampling = transport == Transport::Sampling;
    if (!sampling)
        m_PlayTime += deltaTime * m_PlaybackRate;

    VideoFrameData frameToUpload;
    bool consumed = false;
    {
        VANS_PROFILE_SCOPE("Video::Tick.SelectFrameLock", Vans::ProfileCategory::Video);
        std::lock_guard queueLock(m_QueueMutex);
        auto& selected = sampling ? m_SampleFrame : frameToUpload;
        while (!m_FrameQueue.empty() && m_FrameQueue.front().pts <= m_PlayTime)
        {
            RecycleFramePixelsLocked(selected.pixels);
            selected = std::move(m_FrameQueue.front());
            m_FrameQueue.pop();
            consumed = true;
        }
        if (sampling && !m_DecodeFailed)
        {
            if (!m_SamplePresentedTime && selected.pixels.empty() && !m_FrameQueue.empty())
            {
                // A stream can begin after the requested timestamp.
                selected = std::move(m_FrameQueue.front());
                m_FrameQueue.pop();
                consumed = true;
            }
            if (m_DecodeEnded || !m_FrameQueue.empty())
            {
                if (!selected.pixels.empty())
                {
                    m_SamplePresentedTime = selected.pts;
                    frameToUpload = std::move(selected);
                }
            }
        }
        else if (!sampling && m_FrameQueue.empty())
        {
            m_Finished = m_DecodeEnded && !m_DecodeFailed && m_PlayTime >= m_VideoDuration;
            if (m_Finished || m_DecodeFailed)
                m_Transport.store(Transport::Paused);
        }
    }
    if (consumed)
        m_ProducerCv.notify_one();
    if (frameToUpload.pixels.empty())
        return false;

    VANS_PROFILE_SCOPE("Video::Tick.PublishPendingFrame", Vans::ProfileCategory::Video);
    std::lock_guard pendingLock(m_PendingFrameMutex);
    m_PendingRadianceChange = std::min(1.0f, m_PendingRadianceChange +
        MeasureTextureRadianceChange(m_LastFramePixels, frameToUpload.pixels, m_Width, m_Height, m_IsSrgb));
    {
        std::lock_guard queueLock(m_QueueMutex);
        RecycleFramePixelsLocked(m_LastFramePixels);
    }

    m_LastFramePixels = std::move(frameToUpload.pixels);
    m_PendingPresentationTime = frameToUpload.pts;
    m_HasPendingUpload = true;
    return true;
}

VansVideoUploadResult VansVideoTexture::RecordPendingUploads(VansVKCommandBuffer& cmd, uint32_t frameSlot,
    VansTexture* targetArray, uint32_t layerMask)
{
    if (frameSlot >= VansCommandRecordingConfig::MaximumFramesInFlight)
        throw std::invalid_argument("Video upload frame slot exceeds the engine ring");
    std::unique_lock<std::mutex> pendingLock(m_PendingFrameMutex);
    if (m_UploadRecorded)
        throw std::logic_error("Video upload must be resolved before recording again");
    if (!m_IsReady.load() || !m_HasPendingUpload || m_LastFramePixels.empty())
        return {};
    if (layerMask && (!targetArray || targetArray->GetSlice() <= 0 ||
        (targetArray->GetSlice() < 32 && (layerMask >> targetArray->GetSlice()) != 0u)))
        throw std::invalid_argument("Video array target does not contain every requested layer");

    // 将待上传请求移交给本次录制；任何失败都由提交结果恢复一次。
    m_UploadRecorded = true;
    m_RecordedEpoch = m_TransportEpoch;
    m_RecordedRadianceChange = m_PendingRadianceChange;
    m_HasPendingUpload = false;
    m_PendingRadianceChange = 0.0f;
    const int bytes = m_Width * m_Height * 4;
    if (!RecordFrameUpload(cmd, frameSlot, m_LastFramePixels.data(), bytes))
        throw std::runtime_error("Video texture upload recording failed");
    const VansVideoUploadResult result{true,m_RecordedRadianceChange,layerMask,m_PendingPresentationTime};
    // 后续仅访问稳定的 GPU 资源，Main 可立即发布下一帧像素。
    pendingLock.unlock();
    for (uint32_t layer = 0; layer < 32; ++layer)
    {
        if ((layerMask & (1u << layer)) == 0u) continue;
        VANS_PROFILE_SCOPE("RectLightVideo::RecordGpuFrameCopy", Vans::ProfileCategory::Video);
        if (!targetArray->RecordArrayLayerCopyFromTexture(cmd, &m_GpuTexture, int(layer)))
            throw std::runtime_error("Video rect-light layer upload recording failed");
    }
    return result;
}

void VansVideoTexture::ResolveRecordedUploads(bool submitted)
{
    std::lock_guard<std::mutex> pendingLock(m_PendingFrameMutex);
    if(!m_UploadRecorded)return;
    if(!submitted && m_RecordedEpoch == m_TransportEpoch && !m_LastFramePixels.empty())
    {
        m_HasPendingUpload=true;
        m_PendingRadianceChange=std::min(1.0f,m_PendingRadianceChange+m_RecordedRadianceChange);
    }
    m_UploadRecorded=false; m_RecordedRadianceChange=0.0f;
}

// ===========================================================================
// RecordFrameUpload — 将 RGBA8 像素写入本帧 staging，并记录 GPU copy 命令
// ===========================================================================
bool VansVideoTexture::RecordFrameUpload(VansVKCommandBuffer& cmd, uint32_t frameSlot, const uint8_t* pixels, int dataSize)
{
    VANS_PROFILE_SCOPE("Video::Upload.RecordFrameUpload", Vans::ProfileCategory::Video);
    VkOffset3D offset = { 0, 0, 0 };
    VkExtent3D extent = {
        static_cast<uint32_t>(m_Width),
        static_cast<uint32_t>(m_Height),
        1u
    };

    // 当前帧槽已等待上一轮 GPU fence；解码线程不再写入 GPU 在用的 staging。
    if (m_FrameUploadBufferReady)
    {
        const VkDeviceSize sourceOffset = static_cast<VkDeviceSize>(frameSlot) * dataSize;
        {
            VANS_PROFILE_SCOPE("Video::Upload.FrameSlotMemcpy", Vans::ProfileCategory::Video);
            m_FrameUploadBuffer.UpdateMapped(pixels, sourceOffset, dataSize);
        }
        return m_VkDevice->RecordDeviceImageBufferData(
            m_GpuTexture.GetImage(), cmd, m_FrameUploadBuffer, sourceOffset, offset, extent, 0, 0);
    }
    return m_VkDevice->RecordDeviceImageData(
        m_GpuTexture.GetImage(),
        cmd,
        pixels,
        dataSize,
        offset, extent,
        0, 0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

// ===========================================================================
// AcquireFramePixelsLocked — 从 CPU 像素缓存池获取 RGBA 缓冲
// ===========================================================================
std::vector<uint8_t> VansVideoTexture::AcquireFramePixelsLocked(int dataSize)
{
    if (!m_FreeFrameBuffers.empty())
    {
        std::vector<uint8_t> pixels = std::move(m_FreeFrameBuffers.back());
        m_FreeFrameBuffers.pop_back();
        pixels.resize(static_cast<size_t>(dataSize));
        return pixels;
    }

    return std::vector<uint8_t>(static_cast<size_t>(dataSize));
}

// ===========================================================================
// RecycleFramePixelsLocked — 回收 RGBA 缓冲，减少逐帧堆分配和释放尖峰
// ===========================================================================
void VansVideoTexture::RecycleFramePixelsLocked(std::vector<uint8_t>& pixels)
{
    if (pixels.empty())
        return;

    const size_t expectedSize = static_cast<size_t>(m_Width) * static_cast<size_t>(m_Height) * 4u;
    if (expectedSize > 0 && pixels.size() == expectedSize &&
        static_cast<int>(m_FreeFrameBuffers.size()) < MAX_FREE_FRAME_BUFFERS)
    {
        // 池中保留完整尺寸，避免下次 resize 在队列锁内将整帧再次清零。
        // MediaCore 仅发布完整转换的帧；调用者在移交后不再持有这些像素。
        m_FreeFrameBuffers.push_back(std::move(pixels));
        pixels.clear();
        return;
    }

    std::vector<uint8_t>().swap(pixels);
}

// ===========================================================================
// ClearFramePixelPoolLocked — 释放队列和缓存池持有的 CPU 帧内存
// ===========================================================================
void VansVideoTexture::ClearFramePixelPoolLocked()
{
    m_FreeFrameBuffers.clear();
    m_FreeFrameBuffers.shrink_to_fit();
}

bool VansVideoTexture::CreateFrameUploadBuffer(int dataSize)
{
    if (!m_VkDevice || dataSize <= 0 || m_FrameUploadBufferReady)
        return m_FrameUploadBufferReady;

    const VkDeviceSize bufferSize =
        static_cast<VkDeviceSize>(dataSize) * static_cast<VkDeviceSize>(VansCommandRecordingConfig::MaximumFramesInFlight);
    const bool bufferCreated = m_FrameUploadBuffer.CreatVulkanBuffer(
            m_VkDevice->GetLogicDevice(),
            bufferSize,
            VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!bufferCreated || !m_FrameUploadBuffer.PersistentMap())
    {
        if (bufferCreated)
            m_FrameUploadBuffer.DestroyVulkanBuffer(m_VkDevice->GetLogicDevice());
        VANS_LOG_WARN("[VansVideoTexture] frame upload buffer unavailable; falling back to main-thread staging copy");
        return false;
    }

    m_FrameUploadBufferReady = true;
    return true;
}

// ===========================================================================
// GetImageView / GetSampler — 转发到底层 VansVKImage
// ===========================================================================
VkImageView VansVideoTexture::GetImageView()
{
    return m_GpuTexture.GetImage().GetImageView();
}

VkSampler VansVideoTexture::GetSampler()
{
    return m_GpuTexture.GetImage().GetSampler();
}

// ===========================================================================
// DecodeThreadFunc — 后台解码线程
//
// MediaCore 统一负责容器、codec、seek 与 RGBA 转换；这里保留播放状态、循环
// PTS、帧池、上传槽和有界队列。循环 PTS 单调递增，主线程无需重置播放时间。
// ===========================================================================
void VansVideoTexture::DecodeThreadFunc()
{
    const int rgbaBufSize = m_Width * m_Height * 4;
    double ptsOffset = 0.0;
    using DecodeStatus = VansEngine::VansMediaDecodeStatus;

    for (;;)
    {
        VideoFrameData frame;
        std::optional<double> seek;
        Transport transport;
        uint64_t epoch;
        {
            std::unique_lock queueLock(m_QueueMutex);
            m_ProducerCv.wait(queueLock, [this] {
                if (m_ShouldStop.load() || m_SeekRequest)
                    return true;
                if (m_DecodeEnded || m_DecodeFailed || m_FrameQueue.size() >= MAX_QUEUE_SIZE)
                    return false;
                const auto mode = m_Transport.load();
                return mode == Transport::Playing || (mode == Transport::Sampling &&
                    (m_FrameQueue.empty() || m_FrameQueue.back().pts <= m_SampleTarget));
            });
            if (m_ShouldStop.load())
                return;

            epoch = m_TransportEpoch;
            transport = m_Transport.load();
            seek = std::exchange(m_SeekRequest, {});
            if (!seek)
                frame.pixels = AcquireFramePixelsLocked(rgbaBufSize);
        }

        std::string error;
        if (seek)
        {
            ptsOffset = 0.0;
            if (!m_DecodeSession->Seek(*seek, error))
            {
                std::lock_guard queueLock(m_QueueMutex);
                if (epoch == m_TransportEpoch && !m_ShouldStop.load())
                {
                    m_DecodeFailed = true;
                    VANS_LOG_ERROR("[VansVideoTexture] 视频跳转失败: " << error);
                }
            }
            continue;
        }

        double presentationTime = 0.0;
        DecodeStatus status;
        {
            VANS_PROFILE_SCOPE("Video::Decode.MediaFrame", Vans::ProfileCategory::Video);
            const auto policy = transport == Transport::Sampling
                ? VansEngine::VansMediaEndPolicy::DrainDecoder
                : VansEngine::VansMediaEndPolicy::StopAtInputEnd;
            status = m_DecodeSession->DecodeVideoFrame(frame.pixels, presentationTime, policy, error);
        }
        const bool loop = status == DecodeStatus::EndOfStream &&
            transport == Transport::Playing && m_Loop && !m_ShouldStop.load();
        if (loop && !m_DecodeSession->Reset(error))
            status = DecodeStatus::Failed;

        VANS_PROFILE_SCOPE("Video::Decode.QueuePush", Vans::ProfileCategory::Video);
        std::lock_guard queueLock(m_QueueMutex);
        if (epoch != m_TransportEpoch || m_ShouldStop.load())
        {
            RecycleFramePixelsLocked(frame.pixels);
            continue;
        }
        if (status == DecodeStatus::FrameReady)
        {
            frame.pts = ptsOffset + presentationTime;
            m_FrameQueue.push(std::move(frame));
            continue;
        }
        RecycleFramePixelsLocked(frame.pixels);
        if (status == DecodeStatus::Failed)
        {
            m_DecodeFailed = true;
            VANS_LOG_ERROR("[VansVideoTexture] 视频帧解码失败: " << error);
        }
        else if (loop)
            ptsOffset += m_VideoDuration > 0.0 ? m_VideoDuration : 1.0;
        else
            m_DecodeEnded = true;
    }
}

} // namespace VansGraphics
