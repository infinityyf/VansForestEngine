#ifndef VANS_SHADOW_RECEIVER_SURFACE_GLSL
#define VANS_SHADOW_RECEIVER_SURFACE_GLSL

// 8×8 工作组共享一圈位置邻域；所有 invocation 必须先经过 barrier。
shared vec4 shadowSurfacePositions[100];

void LoadShadowSurfacePositions(ivec2 size)
{
    ivec2 origin = ivec2(gl_WorkGroupID.xy) * 8 - 1;
    for (uint i = gl_LocalInvocationIndex; i < 100u; i += 64u)
    {
        ivec2 offset = ivec2(int(i % 10u), int(i / 10u));
        shadowSurfacePositions[i] = texelFetch(gbuffer2Input,
            clamp(origin + offset, ivec2(0), size - 1), 0);
    }
    barrier();
}

vec3 ShadowSurfaceDerivative(vec4 center, vec4 negative, vec4 positive)
{
    vec3 a = center.xyz - negative.xyz;
    vec3 b = positive.xyz - center.xyz;
    float la = dot(a, a), lb = dot(b, b);
    bool va = negative.w > 0.0 && la > 1e-20;
    bool vb = positive.w > 0.0 && lb > 1e-20;
    return va && (!vb || la < lb) ? a : (vb ? b : vec3(0.0));
}

vec3 ShadowGeometricNormal(vec4 center, vec3 fallback, out float footprint)
{
    int i = int(gl_LocalInvocationID.y + 1u) * 10 + int(gl_LocalInvocationID.x + 1u);
    vec3 dx = ShadowSurfaceDerivative(center, shadowSurfacePositions[i - 1], shadowSurfacePositions[i + 1]);
    vec3 dy = ShadowSurfaceDerivative(center, shadowSurfacePositions[i - 10], shadowSurfacePositions[i + 10]);
    float lx = dot(dx, dx), ly = dot(dy, dy);
    footprint = 0.0;
    if (lx <= 1e-20 || ly <= 1e-20) return fallback;
    footprint = sqrt(min(lx, ly));
    vec3 n = cross(dx * inversesqrt(lx), dy * inversesqrt(ly));
    float area = dot(n, n);
    if (area <= 1e-6) return fallback;
    n *= inversesqrt(area);
    return dot(n, fallback) < 0.0 ? -n : n;
}

#endif
