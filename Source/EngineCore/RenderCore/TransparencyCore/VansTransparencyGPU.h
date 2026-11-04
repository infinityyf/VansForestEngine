#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

// C++ entry for the shared ABI. Shader dependency scans must never traverse
// C++ standard-library includes, including branches excluded by GLSL.
#include "../../../../EngineAssets/Shaders/Transparency/TransparencyRecordLayout.h"
#include "../../../../EngineAssets/Shaders/Transparency/TransparencyRainTransportLayout.h"


namespace VansGraphics
{
    inline constexpr std::uint32_t VansTransparencyMaximumCaptureWindows = 256u;
    // Query 两遍窗口、介质初始化与最终检查的共同上界。
    inline constexpr std::uint32_t VansTransparencyMaximumFrameStatusSnapshots =
        2u*VansTransparencyMaximumCaptureWindows+2u;
    inline constexpr std::uint32_t VansTransparencyFrameStatusSnapshotBytes = 4u*sizeof(std::uint32_t);

    struct VansTransparencyWindowAdmission
    {
        std::uint32_t status = 0;
        std::uint32_t pages = 0;
        std::uint32_t protectedRecords = 0;
        std::uint32_t queries = 0;
    };
    static_assert(sizeof(VansTransparencyWindowAdmission) == 16);

    // 同一槽的帧号头与有界快照共享原 readback owner。
    struct alignas(16) VansTransparencyFrameStatus
    {
        std::uint64_t frameNumber = 0;
        std::uint32_t captureErrors = 0;
        std::uint32_t allocationErrors = 0;
        std::uint32_t mediaStatus = 0;
        std::uint32_t snapshotCount = 0;
        std::uint32_t rainStatus = 0;
        // Failed frames may stop later batches; this is then a lower bound.
        std::uint32_t attemptedSuffixNodes = 0;
        VansTransparencyWindowAdmission admission;
        bool HasErrors() const
        { return captureErrors || allocationErrors || mediaStatus || rainStatus; }
    };
    static_assert(sizeof(VansTransparencyFrameStatus) == 48);
    static_assert(offsetof(VansTransparencyFrameStatus, captureErrors) == 8);
    static_assert(offsetof(VansTransparencyFrameStatus, snapshotCount) == 20);
    static_assert(offsetof(VansTransparencyFrameStatus, attemptedSuffixNodes) == 28);
    static_assert(offsetof(VansTransparencyFrameStatus, admission) == 32);
    inline constexpr std::uint64_t VansTransparencyFrameStatusReadbackBytes =
        sizeof(VansTransparencyFrameStatus)+std::uint64_t(VansTransparencyMaximumFrameStatusSnapshots)*
            VansTransparencyFrameStatusSnapshotBytes;
}
