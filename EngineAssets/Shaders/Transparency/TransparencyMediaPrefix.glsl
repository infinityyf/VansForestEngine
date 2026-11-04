#ifndef VANS_TRANSPARENCY_MEDIA_PREFIX_GLSL
#define VANS_TRANSPARENCY_MEDIA_PREFIX_GLSL
// 可选媒体查询的全帧状态位于 Metadata 末尾，不能被窗口 Capture clear 覆盖。
uint TransparencyMediaQueryStatus()
{
    return transparencyFrame.mediaPrefixOffsetWords == 0u ? 0u : transparencyMetadata[transparencyMetadata.length()-1];
}
const uint VANS_TRANSPARENCY_MEDIA_QUERY_INVALID_INPUT = 1u;
const uint VANS_TRANSPARENCY_MEDIA_QUERY_INCOMPLETE_CUTS = 2u;
const uint VANS_TRANSPARENCY_MEDIA_QUERY_SOURCE_INTERVAL_MISMATCH = 4u;
void TransparencyReportMediaQueryError(uint reasons)
{
    atomicOr(transparencyMetadata[transparencyMetadata.length()-1],reasons);
}
TransparencyTransport TransparencyReadMediaPrefix(uint offset)
{
    return TransparencyTransport(
        uintBitsToFloat(uvec3(transparencyMetadata[offset],transparencyMetadata[offset+1u],transparencyMetadata[offset+2u])),
        uintBitsToFloat(uvec3(transparencyMetadata[offset+3u],transparencyMetadata[offset+4u],transparencyMetadata[offset+5u])));
}
void TransparencyWriteMediaPrefix(uint offset,TransparencyTransport value)
{
    uvec3 s = floatBitsToUint(value.radiance);
    uvec3 t = floatBitsToUint(value.transmittance);
    for (uint c=0u;c<3u;++c)
    {
        transparencyMetadata[offset+c] = s[c];
        transparencyMetadata[offset+3u+c] = t[c];
    }
}
#endif
