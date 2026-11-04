#ifndef VANS_TRANSPARENCY_SURFACE_EVALUATION_GLSL
#define VANS_TRANSPARENCY_SURFACE_EVALUATION_GLSL
#include "TransparencyMaterial.glsl"
#include "TransparencyRadianceQuery.glsl"
TransparencyTransport TransparencyEvaluateSurface(VansTransparencySurfaceRecordGPU record,vec2 uv,uint phase,uint querySource,TransparencyTransport prefix,out bool nativeAlpha)
{
    float alpha=unpackHalf2x16(record.transmittanceBAndBlendAlpha).y;
    nativeAlpha=(record.kindAndFlags & VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND)==0u && alpha>=0.0 && alpha<=1.0 &&
        all(equal(TransparencyUnpackSurface(record).transmittance,vec3(1.0-alpha)));
    if((record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR)
    {
        nativeAlpha=true;
        return phase==VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX ? TransparencyEvaluateHairInLocalSpace(record) :
            TransparencyEvaluateHairInCameraSpace(record,uvec2(uv*vec2(transparencyFrame.width,transparencyFrame.height)));
    }
    if((record.kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY) == 0u || phase!=VANS_TRANSPARENCY_RESOLVE_QUERY_SUFFIX)
        return TransparencyEvaluateUnqueriedSurface(record,uv,prefix);
    TransparencyRadianceQueryPayload payload;
    if(!TransparencyReadQueryPayload(record.payloadIndex,payload)) return TransparencyIdentity();
    TransparencyTransport surface=TransparencyUnpackSurface(record);
    float coverage=unpackHalf2x16(record.radianceBAndCoverage).y;
    vec3 background=TransparencyQueryRadiance(payload,record,querySource,prefix);
    nativeAlpha=true;
    return TransparencyTransport(SceneBackgroundQuerySurface(surface.radiance,surface.transmittance,coverage,
        background,prefix.radiance,prefix.transmittance),vec3(1.0-coverage));
}
#endif
