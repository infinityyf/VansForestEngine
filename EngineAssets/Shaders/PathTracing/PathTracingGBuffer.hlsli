// Input is the material attachment from this PT frame, not the deferred color.
[[vk::binding(57,0)]] Texture2D<float4> ptVisibility;
[[vk::binding(58,0)]] Texture2D<float4> ptPosition;

bool PTGBufferId(uint2 pixelXY, out uint2 id)
{
    float4 record = ptVisibility.Load(int3(pixelXY,0));
    id = 0;
    if (!(record.x<=-1024 && record.x>=-2047 && all(record.yzw>=0) && all(record.yzw<=2047))) return false;
    if (any(record!=floor(record))) return false;
    uint4 code = uint4(-1024-record.x,record.yzw);
    id = uint2(code.x*2048+code.y,code.z*2048+code.w);
    return id.x<frame.extent.z;
}

bool PTGBufferHit(uint pixel,float3 origin,float3 direction,out PTHit hit)
{
    hit = (PTHit)0;
    uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
    uint2 id;
    if (!PTGBufferId(xy,id)) return false;
    float4 pos = ptPosition.Load(int3(xy,0));
    if (!(pos.w>0.0)) return false;
    float t = dot(pos.xyz-origin,direction);
    if (!(t>0 && t<1e25)) return false;
    hit.instance = id.x;
    hit.primitive = id.y;
    // Preserve PTTrace's full interval and hardware tie-breaking. A shorter ray
    // changed coincident primitive ownership on the workshop models. A candidate
    // that needs an alpha draw, procedural intersection, or a different triangle
    // leaves the original trace and its RNG untouched.
    RayQuery<RAY_FLAG_NONE> test;
    RayDesc prefix;
    prefix.Origin=origin; prefix.Direction=direction; prefix.TMin=0;
    prefix.TMax=1e30;
    test.TraceRayInline(scene,RAY_FLAG_NONE,0xffu,prefix);
    if (test.Proceed()) return false;
    if (test.CommittedStatus()!=COMMITTED_TRIANGLE_HIT ||
        test.CommittedInstanceIndex()!=id.x || test.CommittedPrimitiveIndex()!=id.y) return false;
    PTInstanceGPU data = instances[id.x];
    uint mesh = data.geometry.x;
    float3 a,ab,ac,areaNormal;
    uint3 tri = PTWorldEdges(data,id.y,a,ab,ac,areaNormal);
    hit.distance=test.CommittedRayT();
    if (abs(hit.distance-t)>max(.001,t*.0005)) return false;
    hit.bary=test.CommittedTriangleBarycentrics();
#define PT_WORLD_TO_OBJECT (float3x3)test.CommittedWorldToObject3x4()
    hit.position=origin+hit.distance*direction;
    const bool primary=true, terminal=false;
#include "PathTracingTriangle.hlsli"
#undef PT_WORLD_TO_OBJECT
}
