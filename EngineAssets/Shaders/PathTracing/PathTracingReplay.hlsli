// ReSTIR PT with full random replay. The mapping is the identity in primary
// sample space (J=1). Never reuse a world-space radiance or visibility result.
[[vk::binding(45,0)]] StructuredBuffer<uint3> previousPaths;
[[vk::binding(46,0)]] RWStructuredBuffer<uint3> currentPaths;

struct PTReplayState
{
    uint3 old; // continuation RNG state, float W, M
    uint seed;
    float choice;
    float3 fresh, fraction, direct, freshDirect;
    float distance;
    bool again;
};
static PTReplayState replay = (PTReplayState)0;

void PTReplayStart(uint pixel, PTDIPixel surface, float4 previous, uint seed)
{
    replay.seed = seed;
    uint2 at;
    if (!di[0].counts.z || !di[0].previousCamera.w || !PTDIReproject(previous,at)) return;

    // One source per path. Interleave temporal and spatial samples from the
    // complete previous bank, so no invocation reads a neighbor still being written.
    uint rng = pixel*277803737u + (frame.sequence.x+stepDI.ordinal)*747796405u + frame.sampling.z + 0x6a09e667u;
    replay.choice = PTRandom(rng);
    if (di[0].counts.y && PTRandom(rng)<.5)
    {
        float angle = PTRandom(rng)*2*PT_PI;
        float radius = di[0].thresholds.z*sqrt(PTRandom(rng));
        int2 other = int2(at)+int2(round(float2(cos(angle),sin(angle))*radius));
        if (any(other<0) || any(other>=int2(frame.extent.xy))) return;
        at = uint2(other);
    }
    uint index = at.x + at.y*frame.extent.x;
    if (!PTDICompatible(surface,previousDI[index],di[0].previousCamera.xyz)) return;
    replay.old = previousPaths[index];
    replay.old.z = min(replay.old.z,di[0].counts.z);
}

// The positive floor preserves support when a black path moves into light.
// Bound the proxy, never the path contribution, to limit sensitivity to highlights.
float PTReplayTarget(float3 value)
{
    float y = PTLuminance(value);
    return .125 + y/(1+y);
}

bool PTReplayEnd(uint pixel, PTDIPixel surface, float3 emission, inout float3 result,
    inout float3 fraction, inout float distance, inout float3 primary, inout float3 diffuseDirect)
{
    bool publish = stepDI.ordinal+1 == frame.sampling.x;
    if (!replay.again)
    {
        currentDI[pixel] = surface;
        if (!replay.old.z)
        {
            if (publish) currentPaths[pixel] = uint3(replay.seed,asuint(1.f),(surface.tag>>24) ? 1u : 0u);
            return false;
        }
        replay.freshDirect = replay.direct;
        replay.fresh = max(0,result-emission-replay.direct);
        replay.fraction = fraction;
        replay.distance = distance;
        replay.direct = 0;
        replay.again = true;
        return true;
    }

    // Two-stream RIS: the fresh proposal has unit density in random space.
    float3 shifted = max(0,result-emission-replay.direct);
    float a = PTReplayTarget(replay.fresh), b = PTReplayTarget(shifted);
    float historyWeight = asfloat(replay.old.y)*replay.old.z;
    float sum = a + b*historyWeight;
    bool fresh = replay.choice*sum < a;
    uint m = 1+replay.old.z;
    float weight = sum/(m*(fresh ? a : b));
    if (publish) currentPaths[pixel] = uint3(fresh ? replay.seed : replay.old.x,asuint(weight),m);
    if (fresh) distance = replay.distance;
    // Keep the original BSDF hit of the sky or an emitter paired with the fresh
    // primary NEE estimator. No contribution from the replayed direct hit.
    primary = emission + replay.freshDirect;
    // Marginalize the final reservoir choice for shading. Only the sampled
    // path is stored, but both RGB estimates and their diffuse shares are known.
    float3 indirect = (replay.fresh + shifted*historyWeight)/m;
    float3 diffuse = (replay.fresh*replay.fraction + shifted*fraction*historyWeight)/m;
    diffuseDirect = replay.freshDirect*replay.fraction;
    fraction = diffuse/max(indirect,1e-20);
    result = primary + indirect;
    replay.again = false;
    return false;
}
