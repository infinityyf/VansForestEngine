#ifndef VANS_REFLECTION_CAPTURE_SUN_GLSL
#define VANS_REFLECTION_CAPTURE_SUN_GLSL

layout(set = REFLECTION_CAPTURE_SET, binding = 1) uniform sampler2DArrayShadow captureSunDepth;
layout(std140, set = REFLECTION_CAPTURE_SET, binding = 2) uniform CaptureSun
{
    mat4 views[2];
    vec4 sampling[2];
    vec4 directionIntensity;
    vec4 color;
} captureSun;

vec2 SampleCaptureSunLayer(int layer, vec3 position, vec3 geometricNormal)
{
    vec4 sampling = captureSun.sampling[layer];
    if (sampling.z == 0.0) return vec2(1.0, 0.0);
    vec3 p = position + geometricNormal * (sampling.x * 0.5);
    vec3 ndc = (captureSun.views[layer] * vec4(p, 1.0)).xyz;
    vec2 uv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    vec2 resolution = vec2(textureSize(captureSunDepth, 0).xy);
    vec2 edge = min(uv, vec2(1.0) - uv) * resolution;
    float edgeTexels = min(edge.x, edge.y);
    if (edgeTexels <= 2.0 || ndc.z <= 0.0 || ndc.z >= 1.0)
        return vec2(1.0, 0.0);
    float reference = ndc.z - sampling.x * sampling.y * 0.25;
    float visibility = 0.0;
    for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 2; ++x)
        visibility += texture(captureSunDepth,
            vec4(uv + (vec2(x, y) - 0.5) * 1.5 / resolution, float(layer), reference));
    return vec2(visibility * 0.25, smoothstep(2.0, 8.0, edgeTexels));
}

float DirectionalShadow(vec3 position, vec3 normal)
{
    vec3 geometric = normalize(normal);
    if (dot(geometric, captureSun.directionIntensity.xyz) < 0.0) geometric = -geometric;
    vec2 nearSample = SampleCaptureSunLayer(0, position, geometric);
    if (nearSample.y >= 1.0) return nearSample.x;
    vec2 farSample = SampleCaptureSunLayer(1, position, geometric);
    return mix(farSample.x, nearSample.x, nearSample.y);
}

#endif
