#ifndef VANS_ATMOSPHERE_CLOUD_FOOTPRINT_GLSL
#define VANS_ATMOSPHERE_CLOUD_FOOTPRINT_GLSL
// 以背景 terminal 固定重建支持域；表面 cut 不能重新剔除出口在其后方的云 texel。
struct AtmosphereCloudFootprintSample
{
    ivec2 texel;
    float weight;
    vec2 distances;
    vec4 opticalDepth;
};
AtmosphereCloudFootprintSample GetAtmosphereCloudFootprintSample(
    vec2 uv,float terminalDistance,int x,int y)
{
    ivec2 extent = textureSize(atmosphereCloudResult,0);
    vec2 samplePosition = uv*vec2(extent)-0.5;
    ivec2 baseTexel = ivec2(floor(samplePosition));
    vec2 fraction = fract(samplePosition);
    ivec2 texel = clamp(baseTexel+ivec2(x,y),ivec2(0),extent-1);
    float weightX = x == 0 ? 1.0-fraction.x : fraction.x;
    float weightY = y == 0 ? 1.0-fraction.y : fraction.y;
    float weight = weightX*weightY;
    vec2 distances = texelFetch(atmosphereCloudDepth,texel,0).rg;
    vec4 opticalDepth = texelFetch(atmosphereCloudOpticalDepth,texel,0);
    float depthTolerance = max(2.0,terminalDistance*1.0e-4);
    bool valid = distances.y > distances.x && opticalDepth.a > 1.0e-6 &&
        distances.x < terminalDistance && distances.y <= terminalDistance+depthTolerance;
    return AtmosphereCloudFootprintSample(texel,valid ? weight : 0.0,distances,opticalDepth);
}
#endif
