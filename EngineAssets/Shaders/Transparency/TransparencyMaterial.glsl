#ifndef VANS_TRANSPARENCY_MATERIAL_GLSL
#define VANS_TRANSPARENCY_MATERIAL_GLSL
#include "TransparencyHairTransport.glsl"
#include "TransparencyBackgroundQuery.glsl"
TransparencyTransport TransparencyEvaluateUnqueriedSurface(VansTransparencySurfaceRecordGPU record,vec2 uv,TransparencyTransport prefix)
{
    if((record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR)
        return TransparencyEvaluateHairInLocalSpace(record);
    TransparencyTransport surface=TransparencyUnpackSurface(record);
    if((record.kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY)==0u) return surface;
    TransparencyRadianceQueryPayload payload;
    if(!TransparencyReadQueryPayload(record.payloadIndex,payload)) return TransparencyIdentity();
    float coverage=unpackHalf2x16(record.radianceBAndCoverage).y;
    return TransparencyTransport(SceneBackgroundQuerySurface(surface.radiance,surface.transmittance,coverage,
        TransparencyQueryBackground(payload,prefix),prefix.radiance,prefix.transmittance),vec3(1.0-coverage));
}

#endif
