#ifndef VANS_VOLUME_SAMPLING
#define VANS_VOLUME_SAMPLING
#extension GL_EXT_nonuniform_qualifier : require
#include "VolumeBindings.h"

struct VolumeInstance
{
    mat4 toLocal;
    mat4 toWorld;
    vec4 albedoExtinction;
    vec4 emissionPower;
    vec4 optics;
    uvec4 grid;
    uvec4 links;
    vec4 lower;
    vec4 upper;
};
layout(set=0,binding=VOLUME_PARAMS_BINDING,std430) readonly buffer VolumeFrame
{
    uvec4 counts;
    VolumeInstance items[VOLUME_MAX_INSTANCES];
    uint pages[];
} svt;
layout(set=0,binding=VOLUME_POOLS_BINDING) uniform sampler3D volumePools[VOLUME_MAX_POOLS];

#include "VolumeIntersection.glsl"

float VolumeStep(VolumeInstance v,vec3 direction)
{
    float scale=v.links.z==0xffffffffu?4.0:1.0;
    vec3 velocity=(mat3(v.toLocal)*direction)*vec3(v.grid.xyz);
    return scale*v.optics.z/max(length(velocity),1e-6);
}

vec3 VolumeCell(VolumeInstance v,vec3 p)
{
    vec3 extent=vec3(v.grid.xyz);
    return clamp((p+.5)*extent-.5,vec3(0),extent-1.0);
}

vec2 SampleVolumePage(uint pool,uint table,uvec3 grid,vec3 cell)
{
    uvec3 tile=uvec3(cell)/8u;
    uvec3 size=grid/8u;
    uint page=svt.pages[table+(tile.z*size.y+tile.y)*size.x+tile.x];
    // The high half contains one bit per 4^3 child. Test each animation
    // frame independently, and leave the Froxel interval untouched.
    uvec3 child=(uvec3(cell)>>2u)&1u;
    uint bit=child.x+2u*child.y+4u*child.z;
    if ((page&(0x10000u<<bit))==0u) return vec2(0);
    uvec3 dims=uvec3(textureSize(volumePools[nonuniformEXT(pool)],0));
    // Decoded pages contain the physical brick coordinates for this frame.
    uvec3 address=uvec3(page,page>>VOLUME_PAGE_AXIS_BITS,page>>(2u*VOLUME_PAGE_AXIS_BITS));
    uvec3 base=(address&VOLUME_PAGE_AXIS_MASK)*9u;
    vec3 texel=vec3(base)+cell-vec3(tile*8u)+.5;
    return textureLod(volumePools[nonuniformEXT(pool)],texel/vec3(dims),0).rg;
}

vec2 VolumeChannels(VolumeInstance v,vec3 p)
{
    if (any(greaterThan(abs(p),vec3(.5)))) return vec2(0);
    vec2 a,b;
    if (v.links.z==0xffffffffu)
    {
        a=textureLod(volumePools[nonuniformEXT(v.links.x)],p+.5,0).rg;
        if (v.optics.x<=0.0) return a;
        b=textureLod(volumePools[nonuniformEXT(v.links.y)],p+.5,0).rg;
    }
    else
    {
        vec3 cell=VolumeCell(v,p);
        a=SampleVolumePage(v.links.x,v.links.z,v.grid.xyz,cell);
        if (v.optics.x<=0.0) return a;
        b=SampleVolumePage(v.links.y,v.links.w,v.grid.xyz,cell);
    }
    return mix(a,b,v.optics.x);
}

// Test both frames including emissive-only cells and the positive interpolation
// border. Whole empty groups can skip to the first group plane.
float VolumeEmptyDistance(VolumeInstance v,vec3 localPos,vec3 worldRay)
{
    if (v.links.z==0xffffffffu) return 0.0;
    uvec3 n=v.grid.xyz/8u;
    vec3 cell=(localPos+.5)*vec3(v.grid.xyz)-.5;
    uvec3 tile=uvec3(clamp(cell,vec3(0),vec3(v.grid.xyz)-1.0))/8u;
    uint group=n.x*n.y*n.z+((tile.z/2u)*(n.y/4u)+tile.y/4u)*(n.x/4u)+tile.x/4u;
    uint bit=1u<<((tile.z%2u)*16u+(tile.y%4u)*4u+tile.x%4u);
    uint occupancy=svt.pages[v.links.z+group]|svt.pages[v.links.w+group];
    if ((occupancy&bit)!=0u) return 0.0;
    vec3 velocity=mat3(v.toLocal)*worldRay*vec3(v.grid.xyz);
    uvec3 span=occupancy==0u ? uvec3(4,4,2) : uvec3(1);
    vec3 boundary=(vec3(tile/span)+step(vec3(0),velocity))*vec3(span*8u);
    vec3 d=mix(vec3(1e20),(boundary-cell)/velocity,greaterThan(abs(velocity),vec3(1e-8)));
    return max(0.0,min(min(d.x,d.y),d.z));
}

vec3 VolumeEmission(VolumeInstance v,float channel)
{
    return v.emissionPower.rgb*pow(max(0.0,channel),v.emissionPower.w);
}
#endif
