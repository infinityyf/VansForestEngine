#pragma once
#include "VansGISettings.h"
#include <array>
#include <functional>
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
        glm::uvec4 requests{}; // receiver (fixed: hard geometry reset), transport support, local lighting, geometry retrace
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
        GIQueueHardware=1u, GIQueueWorld=2u, GIQueueSparse=4u, GIQueueFixedWorld=8u,
        GIQueueWorldResidencyRefresh=16u, GIQueueFirstSupport=32u
    };
    struct alignas(16) GIProbeQueueFrame
    {
        glm::uvec4 frame{}; // nonzero serial, global-light request, region count, active count
        glm::uvec4 limits{}; // jobs, hardware geometry, world geometry, lighting texels
        glm::uvec4 worldLimits{}; // sun queries, scatter queries, max primary/scatter steps
        glm::uvec4 storage{}; // candidate, group-histogram, sorted-index, bucket-prefix words
        glm::mat4 viewProjection{1.f};
        glm::vec4 viewPosition{}; // xyz: camera; w: finest active spacing, derived by the packer
        glm::vec4 supportViewGuard{}; // xy：本帧实际 temporal jitter 的 NDC 绝对值；zw 保留为零。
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
        glm::uvec4 fixedWorld{}; // requested resident, mapped slots, eligible, eligible published
        glm::uvec4 residency{}; // missing before allocation, allocated, off-frustum publications, maximum eligible age
        glm::uvec4 pressure{}; // request overflow, pool unavailable, allocation budget deferred, exhausted generations
        glm::uvec4 transport{}; // registered dependencies, admitted requests, overflow, outside support envelope
        glm::uvec4 support{}; // 策略版本、支撑域外完成、无本帧请求完成、严格视锥外主请求 eligible 数。
    };
    struct alignas(16) GIProbeQueueStats
    {
        glm::uvec4 frame{}; // serial, region count, active count, valid candidates
        std::array<GIProbeQueueRegionStats,kGIMaximumRegionCount> regions{};
    };
    static_assert(sizeof(GIProbeQueueControl)==48 && sizeof(GIProbeQueueRegion)==80);
    static_assert(sizeof(GIProbeQueueFrame)==176+80*kGIMaximumRegionCount);
    static_assert(offsetof(GIProbeQueueFrame,supportViewGuard)==144 && offsetof(GIProbeQueueFrame,events)==160 &&
        offsetof(GIProbeQueueFrame,regions)==176);
    static_assert(sizeof(GIProbeQueueEvent)==16 && sizeof(GIProbeQueueRegionStats)==176);
    static_assert(offsetof(GIProbeQueueRegionStats,support)==160);
    constexpr uint32_t GIProbeQueueWorkgroupSize=128,GIProbeQueueBuckets=256;
    constexpr bool GIProbeQueueSerialExhausted(uint32_t serial) { return serial==UINT32_MAX; }
    // 拒绝复用任何旧 stamp；达到末值后由现有资源事务换代，而不是清零局部事件。
    bool AdvanceGIProbeQueueSerial(uint32_t& serial);
    uint64_t GIProbeQueueStorageBytes(uint32_t activeCount);
    // Layout/event packing only. Selection, service ages and completion live on the GPU.
    using GIProbePlacements = std::vector<std::reference_wrapper<const std::vector<uint32_t>>>;
    bool PackGIProbeQueueFrame(GIProbeQueueFrame frame,
        const GIProbePlacements& placements,
        std::vector<GIProbeQueueEvent> events,
        std::vector<uint8_t>& bytes,std::string& error);
}
