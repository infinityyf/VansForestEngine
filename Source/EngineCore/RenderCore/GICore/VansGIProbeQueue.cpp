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
        const GIProbePlacements& placements,
        std::vector<GIProbeQueueEvent> events,
        std::vector<uint8_t>& bytes,std::string& error)
    {
        error.clear();
        if(frame.frame.x==0 || placements.size()!=frame.frame.z || placements.size()>kGIMaximumRegionCount)
        {error="Invalid GI queue frame or region count";return false;}
        const auto guard=frame.supportViewGuard;
        if(!std::isfinite(guard.x) || !std::isfinite(guard.y) || guard.x<0.f || guard.y<0.f || guard.z!=0.f || guard.w!=0.f)
        {error="Invalid GI queue support-view guard";return false;}
        frame.events.x=0;
        uint64_t active=0;
        float finestSpacing=std::numeric_limits<float>::max();
        for(size_t region=0;region<placements.size();++region)
        {
            const auto& ids=placements[region].get();auto& description=frame.regions[region];
            if(std::adjacent_find(ids.begin(),ids.end(),std::greater_equal<uint32_t>{})!=ids.end() ||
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
            description.work.x=uint32_t(ids.size());description.work.y=frame.events.x;
            description.shape.z=uint32_t(active);active+=ids.size();
            if(active>std::numeric_limits<uint32_t>::max()/16u)
            {error="GI queue address space exceeded";return false;}
            frame.events.x+=uint32_t((ids.size()+3)/4);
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
        const auto before=[](const auto& a,const auto& b) {return a.region<b.region || (a.region==b.region && a.probe<b.probe);};
        if(!std::is_sorted(events.begin(),events.end(),before))std::sort(events.begin(),events.end(),before);
        size_t count=0;
        for(const auto& event:events)
        {
            if(count && !before(events[count-1],event))
                events[count-1].actions|=event.actions;
            else events[count++]={event.region,event.probe,event.actions,0};
        }
        frame.events.y=uint32_t(count);
        const size_t end=sizeof(frame)+size_t(frame.events.x)*sizeof(glm::uvec4);
        bytes.assign(end+count*sizeof(GIProbeQueueEvent),0xff);
        std::memcpy(bytes.data(),&frame,sizeof(frame));
        for(size_t i=0;i<placements.size();++i)
        {
            const auto& ids=placements[i].get();
            const auto offset=sizeof(frame)+frame.regions[i].work.y*sizeof(glm::uvec4);
            if(!ids.empty())std::memcpy(bytes.data()+offset,ids.data(),ids.size()*sizeof(uint32_t));
        }
        if(count)std::memcpy(bytes.data()+end,events.data(),count*sizeof(GIProbeQueueEvent));
        return true;
    }
}
