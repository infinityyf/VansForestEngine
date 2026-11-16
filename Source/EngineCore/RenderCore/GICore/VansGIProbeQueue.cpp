#include "VansGIProbeQueue.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace VansGraphics
{
    bool AdvanceGIProbeQueueSerial(uint32_t& serial)
    {
        if(GIProbeQueueSerialExhausted(serial))return false;
        ++serial;return true;
    }
    uint64_t GIProbeQueueStorageBytes(uint32_t activeCount)
    {
        const uint64_t groups=(uint64_t(activeCount)+GIProbeQueueWorkgroupSize-1)/GIProbeQueueWorkgroupSize;
        return kGIMaximumRegionCount*sizeof(glm::uvec4)+
            (uint64_t(activeCount)*13u+groups*GIProbeQueueBuckets+GIProbeQueueBuckets)*sizeof(uint32_t);
    }
    bool PackGIProbeQueueFrame(GIProbeQueueFrame frame,
        const std::vector<std::vector<uint32_t>>& placements,
        const std::vector<GIProbeQueueEvent>& events,
        std::vector<uint8_t>& bytes,std::string& error)
    {
        error.clear();
        if(frame.frame.x==0 || placements.size()!=frame.frame.z || placements.size()>kGIMaximumRegionCount)
        {error="Invalid GI queue frame or region count";return false;}
        const auto guard=frame.supportViewGuard;
        if(!std::isfinite(guard.x) || !std::isfinite(guard.y) || guard.x<0.f || guard.y<0.f || guard.z!=0.f || guard.w!=0.f)
        {error="Invalid GI queue support-view guard";return false;}
        std::vector<glm::uvec4> payload;
        uint64_t active=0;
        float finestSpacing=std::numeric_limits<float>::max();
        for(size_t region=0;region<placements.size();++region)
        {
            const auto& ids=placements[region];auto& description=frame.regions[region];
            if(!std::is_sorted(ids.begin(),ids.end()) || std::adjacent_find(ids.begin(),ids.end())!=ids.end() ||
                (!ids.empty() && ids.back()>=description.shape.x) ||
                (description.work.w!=100u && description.work.w!=400u))
            {error="Invalid GI queue placement or direction stride";return false;}
            if(!ids.empty())
            {
                const auto spacing=description.spacing;
                if(!(spacing.x>0.f && spacing.y>0.f && spacing.z>0.f) ||
                    !std::isfinite(spacing.x) || !std::isfinite(spacing.y) || !std::isfinite(spacing.z))
                {error="Invalid active GI queue spacing";return false;}
                finestSpacing=std::min(finestSpacing,std::min({spacing.x,spacing.y,spacing.z}));
            }
            description.work.x=uint32_t(ids.size());description.work.y=uint32_t(payload.size());
            description.shape.z=uint32_t(active);active+=ids.size();
            if(active>std::numeric_limits<uint32_t>::max()/16u)
            {error="GI queue address space exceeded";return false;}
            for(size_t first=0;first<ids.size();first+=4)
            {
                glm::uvec4 packed(~0u);
                for(size_t i=0;i<4 && first+i<ids.size();++i)packed[int(i)]=ids[first+i];
                payload.push_back(packed);
            }
        }
        frame.frame.w=uint32_t(active);
        frame.viewPosition.w=active?finestSpacing:1.f;
        const uint32_t groups=(frame.frame.w+GIProbeQueueWorkgroupSize-1)/GIProbeQueueWorkgroupSize;
        frame.storage={0u,frame.frame.w*12u,frame.frame.w*12u+groups*GIProbeQueueBuckets,
            frame.frame.w*13u+groups*GIProbeQueueBuckets};
        for(const auto& event:events)
            if(event.region>=placements.size() || event.probe>=frame.regions[event.region].shape.x ||
                event.actions==0 || (event.actions&~7u)!=0)
            {error="Invalid GI queue input event";return false;}
        std::vector<GIProbeQueueEvent> merged=events;
        std::sort(merged.begin(),merged.end(),[](const auto& a,const auto& b)
        {return a.region<b.region || (a.region==b.region && a.probe<b.probe);});
        size_t count=0;
        for(const auto& event:merged)
        {
            if(count && merged[count-1].region==event.region && merged[count-1].probe==event.probe)
                merged[count-1].actions|=event.actions;
            else merged[count++]=event;
        }
        merged.resize(count);
        frame.events.x=uint32_t(payload.size());frame.events.y=uint32_t(merged.size());
        for(const auto& event:merged)
        {
            payload.emplace_back(event.region,event.probe,event.actions,0u);
        }
        std::vector<uint8_t> packed(sizeof(frame)+payload.size()*sizeof(glm::uvec4));
        std::memcpy(packed.data(),&frame,sizeof(frame));
        if(!payload.empty())std::memcpy(packed.data()+sizeof(frame),payload.data(),payload.size()*sizeof(glm::uvec4));
        bytes=std::move(packed);return true;
    }
}
