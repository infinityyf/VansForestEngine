#ifndef GI_PROBE_QUEUE_TYPES_GLSL
#define GI_PROBE_QUEUE_TYPES_GLSL
#include "GIRegionCapacity.h"
struct GIProbeQueueControl { uvec4 service,requests,demand; };
struct GIProbeQueueRegion { uvec4 work,shape;vec4 minimum,spacing;uvec4 dimensions; };
struct GIProbeQueueFrame
{
    uvec4 frame,limits,worldLimits,storage;
    mat4 viewProjection;
    vec4 viewPosition; // xyz: camera; w: finest active spacing from the input packer
    vec4 supportViewGuard; // xy: abs current-frame NDC jitter; zw: reserved zero
    uvec4 events;
    GIProbeQueueRegion regions[GI_MAX_REGION_COUNT];
};
struct GIProbeQueueRegionStats { uvec4 jobs,rays,lighting,demand,reservations,failures,fixedWorld,residency,pressure,transport,support; };
const uint GI_QUEUE_HARDWARE=1u,GI_QUEUE_WORLD=2u,GI_QUEUE_SPARSE=4u;
const uint GI_QUEUE_FIXED_WORLD=8u;
const uint GI_QUEUE_WORLD_RESIDENCY_REFRESH=16u;
const uint GI_QUEUE_VISIBLE=256u,GI_QUEUE_COLD=512u,GI_QUEUE_UPGRADE=1024u,GI_QUEUE_RELIGHT=2048u;
const uint GI_QUEUE_GROUP_SIZE=128u,GI_QUEUE_BUCKETS=256u;
#endif
