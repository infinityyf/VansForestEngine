#include "../Common/CameraData.glsl"
#include "../Atmosphere/AtmosphereCommon.glsl"
#include "../Atmosphere/AtmosphereViewCommon.glsl"
#include "../Atmosphere/AtmosphereMediaComposition.glsl"
#include "../Transparency/TransparencyFrame.glsl"
#include "../Transparency/TransparencyTransport.glsl"
#include "../Transparency/TransparencyCapture.glsl"
#define HAIR_LAYER_DEPTH_BINDING 12
#include "../Hair/HairVisibilityData.glsl"
#include "../Transparency/TransparencyMediaPrefix.glsl"
#include "../Common/CloudParameters.glsl"
layout(local_size_x=8,local_size_y=8) in;
layout(set=1,binding=3) uniform sampler3D cloudMainNoise;
layout(set=1,binding=4) uniform sampler3D cloudDetailNoise;
layout(set=1,binding=6) uniform sampler2D cloudSceneDepth;
layout(set=1,binding=10) uniform sampler3D localMediaInjection;
layout(set=1,binding=11) uniform sampler3D atmosphereClearAerialScattering;
layout(push_constant) uniform Constants { VansTransparencyResolveParamsGPU resolveRegion; };
#include "../Atmosphere/AtmosphereBackgroundPath.glsl"
#include "CloudSceneTerminal.glsl"
#include "CloudViewPrefix.glsl"

uint hairPixel,queryPixel;
bool PrepareQueryCuts(uvec2 pixel,out uint count)
{
    queryPixel=TransparencyDensePixel(pixel,transparencyFrame);
    count=0u;
    if(queryPixel==VANS_TRANSPARENCY_EMPTY_KEY) return false;
    hairPixel=HairPixelBase(ivec2(pixel),transparencyFrame.width);
    while (count<HAIR_LAYER_COUNT && hairLayerDepths[hairPixel+count]!=VANS_TRANSPARENCY_EMPTY_KEY) ++count;
    return count!=0u;
}
bool QueryCutRequired(uint index) { return true; }
void PrepareQueryCut(uint index) {}
float QueryCutDistance(uint index)
{
    uint pixel=hairPixel/HAIR_LAYER_COUNT;
    vec2 uv=(vec2(pixel%transparencyFrame.width,pixel/transparencyFrame.width)+0.5)/vec2(transparencyFrame.width,transparencyFrame.height);
    vec3 world=CameraWorldPositionFromDeviceDepth(uv,uintBitsToFloat(hairLayerDepths[hairPixel+index]));
    return length(world-cameraPosition.xyz);
}
uint CutPrefixOffset(uint index)
{
    return transparencyFrame.mediaPrefixOffsetWords+(queryPixel*HAIR_LAYER_COUNT+index)*VANS_TRANSPARENCY_MEDIA_QUERY_WORDS;
}
#ifdef VANS_CLOUD_VIEW_QUERY_FINALIZE
#include "../Transparency/TransparencyRetained.glsl"
#include "../Hair/PublishHairPackedLighting.glsl"
#endif
#include "CloudViewPrefixQuery.glsl"
