#ifndef VANS_TRANSPARENCY_TRANSPORT_GLSL
#define VANS_TRANSPARENCY_TRANSPORT_GLSL

#include "TransparencyRecordLayout.h"

struct TransparencyTransport
{
    vec3 radiance;
    vec3 transmittance;
};

TransparencyTransport TransparencyIdentity()
{
    return TransparencyTransport(vec3(0.0), vec3(1.0));
}

TransparencyTransport TransparencyCompose(TransparencyTransport nearValue, TransparencyTransport farValue)
{
    return TransparencyTransport(nearValue.radiance + nearValue.transmittance * farValue.radiance,
        nearValue.transmittance * farValue.transmittance);
}

vec3 TransparencyApply(TransparencyTransport value, vec3 background)
{
    return value.radiance + value.transmittance * background;
}

TransparencyTransport TransparencyCovered(TransparencyTransport value, float coverage)
{
    return TransparencyTransport(coverage * value.radiance,
        vec3(1.0 - coverage) + coverage * value.transmittance);
}

TransparencyTransport TransparencySurfaceInCameraSpace(
    TransparencyTransport surface, TransparencyTransport cameraToSurface, uint kindAndFlags)
{
    vec3 radiance = cameraToSurface.transmittance * surface.radiance;
    if ((kindAndFlags & VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY) == 0u)
        radiance += (vec3(1.0) - surface.transmittance) * cameraToSurface.radiance;
    return TransparencyTransport(radiance, surface.transmittance);
}

bool TransparencyNonnegativeFinite(vec3 value)
{
    return !any(isnan(value)) && !any(isinf(value)) && all(greaterThanEqual(value, vec3(0.0)));
}

uint TransparencyExtractMediaSegment(vec3 startS, vec3 startTau, vec3 endS, vec3 endTau,
    out TransparencyTransport segment)
{
    segment = TransparencyIdentity();
    if (!TransparencyNonnegativeFinite(startS) || !TransparencyNonnegativeFinite(startTau) ||
        !TransparencyNonnegativeFinite(endS) || !TransparencyNonnegativeFinite(endTau) ||
        any(lessThan(endS, startS)) || any(lessThan(endTau, startTau))) return VANS_TRANSPARENCY_MEDIA_INVALID;
    vec3 prefixT = exp(-startTau);
    if (any(lessThanEqual(prefixT, vec3(VANS_TRANSPARENCY_MIN_PREFIX_TRANSMITTANCE))))
        return VANS_TRANSPARENCY_MEDIA_LOCAL_INTEGRATION;
    segment = TransparencyTransport((endS - startS) / prefixT, exp(-(endTau - startTau)));
    if (!TransparencyNonnegativeFinite(segment.radiance) ||
        !TransparencyNonnegativeFinite(segment.transmittance)) return VANS_TRANSPARENCY_MEDIA_INVALID;
    return VANS_TRANSPARENCY_MEDIA_VALID;
}

bool TransparencyKeyLess(uvec2 a, uvec2 b)
{
    return a.x < b.x || (a.x == b.x && a.y < b.y);
}

// 有效深度编码在 [0, floatBitsToUint(1)]，token 不含 EMPTY。
// 两个分量都反序且仍避开 EMPTY；不会量化深度或吞掉 depth=0/token=0。
uvec2 TransparencyReverseKey(uvec2 key)
{
    return uvec2(0x3f800000u, 0xfffffffeu) - key;
}

bool TransparencyMakeDepthKey(float depth, uint token, out uvec2 key)
{
    key = uvec2(VANS_TRANSPARENCY_EMPTY_KEY);
    if (isnan(depth) || isinf(depth) || depth < 0.0 || depth > 1.0 ||
        token == VANS_TRANSPARENCY_EMPTY_KEY) return false;
    key = uvec2(floatBitsToUint(depth == 0.0 ? 0.0 : depth), token);
    return true;
}
// The environment term is material-local; only the screen term consumes the
// immutable cross-pixel suffix. Applying screen confidence here exactly once
// preserves the existing environment/screen mixture on a query miss.
TransparencyTransport TransparencyScreenQueryTransport(vec3 source,vec3 transmission,vec3 environment,
    float coverage,float screenWeight)
{
    return TransparencyTransport(coverage*(source+transmission*environment*(1.0-screenWeight)),
        coverage*transmission*screenWeight);
}
#endif
