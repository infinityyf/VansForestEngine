#pragma once
#include "../../IOCore/VansReadFile.h"
#include "VansTexture.h"
#include "VansVKDevice.h"
#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <memory>
#include <optional>

namespace VansEngine
{
    class VansMediaDecodeSession;
}

namespace VansGraphics
{
    // ── 帧数据：RGBA8 像素 + 显示时间戳 ─────────────────────────────────────
    struct VideoFrameData
    {
        std::vector<uint8_t> pixels; // RGBA8，大小 = width * height * 4
        double               pts    = 0.0; // 显示时间戳（秒，循环时已加偏移）
    };

    struct VansVideoUploadResult
    {
        bool recorded=false;
        float radianceChange=0.0f;
        uint32_t arrayLayers=0;
        double presentationTime=0.0;
    };

    // ===========================================================================
    // VansVideoTexture — 媒体帧消费 + Vulkan 逐帧上传
    //
    // 使用方式：
    //   1. Open()        — 打开文件，解码首帧初始化 GPU 纹理，启动后台解码线程
    //   2. Tick(dt)      — 每帧调用：推进播放时间，挑选本帧应显示的新帧
    //   3. RecordPendingUploads(cmd, frameSlot, targets, layers) — 在渲染命令录制阶段将新帧上传到 GPU
    //   4. GetTexture()  — 获取底层 VansTexture*（可用于绑定到 PBR 材质）
    //   5. Close()       — 停止后台线程，释放媒体会话和 GPU 资源
    //
    // 线程模型：
    //   - 后台解码线程从 MediaCore 取得 RGBA 帧，写入 m_FrameQueue（mutex 保护）。
    //   - 主线程 Tick() 从 m_FrameQueue 取帧并缓存像素，GPU 上传延迟到
    //     RecordPendingUploads()，合并进当前帧图形命令缓冲，避免同步 submit/wait。
    // ===========================================================================
    class VansVideoTexture
    {
    public:
        VansVideoTexture();
        ~VansVideoTexture();

        // ── 打开 / 关闭 ──────────────────────────────────────────────────────
        // filePath  : 视频文件的绝对路径
        // loop      : 是否循环播放
        // autoPlay  : 打开后立即开始播放，false 则需手动调用 Play()
        // isSrgb    : 图像颜色空间（true = VK_FORMAT_R8G8B8A8_SRGB）
        bool Open(VansVKDevice* device,
                  const std::string& filePath,
                  bool loop     = true,
                  bool autoPlay = true,
                  bool isSrgb   = true, const Vans::VansReadFileLease& input = {});

        void Close();

        // ── 每帧驱动 ─────────────────────────────────────────────────────────
        // deltaTime : 本帧耗时（秒），与 VansTimer::GetDeltaTime() 一致
        // 返回 true 表示本帧选中了新像素，等待后续 RecordPendingUploads() 上传到 GPU
        bool Tick(double deltaTime);

        // ── 播放控制 ─────────────────────────────────────────────────────────
        void Play();
        void Pause();
        // Stop — 停止播放并将解码位置重置到视频起点
        // 下次调用 Play() 时将从第 0 帧开始播放
        void Stop();
		bool Seek(double seconds);
        bool RequestSampleAt(double seconds);
		void SetPlaybackRate(double rate) { m_PlaybackRate = rate > 0.0 ? rate : 0.0; }
		double GetPlaybackRate() const { return m_PlaybackRate; }
		double GetDuration() const { return m_VideoDuration; }
        bool IsPlaying() const { return m_Transport.load() == Transport::Playing; }
        bool IsFinished() const { return m_Finished; }
        bool IsReady()   const { return m_IsReady.load();  }
        std::uint64_t GetResourceId() const { return m_ResourceId; }
        double GetSourcePosition() const;

        // ── GPU 资源访问 ──────────────────────────────────────────────────────
        // VkImageView / VkSampler 在 Open → Close 整个生命周期内保持不变，
        // 可在场景加载时一次性写入 Bindless 描述符集，无需每帧更新。
        VkImageView  GetImageView();
        VkSampler    GetSampler();
        VansTexture* GetTexture() { return &m_GpuTexture; }

        int GetWidth()  const { return m_Width;  }
        int GetHeight() const { return m_Height; }

        // 主纹理与全部目标层在同一命令缓冲内发布；frameSlot 必须由渲染器退役后传入。
        // 交接锁只保护像素上传，后续数组 GPU 命令不占用 Main 交接锁。
        VansVideoUploadResult RecordPendingUploads(VansVKCommandBuffer& cmd, uint32_t frameSlot,
            VansTexture* targetArray, uint32_t layerMask);
        // 只有实际上传节点被提交才确认；取消保留最新选中帧，且不覆盖 Main 已发布的新请求。
        void ResolveRecordedUploads(bool submitted);

    private:
        friend class VansVideoManager;
        std::uint64_t m_ResourceId = 0;
        enum class Transport { Paused, Playing, Sampling };
        void DecodeThreadFunc();
        // Call with both pixel handoff and queue locks held, in that order.
        void QueueSeekLocked(double seconds);
        double ClampPosition(double seconds) const;

        // ── 将像素数据上传到 GPU（仅渲染命令录制阶段调用）────────────────────
        bool RecordFrameUpload(VansVKCommandBuffer& cmd, uint32_t frameSlot, const uint8_t* pixels, int dataSize);

        // ── CPU 像素缓存池（必须在 m_QueueMutex 保护下调用）───────────────
        std::vector<uint8_t> AcquireFramePixelsLocked(int dataSize);
        void RecycleFramePixelsLocked(std::vector<uint8_t>& pixels);
        void ClearFramePixelPoolLocked();
        bool CreateFrameUploadBuffer(int dataSize);

    private:
        // ── MediaCore 解码会话 ─────────────────────────────────────────────
        std::unique_ptr<VansEngine::VansMediaDecodeSession> m_DecodeSession;
        double           m_VideoDuration = 0.0;  // 视频总时长（秒），用于循环 PTS 偏移

        // ── 视频属性 ────────────────────────────────────────────────────────
        int  m_Width  = 0;
        int  m_Height = 0;
        bool m_Loop   = true;
        bool m_AutoPlay = false;
        bool m_IsSrgb = true;

        // ── 播放状态 ────────────────────────────────────────────────────────
        std::atomic<Transport> m_Transport{ Transport::Paused };
        bool m_Finished = false;
        std::atomic<bool> m_IsReady  = { false };
        double            m_PlayTime = 0.0; // 当前播放时间（秒），仅主线程写
		double            m_PlaybackRate = 1.0;

        // ── GPU 贴图 ─────────────────────────────────────────────────────────
        VansTexture   m_GpuTexture;
        VansVKDevice* m_VkDevice = nullptr;

        // ── 帧队列（生产者：解码线程 → 消费者：主线程）──────────────────────
        static constexpr int     MAX_QUEUE_SIZE = 4;
        static constexpr int     MAX_FREE_FRAME_BUFFERS = MAX_QUEUE_SIZE + 2;
        std::queue<VideoFrameData> m_FrameQueue;
        VideoFrameData m_SampleFrame;
        std::optional<double> m_SamplePresentedTime;
        std::optional<double> m_SeekRequest;
        double m_SampleTarget = 0.0;
        bool m_DecodeEnded = false;
        bool m_DecodeFailed = false;
        // Changed under both locks. The worker reads it under the queue lock.
        // Recording and submit resolution read it under the handoff lock.
        uint64_t m_TransportEpoch = 0;
        std::vector<std::vector<uint8_t>> m_FreeFrameBuffers;
        VansVKBuffer               m_FrameUploadBuffer;
        bool                       m_FrameUploadBufferReady = false;
        std::mutex                 m_QueueMutex;
        std::condition_variable    m_ProducerCv; // 生产者等待队列有空位

        // ── 最后一帧像素缓存（由交接锁保护）────────────────────────────────────
		// Main 发布、RT 消费的待上传帧交接锁；不覆盖 present 或 GPU 等待。
		std::mutex m_PendingFrameMutex;
        std::vector<uint8_t> m_LastFramePixels;
        bool                 m_HasPendingUpload = false;
        bool                 m_UploadRecorded = false;
        uint64_t             m_RecordedEpoch = 0;
        double               m_PendingPresentationTime = 0.0;
        float                m_PendingRadianceChange = 0.0f, m_RecordedRadianceChange = 0.0f;

        // ── 后台线程 ─────────────────────────────────────────────────────────
        std::thread       m_DecodeThread;
        std::atomic<bool> m_ShouldStop   = { false };
    };

} // namespace VansGraphics
