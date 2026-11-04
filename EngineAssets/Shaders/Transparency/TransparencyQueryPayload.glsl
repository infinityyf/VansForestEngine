#ifndef VANS_TRANSPARENCY_QUERY_PAYLOAD_GLSL
#define VANS_TRANSPARENCY_QUERY_PAYLOAD_GLSL
struct TransparencyRadianceQueryPayload
{
    vec4 positionAndMinimumDistance;
    vec4 directionAndMaximumDistance;
    vec4 fallbackAndLod;
    vec4 policy; // existing thin UV, refraction mode, screen confidence
};
bool TransparencyRadianceQueryPayloadValid(TransparencyRadianceQueryPayload payload)
{
    return !any(isnan(payload.positionAndMinimumDistance)) && !any(isinf(payload.positionAndMinimumDistance)) &&
        !any(isnan(payload.directionAndMaximumDistance)) && !any(isinf(payload.directionAndMaximumDistance)) &&
        !any(isnan(payload.fallbackAndLod)) && !any(isinf(payload.fallbackAndLod)) &&
        !any(isnan(payload.policy)) && !any(isinf(payload.policy));
}
uint TransparencyAllocateQueryPayload()
{
    if (transparencyFrame.queryPayloadOffsetWords == 0u) return VANS_TRANSPARENCY_EMPTY_KEY;
    uint index=atomicAdd(transparencyMetadata[transparencyFrame.queryPayloadOffsetWords-1u],1u);
    if (index >= transparencyFrame.queryPayloadCapacity)
    {
        atomicOr(transparencyMetadata[transparencyFrame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS],1u);
        return VANS_TRANSPARENCY_EMPTY_KEY;
    }
    return index;
}
void TransparencyWriteQueryPayload(uint index, TransparencyRadianceQueryPayload payload)
{
    uint offset = transparencyFrame.queryPayloadOffsetWords + index * VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS;
    vec4 fields[4] = vec4[4](payload.positionAndMinimumDistance, payload.directionAndMaximumDistance,
        payload.fallbackAndLod, payload.policy);
    for (uint field = 0u; field < 4u; ++field)
        for (uint component = 0u; component < 4u; ++component)
            transparencyMetadata[offset + field*4u + component] = floatBitsToUint(fields[field][component]);
}
bool TransparencyReadQueryPayload(uint index, out TransparencyRadianceQueryPayload payload)
{
    if (transparencyFrame.queryPayloadOffsetWords == 0u ||
        index >= transparencyFrame.queryPayloadCapacity) return false;
    uint offset = transparencyFrame.queryPayloadOffsetWords + index * VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS;
    vec4 fields[4];
    for (uint field = 0u; field < 4u; ++field)
        for (uint component = 0u; component < 4u; ++component)
            fields[field][component] = uintBitsToFloat(transparencyMetadata[offset + field*4u + component]);
    payload = TransparencyRadianceQueryPayload(fields[0], fields[1], fields[2], fields[3]);
    return TransparencyRadianceQueryPayloadValid(payload);
}
#endif
