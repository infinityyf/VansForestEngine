#include "VansGIProbeAtlasResidency.h"
#include "../../../../EngineAssets/Shaders/GI/GIProbeAtlasLayout.h"
#include "VansGIProbeGeometryCache.h"
#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace VansGraphics
{
    bool VansGIProbeAtlasResidency::Configure(const std::vector<std::vector<Source>>& sources,
        uint64_t cacheBytes,uint32_t maximumLayers,std::string& error)
    {
        // 单页包含完整方向 GBuffer、照度、归一化距离矩和方向辐亮度；不通过降低精度节省显存。
        constexpr uint64_t pageBytes=uint64_t(ProbesPerPage)*(GI_IRRADIANCE_OCTA_RES*GI_IRRADIANCE_OCTA_RES*8+GI_VISIBILITY_OCTA_RES*GI_VISIBILITY_OCTA_RES*8+GI_RADIANCE_OCTA_RES*GI_RADIANCE_OCTA_RES*8+GIProbeGeometryCacheBytesPerProbe);
        uint64_t available=cacheBytes/pageBytes;
        std::vector<Region> regions; std::vector<uint32_t> capacities;
        for(const auto& input:sources)
        {
            Region region;region.probes=uint32_t(input.size());
            uint32_t pinned=0;
            for(size_t first=0;first<input.size();first+=ProbesPerPage)
            {
                Page page{glm::vec3(std::numeric_limits<float>::max()),glm::vec3(-std::numeric_limits<float>::max())};
                for(size_t i=first;i<std::min(input.size(),first+ProbesPerPage);++i)
                {page.minimum=glm::min(page.minimum,input[i].position);page.maximum=glm::max(page.maximum,input[i].position);page.pinned|=input[i].coarse;}
                pinned+=page.pinned;region.pages.push_back(page);
            }
            const uint32_t required=std::max(1u,pinned+(pinned<region.pages.size()?1u:0u));
            if(required>available || required>maximumLayers){error="GI atlas cache cannot retain coarse coverage; increase residentAtlasMiB";return false;}
            available-=required;capacities.push_back(required);
            region.pageToLayer.assign(region.pages.size(),Invalid);regions.push_back(std::move(region));
        }
        // 按未驻留规模的平方根分配组内层池，大组不独占全部缓存；显存额度与逻辑数量分离。
        while(available)
        {
            size_t selected=regions.size();double best=-1;
            for(size_t i=0;i<regions.size();++i)
            {
                if(capacities[i]>=regions[i].pages.size() || capacities[i]>=maximumLayers)continue;
                const double score=std::sqrt(double(regions[i].pages.size()))/double(capacities[i]+1);
                if(score>best){best=score;selected=i;}
            }
            if(selected==regions.size())break;
            ++capacities[selected];--available;
        }
        for(size_t i=0;i<regions.size();++i)regions[i].layers.assign(capacities[i],Invalid);
        m_Regions=std::move(regions);m_HasView=false;error.clear();Move(glm::vec3(0));return true;
    }

    std::vector<uint32_t> VansGIProbeAtlasResidency::Placed(size_t index) const
    {
        const auto& region=m_Regions.at(index);std::vector<uint32_t> result;
        for(uint32_t page=0;page<region.pages.size();++page)if(region.pageToLayer[page]!=Invalid)
            for(uint32_t id=page*ProbesPerPage;id<std::min(region.probes,(page+1)*ProbesPerPage);++id)result.push_back(id);
        return result;
    }

    bool VansGIProbeAtlasResidency::NeedsMove(glm::vec3 center) const
    {
        if(glm::any(glm::isnan(center)) || glm::any(glm::isinf(center)) || glm::any(glm::greaterThan(glm::abs(center),glm::vec3(1e9f))))
            throw std::invalid_argument("Invalid GI atlas view center");
        return !m_HasView || glm::ivec3(glm::floor(center/8.f))!=m_ViewCell;
    }

    std::vector<VansGIProbeAtlasResidency::Change> VansGIProbeAtlasResidency::Move(glm::vec3 center)
    {
        if(!NeedsMove(center))return {};
        const auto cell=glm::ivec3(glm::floor(center/8.f));std::vector<Change> changes;
        m_ViewCell=cell;m_HasView=true;center=(glm::vec3(cell)+.5f)*8.f;
        for(uint32_t index=0;index<m_Regions.size();++index)
        {
            auto& region=m_Regions[index];
            if(region.pages.size()<=region.layers.size() && std::all_of(region.pageToLayer.begin(),region.pageToLayer.end(),[](auto p){return p!=Invalid;}))continue;
            std::vector<uint32_t> order(region.pages.size());std::iota(order.begin(),order.end(),0u);
            const auto score=[&](uint32_t id)
            {
                const auto& page=region.pages[id];if(page.pinned)return -1.f;
                const auto delta=glm::max(glm::max(page.minimum-center,center-page.maximum),glm::vec3(0));
                // 8m 驻留滞后避免边界来回移动造成页交换；不改变布局或查询距离。
                return std::max(0.f,glm::length(delta)-(region.pageToLayer[id]!=Invalid?8.f:0.f));
            };
            const auto less=[&](uint32_t a,uint32_t b){const auto x=score(a),y=score(b);return x==y?a<b:x<y;};
            const size_t count=std::min(order.size(),region.layers.size());
            if(count<order.size())std::nth_element(order.begin(),order.begin()+count,order.end(),less);
            order.resize(count);std::sort(order.begin(),order.end());
            Change change;change.region=index;
            const auto clearPage=[&](uint32_t page)
            {for(uint32_t id=page*ProbesPerPage;id<std::min(region.probes,(page+1)*ProbesPerPage);++id)change.cleared.push_back(id);};
            std::vector<uint32_t> free;
            for(uint32_t layer=0;layer<region.layers.size();++layer)
            {
                const auto page=region.layers[layer];
                if(page!=Invalid && !std::binary_search(order.begin(),order.end(),page))
                {clearPage(page);region.pageToLayer[page]=Invalid;region.layers[layer]=Invalid;}
                if(region.layers[layer]==Invalid)free.push_back(layer);
            }
            for(auto page:order)if(region.pageToLayer[page]==Invalid)
            {const auto layer=free.back();free.pop_back();region.layers[layer]=page;region.pageToLayer[page]=layer;clearPage(page);}
            if(!change.cleared.empty()){change.placed=Placed(index);changes.push_back(std::move(change));}
        }
        return changes;
    }

    std::vector<glm::uvec4> VansGIProbeAtlasResidency::GPUData() const
    {
        std::vector<glm::uvec4> data(m_Regions.size(),glm::uvec4(0));
        for(size_t index=0;index<m_Regions.size();++index)
        {
            const auto& region=m_Regions[index];const uint32_t offset=uint32_t(data.size());
            data[index]={offset,uint32_t(region.layers.size()),uint32_t(region.pages.size()),region.probes};
            data.resize(data.size()+(region.pages.size()+3)/4,glm::uvec4(Invalid));
            for(size_t page=0;page<region.pages.size();++page)data[offset+page/4][page%4]=region.pageToLayer[page];
        }
        return data;
    }
}
