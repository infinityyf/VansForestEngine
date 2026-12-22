#pragma once
#include "VansGISettings.h"
#include <cstddef>
namespace VansGraphics
{
    struct alignas(16) GIProbeWorkHeader
    {
        glm::uvec4 dispatch{}; // count, direction stride, region, sparse
        glm::uvec4 arena{}; // frame ray base, frame order base, nonzero frame serial, reserved
        glm::uvec4 traceCommand{0u,1u,1u,0u};
        glm::uvec4 worldCommand{0u,1u,1u,0u};
        glm::uvec4 commitCommand{0u,1u,1u,0u};
        glm::uvec4 probeCommand{0u,1u,1u,0u};
        glm::uvec4 lightingCommand{0u,1u,1u,0u};
        glm::uvec4 prefixCommand{0u,1u,1u,0u};
    };
    static_assert(sizeof(GIProbeWorkHeader)==128 && offsetof(GIProbeWorkHeader,traceCommand)==32 &&
        offsetof(GIProbeWorkHeader,worldCommand)==48 && offsetof(GIProbeWorkHeader,commitCommand)==64);
    constexpr uint32_t GIWorkResetGeometry=1u;
    struct alignas(16) GIProbeWorkEntry
    {
        glm::uvec4 scheduling{};
        glm::uvec4 service{};
        glm::uvec4 emitters[2]{};
    };
    static_assert(sizeof(GIProbeWorkEntry)==64);
    enum GIProbeFeedbackStatus : uint32_t
    {
        GIProbeComplete = 1u,
        GIProbeHeightBudget = 2u,
        GIProbeVoxelPage = 4u,
        GIProbeVoxelBudget = 8u,
        GIProbeVoxelCoverage = 16u,
        GIProbePrimaryFailureMask = 30u,
        GIProbeScatterHeightBudget = 32u,
        GIProbeScatterVoxelPage = 64u,
        GIProbeScatterVoxelBudget = 128u,
        GIProbeScatterVoxelCoverage = 256u,
        GIProbeScatterFailureMask = 480u,
        GIProbePrimaryPublished = 512u, // 仅与辅助失败位组合；不代表完整更新。
        GIProbeGeometryReused = 1024u,
        GIProbeDeferred = 2048u, // 整项准入延后，不消费发布状态、光源变化或几何序号。
        GIProbeStartup = 4096u, // 本项以完整 100 方向发布，暂存容量仍可为 400。
        GIProbeFailureMask = GIProbePrimaryFailureMask | GIProbeScatterFailureMask
    };
    struct alignas(16) GIProbeFeedback
    {
        uint32_t probeIndex, status;
        uint32_t directionCount, originSeed;
    };
    static_assert(sizeof(GIProbeFeedback) == 16);

}
