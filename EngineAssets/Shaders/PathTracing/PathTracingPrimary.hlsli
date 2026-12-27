// This is a visibility buffer, never a second material evaluation. Only replace the camera query.
[[vk::binding(57,0)]] Texture2D<uint2> primaryVisibility;
[[vk::binding(59,0)]] StructuredBuffer<uint2> primaryDepths;

bool PTPrimaryHit(uint pixel, float3 origin, float3 direction, out PTHit hit)
{
    hit = (PTHit)0;
    uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
    uint2 id = primaryVisibility.Load(int3(xy,0));
    if (!id.x || any(xy<1u) || any(xy+1u>=frame.extent.xy)) return false;
    [unroll] for (int j=-1;j<=1;++j)
        [unroll] for (int i=-1;i<=1;++i)
            if (any(primaryVisibility.Load(int3(int2(xy)+int2(i,j),0))!=id)) return false;
    float2 layers = asfloat(primaryDepths[pixel]);
    if (!(layers.x>layers.y*1.0002)) return false;
    PTInstanceGPU data = instances[id.x-1];
    if (data.geometry.z & (((1u<<PT_TEXTURE_SHIFT)-1u) & ~PT_NORMAL)) return false;

    float3 a,ab,ac,areaNormal;
    uint3 tri = PTWorldEdges(data,id.y,a,ab,ac,areaNormal);
    float3 e = ab, f = ac;
    float3 q = cross(direction,f), r = cross(origin-a,e);
    float det = dot(e,q);
    if (abs(det) < 1e-5*length(areaNormal) || abs(det)<1e-15) return false;
    float2 uv = float2(dot(origin-a,q),dot(direction,r))/det;
    float t = dot(f,r)/det;
    // Subpixel snapping can change edge ownership. Never shade a candidate outside the actual ray.
    if (!(min(min(uv.x,uv.y),1.0-uv.x-uv.y)>1e-4 && t>1e-4 && t<1e30)) return false;
    float3x3 m = (float3x3)data.objectToWorld;
    float3x3 cofactor = float3x3(cross(m[1],m[2]),cross(m[2],m[0]),cross(m[0],m[1]));
    float d = dot(m[0],cofactor[0]);
    if (!(abs(d)>1e-12)) return false;
    hit.instance = id.x-1;
    hit.primitive = id.y;
    hit.distance = t;
    hit.position = origin+t*direction;
    hit.bary = uv;
#define PT_WORLD_TO_OBJECT (transpose(cofactor)/d)
    uint mesh = data.geometry.x;
    const bool primary = true, terminal = false;
#include "PathTracingTriangle.hlsli"
#undef PT_WORLD_TO_OBJECT
}
