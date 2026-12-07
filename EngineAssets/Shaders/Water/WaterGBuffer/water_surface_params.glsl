#ifndef WATER_SURFACE_SET
#define WATER_SURFACE_SET 1
#endif
layout(set = WATER_SURFACE_SET, binding = 0) uniform WaterSurfaceParams
{
    mat4 waterVPMatrix;
    mat4 waterViewMatrix;
    vec4 waterCameraPosition;
    ivec4 geometryParams;
    vec4 geometryScale;
    vec4 spectrumScale;
    vec4 windAndChop;
    ivec4 simulationParams;
    vec4 waveParticleParams0;
    vec4 waveParticleParams1;
    vec4 flowMapWorld;
    vec4 flowMapParams;
    vec4 flowMapFallback;
    vec4 surfaceOptics;
    vec4 scatteringCoeff;
    vec4 absorptionCoeff;
    ivec4 detailNormalFlags;
    vec4 detailNormalGlobal;
    vec4 detailLayerUvMotion[4];
    vec4 detailLayerStrengthFade[4];
    ivec4 detailLayerEnabled;
    vec4 effectiveRoughnessParams;
    vec4 riverRendering;
} params;
