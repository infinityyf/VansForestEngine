#include "../Lights/LightCookie.glsl"
#include "../Lights/PunctualShadowFace.glsl"

#define IES_PROFILE_SET REFLECTION_CAPTURE_SET
#define IES_PROFILE_BINDING 10
#include "../Lights/IESProfile.glsl"

struct CapturePunctualLight
{
    vec4 positionRadius;
    vec4 colorIntensity;
    vec4 directionInnerCos;
    vec4 outerCosIesScaleBias;
    ivec4 indices; // Cookie slot, IES index, first view, number of views
};

struct CapturePunctualView
{
    mat4 worldToShadow;
    vec4 tileAndScale; // pixel origin, texel size per metre of depth, source radius
};

layout(set = REFLECTION_CAPTURE_SET, binding = 8) uniform sampler2DShadow capturePunctualDepth;
layout(std430, set = REFLECTION_CAPTURE_SET, binding = 9) readonly buffer CapturePunctual
{
    ivec4 info; // number of lights, tile side, atlas side
    CapturePunctualLight lights[LIGHT_MAX_POINT_COUNT + LIGHT_MAX_SPOT_COUNT];
    CapturePunctualView views[];
} capturePunctual;

float SampleCapturePunctualShadow(CapturePunctualLight light, vec3 position, vec3 geometricNormal, vec3 L)
{
    if (light.indices.w == 0) return 1.0;
    vec3 fromLight = position - light.positionRadius.xyz;
    int face = light.indices.w == 6 ? GetCubemapFaceIndex(fromLight) : 0;
    CapturePunctualView view = capturePunctual.views[light.indices.z + face];
    vec4 clip = view.worldToShadow * vec4(position, 1.0);
    float worldTexel = clip.w * view.tileAndScale.z;
    vec3 biasNormal = dot(geometricNormal, L) < 0.0 ? -geometricNormal : geometricNormal;
    vec3 offset = biasNormal * light.outerCosIesScaleBias.z * 0.5;
    clip = view.worldToShadow * vec4(position + offset * worldTexel, 1.0);
    if (clip.w <= 1e-6) return 1.0;
    vec3 ndc = clip.xyz / clip.w;
    if (ndc.z <= 0.0 || ndc.z >= 1.0) return 1.0;

    vec4 depthClip = clip + view.worldToShadow *
        vec4(L * (worldTexel * light.outerCosIesScaleBias.w * 0.25), 0.0);
    float reference = depthClip.z / max(depthClip.w, 1e-6);
    float side = float(capturePunctual.info.y);
    float atlas = float(capturePunctual.info.z);
    vec2 base = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * side;
    float kernel = clamp(view.tileAndScale.w / max(worldTexel, 1e-6), 1.0, 3.0);
    float visibility = 0.0;
    for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 2; ++x)
    {
        vec2 local = clamp(base + (vec2(x, y) - 0.5) * kernel, vec2(1.5), vec2(side - 1.5));
        visibility += texture(capturePunctualDepth, vec3((view.tileAndScale.xy + local) / atlas, reference));
    }
    return visibility * 0.25;
}

vec3 CapturePunctualRadiance(int index, vec3 position, vec3 normal, vec3 geometricNormal,
    float footprint, bool twoSided, out vec3 L)
{
    CapturePunctualLight light = capturePunctual.lights[index];
    vec3 toLight = light.positionRadius.xyz - position;
    float distance = length(toLight);
    L = toLight / max(distance, 1e-6);
    if (distance >= light.positionRadius.w || distance <= 1e-6 || (!twoSided && dot(normal, L) <= 0.0))
        return vec3(0.0);

    float falloff = 1.0 - distance / light.positionRadius.w;
    float attenuation = falloff * falloff;
    bool spot = light.indices.x >= LIGHT_COOKIE_SPOT_OFFSET;
    vec3 nadir = vec3(0.0, -1.0, 0.0);
    if (spot)
    {
        nadir = light.directionInnerCos.xyz;
        float outer = light.outerCosIesScaleBias.x;
        float angle = dot(nadir, L);
        if (angle < outer) return vec3(0.0);
        attenuation *= clamp((angle - outer) / max(light.directionInnerCos.w - outer, 1e-6), 0.0, 1.0);
    }
    if (light.indices.y >= 0)
        attenuation *= SampleIESProfile(light.indices.y, L, nadir) * light.outerCosIesScaleBias.y;
    attenuation *= SampleLightCookie(light.indices.x, position, footprint);
    attenuation *= SampleCapturePunctualShadow(light, position, geometricNormal, L);
    return light.colorIntensity.rgb * (light.colorIntensity.w * attenuation);
}
