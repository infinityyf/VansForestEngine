#ifndef VANS_WORLD_SHADOW_SAMPLING_GLSL
#define VANS_WORLD_SHADOW_SAMPLING_GLSL

#ifndef VANS_WORLD_SHADOW_SET
#define VANS_WORLD_SHADOW_SET 0
#define VANS_WORLD_SHADOW_DEPTH LIGHT_WORLD_SHADOW_DEPTH_BINDING
#define VANS_WORLD_SHADOW_VIEW LIGHT_WORLD_SHADOW_VIEW_BINDING
#endif

layout(set = VANS_WORLD_SHADOW_SET, binding = VANS_WORLD_SHADOW_DEPTH) uniform sampler2DArrayShadow worldShadowDepth;
layout(std140, set = VANS_WORLD_SHADOW_SET, binding = VANS_WORLD_SHADOW_VIEW) uniform WorldShadowView
{
    mat4 viewProjection;
    vec4 lightDirection;
    vec4 sampling;
    uvec4 state;
} worldShadow;

float SampleWorldShadow(vec3 positionWS, vec3 normalWS)
{
    if (worldShadow.state.x == 0u)
        return 1.0;

    float texelWorld = worldShadow.sampling.x;
    vec4 clip = worldShadow.viewProjection * vec4(positionWS + normalWS * texelWorld * 0.5, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    float texel = 1.0 / float(worldShadow.state.z);
    vec2 margin = vec2(2.0 * texel);
    if (any(lessThanEqual(uv, margin)) || any(greaterThanEqual(uv, 1.0 - margin)) || ndc.z <= 0.0 || ndc.z >= 1.0)
        return 1.0;

    float depth = ndc.z - texelWorld * 0.25 * worldShadow.sampling.y;
    float visibility = 0.0;
#ifdef VANS_GLASS_FIXED_LIGHTING_MIP
#define VANS_WORLD_SHADOW_COMPARE(p) textureGrad(worldShadowDepth, p, vec2(0.0), vec2(0.0))
#else
#define VANS_WORLD_SHADOW_COMPARE(p) texture(worldShadowDepth, p)
#endif
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x)
            visibility += VANS_WORLD_SHADOW_COMPARE(vec4(uv + (vec2(x, y) - 0.5) * 1.5 * texel,
                float(worldShadow.state.y), depth));
#undef VANS_WORLD_SHADOW_COMPARE
    return visibility * 0.25;
}

float BlendCascadeWithWorldShadow(float cascadeVisibility, vec3 positionWS, vec3 normalWS, float viewDepth, float lastSplit)
{
    float weight = smoothstep(lastSplit - max(lastSplit * 0.08, 8.0), lastSplit, viewDepth);
    if (weight <= 0.0)
        return cascadeVisibility;
    return mix(cascadeVisibility, SampleWorldShadow(positionWS, normalWS), weight);
}

#endif
