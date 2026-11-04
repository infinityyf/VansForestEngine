#pragma once
#include "VansGISettings.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace VansGraphics
{
    struct GIProbePlacementUpdate
    {
        size_t region=0;
        std::vector<uint32_t> indices,recycled;
        std::vector<glm::vec3> positions;
    };

    struct alignas(16) GIProbeQueueControl
    {
        glm::uvec4 service{}; // last attempt, light publication, geometry completion, work index
        glm::uvec4 requests{}; // receiver, transport support, local lighting, geometry
        glm::uvec4 demand{}; // first visible cold/upgrade/relight request, placement frame
    };
    struct alignas(16) GIProbeQueueRegion
    {
        glm::uvec4 work{}; // active count, packed active-list word, capacity, direction stride
        glm::uvec4 shape{}; // logical count, flags, candidate begin, geometry refresh interval
        glm::vec4 minimum{};
        glm::vec4 spacing{};
        glm::uvec4 dimensions{};
    };
    enum GIProbeQueueRegionFlags : uint32_t
    {
        GIQueueHardware=1u, GIQueueWorld=2u, GIQueueSparse=4u
    };
    struct alignas(16) GIProbeQueueFrame
    {
        glm::uvec4 frame{}; // nonzero serial, global-light request, region count, active count
        glm::uvec4 limits{}; // jobs, hardware geometry, world geometry, lighting texels
        glm::uvec4 worldLimits{}; // sun queries, scatter queries, max primary/scatter steps
        glm::uvec4 storage{}; // candidate, group-histogram, sorted-index, bucket-prefix words
        glm::mat4 viewProjection{1.f};
        glm::vec4 viewPosition{}; // xyz: camera; w: finest active spacing, derived by the packer
        glm::uvec4 events{}; // payload word offset, count, padded scratch capacity, geometry-dirty region mask
        std::array<GIProbeQueueRegion,kGIMaximumRegionCount> regions{};
    };
    struct alignas(16) GIProbeQueueEvent
    {
        uint32_t region=0, probe=0, actions=0, reserved=0;
    };
    enum GIProbeQueueEventActions : uint32_t
    {
        GIQueueResetPlacement=1u, GIQueueDirtyLighting=2u, GIQueueDirtyGeometry=4u
    };
    struct alignas(16) GIProbeQueueRegionStats
    {
        glm::uvec4 jobs{}; // admitted, completed, failed/deferred, geometry reused
        glm::uvec4 rays{}; // geometry directions, hardware, world geometry, lighting texels
        glm::uvec4 lighting{}; // world sun/scatter queries, hardware/world geometry reservations
        glm::uvec4 demand{}; // cold/upgrade/lighting pending, maximum visible completion latency
        glm::uvec4 reservations{}; // world sun/scatter upper bounds, reserved padded scratch, visible jobs
        glm::uvec4 failures{}; // height, page, step budget, coverage failures
    };
    struct alignas(16) GIProbeQueueStats
    {
        glm::uvec4 frame{}; // serial, region count, active count, valid candidates
        std::array<GIProbeQueueRegionStats,kGIMaximumRegionCount> regions{};
    };
    static_assert(sizeof(GIProbeQueueControl)==48 && sizeof(GIProbeQueueRegion)==80);
    static_assert(sizeof(GIProbeQueueFrame)==160+80*kGIMaximumRegionCount);
    static_assert(sizeof(GIProbeQueueEvent)==16 && sizeof(GIProbeQueueRegionStats)==96);
    constexpr uint32_t GIProbeQueueWorkgroupSize=128,GIProbeQueueBuckets=256;
    uint64_t GIProbeQueueStorageBytes(uint32_t activeCount);
    // Layout/event packing only. Selection, service ages and completion live on the GPU.
    bool PackGIProbeQueueFrame(GIProbeQueueFrame frame,
        const std::vector<std::vector<uint32_t>>& placements,
        const std::vector<GIProbeQueueEvent>& events,
        std::vector<uint8_t>& bytes,std::string& error);
}
