#pragma once

#include "VansGIScrollingGrid.h"

namespace VansGraphics
{
    struct VansGIProbeClipmapLevel
    {
        glm::uvec3 dimensions{16u, 8u, 16u};
        float spacing = 1.0f;
        glm::vec3 center{0.0f};
    };

    struct VansGIProbeClipmapScroll
    {
        uint32_t level = 0u;
        std::vector<uint32_t> entering;
    };

    // 只拥有相机工作集的整数格地址。没有全场景位置表、GPU 资源或探针更新策略。
    // 单层格点数学保留在 VansGIScrollingGrid；这里统一验证与发布所有层的移动。
    class VansGIProbeClipmap
    {
    public:
        static constexpr uint32_t ProbesPerArrayLayer = 256u;
        bool Initialize(const std::vector<VansGIProbeClipmapLevel>& levels, std::string& error);
        bool Move(glm::vec3 center, std::vector<VansGIProbeClipmapScroll>& changes, std::string& error);
        uint32_t LevelCount() const { return static_cast<uint32_t>(m_Grids.size()); }
        const VansGIScrollingGrid& Grid(uint32_t level) const { return m_Grids.at(level); }
        uint32_t ProbeCount() const { return m_ProbeCount; }
        uint32_t ArrayLayerCount() const { return m_ArrayLayerCount; }
        uint32_t FirstProbe(uint32_t level) const { return m_FirstProbe.at(level); }
        uint32_t FirstArrayLayer(uint32_t level) const { return m_FirstArrayLayer.at(level); }
        uint32_t ArrayLayer(uint32_t level, uint32_t probe) const;
        uint32_t ArrayTile(uint32_t level, uint32_t probe) const;

    private:
        std::vector<VansGIScrollingGrid> m_Grids;
        std::vector<uint32_t> m_FirstProbe, m_FirstArrayLayer;
        uint32_t m_ProbeCount = 0u, m_ArrayLayerCount = 0u;
    };
}
