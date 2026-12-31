#ifndef VANS_TRANSPARENCY_RECORDS_GLSL
#define VANS_TRANSPARENCY_RECORDS_GLSL

#include "TransparencyTransport.glsl"

bool TransparencyPackSurface(uvec2 key, uint kindAndFlags, uint payloadIndex,
    TransparencyTransport surface, float coverage, float blendAlpha, vec2 motion, float rayDistanceMeters,
    uint motionValidityAndPolicy, out VansTransparencySurfaceRecordGPU record)
{
    record = VansTransparencySurfaceRecordGPU(0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);
    bool artistic = (kindAndFlags & VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND) != 0u;
    if (any(equal(key, uvec2(VANS_TRANSPARENCY_EMPTY_KEY))) ||
        any(isnan(surface.radiance)) || any(isinf(surface.radiance)) || any(greaterThan(abs(surface.radiance), vec3(65504.0))) ||
        any(isnan(surface.transmittance)) || any(isinf(surface.transmittance)) || any(greaterThan(abs(surface.transmittance), vec3(65504.0))) ||
        (!artistic && (!TransparencyNonnegativeFinite(surface.radiance) ||
            !TransparencyNonnegativeFinite(surface.transmittance) || any(greaterThan(surface.transmittance, vec3(1.0))))) ||
        isnan(blendAlpha) || isinf(blendAlpha) || abs(blendAlpha) > 65504.0 ||
        (!artistic && (blendAlpha < 0.0 || blendAlpha > 1.0)) ||
        isnan(coverage) || isinf(coverage) || coverage < 0.0 || coverage > 1.0 ||
        any(isnan(motion)) || any(isinf(motion)) || any(greaterThan(abs(motion), vec2(65504.0))) ||
        isnan(rayDistanceMeters) || isinf(rayDistanceMeters) || rayDistanceMeters < 0.0) return false;
    record.orderedDepth = key.x;
    record.stableToken = key.y;
    record.kindAndFlags = kindAndFlags;
    record.payloadIndex = payloadIndex;
    record.radianceRG = packHalf2x16(surface.radiance.rg);
    record.radianceBAndCoverage = packHalf2x16(vec2(surface.radiance.b, coverage));
    record.transmittanceRG = packHalf2x16(surface.transmittance.rg);
    record.transmittanceBAndBlendAlpha = packHalf2x16(vec2(surface.transmittance.b, blendAlpha));
    record.motionXY = packHalf2x16(motion);
    record.rayDistanceBits = floatBitsToUint(rayDistanceMeters);
    record.motionValidityAndPolicy = motionValidityAndPolicy;
    return true;
}

TransparencyTransport TransparencyUnpackSurface(VansTransparencySurfaceRecordGPU record)
{
    // Preserve very small opacities: half(1-alpha) can round to one.
    vec2 ba = unpackHalf2x16(record.transmittanceBAndBlendAlpha);
    vec3 transmission = (record.kindAndFlags & VANS_TRANSPARENCY_FLAG_SCALAR_ALPHA) != 0u ?
        vec3(1.0-ba.y) : vec3(unpackHalf2x16(record.transmittanceRG),ba.x);
    return TransparencyTransport(vec3(unpackHalf2x16(record.radianceRG),
            unpackHalf2x16(record.radianceBAndCoverage).x),transmission);
}
#endif
