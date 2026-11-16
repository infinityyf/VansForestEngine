#pragma once

#include "VansReflectionProbeCache.h"
#include "../../IOCore/VansAsyncIO.h"
#include "../../SceneCore/VansSceneReflectionProbeConfig.h"

namespace VansGraphics
{
    enum class VansReflectionProbeReadStatus : uint8_t
    {
        Ready,
        Missing,
        ConfigMismatch,
        Corrupt,
        IOError
    };

    struct VansReflectionProbeReadResult
    {
        uint64_t request = 0;
        Vans::VansAssetGuid partition;
        Vans::VansAssetGuid probe;
        VansReflectionProbeReadStatus status = VansReflectionProbeReadStatus::IOError;
        std::string error;
        Vans::VansReadBufferLease buffer;
        VansReflectionProbeCacheView cube;
    };

    // 内容侧独占状态机。调用者负责在工作线程调度 Pump，并以所有权转移交付结果。
    // request 由页调度方分配，取消或换场后禁止复用。
    class VansReflectionProbeReadQueue
    {
    public:
        static constexpr size_t MaximumRequests = 8;
        static constexpr size_t MaximumOpenFiles = 8;
        static constexpr size_t MaximumReadBytes = 32 * 1024 * 1024;

        VansReflectionProbeReadQueue(Vans::VansAsyncIO& io, Vans::VansDirectoryMount mount,
            Vans::VansSceneReflectionProbeConfig config);
        ~VansReflectionProbeReadQueue();
        VansReflectionProbeReadQueue(const VansReflectionProbeReadQueue&) = delete;
        VansReflectionProbeReadQueue& operator=(const VansReflectionProbeReadQueue&) = delete;

        bool Request(uint64_t request, Vans::VansAssetGuid partition, Vans::VansAssetGuid probe,
            Vans::VansIOPriority priority);
        void Cancel(uint64_t request);
        void Pump();
        bool HasPendingWork() const;
        bool TryPop(VansReflectionProbeReadResult& result);

        void ClosePartition(Vans::VansAssetGuid partition);
        bool IsPartitionDrained(Vans::VansAssetGuid partition) const;
        bool ReopenPartition(Vans::VansAssetGuid partition);
        void Close();

    private:
        struct State;
        std::unique_ptr<State> m_State;
    };
}
