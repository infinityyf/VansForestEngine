#include "GIProbeFirstSupport.glsl"

layout(local_size_x=128) in;
// Each parent bit denotes one nonempty child word. Only lane0 mutates the
// completed hierarchy after the build barriers; aliases are never cached here.
layout(set=0,binding=13,std430) coherent buffer GIAllocationAvailability
{
    uint words[];
} availabilityMask;
uint leafWords,branchWords,upperWords;
uint branchOffset,upperOffset,rootOffset;

uint LowMask(uint bits)
{
    if(bits>=32u)return 0xffffffffu;
    if(bits==0u)return 0u;
    return (1u<<bits)-1u;
}
uint BoundedMask(uint offset,uint group,uint first,uint end)
{
    uint mask=availabilityMask.words[offset+group];
    if(group==first/32u)mask&=~LowMask(first%32u);
    if(group==(end-1u)/32u)mask&=LowMask((end-1u)%32u+1u);
    return mask;
}
uint FindUpper(uint first,uint end)
{
    if(first>=end)return GI_INVALID_ADDRESS;
    uint mask=BoundedMask(rootOffset,0u,first,end);
    return mask==0u?GI_INVALID_ADDRESS:uint(findLSB(mask));
}
uint FindBranch(uint first,uint end)
{
    if(first>=end)return GI_INVALID_ADDRESS;
    uint group=first/32u,mask=BoundedMask(upperOffset,group,first,end);
    if(mask==0u)
    {
        group=FindUpper(group+1u,(end-1u)/32u+1u);
        if(group==GI_INVALID_ADDRESS)return GI_INVALID_ADDRESS;
        mask=BoundedMask(upperOffset,group,first,end);
    }
    return mask==0u?GI_INVALID_ADDRESS:group*32u+uint(findLSB(mask));
}
uint FindLeaf(uint first,uint end)
{
    if(first>=end)return GI_INVALID_ADDRESS;
    uint group=first/32u,mask=BoundedMask(branchOffset,group,first,end);
    if(mask==0u)
    {
        group=FindBranch(group+1u,(end-1u)/32u+1u);
        if(group==GI_INVALID_ADDRESS)return GI_INVALID_ADDRESS;
        mask=BoundedMask(branchOffset,group,first,end);
    }
    return mask==0u?GI_INVALID_ADDRESS:group*32u+uint(findLSB(mask));
}
uint FindSlotRange(uint first,uint end)
{
    if(first>=end)return GI_INVALID_ADDRESS;
    uint group=first/32u,mask=BoundedMask(0u,group,first,end);
    if(mask==0u)
    {
        group=FindLeaf(group+1u,(end-1u)/32u+1u);
        if(group==GI_INVALID_ADDRESS)return GI_INVALID_ADDRESS;
        mask=BoundedMask(0u,group,first,end);
    }
    return mask==0u?GI_INVALID_ADDRESS:group*32u+uint(findLSB(mask));
}
uint FindCircularPrefix(uint first,uint count,uint slots,out uint distance)
{
    distance=0u;
    if(count==0u)return GI_INVALID_ADDRESS;
    uint prefix=min(count,slots-first);
    uint chosen=FindSlotRange(first,first+prefix);
    if(chosen!=GI_INVALID_ADDRESS){distance=chosen-first;return chosen;}
    chosen=FindSlotRange(0u,count-prefix);
    if(chosen!=GI_INVALID_ADDRESS)distance=prefix+chosen;
    return chosen;
}
uint FindClockSlot(uint cursor,uint slots,out uint advance)
{
    // The old walk uses uint(cursor++) before modulo slots. At UINT_MAX it
    // restarts at physical0, not necessarily the next physical circular index.
    uint firstCount=slots;
    if((~cursor)<slots-1u)firstCount=(~cursor)+1u;
    uint distance,chosen=FindCircularPrefix(cursor%slots,firstCount,slots,distance);
    if(chosen!=GI_INVALID_ADDRESS){advance=distance+1u;return chosen;}
    uint remaining=slots-firstCount;
    chosen=FindSlotRange(0u,remaining);
    advance=chosen==GI_INVALID_ADDRESS?slots:firstCount+chosen+1u;
    return chosen;
}
void RemoveAvailableSlot(uint slot)
{
    uint child=slot/32u;
    uint mask=availabilityMask.words[child]&~(1u<<(slot%32u));
    availabilityMask.words[child]=mask;
    if(mask!=0u)return;
    uint group=child/32u;
    mask=availabilityMask.words[branchOffset+group]&~(1u<<(child%32u));
    availabilityMask.words[branchOffset+group]=mask;
    if(mask!=0u)return;
    child=group;group=child/32u;
    mask=availabilityMask.words[upperOffset+group]&~(1u<<(child%32u));
    availabilityMask.words[upperOffset+group]=mask;
    if(mask==0u)availabilityMask.words[rootOffset]&=~(1u<<group);
}
const uint GI_ALLOCATION_TILE_SIZE=1024u;
shared uvec2 allocationRequestTile[GI_ALLOCATION_TILE_SIZE];
shared uint availableSlots;
shared uint exhaustedGenerations;
shared uint allocatedSlots;

void main()
{
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x,frame=queueInput.value.frame.x;
    uvec4 pool=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+1u],auxiliary=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+2u];
    uint requestHeader=directory+pool.z,requests=min(giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].x,pool.w);
    if(requests==0u)return;
    uint lane=gl_LocalInvocationIndex;
    if(lane==0u){availableSlots=0u;exhaustedGenerations=0u;allocatedSlots=0u;}
    barrier();
    leafWords=(pool.y+31u)/32u;branchWords=(leafWords+31u)/32u;upperWords=(branchWords+31u)/32u;
    branchOffset=leafWords;upperOffset=branchOffset+branchWords;rootOffset=upperOffset+upperWords;
    uint allocationBudget=min(min(queueInput.value.limits.x,1024u),queueInput.value.limits.w/100u);
    uint localAvailable=0u,localExhausted=0u;
#ifdef GI_PREPARED_ALLOCATION_AVAILABILITY
    for(uint word=lane;word<leafWords;word+=128u)
        localAvailable+=uint(bitCount(availabilityMask.words[word]));
    for(uint word=lane;word<branchWords;word+=128u)
        localExhausted+=availabilityMask.words[branchOffset+word];
#else
    for(uint word=lane;word<leafWords;word+=128u)
    {
        uint mask=0u;
        for(uint bit=0u;bit<32u;++bit)
        {
            uint slot=word*32u+bit;
            if(slot>=pool.y)break;
            uvec4 old=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+pool.x+slot];
            if((old.x==GI_INVALID_ADDRESS || (old.z!=frame && old.w!=frame)) && old.y!=0xffffffffu)mask|=1u<<bit;
            if(old.y==0xffffffffu)++localExhausted;
        }
        localAvailable+=uint(bitCount(mask));
        if(allocationBudget>0u)availabilityMask.words[word]=mask;
    }
#endif
    atomicAdd(availableSlots,localAvailable);atomicAdd(exhaustedGenerations,localExhausted);
    memoryBarrierBuffer();barrier();
    if(availableSlots>0u && allocationBudget>0u)
    {
        for(uint word=lane;word<branchWords;word+=128u)
        {
            uint mask=0u;
            for(uint bit=0u;bit<32u && word*32u+bit<leafWords;++bit)
                if(availabilityMask.words[word*32u+bit]!=0u)mask|=1u<<bit;
            availabilityMask.words[branchOffset+word]=mask;
        }
        memoryBarrierBuffer();barrier();
        for(uint word=lane;word<upperWords;word+=128u)
        {
            uint mask=0u;
            for(uint bit=0u;bit<32u && word*32u+bit<branchWords;++bit)
                if(availabilityMask.words[branchOffset+word*32u+bit]!=0u)mask|=1u<<bit;
            availabilityMask.words[upperOffset+word]=mask;
        }
        memoryBarrierBuffer();barrier();
        if(lane==0u)
        {
            uint mask=0u;
            for(uint bit=0u;bit<upperWords;++bit)
                if(availabilityMask.words[upperOffset+bit]!=0u)mask|=1u<<bit;
            availabilityMask.words[rootOffset]=mask;
        }
        memoryBarrierBuffer();barrier();
    }
    uint cursor=0u;
    if(lane==0u)cursor=giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].y;
    // 驻留准入也有独立工作上限；未准入请求下帧由当前表面重发，不执行额外追踪。
    int maximumLevel=int(round(log2(max(1.0,GI_LayoutRegionMin(0u).w/queueInput.value.regions[0].spacing.x))));
    // 合并后的所有层共用一个 clock 池；本帧更新需求与已发布回退 readPin 都保护 live slot。
    // 有首份覆盖请求时预留最多半数准入名额。其余名额按原顺序处理主请求和传输请求。
    bool firstSupportEnabled=(queueInput.value.regions[0].shape.y & GI_QUEUE_FIRST_SUPPORT)!=0u;
    uint firstSupportHeader=GI_FirstSupportHeader(directory);
    uint firstSupportLimit=allocationBudget/2u;
    bool hasFirstSupport=firstSupportEnabled && firstSupportLimit!=0u && giLayout[GI_PROBE_LAYOUT_STATE].words[firstSupportHeader].x!=0u;
    // Every lane visits the same priority/level/tile sequence. Only immutable
    // request metadata is read cooperatively; admission remains ordered lane0.
    for(uint priority=hasFirstSupport?0u:1u;priority<3u && allocatedSlots<allocationBudget && availableSlots>0u;++priority)
    {
        bool firstSupport=priority==0u;
        uint limit=firstSupport?firstSupportLimit:allocationBudget;
        for(int level=firstSupport?0:maximumLevel;level>=0 && allocatedSlots<limit && availableSlots>0u;--level)
        {
            for(uint firstRequest=0u;firstRequest<requests && allocatedSlots<limit && availableSlots>0u;firstRequest+=GI_ALLOCATION_TILE_SIZE)
            {
                uint tileCount=min(GI_ALLOCATION_TILE_SIZE,requests-firstRequest);
                for(uint localRequest=lane;localRequest<tileCount;localRequest+=128u)
                {
                    uint request=firstRequest+localRequest;
                    uint probe=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+auxiliary.y+request/4u][request%4u];
                    uint primaryStamps=directory+giLayout[GI_PROBE_LAYOUT_STATE].words[directory+3u].x;
                    bool primary=giLayout[GI_PROBE_LAYOUT_STATE].words[primaryStamps+probe/4u][probe%4u]==frame;
                    bool eligible=firstSupport?primary && GI_HasFirstSupport(firstSupportHeader,probe):primary==(priority==1u);
                    uint probeLevel=0u;
                    // The original wrong-priority path never read logical spacing.
                    // Keep that work bound; its dummy level is never admitted.
                    if(eligible && !firstSupport)
                    {
                        float spacing=GI_LayoutPosition(0u,probe).w;
                        probeLevel=uint(round(log2(max(1.0,spacing/queueInput.value.regions[0].spacing.x))));
                    }
                    allocationRequestTile[localRequest]=uvec2(probe,(probeLevel<<1u)|(eligible?1u:0u));
                }
                barrier();
                if(lane==0u)
                {
                    for(uint localRequest=0u;localRequest<tileCount && allocatedSlots<limit && availableSlots>0u;++localRequest)
                    {
                        uvec2 metadata=allocationRequestTile[localRequest];
                        uint probe=metadata.x;
                        if((metadata.y&1u)==0u)continue;
                        uint probeLevel=metadata.y>>1u;
                        if(probeLevel!=uint(level) || GI_AtlasPhysicalProbe(0u,probe)!=GI_INVALID_ADDRESS)continue;
                        uint advance;
                        uint chosen=FindClockSlot(cursor,pool.y,advance);
                        cursor+=advance;
                        if(chosen==GI_INVALID_ADDRESS){++giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].w;continue;}
                        --availableSlots;
                        RemoveAvailableSlot(chosen);
                        uint address=directory+pool.x+chosen;
                        uvec4 old=giLayout[GI_PROBE_LAYOUT_STATE].words[address];
                        if(old.y==0xffffffffu){++giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].w;continue;}
                        if(old.x!=GI_INVALID_ADDRESS)
                            giLayout[GI_PROBE_LAYOUT_STATE].words[directory+giLayout[GI_PROBE_LAYOUT_STATE].words[directory].x+old.x/4u][old.x%4u]=GI_INVALID_ADDRESS;
                        giLayout[GI_PROBE_LAYOUT_STATE].words[directory+giLayout[GI_PROBE_LAYOUT_STATE].words[directory].x+probe/4u][probe%4u]=chosen;
                        giLayout[GI_PROBE_LAYOUT_STATE].words[address]=uvec4(probe,old.y+1u,frame,0u);
                        ++allocatedSlots;
                        queueStates[0].values[chosen]=GIProbeState(vec4(0),vec4(0),uvec4(0));
                        queueControls[0].values[chosen]=GIProbeQueueControl(uvec4(0),uvec4(0u,0u,frame,frame),uvec4(frame,0,0,frame));
                        queueIdentities[0].values[chosen]=GIProbeGeometryIdentity(vec4(0),vec4(0),uvec4(0),uvec4[2](uvec4(0),uvec4(0)));
                    }
                }
                // Publish the lane0 counters before any lane evaluates whether
                // another tile/level/priority is admitted. No lane returns early.
                barrier();
            }
        }
        if(firstSupport && lane==0u)giLayout[GI_PROBE_LAYOUT_STATE].words[firstSupportHeader].y=allocatedSlots;
    }
    if(lane==0u)
    {
        giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].y=cursor;
        giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].w+=requests-allocatedSlots;
        uint missing=giLayout[GI_PROBE_LAYOUT_STATE].words[requestHeader].x;
        queueStats.regions[0].residency.xy=uvec2(missing,allocatedSlots);
        queueStats.regions[0].pressure=uvec4(missing-requests,availableSlots==0u?requests-allocatedSlots:0u,
            availableSlots>0u?requests-allocatedSlots:0u,exhaustedGenerations);
    }
}
