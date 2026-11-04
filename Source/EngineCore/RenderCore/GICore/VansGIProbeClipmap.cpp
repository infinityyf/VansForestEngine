#include "VansGIProbeClipmap.h"
#include <limits>
#include <stdexcept>

namespace VansGraphics
{
    bool VansGIProbeClipmap::Initialize(const std::vector<VansGIProbeClipmapLevel>& levels, std::string& error)
    {
        VansGIProbeClipmap candidate;
        candidate.m_Grids.reserve(levels.size());
        candidate.m_FirstProbe.reserve(levels.size());
        candidate.m_FirstArrayLayer.reserve(levels.size());
        uint64_t probes = 0u, layers = 0u;
        for (const auto& level : levels)
        {
            VansGIScrollingGrid grid;
            if (!grid.Initialize(level.dimensions, level.spacing, level.center, error)) return false;
            candidate.m_FirstProbe.push_back(static_cast<uint32_t>(probes));
            candidate.m_FirstArrayLayer.push_back(static_cast<uint32_t>(layers));
            probes += grid.ProbeCount();
            layers += (uint64_t(grid.ProbeCount()) + ProbesPerArrayLayer - 1u) / ProbesPerArrayLayer;
            if (probes > std::numeric_limits<uint32_t>::max() || layers > std::numeric_limits<uint32_t>::max())
            { error = "GI clipmap exceeds uint32 address space"; return false; }
            candidate.m_Grids.push_back(std::move(grid));
        }
        candidate.m_ProbeCount = static_cast<uint32_t>(probes);
        candidate.m_ArrayLayerCount = static_cast<uint32_t>(layers);
        *this = std::move(candidate);
        error.clear();
        return true;
    }

    bool VansGIProbeClipmap::Move(glm::vec3 center, std::vector<VansGIProbeClipmapScroll>& changes, std::string& error)
    {
        // 即使关闭所有层也拒绝非有限相机；失败不能清空调用方尚未消费的变化。
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
        { error = "GI clipmap requires a finite view center"; return false; }
        auto grids = m_Grids;
        std::vector<VansGIProbeClipmapScroll> candidate;
        candidate.reserve(grids.size());
        for (uint32_t level = 0u; level < grids.size(); ++level)
        {
            if (grids[level].Center() == center) continue;
            VansGIProbeClipmapScroll change;
            change.level = level;
            if (!grids[level].Move(center, change.entering, error)) return false;
            // 连续包络跟随亚格移动，但没有换入平面时不产生 probe 清除/更新请求。
            if (!change.entering.empty()) candidate.push_back(std::move(change));
        }
        m_Grids = std::move(grids);
        changes = std::move(candidate);
        error.clear();
        return true;
    }

    uint32_t VansGIProbeClipmap::ArrayLayer(uint32_t level, uint32_t probe) const
    {
        if (probe >= Grid(level).ProbeCount()) throw std::out_of_range("GI clipmap probe address");
        return FirstArrayLayer(level) + probe / ProbesPerArrayLayer;
    }

    uint32_t VansGIProbeClipmap::ArrayTile(uint32_t level, uint32_t probe) const
    {
        if (probe >= Grid(level).ProbeCount()) throw std::out_of_range("GI clipmap probe address");
        return probe % ProbesPerArrayLayer;
    }
}
