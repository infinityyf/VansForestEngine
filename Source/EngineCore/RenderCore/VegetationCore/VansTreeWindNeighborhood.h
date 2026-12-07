#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace VansGraphics
{
// 风场只用静态根位置查找预留槽候选；精确球形距离与风 LOD 仍由调用方决定。
class VansTreeWindNeighborhood final
{
public:
    uint32_t Build(const std::vector<glm::vec3>& roots, float cellWidth);
    void Query(const glm::vec3& position, float radius, std::vector<uint32_t>& indices) const;
    void Clear() { m_Cells.clear(); m_CellWidth=0; }

private:
    using Key=std::pair<int64_t,int64_t>;
    std::map<Key,std::vector<uint32_t>> m_Cells;
    double m_CellWidth=0;
    int64_t m_MinimumZ=0,m_MaximumZ=0;
};
}
