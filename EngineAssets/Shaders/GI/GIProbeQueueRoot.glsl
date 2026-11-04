#include "../Common/Common.glsl"
#include "GIProbeQueueTypes.glsl"
#include "GIProbeWorkTypes.glsl"
#include "GIProbeStateData.glsl"
#include "GIProbeGeometryTypes.glsl"
#define GI_LAYOUT_SET 0
#define GI_LAYOUT_BINDING 4
#include "GIProbeLayoutData.glsl"
layout(set=0,binding=0,std430) readonly buffer QueueInput
{ GIProbeQueueFrame value;uvec4 payload[]; } queueInput;
layout(set=0,binding=1,std430) buffer QueueControls
{ GIProbeQueueControl values[]; } queueControls[GI_MAX_REGION_COUNT];
layout(set=0,binding=2,std430) buffer QueueWorks
{
    uvec4 header,arena,traceCommand,worldCommand,commitCommand;
    uvec4 probeCommand,lightingCommand,prefixCommand;
    GIProbeWorkEntry entries[];
} queueWorks[GI_MAX_REGION_COUNT];
layout(set=0,binding=3,std430) buffer QueueStorage
{ uvec4 cursors[GI_MAX_REGION_COUNT];uint words[]; } queueStorage;
layout(set=0,binding=5,std430) buffer QueueStates
{ GIProbeState values[]; } queueStates[GI_MAX_REGION_COUNT];
layout(set=0,binding=6,std430) buffer QueueIdentities
{ GIProbeGeometryIdentity values[]; } queueIdentities[GI_MAX_REGION_COUNT];
layout(set=0,binding=7,std430) buffer QueueStats
{ uvec4 frame;GIProbeQueueRegionStats regions[GI_MAX_REGION_COUNT]; } queueStats;
struct GIQueueCandidate { GIProbeWorkEntry work;uvec4 cost; };
uvec4 GI_QueueLoad4(uint word)
{return uvec4(queueStorage.words[word],queueStorage.words[word+1u],queueStorage.words[word+2u],queueStorage.words[word+3u]);}
void GI_QueueStore4(uint word,uvec4 value)
{for(uint i=0u;i<4u;++i)queueStorage.words[word+i]=value[i];}
GIQueueCandidate GI_QueueCandidate(uint index)
{
    uint word=queueInput.value.storage.x+index*12u;
    return GIQueueCandidate(GIProbeWorkEntry(GI_QueueLoad4(word),GI_QueueLoad4(word+4u)),GI_QueueLoad4(word+8u));
}
void GI_QueueStoreCandidate(uint index,GIQueueCandidate value)
{
    uint word=queueInput.value.storage.x+index*12u;
    GI_QueueStore4(word,value.work.scheduling);GI_QueueStore4(word+4u,value.work.service);GI_QueueStore4(word+8u,value.cost);
}
uint GI_QueueRegion(uint candidate)
{
    for(uint region=0u;region<queueInput.value.frame.z;++region)
    {
        GIProbeQueueRegion info=queueInput.value.regions[region];
        if(candidate>=info.shape.z && candidate-info.shape.z<info.work.x)return region;
    }
    return GI_INVALID_ADDRESS;
}
