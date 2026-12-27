#include "PathTracingScene.hlsli"

// The centroid is only a proposal. Actual radiance and coverage are evaluated at the sampled point.
float PTPower(uint index, out float3 center)
{
    center = 0;
    if (index >= frame.path.w)
        return PTLuminance(PTSky(PTSkyDirection(index - frame.path.w, 0.5))) * (4.0 * PT_PI / PT_SKY_CELLS);
    if (index < frame.extent.w)
    {
        PTLightGPU light = lights[index];
        center = light.positionType.xyz;
        float power = PTLuminance(light.radianceRange.rgb);
        switch (uint(light.positionType.w))
        {
        case 0: return power;
        case 1: return power * (4.0 * PT_PI);
        case 2: return power * (2.0 * PT_PI) * (1.0 - light.directionOuter.w);
        default:
            // The coarsest mip estimates the average emission for light selection only.
            power = PTLuminance(light.radianceRange.rgb * PTRectEmission(light, 0.5, 32.0));
            return power * (4.0 * PT_PI) * light.rightWidth.w * light.upHeight.w * (light.parameters.y > 0.5 ? 2.0 : 1.0);
        }
    }
    uint emitter = index - frame.extent.w;
    uint instance = emitters[emitter];
    uint primitive = emitter + 1u - instances[instance].geometry.w;
    PTInstanceGPU data = instances[instance];
    float3 p, u, v, a, ab, ac, areaNormal, normal;
    uint3 tri = PTLocalEdges(data.geometry.x, primitive, p, u, v);
    PTTransformEdges(data, p, u, v, a, ab, ac, areaNormal);
    float area = PTTriangleArea(areaNormal, normal);
    center = a + (ab + ac) / 3.0;
#ifdef PT_WITH_REGIR
    // First frame.path.w entries remain the ReGIR centroid/power table.
    // Four float4s per emitter store the local anchor, edges and UVs.
    uint count, stride;
    lightVolumes.GetDimensions(count,stride);
    uint base = frame.path.w + 4*emitter;
    if (base+3<count)
    {
        uint mesh = instances[instance].geometry.x;
        float2 uv0 = PTAttribute(mesh,tri.x,1).xy;
        lightVolumes[base]   = float4(p,uv0.x);
        lightVolumes[base+1] = float4(u,uv0.y);
        lightVolumes[base+2] = float4(v,0);
        lightVolumes[base+3] = float4(PTAttribute(mesh,tri.y,1).xy,PTAttribute(mesh,tri.z,1).xy);
    }
#endif
    float2 uv = PTInterpolate(instances[instance].geometry.x, tri, 1.0 / 3.0, 1).xy;
    return area > 0.0 ? PTLuminance(PTEmission(instance, uv)) * (2.0 * PT_PI * area) : 0.0;
}

// One workgroup scans contiguous ranges. No fixed light count limit, CPU readback or per-frame sort.
groupshared float offsets[256];
[numthreads(256, 1, 1)]
void main(uint lane : SV_GroupIndex)
{
#ifdef PT_WITH_REGIR
    // One 32-bit mask per 2 m XZ cell, packed after all emitter records.
    // The outer cells are unbounded so distant queries remain conservative.
    uint n, stride;
    lightVolumes.GetDimensions(n,stride);
    uint analytic = frame.extent.w, first = frame.sampling.w;
    uint table = frame.path.w + 4u*(frame.path.w-analytic);
    if (analytic > first && analytic <= 32 && table+256u <= n)
    {
        float2 anchor = floor(lights[first].positionType.xz*0.5)*2.0;
        float4 x = (lane&7u)*4u + float4(0,1,2,3);
        uint z = lane>>3;
        float4 left = anchor.x + (x-16.0)*2.0;
        float nearZ = anchor.y + (float(z)-16.0)*2.0;
        uint4 masks = 0;
        [loop] for (uint j=0; j<analytic; ++j)
        {
            float2 c = lights[j].positionType.xz;
            float r = lights[j].radianceRange.w;
            float limit = r*r*1.0001;
            float4 dx = max(0.0, max((left-c.x)*float4(x>0), (c.x-(left+2.0))*float4(x<31)));
            float dz = max(0.0, max(z ? nearZ-c.y : 0.0, z<31 ? c.y-(nearZ+2.0) : 0.0));
            bool keep = j<first || !all(abs(anchor)<=1048576.0) || !all(isfinite(c)) || !isfinite(limit);
            masks |= keep ? (1u<<j) : uint4(dx*dx+dz*dz<=limit)*(1u<<j);
        }
        lightVolumes[table+lane] = asfloat(masks);
    }
#endif
    uint span = (frame.path.z + 255u) / 256u;
    uint start = lane * span, end = min(start + span, frame.path.z);
    float sum = 0.0;
    for (uint i = start; i < end; ++i)
    {
        float3 center;
        float power = PTPower(i,center);
        power = isfinite(power) ? max(0.0,power) : 0.0;
#ifdef PT_WITH_REGIR
        if (i < frame.path.w) lightVolumes[i] = float4(center,power);
#endif
        sum += power;
        lightCdf[i] = sum;
    }
    offsets[lane] = sum;
    AllMemoryBarrierWithGroupSync();
    if (lane == 0)
    {
        float prefix = 0.0;
        for (uint j = 0; j < 256; ++j)
        {
            float value = offsets[j];
            offsets[j] = prefix;
            prefix += value;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint k = start; k < end; ++k) lightCdf[k] += offsets[lane];
}
