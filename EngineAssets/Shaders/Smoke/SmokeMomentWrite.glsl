#include "SmokeViews.glsl"
layout(local_size_x=8, local_size_y=8) in;
layout(set=SMOKE_WRITE_SET,binding=1,rgba32f) uniform image2DArray atlas;
layout(push_constant) uniform Batch
{
    uvec4 source;
    vec4 optics;
} batch;

struct SmokeRay
{
    vec3 origin;
    vec3 direction;
    SmokeView view;
    vec4 moments;
    float total;
};

// 一个工作组只覆盖一张灯光视图。所有视图的边长和原点对齐到 8。
bool BeginSmokeRay(out SmokeRay r)
{
    uvec2 pixel=gl_GlobalInvocationID.xy;
    uint width=uint(imageSize(atlas).x);
    uint index=0u;
    if (pixel.y<width)
    {
        if (smoke.counts.x==0u) return false;
    }
    else
    {
        if (smoke.counts.w<=smoke.counts.x) return false;
        uint size=smoke.views[smoke.counts.x].tile.z;
        index=smoke.counts.x+(pixel.y-width)/size*(width/size)+pixel.x/size;
        if (index>=smoke.counts.w) return false;
    }
    SmokeView view=smoke.views[index];
    float resolution=float(view.tile.z);
    vec2 ndc=(vec2(pixel-view.tile.xy)+0.5)*(2.0/resolution)-1.0;
    vec3 plane=view.rightExtent.xyz*ndc.x+view.up.xyz*ndc.y;
    vec3 origin=view.originRange.xyz+view.rightExtent.w*plane;
    vec3 ray=normalize(view.forwardTan.xyz+view.forwardTan.w*plane);
    vec4 moments=vec4(0);
    float total=0.0;
    if (batch.source.w==0u)
    {
        total=imageLoad(atlas,ivec3(pixel,0)).x;
        moments=imageLoad(atlas,ivec3(pixel,1));
    }
    r=SmokeRay(origin,ray,view,moments,total);
    return true;
}

void AddOpticalDepth(inout SmokeRay r, float distance, float tau)
{
    float z=2.0*distance/r.view.originRange.w-1.0;
    r.total+=tau;
    r.moments+=tau*vec4(z,z*z,z*z*z,z*z*z*z);
}

void EndSmokeRay(SmokeRay r)
{
    uvec2 pixel=gl_GlobalInvocationID.xy;
    imageStore(atlas,ivec3(pixel,0),vec4(r.total,0,0,0));
    imageStore(atlas,ivec3(pixel,1),r.moments);
}
