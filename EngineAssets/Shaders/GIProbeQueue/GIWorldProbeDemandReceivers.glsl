#ifndef GI_WORLD_PROBE_DEMAND_RECEIVERS_GLSL
#define GI_WORLD_PROBE_DEMAND_RECEIVERS_GLSL

#include "../SSGI/SSGIDirectionalGeometry.glsl"
layout(set=0,binding=9) uniform sampler2D currentPosition;
layout(set=0,binding=10) uniform sampler2D currentNormal;
layout(set=0,binding=11) uniform sampler2D currentMaterial;
layout(push_constant) uniform VisibleDemandParameters
{
    vec4 receiverView; // x: consumer FarPlane; y: ReceiverPrepare enabled; z: sparse demand recorded.
} visibleDemand;

bool IsReceiverPrepareAnchor(ivec2 pixel,ivec2 size)
{
    // ReceiverPrepare dispatches ceil(fullSize/4) and clamps coord*4+2.
    ivec2 last=min(((size-1)/4)*4+2,size-1);
    return (pixel.x%4==2 || pixel.x==last.x) && (pixel.y%4==2 || pixel.y==last.y);
}

bool IsOriginalCentre(ivec2 pixel)
{
    return pixel.x%8==4 && pixel.y%8==4;
}

#endif
