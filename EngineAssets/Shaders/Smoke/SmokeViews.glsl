#ifndef VANS_SMOKE_VIEWS
#define VANS_SMOKE_VIEWS
#include "../Lights/LightCapacity.h"
struct SmokeView
{
    vec4 originRange;
    vec4 forwardTan;
    vec4 rightExtent;
    vec4 up;
    uvec4 tile;
};
#ifdef VANS_SMOKE_BUILD
layout(set=0,binding=0,std430)
#else
layout(set=0,binding=LIGHT_SMOKE_VIEWS_BINDING,std430)
#endif
readonly buffer SmokeViewBuffer
{
    uvec4 counts;
    vec4 camera;
    SmokeView views[LIGHT_SMOKE_MAX_VIEWS];
} smoke;
#endif
