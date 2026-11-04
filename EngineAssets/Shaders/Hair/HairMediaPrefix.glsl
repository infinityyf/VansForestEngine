#ifndef VANS_HAIR_MEDIA_PREFIX_GLSL
#define VANS_HAIR_MEDIA_PREFIX_GLSL
#include "HairVisibilityData.glsl"
#include "../Transparency/TransparencyFrame.glsl"
#include "../Transparency/TransparencyTransport.glsl"
#include "../Transparency/TransparencyCapture.glsl"
#include "../Transparency/TransparencyMediaPrefix.glsl"
bool CompositeHairMediaRadiance(vec3 rawRadiance,out vec3 radiance)
{
    radiance=vec3(0.0);
    uvec2 pixel=uvec2(gl_FragCoord.xy);
    if (transparencyFrame.mode!=VANS_TRANSPARENCY_MODE_HAIR_MEDIA || TransparencyMediaQueryStatus()!=0u ||
        pixel.x<transparencyFrame.mediaQueryX || pixel.y<transparencyFrame.mediaQueryY ||
        pixel.x-transparencyFrame.mediaQueryX>=transparencyFrame.mediaQueryWidth)
    { TransparencyReportMediaQueryError(VANS_TRANSPARENCY_MEDIA_QUERY_INVALID_INPUT); return false; }
    uint base=HairPixelBase(ivec2(pixel),transparencyFrame.width);
    uint key=floatBitsToUint(gl_FragCoord.z);
    uint layer=0u;
    while (layer<HAIR_LAYER_COUNT && hairLayerDepths[base+layer]!=key) ++layer;
    if (layer==HAIR_LAYER_COUNT) { TransparencyReportMediaQueryError(VANS_TRANSPARENCY_MEDIA_QUERY_INVALID_INPUT); return false; }
    // 同一冻结实测页表供 compute 写入与片元读取，不为空白矩形保留 scratch。
    uint localPixel=TransparencyDensePixel(pixel,transparencyFrame);
    if (localPixel>=transparencyFrame.frontKeyCapacity/HAIR_LAYER_COUNT)
    { TransparencyReportMediaQueryError(VANS_TRANSPARENCY_MEDIA_QUERY_INVALID_INPUT); return false; }
    uint offset=transparencyFrame.mediaPrefixOffsetWords+(localPixel*HAIR_LAYER_COUNT+layer)*VANS_TRANSPARENCY_MEDIA_QUERY_WORDS;
    TransparencyTransport prefix=TransparencyReadMediaPrefix(offset);
    if (!TransparencyNonnegativeFinite(prefix.radiance) || !TransparencyNonnegativeFinite(prefix.transmittance) ||
        any(lessThanEqual(prefix.transmittance,vec3(0.0))) || any(greaterThan(prefix.transmittance,vec3(1.0))))
    { TransparencyReportMediaQueryError(VANS_TRANSPARENCY_MEDIA_QUERY_INVALID_INPUT); return false; }
    radiance=prefix.radiance+prefix.transmittance*rawRadiance;
    return true;
}
#endif
