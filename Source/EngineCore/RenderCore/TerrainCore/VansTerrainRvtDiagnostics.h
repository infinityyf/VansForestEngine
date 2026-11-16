#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace VansGraphics
{
    enum class TerrainRvtPageState { Absent, Queued, Ready };

    struct TerrainRvtPageInfo
    {
        uint32_t mip = 0;
        uint32_t x = 0;
        uint32_t z = 0;
        uint32_t physicalSlot = 0;
        TerrainRvtPageState state = TerrainRvtPageState::Absent;
        bool requested = false;
        bool mapped = false;
        uint32_t contributorCount = 0;
        uint32_t demandPixels = 0;
    };

    // 不可变快照。帧计数与页列表都来自同一份已提交的映射。
    struct TerrainRvtDiagnostics
    {
        bool requested = false;
        bool effective = false;
        uint64_t generation = 0;
        uint64_t frameIndex = 0;
        uint64_t feedbackFrame = 0;
        uint32_t feedbackBaseRequests = 0;
        uint32_t feedbackPcgRequests = 0;
        uint32_t feedbackBaseDropped = 0;
        uint32_t feedbackPcgDropped = 0;
        float worldSize = 0.0f;
        uint32_t basePagesPerAxis = 0;
        uint32_t mipCount = 0;
        uint32_t capacity = 0;
        uint32_t queued = 0;
        uint32_t built = 0;
        uint32_t evicted = 0;
        uint32_t routedSplineDecals = 0;
        uint32_t decalBasePagesPerAxis = 0;
        uint32_t decalMipCount = 0;
        uint32_t decalCapacity = 0;
        uint32_t decalPageExtent = 0;
        uint32_t decalAtlasColumns = 0;
        uint32_t decalEvicted = 0;
        uint64_t allocatedBytes = 0;
        std::string message;
        std::vector<TerrainRvtPageInfo> pages;
        std::vector<TerrainRvtPageInfo> decalPages;
    };
}
