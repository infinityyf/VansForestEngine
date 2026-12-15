#pragma once

namespace Vans
{
enum class VansRuntimeProfile { Full, Compact };

struct VansPackageSettings
{
    static constexpr int MaxZstdLevel = 19;
    int zstdLevel = 3;
    bool losslessWav = false;
    VansRuntimeProfile runtimeProfile = VansRuntimeProfile::Full;
};
}
