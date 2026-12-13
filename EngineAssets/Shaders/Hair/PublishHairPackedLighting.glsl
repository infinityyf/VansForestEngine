#include "HairPackedLighting.glsl"

void PublishHairPackedLighting(uvec2 pixel, uint count)
{
    if (!HairPackedLightingFrame())
        return;
    const uint scratch = HairPackedLightingScratch(queryPixel);
    transparencyMetadata[scratch + 4u] = 0u;
    // A zero-depth fragment would still pass the fallback depth test.
    uint page = queryPixel / (VANS_TRANSPARENCY_TILE_SIZE * VANS_TRANSPARENCY_TILE_SIZE);
    if (hairLayerDepths[hairPixel] == 0u || !TransparencyPageNeedsRadiance(page, transparencyFrame.suffixOffsetWords))
        return;

    TransparencyRetainedRange range = TransparencyGetRetainedRange(pixel);
    if (range.status != TRANSPARENCY_RANGE_COMPLETE || range.frontCount != 0u)
        return;

    const uint lastDepth = hairLayerDepths[hairPixel + count - 1u];
    uint matched = 0u;
    vec4 accumulation = vec4(0.0);
    for (uint index = 0u; index < range.protectedCount; ++index)
    {
        VansTransparencySurfaceRecordGPU record = TransparencyReadRetainedSurface(range, index);
        if (record.orderedDepth > lastDepth && count == HAIR_LAYER_COUNT)
            break;
        // Dense pixels with a long retained range stay on the existing raster path.
        if (index == 64u)
            return;
        if ((record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK) != VANS_TRANSPARENCY_KIND_HAIR)
            continue;
        if (matched < count && record.orderedDepth != hairLayerDepths[hairPixel + matched])
            return;

        uint layer = 0u;
        while (layer < count && record.orderedDepth != hairLayerDepths[hairPixel + layer])
            ++layer;
        if (layer == count)
            return;

        vec4 local = vec4(unpackHalf2x16(record.radianceRG), unpackHalf2x16(record.radianceBAndCoverage));
        float opticalDepth = uintBitsToFloat(record.payloadIndex);
        float alpha = 1.0 - exp(-opticalDepth);
        TransparencyTransport prefix = TransparencyReadMediaPrefix(CutPrefixOffset(layer));
        if (isnan(opticalDepth) || isinf(opticalDepth) || opticalDepth < 0.0 ||
            abs(alpha - local.a) > 0.0003 ||
            !TransparencyNonnegativeFinite(local.rgb) || all(equal(local.rgb, vec3(0.0))) ||
            !TransparencyNonnegativeFinite(prefix.radiance) ||
            !TransparencyNonnegativeFinite(prefix.transmittance) ||
            any(lessThanEqual(prefix.transmittance, vec3(0.0))) ||
            any(greaterThan(prefix.transmittance, vec3(1.0))))
            return;
        accumulation += vec4(prefix.radiance * alpha + prefix.transmittance * local.rgb, alpha);
        ++matched;
    }

    if (matched < count || any(isnan(accumulation)) || any(isinf(accumulation)) ||
        any(greaterThan(accumulation, vec4(65504.0))))
        return;
    uvec4 bits = floatBitsToUint(accumulation);
    transparencyMetadata[scratch + 0u] = bits.x;
    transparencyMetadata[scratch + 1u] = bits.y;
    transparencyMetadata[scratch + 2u] = bits.z;
    transparencyMetadata[scratch + 3u] = bits.w;
    transparencyMetadata[scratch + 4u] = HAIR_PACKED_LIGHTING_READY;
}
