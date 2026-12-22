#pragma once
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include "../../../../EngineAssets/Shaders/GI/GIProbeSamplingPolicy.h"

namespace VansGraphics
{
    // Original trace data, never the radiance that overwrites the lighting scratch.
    struct alignas(16) GIProbeCachedRay
    {
        float distance, transmission;
        uint16_t normal[4], albedoRoughness[4], emission[4];
        glm::vec4 scattering;
    };
    struct alignas(16) GIProbeGeometryIdentity
    {
        glm::vec4 basePosition, traceOffset;
        glm::uvec4 identity; // logical probe, direction count, origin sample seed, completed geometry frame (0 invalid)
        glm::uvec4 emitters[2]{};
    };
    static_assert(sizeof(GIProbeCachedRay) == 48 && offsetof(GIProbeCachedRay, scattering) == 32);
    static_assert(sizeof(GIProbeGeometryIdentity) == 80);
    inline constexpr uint64_t GIProbeGeometryCacheBytesPerProbe =
        GI_PROBE_REFRESH_RAYS * sizeof(GIProbeCachedRay) + sizeof(GIProbeGeometryIdentity);
}
