#pragma once
#include "VansGISettings.h"
#include <string>

namespace VansGraphics
{
    // 逻辑探针不裁减；图集页只保存当前驻留位置，稳定逻辑 ID 继续用于可见性和状态。
    class VansGIProbeAtlasResidency
    {
    public:
        static constexpr uint32_t ProbesPerPage=256, PageColumns=16, HeaderWords=5;
        static constexpr uint32_t Invalid=UINT32_MAX;
        struct Source {glm::vec3 position; bool coarse=false;};
        struct Change {uint32_t region; std::vector<uint32_t> placed, cleared;};
        bool Configure(const std::vector<std::vector<Source>>& sources, uint64_t cacheBytes,
            uint32_t maximumLayers, std::string& error, bool fixedWorld = false, bool gpuManaged = false);
        std::vector<Change> Move(glm::vec3 center);
        bool NeedsMove(glm::vec3 center) const;
        uint32_t Layers(size_t region) const {return uint32_t(m_Regions.at(region).layers.size());}
        std::vector<uint32_t> Placed(size_t region) const;
        // 表头给出每组页表的相对 uvec4 地址；值为 array layer 或 Invalid。
        std::vector<glm::uvec4> GPUData() const;
        uint32_t Slot(size_t region, uint32_t probe) const
        { return m_FixedWorld && probe < m_Regions.at(region).probeToSlot.size() ? m_Regions.at(region).probeToSlot[probe] : Invalid; }
        bool IsFixedWorld() const { return m_FixedWorld; }
        bool IsGpuManaged() const { return m_GpuManaged; }
    private:
        struct Page {glm::vec3 minimum,maximum;bool pinned=false;};
        struct Region
        {
            uint32_t probes=0;
            std::vector<Page> pages;
            std::vector<uint32_t> pageToLayer,layers;
            std::vector<glm::vec3> positions;
            std::vector<uint32_t> probeToSlot, slotToProbe, generations;
        };
        std::vector<Region> m_Regions;
        glm::ivec3 m_ViewCell{0};
        bool m_HasView=false;
        bool m_FixedWorld=false;
        bool m_GpuManaged=false;
    };
}
