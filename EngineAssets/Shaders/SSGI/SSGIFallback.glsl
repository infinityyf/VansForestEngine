#ifndef SSGI_FALLBACK_GLSL
#define SSGI_FALLBACK_GLSL

// Fixed-world SSGI uses separate directional programs. Clipmap regions may still be sparse.
#define GI_LAYOUT_CLIPMAP
#include "../GI/GIProbeLayoutData.glsl"
GIProbeState SSGI_LoadProbeState(uint regionIndex, uint address)
{
    if(address==GI_INVALID_ADDRESS)return GIProbeState(vec4(0),vec4(0),uvec4(0));
    return probeStateBuffers[nonuniformEXT(regionIndex)].states[address];
}

#define GI_LOAD_PROBE_STATE_AT_ADDRESS(regionIndex, probeLinearIndex) \
    SSGI_LoadProbeState(regionIndex, probeLinearIndex)
#include "../GIReceiverBias/GIReceiverBiasCommon.glsl"
#include "../GI/GIReceiverVisibilityRead.glsl"
#include "../GI/GIProbeCommon.glsl"

vec4 SSGI_SampleRegion(uint regionIndex, vec3 worldPosition, GIReceiverNormals normal, float normalBiasScale)
{
    GIRegionParams region = regions[regionIndex];
    GIProbeLighting value = GI_SampleProbeIrradianceAtlas(regionIndex, ivec3(region.gridDimensionsAndPriority.xyz),
        irradianceAtlas[nonuniformEXT(regionIndex)], visibilityAtlas[nonuniformEXT(regionIndex)],
        worldPosition, normal, region.volumeMin.xyz, region.volumeSizeAndBias.xyz,
        region.volumeSizeAndBias.w * normalBiasScale, 1.0);
    receiverLightingCorrection = value.visibilityCorrection;
    return vec4(value.irradiance, value.published);
}
#define GI_SAMPLE_REGION SSGI_SampleRegion
#define GI_SAMPLE_SKY(N) SampleSkyDiffuseCube(inputSkyDiffuse, N)
#include "../GI/GIRegionBlend.glsl"
#undef GI_SAMPLE_REGION
#undef GI_SAMPLE_SKY

// Cache 与全分辨率 miss 共用相同的 E/pi 查询；几何偏移和材质积分方向独立传递。
// 这里保留现有薄叶正背面混合，方向辐亮度与屏幕条件采样的限制另行处理。
vec3 SSGI_EvaluateFallback(vec3 worldPosition, GIReceiverNormals normals, float vegetationTranslucency)
{
    vec3 front = GI_BlendRegionLighting(worldPosition, normals, 1.0);
    if (vegetationTranslucency <= 0.001) return front;
    vec3 previousFront = front - receiverLightingCorrection;
    vec3 back = GI_BlendRegionLighting(worldPosition,
        GIReceiverNormals(-normals.geometric, -normals.shading), 1.0);
    vec3 previousBack = back - receiverLightingCorrection;
    float blend = clamp(vegetationTranslucency * 0.7, 0.0, 0.7);
    vec3 current = mix(front, max(front, back), blend);
    receiverLightingCorrection = current - mix(previousFront, max(previousFront, previousBack), blend);
    return current;
}

#endif
