#pragma once

#include <cstdint>
#include <cmath>
#include <cstring>

// Profiler 内部名称复制与时间戳运算，保留字节截断、空值和 tick 精度。
namespace Vans::ProfilerDetail
{
    inline int64_t HostTicksToNs(uint64_t ticks, uint64_t frequency)
    {
        return frequency == 0 ? 0 : static_cast<int64_t>((ticks / frequency) * 1000000000ull
            + (ticks % frequency) * 1000000000ull / frequency);
    }

    // 半周期外无法唯一解回 timestamp；调用方还须以 Host 经过时间限制校准年龄。
    inline bool CanCorrelateGpu(uint32_t validBits, double periodNs, uint64_t ageNs, uint64_t deviationNs)
    {
        if (validBits == 0 || validBits > 64 || !std::isfinite(periodNs) || periodNs <= 0 || deviationNs == 0 || deviationNs > 1000000ull || ageNs > 1000000000ull)
            return false;
        return validBits >= 64 || static_cast<double>(ageNs + deviationNs) <
            static_cast<double>(uint64_t{1} << (validBits - 1u)) * periodNs;
    }
    inline void CopyText(
        char* destination,
        uint32_t destinationSize,
        const char* source)
    {
        if (destination == nullptr || destinationSize == 0u)
            return;
        if (!source) source = "?";
        uint32_t length = 0;
        while (length + 1 < destinationSize && source[length]) ++length;
        std::memcpy(destination, source, length);
        destination[length] = '\0';
    }

    inline int64_t GpuTimestampDelta(uint64_t value, uint64_t reference, uint32_t validBits)
    {
        if (validBits == 0u)
            return 0;
        if (validBits >= 64u)
            return static_cast<int64_t>(value - reference);

        const uint64_t mask = (uint64_t{ 1 } << validBits) - 1u;
        const uint64_t signBit = uint64_t{ 1 } << (validBits - 1u);
        uint64_t difference = (value - reference) & mask;
        if ((difference & signBit) != 0u)
            difference |= ~mask;
        return static_cast<int64_t>(difference);
    }

    inline double GpuTimestampHostUs(uint64_t value, uint64_t reference, uint32_t validBits,
        double periodUs, int64_t hostNs)
    {
        return static_cast<double>(hostNs) / 1000.0 +
            static_cast<double>(GpuTimestampDelta(value, reference, validBits)) * periodUs;
    }
}
