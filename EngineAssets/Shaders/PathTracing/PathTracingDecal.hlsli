[[vk::binding(18, 0)]] StructuredBuffer<PTDecalPage> decalPages;

// Project only at surface hits. A decal volume is never an occluder or an emitter.
void PTApplyDecals(inout PTHit hit, inout PTMaterial m, float3 direction)
{
    PTInstanceGPU data = instances[hit.instance];
    if (data.geometry.z & (PT_GLASS | PT_HAIR | PT_UNLIT)) return;
    bool vegetation = (data.geometry.z & (PT_TREE | PT_GRASS)) != 0u;
    uint receiver = vegetation || (data.geometry.z & PT_CLOTH) ? 0u : data.geometry.y >> 16u;
    float3 normal = hit.normal;
    for (uint page = 0u; page < frame.sequence.w; ++page)
    {
        float3 cell = (hit.position - decalPages[page].origin.xyz) * decalPages[page].scale.xyz;
        if (any(cell < 0.0) || any(cell > PT_DECAL_BINS)) continue;
        uint3 bin = min(uint3(cell), uint(PT_DECAL_BINS - 1));
        uint bits = decalPages[page].mask[bin.x].x & decalPages[page].mask[bin.y].y & decalPages[page].mask[bin.z].z;
        while (bits)
        {
            PTDecalGPU d = decalPages[page].layers[firstbitlow(bits)];
            bits &= bits - 1u;
            if (d.tangent.w > 0.0 && d.tangent.w != float(receiver)) continue;
            if (d.normal.w >= 0.0 && dot(hit.normal, d.normal.xyz) < d.normal.w) continue;
            float4 p = float4(hit.position, 1.0);
            float3 q = float3(dot(d.rows[0], p), dot(d.rows[1], p), dot(d.rows[2], p));
            if (any(abs(q) > 1.0)) continue;
            float2 uv = q.xz * 0.5 + 0.5;
            uint base = d.binding.y;
            PTCustom c = customMaterials[d.binding.x];
            float3 strength = saturate(PTTexture(base + 3u, uv).rgb * c.values[0].a * c.values[1].yzw);
            float4 color = PTTexture(base, uv);
            m.baseColor = lerp(m.baseColor, saturate(c.values[0].rgb * color.rgb), strength.x * color.a);
            if (vegetation) continue;
            float4 n = PTTexture(base + 1u, uv), r = PTTexture(base + 2u, uv);
            float3 t = d.tangent.xyz, z = d.normal.xyz;
            float3 v = n.xyz * 2.0 - 1.0;
            v = t * v.x + cross(z, t) * v.y + z * v.z;
            normal = lerp(normal, dot(v,v) > 1e-8 ? normalize(v) : z, strength.y * n.a);
            m.roughness = lerp(m.roughness, saturate(c.values[1].x * r.r), strength.z * r.a);
        }
    }
    // Match the modifier pass: project against the original normal and normalize only after blending.
    if (any(normal != hit.normal) && dot(normal, hit.geometricNormal) > 0.0 && dot(normal, direction) < -1e-5)
        hit.normal = normalize(normal);
}
