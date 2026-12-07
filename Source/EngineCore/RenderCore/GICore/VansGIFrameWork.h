#pragma once
#include "VansGISettings.h"
#include "VansGILightingChangeDiagnostics.h"
#include <array>
#include <cstdint>

namespace VansGraphics
{
    // 仅标记 CPU 实际执行的通知动作，不反推 GPU 受影响或调度原因。
    enum VansGIQueueCpuEventSource : uint32_t
    {
        GIQueueCpuTrackerGlobalLighting = 1u << 0,
        GIQueueCpuLocalLighting = 1u << 1,
        GIQueueCpuWorldMaterialLighting = 1u << 2,
        GIQueueCpuSurfaceContentReset = 1u << 3,
        GIQueueCpuClothMaterialReset = 1u << 4,
        GIQueueCpuWorldGeometryReset = 1u << 5,
        GIQueueCpuSceneGeometryReset = 1u << 6,
        GIQueueCpuCancelledFrameReset = 1u << 7,
        GIQueueCpuTraceSettingsReset = 1u << 8,
        GIQueueCpuPlacementChange = 1u << 9,
        GIQueueCpuPlacementGeometryDirty = 1u << 10,
        GIQueueCpuHeightPatchGeometryReset = 1u << 11,
        GIQueueCpuWorldPreparedSourceDelta = 1u << 12,
        GIQueueCpuWorldResidencyRefresh = 1u << 13
    };
    struct VansGIQueueRegionInputWork
    {
        uint32_t physicalSlotCount=0,activeCandidateCount=0,geometryRefreshInterval=0;
    };
    // 既有队列命令全部录制成功后才 available；Accepted/retired 各自复制同一值。
    struct VansGIQueueInputWork
    {
        bool available=false,gpuManagedResidency=false,retainedGlobalLightingSourceAvailable=false;
        bool visibleDemandRecorded=false;
        glm::vec4 visibleDemandPush{};
        VansGILocalLightDiffWork localLightDiff{};
        uint64_t renderFrameSerial=0;
        uint32_t frameSlot=UINT32_MAX,queueInputSerial32=0;
        uint32_t retainedGlobalLightingStamp=0,retainedGlobalLightingSourceMask=0;
        // 自上次成功录制以后实际发生的 CPU 动作；保留的 stamp 不会重置此 mask。
        uint32_t cpuEventSourceMask=0,geometryResetMask=0,inputEventCount=0;
        uint32_t maxProbeUpdates=0,maxLightingDirections=0,scratchRayCapacity=0;
        uint32_t activeCandidates=0,regionCount=0;
        std::array<VansGIQueueRegionInputWork,kGIMaximumRegionCount> regions{};
    };

    // 世界 owner 在实际录制上传时产生；尚未代表已提交或已完成。
    struct VansGIWorldUploadWork
    {
        uint64_t heightBytes=0, rangeBytes=0, colorBytes=0;
        uint64_t pageTableBytes=0, parameterBytes=0, voxelBytes=0, materialBytes=0;
        uint64_t bufferCapacityBytes=0; // VkBuffer 请求尺寸之和，不是 VMA 分配量或显存驻留。
        uint32_t updateCommands=0, uploadedBricks=0;
        uint32_t mappedBricks=0, readyBricks=0, brickCapacity=0, pendingBuildBricks=0;
        uint64_t UploadBytes() const
        { return heightBytes+rangeBytes+colorBytes+pageTableBytes+parameterBytes+voxelBytes+materialBytes; }
    };

    struct VansGIRegionFrameWork
    {
        uint32_t stableId=0, physicalProbes=0, probeUpdates=0, prewarmUpdates=0;
        uint64_t primaryRays=0, hardwareRays=0, worldRays=0;
        uint32_t rejectedFeedback=0;
        uint32_t completedProbes=0,failedProbes=0,reusedGeometry=0;
        uint64_t lightingDirections=0;
        bool fixedWorld=false;
        uint32_t logicalProbes=0,requestedProbes=0,residentProbes=0,eligibleProbes=0,publishedEligible=0;
        uint32_t missingResidency=0,newResidency=0,offscreenPublications=0,maximumEligibleAge=0;
        glm::uvec4 residencyPressure{},queryFailures{};
        // Classify 在 due/retry 前的 visible cold/upgrade；relight 仅 fixed-world 限 visible，其他模式为全部 pending。
        // Retire 的已完成 visible 非零 first-demand 最大延迟；不是持续排队时长。
        glm::uvec4 schedulingDemand{};
        glm::uvec4 transportRequests{};
        glm::uvec4 support{}; // 策略2：版本、支撑域外完成、无本帧请求完成、严格视锥外主请求 eligible 数。
    };

    // 固定大小的最后完成批次；帧号沿用 Render/Profiler 身份，不创建第二条计时历史。
    struct VansGIProbeFrameWork
    {
        bool available=false, worldRecorded=false;
        uint64_t renderFrameNumber=0, profilerFrameIndex=UINT64_MAX;
        uint64_t probeUploadBytes=0, feedbackReadbackBytes=0, diagnosticReadbackBytes=0;
        // 与这批已退役 GPU 输入对应，区分内容事件导致的整组失效和普通刷新。
        uint32_t geometryResetMask=0;
        float surfaceContentChange=0.0f;
        VansGIQueueInputWork queueInput{};
        glm::vec4 supportViewGuard{}; // 与已退役批次输入一致的实际相机 jitter NDC 绝对值。
        VansGIWorldUploadWork world;
        uint32_t regionCount=0;
        std::array<VansGIRegionFrameWork, kGIMaximumRegionCount> regions{};
    };
    // 命令提交的处理规模；Shader 可提前退出，不代表有效样本、实际查询或写入数。
    struct VansGIReceiverFrameWork
    {
        uint64_t stableAnchors=0, preparedAnchors=0;
        uint64_t invalidatedAnchors=0;
        uint64_t biasHardwareInvocations=0, biasWorldInvocations=0;
        uint64_t visibilityHardwareInvocations=0, visibilityWorldInvocations=0;
        uint64_t clearBytes=0, historyCopyBytes=0;
    };
    enum class VansSSGIProbeCacheDispatch : uint8_t
    {
        None,
        Compute,
        NearTrace,
        ComputeFallback,
    };
    struct VansSSGIClipmapSamplingWork
    {
        bool available=false;
        uint32_t tracedRays=0,refreshedAnchors=0,retainedAnchors=0,backgroundAnchors=0;
        uint32_t reliableScreenHits=0,screenMisses=0,historyRejects=0;
        uint32_t knownHistoryDirections=0,knownOutputDirections=0,rejectedDirectionBins=0;
        // 线性HDR最大分量；第二项为新观测在等余弦bin中的贡献上界，未乘EMA权重。
        float maxSourceRadiance=0,maxWeightedScreenContribution=0;
    };
    struct VansSSGIFrameWork
    {
        uint64_t cacheTexels=0, reconstructedPixels=0, temporalPixels=0, filteredPixels=0;
        VansSSGIProbeCacheDispatch cacheDispatch = VansSSGIProbeCacheDispatch::None;
        // 以下为 fence 退役后读取的实际 Shader 计数，与上面的 dispatch 规模分开。
        bool directionalAvailable=false;
        VansSSGIClipmapSamplingWork clipmap;
        bool splitReconstruction=false,splitValidationEnabled=false;
        uint32_t reconstructionFrameSlot=UINT32_MAX;
        glm::vec2 reconstructionClipPlanes{};
        uint32_t directionCount=0, tracedRays=0, screenHits=0, worldFallbacks=0, unknownDirections=0;
        uint32_t validAnchors=0, colorHistoryRejects=0, sourceHistoryRejects=0, surfaceHistoryRejects=0;
        uint32_t validPixels=0, unknownPixels=0, fallbackPixels=0, skyDirections=0;
        uint32_t irradianceFallbackPixels=0;
    };
    struct VansAmbientSkyFrameWork
    {
        uint64_t updatedCells=0, clearTestCells=0;
    };
    struct VansGIConsumerFrameWork
    {
        bool available=false;
        uint64_t renderFrameNumber=0, profilerFrameIndex=UINT64_MAX;
        VansGIReceiverFrameWork receiver;
        VansSSGIFrameWork ssgi;
        VansAmbientSkyFrameWork ambientSky;
    };
    // 探针反馈和屏幕阶段沿各自既有 fence 退役，必须保留独立帧身份。
    struct VansGIFrameWork
    {
        VansGIProbeFrameWork probes;
        VansGIConsumerFrameWork consumers;
    };
    static_assert(sizeof(VansGIFrameWork)<=512+sizeof(VansGIQueueInputWork)+sizeof(VansGIRegionFrameWork)*kGIMaximumRegionCount);
}
