#include "../GI/GIRegionCapacity.h"
#define VANS_SURFACE_COOKIES

// TileLight：先引入 CameraData（提供 ScreenParams），再定义 TILE_LIGHT，再引入 TileLightData
#include "../Common/CameraData.glsl"
#include "../SSGI/SSGISurface.glsl"
#define AMBIENT_SKY_CACHE_ENABLED
#include "../BRDF/AmbientSkyTransmittance.glsl"
#define TILE_LIGHT
#define SCREEN_SPACE_PUNCTUAL_SHADOW
#include "../Common/TileLightData.glsl"

#include "../Lights/LightsData.glsl"
#include "../BRDF/BRDFData.glsl"
#include "../Decal/DecalResponse.glsl"

layout(set = 1, binding = 0) uniform sampler2D normalInput;
layout(set = 1, binding = 1) uniform sampler2D gbufferInput0;
layout(set = 1, binding = 2) uniform sampler2D gbufferInput1;
layout(set = 1, binding = 3) uniform sampler2D gbufferInput2;
layout(set = 1, binding = 30) uniform sampler2D decalColorInput;
layout(set = 1, binding = 31) uniform sampler2D decalNormalInput;
layout(set = 1, binding = 32) uniform sampler2D decalRoughnessInput;
layout(set = 1, binding = 39) uniform sampler2D treeLocalVisibilityInput;
layout(set = 0, binding = 50) uniform sampler2D globalPBRTextures[];

void ApplySurfaceDecals(vec2 uv, int materialID, inout vec3 albedo, inout vec3 normal,
    inout float roughness, inout float ao)
{
#if !defined(VANS_NO_DECALS)
    vec4 roughnessModifier=texture(decalRoughnessInput, uv);
    ApplyDecalModifiers(materialID, texture(decalColorInput, uv), texture(decalNormalInput, uv),
        roughnessModifier, albedo, normal, roughness);
    // G 已按 A 预乘；B 是 AO 覆盖率，未使用 AO 的贴花保持原值。
    ao=clamp(ao*(1.0-roughnessModifier.b)+roughnessModifier.g,0.0,1.0);
#endif
}

layout(set = 1, binding = 5, rg16f ) uniform readonly image2D gtao;
#ifndef VANS_NO_SSGI
layout(set = 1, binding = 6) uniform sampler2D ssgi;
#endif
#ifndef VANS_NO_SSR
layout(set = 1, binding = 7, rgba32f) readonly uniform image2D ssr;
#endif
layout(set = 1, binding = 9) uniform sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT];
layout( set = 1, binding = 14 ) uniform sampler2D screenSpaceShadow;
#include "../GI/GIConsumerParameters.glsl"
layout(set = 1, binding = 19) uniform giProbeInfo
{
    GI_CONSUMER_PARAMETER_FIELDS
};
layout(set = 1, binding = 20) uniform sampler2DArray giVisibilityAtlas[GI_MAX_REGION_COUNT];
layout(set = 1, binding = 21) uniform sampler2DArray giIrradianceAtlas[GI_MAX_REGION_COUNT];
#include "../GI/GIProbeStateData.glsl"
layout(set = 1, binding = 22, std430) readonly buffer DeferredGIProbeStateBuffer
{
    GIProbeState states[];
} giProbeStates[GI_MAX_REGION_COUNT];
#define GI_LAYOUT_SET 1
#define GI_LAYOUT_BINDING 33
#include "../GI/GIProbeLayoutData.glsl"
GIProbeState LoadDeferredGIProbeState(uint regionIndex, uint address)
{
    if(address==GI_INVALID_ADDRESS)return GIProbeState(vec4(0),vec4(0),uvec4(0));
    return giProbeStates[nonuniformEXT(regionIndex)].states[address];
}
#define GI_LOAD_PROBE_STATE_AT_ADDRESS(regionIndex, probeLinearIndex) LoadDeferredGIProbeState(regionIndex, probeLinearIndex)
// 仅探针显示读取正面接收记录，背面 GI 始终按距离矩判断可见性。
#ifdef GI_RECEIVER_BINDING
#include "../GI/GIReceiverVisibilityRead.glsl"
#endif
#include "../GI/GIProbeCommon.glsl"

layout(location = 0) out vec4 outColor;
#ifndef VANS_NO_SSGI
layout(location = 1) out vec4 outDiffuseExitantRadiance;
#endif

vec4 SampleDeferredProbeIrradianceForRegion(uint regionIndex, vec3 worldPos, GIReceiverNormals normal, float normalBiasScale)
{
    GIRegionParams region = regions[regionIndex];
    GIProbeLighting value = GI_SampleProbeIrradianceAtlasVisible(regionIndex, ivec3(region.gridDimensionsAndPriority.xyz),
        giIrradianceAtlas[nonuniformEXT(regionIndex)], giVisibilityAtlas[nonuniformEXT(regionIndex)],
        worldPos, normal, region.volumeMin.xyz, region.volumeSizeAndBias.xyz,
        region.volumeSizeAndBias.w * normalBiasScale, 0.0);
    return vec4(value.irradiance, value.published);
}

#define GI_SAMPLE_REGION SampleDeferredProbeIrradianceForRegion
#define GI_SAMPLE_SKY(N) SampleSkyDiffuseCube(PreConvDiffuseEnvironment, N)
#include "../GI/GIRegionBlend.glsl"
#undef GI_SAMPLE_REGION
#undef GI_SAMPLE_SKY

vec3 ComputeDeferredGINormal(vec3 worldPos, vec3 shadingNormal)
{
    vec3 fallback = dot(shadingNormal, shadingNormal) > 1e-6
        ? normalize(shadingNormal)
        : vec3(0.0, 1.0, 0.0);
    vec3 dx = dFdx(worldPos);
    vec3 dy = dFdy(worldPos);
    return SSGI_NormalFromDerivatives(dx, dy, fallback);
}
