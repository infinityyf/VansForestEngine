#include "VansTreeWindNeighborhood.h"
#include "../../PcgCore/VansPcgRuntimePolicy.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace VansGraphics
{
uint32_t VansTreeWindNeighborhood::Build(const std::vector<glm::vec3>& roots,float cellWidth)
{
    Clear();
    if(!std::isfinite(cellWidth) || cellWidth<=0 || roots.size()>UINT32_MAX)
        throw std::invalid_argument("Tree wind neighbourhood size is invalid");
    m_CellWidth=cellWidth;
    const auto coordinate=[&](float value) {
        const double cell=std::floor(double(value)/m_CellWidth);
        if(!std::isfinite(cell) || std::abs(cell)>Vans::MaximumExactPcgCellCoordinate)
            throw std::invalid_argument("Tree wind neighbourhood coordinate exceeds exact capacity");
        return int64_t(cell);
    };
    for(uint32_t i=0;i<roots.size();++i)
        m_Cells[{coordinate(roots[i].x),coordinate(roots[i].z)}].push_back(i);
    std::set<Key> centres;
    m_MinimumZ=std::numeric_limits<int64_t>::max();m_MaximumZ=std::numeric_limits<int64_t>::min();
    for(const auto& [key,indices]:m_Cells)
    {
        m_MinimumZ=std::min(m_MinimumZ,key.second);m_MaximumZ=std::max(m_MaximumZ,key.second);
        for(int x=-1;x<=1;++x)for(int z=-1;z<=1;++z)
            centres.emplace(key.first+x,key.second+z);
    }
    // 半径等于格宽时，每个邻域至多覆盖 3x3 格；包含相邻空格作为相机中心。
    uint32_t maximum=1;
    for(const auto& key:centres)
    {
        uint32_t sum=0;
        for(int x=-1;x<=1;++x)for(int z=-1;z<=1;++z)
        {
            const auto found=m_Cells.find({key.first+x,key.second+z});
            if(found!=m_Cells.end())sum+=uint32_t(found->second.size());
        }
        maximum=std::max(maximum,sum);
    }
    return maximum;
}

void VansTreeWindNeighborhood::Query(const glm::vec3& position,float radius,std::vector<uint32_t>& indices) const
{
    indices.clear();
    if(!std::isfinite(position.x) || !std::isfinite(position.z) || !std::isfinite(radius) || radius<0)
        throw std::invalid_argument("Tree wind neighbourhood query is invalid");
    if(m_Cells.empty())return;
    // 先夹到已占用范围再转整数；极远的合法相机不能溢出格坐标。
    const double infinity=std::numeric_limits<double>::infinity();
    const auto lower=[&](float value){return std::floor(std::nextafter((double(value)-radius)/m_CellWidth,-infinity));};
    const auto upper=[&](float value){return std::floor(std::nextafter((double(value)+radius)/m_CellWidth,infinity));};
    const double minX=std::max(lower(position.x),double(m_Cells.begin()->first.first));
    const double maxX=std::min(upper(position.x),double(m_Cells.rbegin()->first.first));
    const double minZ=std::max(lower(position.z),double(m_MinimumZ));
    const double maxZ=std::min(upper(position.z),double(m_MaximumZ));
    if(minX>maxX || minZ>maxZ)return;
    const Key first{int64_t(minX),int64_t(minZ)};
    for(auto cell=m_Cells.lower_bound(first);cell!=m_Cells.end() && cell->first.first<=int64_t(maxX);++cell)
        if(cell->first.second>=int64_t(minZ) && cell->first.second<=int64_t(maxZ))
            indices.insert(indices.end(),cell->second.begin(),cell->second.end());
    // 保持原全量扫描的实例顺序，槽回收／分配结果与原实现一致。
    std::sort(indices.begin(),indices.end());
}
}
