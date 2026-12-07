#pragma once
#include <array>
#include <cstdint>
#include <cstddef>

namespace Vans { struct ProfileFrame; }

namespace VansGraphics
{
    enum class GICostStage : uint8_t
    {
        ProbeTrace,
        QueueUpload,
        QueueInit,
        ProbeDemand,
        DemandSurface,
        DemandCollect,
        DemandIndirect,
        DemandResolve,
        ProbeResidency,
        QueueClassify,
        QueuePrefix,
        QueueScatter,
        QueueSelect,
        ProbeHardwareTrace,
        ProbeWorldTrace,
        ProbeUpdate,
        ProbeRadiance,
        ProbeAtlas,
        ProbeState,
        ReceiverBias,
        Receiver,
        ReceiverPrepare,
        ReceiverClear,
        ReceiverInvalidate,
        ReceiverStable,
        ReceiverCandidates,
        ReceiverAlternate,
        ReceiverTrace,
        ReceiverHardware,
        ReceiverWorld,
        ReceiverHistory,
        ScreenHistory,
        ScreenTrace,
        ScreenNearTrace,
        ScreenCacheCompute,
        ScreenDirectionFilter,
        ScreenReconstruct,
        ScreenTemporal,
        ScreenFilter1,
        ScreenFilter2,
        ScreenCoverage,
        AmbientSky,
        WorldUpload,
        ProbePrepare,
        WorldPublish,
        WorldBuild,
        WorldCapture,
        WorldRecord,
        QueueRecord,
        ConsumerRecord,
        ReceiverRecord,
        ScreenCacheRecord,
        ReconstructRecord,
        Count
    };
    struct GICostStageDescription { const char* scope; const char* label; bool gpu; };
    // One GI-owned catalog feeds recording, diagnostics, and the Editor cost table.
    inline constexpr std::array<GICostStageDescription, size_t(GICostStage::Count)> GICostStages{{
        {"DDGI.RayTrace", "Probe trace / transfers", true},
        {"DDGI.QueueUpload", "  Queue input transfer", true},
        {"DDGI.QueueInit", "  Queue initialize", true},
        {"DDGI.VisibleDemand", "  Visible probe demand", true},
        {"DDGI.DemandSurface", "    Uniform probe surface", true},
        {"DDGI.DemandCollect", "    Receiver demand collection", true},
        {"DDGI.DemandIndirect", "    Demand dispatch preparation", true},
        {"DDGI.DemandResolve", "    Probe demand resolution", true},
        {"DDGI.ResidencyAllocate", "  Probe residency allocation", true},
        {"DDGI.QueueClassify", "  Queue classify", true},
        {"DDGI.QueuePrefix", "  Queue prefix", true},
        {"DDGI.QueueScatter", "  Queue scatter", true},
        {"DDGI.QueueSelect", "  Queue select", true},
        {"DDGI.HardwareTrace", "  Hardware geometry trace", true},
        {"DDGI.WorldTrace", "  GIWorld geometry trace", true},
        {"DDGI.Update", "Probe lighting / integration", true},
        {"DDGI.RadianceShade", "  Hit lighting / scattering", true},
        {"DDGI.AtlasPrefilter", "  Atlas integration", true},
        {"DDGI.ProbeState", "  Probe state", true},
        {"DDGI.ReceiverBias", "Receiver normal bias", true},
        {"DDGI.ReceiverVisibility", "Receiver visibility", true},
        {"DDGI.ReceiverVisibilityPrepare", "  Receiver preparation", true},
        {"DDGI.ReceiverClear", "    Work buffer clear / dependency", true},
        {"DDGI.ReceiverVisibilityInvalidate", "    Geometry invalidation", true},
        {"DDGI.ReceiverStableAnchors", "    Stable anchor reprojection", true},
        {"DDGI.ReceiverCandidates", "    Primary visibility candidates", true},
        {"DDGI.ReceiverAlternate", "    Alternate visibility candidates", true},
        {"DDGI.ReceiverVisibilityTrace", "  Receiver trace", true},
        {"DDGI.ReceiverHardwareTrace", "    Hardware visibility trace", true},
        {"DDGI.ReceiverWorldTrace", "    Voxel / terrain visibility trace", true},
        {"DDGI.ReceiverHistoryCopy", "  Probe state history transfer", true},
        {"SSGI.LightingHistory", "Lighting response history", true},
        {"SSGI.ScreenProbeCacheTrace", "Screen gather", true},
        {"SSGI.NearTrace", "  Near geometry / world ray query", true},
        {"SSGI.CacheCompute", "  Compute cache fallback", true},
        {"SSGI.DirectionFilter", "Screen direction filter", true},
        {"SSGI.Reconstruct", "Screen reconstruction", true},
        {"SSGI.Temporal", "Screen temporal", true},
        {"SSGI.Atrous1", "Screen spatial filter 1", true},
        {"SSGI.Atrous2", "Screen spatial filter 2", true},
        {"SSGI.FilteredCoverage", "Filtered coverage statistics", true},
        {"GI.AmbientSkyCache", "Ambient specular sky cache", true},
        {"GIWorld.Upload", "World page / terrain upload", true},
        {"GI.PrepareProbes", "Probe scheduling / preparation", false},
        {"GIWorld.Publish", "  World CPU publication", false},
        {"GIWorld.Build", "World background build / retirement", false},
        {"GIWorld.Capture", "World source capture", false},
        {"GIWorld.Record", "World upload recording", false},
        {"GI.RecordQueue", "Queue command recording", false},
        {"GI.RecordConsumers", "Consumer command recording", false},
        {"GI.RecordReceiver", "  Receiver command recording", false},
        {"GI.RecordScreenCache", "  Screen cache command recording", false},
        {"GI.RecordReconstruction", "  Reconstruction command recording", false},
    }};
    constexpr const char* GIProfileScope(GICostStage stage) { return GICostStages[size_t(stage)].scope; }

    struct GIStageCost
    {
        double milliseconds = 0.0;
        uint32_t samples = 0; // 0 表示该帧没有此阶段样本，不能解释成零成本。
    };
    struct GIFrameCostSnapshot
    {
        uint64_t frameIndex = 0;
        bool hasFrame = false, capturing = false, cpuValid = false, gpuValid = false;
        // 同一线程/队列内取区间并集，再跨线程/队列相加；不是帧关键路径或 GPU busy time。
        double cpuScopedMilliseconds = 0.0, gpuScopedMilliseconds = 0.0;
        std::array<GIStageCost, size_t(GICostStage::Count)> stages{};
    };
    // 仅消费 profiler 已发布的不可变退役帧，不触发 fence 等待或 GPU 读回。
    GIFrameCostSnapshot BuildGIFrameCostSnapshot(const Vans::ProfileFrame& frame, bool capturing);
}
