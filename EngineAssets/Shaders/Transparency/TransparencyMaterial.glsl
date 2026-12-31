#ifndef VANS_TRANSPARENCY_MATERIAL_GLSL
#define VANS_TRANSPARENCY_MATERIAL_GLSL
#include "TransparencyHairTransport.glsl"
TransparencyTransport TransparencyEvaluateUnqueriedSurface(VansTransparencySurfaceRecordGPU record,vec2 uv,TransparencyTransport prefix)
{
    if((record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR)
        return TransparencyEvaluateHairInLocalSpace(record);
    TransparencyTransport surface=TransparencyUnpackSurface(record);
    if((record.kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY)==0u) return surface;
    // At a secondary hit continue along this texel, without another screen-space offset.
    // The environment term is already in L. Screen transmission multiplies the far layers once.
    float coverage=unpackHalf2x16(record.radianceBAndCoverage).y;
    surface.transmittance += vec3(1.0-coverage);
    return TransparencySurfaceInCameraSpace(surface,prefix,record.kindAndFlags);
}

#endif
