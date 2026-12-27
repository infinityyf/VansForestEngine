#define PT_SHARC_RESOLVE
#include "PathTracingSHaRC.hlsli"
struct ResolveStep { uint frameIndex, clear; };
[[vk::push_constant]] ConstantBuffer<ResolveStep> step;
[numthreads(256,1,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    if (i>=cacheFrame.counts.x) return;
    if (i<4) cacheStats[i] = 0;
    if (step.clear)
    {
        cacheKeys[i] = 0;
        cacheSums[i] = (SharcAccumulationData)0;
        cacheValues[i] = (SharcPackedData)0;
        return;
    }
    SharcResolveParameters r = (SharcResolveParameters)0;
    r.accumulationFrameNum = cacheFrame.counts.z;
    r.staleFrameNumMax = cacheFrame.counts.w;
    r.frameIndex = step.frameIndex;
    SharcResolveEntry(i,PTCacheParameters(),r);
}
