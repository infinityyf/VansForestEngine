#ifndef WATER_SSR_PARAMETERS_GLSL
#define WATER_SSR_PARAMETERS_GLSL
#if !defined(WATER_SSR_PARAMS_SET) || !defined(WATER_SSR_PARAMS_BINDING) || !defined(WATER_SSR_PARAMS_INSTANCE)
#error "Define Water SSR parameter set, binding and instance"
#endif
layout(set=WATER_SSR_PARAMS_SET,binding=WATER_SSR_PARAMS_BINDING) uniform WaterSSRParams
{
    vec4 cameraPosition;
    mat4 projection;
    mat4 inverseProjection;
    mat4 view;
    vec4 traceParams;
    vec4 screenParams;
    vec4 colorMipParams;
    vec4 roughnessParams;
    vec4 edgeParams;
} WATER_SSR_PARAMS_INSTANCE;
float WaterSSRFootprintPixels(float rayLength,float roughness,float viewDepth)
{
    float pixelsPerMeter=0.5*WATER_SSR_PARAMS_INSTANCE.screenParams.y*
        abs(WATER_SSR_PARAMS_INSTANCE.projection[1][1])/viewDepth;
    float coneRadiusWorld=rayLength*roughness*roughness*WATER_SSR_PARAMS_INSTANCE.colorMipParams.x;
    return max(coneRadiusWorld*pixelsPerMeter,1.0);
}
float WaterSSRColorLod(float footprintPixels)
{
    return clamp(log2(footprintPixels)+WATER_SSR_PARAMS_INSTANCE.colorMipParams.y,
        0.0,WATER_SSR_PARAMS_INSTANCE.screenParams.z);
}
float WaterSSRRoughnessValidity(float roughness)
{
    return 1.0-smoothstep(WATER_SSR_PARAMS_INSTANCE.roughnessParams.x,
        max(WATER_SSR_PARAMS_INSTANCE.roughnessParams.y,WATER_SSR_PARAMS_INSTANCE.roughnessParams.x+1e-4),roughness);
}
#endif
