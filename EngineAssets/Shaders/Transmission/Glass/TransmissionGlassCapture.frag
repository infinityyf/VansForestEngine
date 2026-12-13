#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : enable
#define VANS_SURFACE_COOKIES
#define VANS_GLASS_FIXED_LIGHTING_MIP
#include "TransmissionGlassSurface.glsl"
#include "../../Transparency/TransparencyFragment.glsl"
#include "../../Transparency/TransparencyMotion.glsl"
#include "../../Transparency/TransparencyQueryPayload.glsl"
layout(early_fragment_tests) in;
void main()
{
    uint token = uint(VansGetDrawData().passUser0) + uint(gl_PrimitiveID);
    float coverage = clamp(customMaterialDataBuffer.materials[VansGetDrawData().materialIndex].values[0].a, 0.0, 1.0);
    if (coverage == 0.0) return;
    if (transparencyFrame.mode != VANS_TRANSPARENCY_MODE_CAPTURE)
    {
        TransparencyRecordFragment(gl_FragCoord.z, token, (VANS_TRANSPARENCY_KIND_SURFACE | VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY), 0u, TransparencyIdentity(),
            coverage, coverage, TransparencyGeometryMotion(), length(positionWS-cameraPosition.xyz), TransparencyGeometryMotionPolicy() | VANS_TRANSPARENCY_MOTION_REFRACTIVE);
        return;
    }
    uvec2 key;
    uint densePixel;
    bool admitted = TransparencyResolveFragmentKey(gl_FragCoord.z, token, key) &&
        TransparencyResolveFragmentPixel(uvec2(gl_FragCoord.xy), key, densePixel);
    GlassSurfaceEvaluation surface;
    EvaluateGlassSurface(admitted, surface);
    if (!admitted) return;
    // 计数保持保守上界；实际颜色、混合和时域记录复用已求出的完整覆盖率。
    coverage = surface.coverage;
    TransparencyRadianceQueryPayload payload = TransparencyRadianceQueryPayload(surface.query.positionAndMinimumDistance,
        surface.query.directionAndMaximumDistance, vec4(surface.query.environmentRadiance, SceneColorLod(surface.roughness)),
        surface.query.policy);
    if (transparencyFrame.queryPayloadOffsetWords == 0u || !TransparencyRadianceQueryPayloadValid(payload))
    {
        atomicOr(transparencyMetadata[transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS], 1u);
        return;
    }
    uint slot;
    TransparencyCaptureSurface(key, densePixel, transparencyFrame,
        (VANS_TRANSPARENCY_KIND_SURFACE | VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY), 0u,
        TransparencyScreenQueryTransport(surface.sourceRadiance,surface.transmission,
            surface.query.environmentRadiance,coverage,surface.query.policy.w),
        coverage, coverage, TransparencyGeometryMotion(), length(positionWS-cameraPosition.xyz),
        TransparencyGeometryMotionPolicy() | VANS_TRANSPARENCY_MOTION_REFRACTIVE, slot);
    if (slot != VANS_TRANSPARENCY_EMPTY_KEY)
    {
        uint index=TransparencyAllocateQueryPayload();
        if (index != VANS_TRANSPARENCY_EMPTY_KEY)
        {
            TransparencyWriteQueryPayload(index,payload);
            transparencyRecords[slot].payloadIndex=index;
        }
    }
}
