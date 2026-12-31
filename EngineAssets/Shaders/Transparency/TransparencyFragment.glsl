#ifndef VANS_TRANSPARENCY_FRAGMENT_GLSL
#define VANS_TRANSPARENCY_FRAGMENT_GLSL
#include "TransparencyFrame.glsl"
#include "TransparencyCapture.glsl"
#include "TransparencyMeasurement.glsl"
#include "TransparencyCompact.glsl"

bool TransparencySurfaceContributes(TransparencyTransport surface,float coverage)
{
    return coverage!=0.0 || any(notEqual(surface.radiance,vec3(0.0))) || any(notEqual(surface.transmittance,vec3(1.0)));
}

bool TransparencyResolveFragmentKey(float deviceDepth, uint stableToken, out uvec2 key)
{
    if (TransparencyMakeDepthKey(deviceDepth, stableToken, key)) return true;

    const uint error = transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS;
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_MEASURE_RECORDS)
        atomicOr(transparencyMeasurement[error], 1u);
    else
        atomicOr(transparencyMetadata[error], 1u);
    return false;
}

uint TransparencyCompactAddress(uvec2 pixel)
{
    if (any(greaterThanEqual(pixel,uvec2(transparencyFrame.width,transparencyFrame.height))))
        return VANS_TRANSPARENCY_EMPTY_KEY;
    uint page = TransparencyTilePage(pixel,transparencyFrame.tileColumns);
    return CompactPixel(page,pixel,transparencyFrame);
}

bool TransparencyResolveFragmentPixel(uvec2 pixel, inout uvec2 key, out uint densePixel)
{
    bool replay = transparencyFrame.rank == VANS_TRANSPARENCY_EMPTY_KEY;
    densePixel = replay ? VANS_TRANSPARENCY_EMPTY_KEY : TransparencyDensePixel(pixel, transparencyFrame);
    if (densePixel == VANS_TRANSPARENCY_EMPTY_KEY)
    {
        densePixel = TransparencyCompactAddress(pixel);
        if (replay) key.x = 0x3f800001u-key.x;
        return densePixel != VANS_TRANSPARENCY_EMPTY_KEY;
    }
    if (transparencyFrame.peelCursorOffset != 0u)
    {
        key = TransparencyReverseKey(key);
        if (transparencyFrame.peelIndex != 0u)
        {
            uint state = transparencyFrame.peelCursorOffset + densePixel * VANS_TRANSPARENCY_PEEL_CURSOR_WORDS;
            uvec2 previous = uvec2(transparencyMetadata[state], transparencyMetadata[state+1u]);
            if (previous.x == VANS_TRANSPARENCY_EMPTY_KEY || !TransparencyKeyLess(previous, key)) return false;
        }
    }
    return true;
}

uint TransparencyRecordFragment(float deviceDepth, uint stableToken, uint kindAndFlags, uint payloadIndex,
    TransparencyTransport surface, float coverage, float blendAlpha, vec2 motion, float rayDistanceMeters,
    uint motionValidityAndPolicy)
{
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_DISABLED) return VANS_TRANSPARENCY_EMPTY_KEY;
    if (!TransparencySurfaceContributes(surface,coverage)) return VANS_TRANSPARENCY_EMPTY_KEY;
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    uvec2 key;
    if (!TransparencyResolveFragmentKey(deviceDepth, stableToken, key)) return VANS_TRANSPARENCY_EMPTY_KEY;
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_MARK)
    {
        TransparencyMarkPixel(pixel, transparencyFrame);
        return VANS_TRANSPARENCY_EMPTY_KEY;
    }
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_MEASURE_RECORDS)
    {
        if (transparencyFrame.rank == VANS_TRANSPARENCY_EMPTY_KEY)
        {
            uint address;
            if (TransparencyResolveFragmentPixel(pixel,key,address))
            {
                uint p = address & 0x3fffffffu;
                uint previous = atomicMax(compactRecords[p],key.x);
                if (previous != 0u) atomicMax(compactRecords[p+1u],min(previous,key.x));
            }
            return VANS_TRANSPARENCY_EMPTY_KEY;
        }
        const uint index = pixel.y * transparencyFrame.width + pixel.x;
        if (index < transparencyFrame.frontKeyCapacity)
        {
            uint first = atomicMin(transparencyFrontKeys[index].x,key.x);
            if (first != VANS_TRANSPARENCY_EMPTY_KEY)
                atomicMin(transparencyFrontKeys[index].y,max(first,key.x));
        }
        TransparencyMeasureRecords(pixel, transparencyFrame, key.x,
            (kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY) != 0u);
        return VANS_TRANSPARENCY_EMPTY_KEY;
    }
    uint densePixel;
    if (!TransparencyResolveFragmentPixel(pixel, key, densePixel)) return VANS_TRANSPARENCY_EMPTY_KEY;
    if (TransparencyCompactPage(densePixel))
    {
        bool hair = (kindAndFlags & VANS_TRANSPARENCY_KIND_MASK) == VANS_TRANSPARENCY_KIND_HAIR;
        if (hair) surface = TransparencyTransport(vec3(0.0),vec3(1.0-coverage));
        CompactCapture(densePixel,key.x,surface,hair ? coverage : 0.0);
        return VANS_TRANSPARENCY_EMPTY_KEY;
    }
    uint recordSlot = VANS_TRANSPARENCY_EMPTY_KEY;
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_SELECT_DEPTH)
        TransparencySelectDepth(key, densePixel, transparencyFrame.rank);
    else if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_SELECT_TOKEN)
        TransparencySelectToken(key, densePixel, transparencyFrame.rank);
    else if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_COUNT_RECORDS)
        TransparencyCountRecords(densePixel, transparencyFrame);
    else if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_CAPTURE)
        TransparencyCaptureSurface(key, densePixel, transparencyFrame, kindAndFlags, payloadIndex,
            surface, coverage, blendAlpha, motion, rayDistanceMeters, motionValidityAndPolicy, recordSlot);
    return recordSlot;
}

void TransparencyRecordAlpha(uint token, vec4 color, vec2 motion, float distanceMeters, uint motionPolicy)
{
    TransparencyRecordFragment(gl_FragCoord.z, token,
        VANS_TRANSPARENCY_KIND_SURFACE | VANS_TRANSPARENCY_FLAG_SCALAR_ALPHA, 0u,
        TransparencyTransport(color.rgb * color.a, vec3(1.0-color.a)),
        color.a, color.a, motion, distanceMeters, motionPolicy);
}
#endif
