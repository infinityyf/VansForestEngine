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
    CustomMaterialPayload material = customMaterialDataBuffer.materials[VansGetDrawData().materialIndex];
    float coverage = clamp(material.values[0].a, 0.0, 1.0);
    if (coverage == 0.0) return;
    // The measurement and capture must reserve exactly the same number of queries.
    bool query = material.values[1].y > 0.0 && material.values[7].x <= 0.5 &&
        int(round(material.values[3].w)) < GLASS_REFRACTION_ENVIRONMENT;
    uint flags = VANS_TRANSPARENCY_KIND_SURFACE |
        (query ? VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY : VANS_TRANSPARENCY_FLAG_SCALAR_ALPHA);
    uint motionPolicy = TransparencyGeometryMotionPolicy() |
        (query ? VANS_TRANSPARENCY_MOTION_REFRACTIVE : 0u);
    if (transparencyFrame.mode != VANS_TRANSPARENCY_MODE_CAPTURE)
    {
        TransparencyRecordFragment(gl_FragCoord.z, token, flags, 0u, TransparencyIdentity(),
            coverage, coverage, TransparencyGeometryMotion(), length(positionWS-cameraPosition.xyz), motionPolicy);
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
    if (TransparencyCompactPage(densePixel))
    {
        TransparencyTransport straight = TransparencyScreenQueryTransport(surface.sourceRadiance,surface.transmission,
            surface.query.environmentRadiance,coverage,query ? surface.query.policy.w : 0.0);
        straight.transmittance += vec3(1.0-coverage);
        CompactCapture(densePixel,key.x,straight,0.0);
        return;
    }
    uint slot;
    if (!query)
    {
        vec3 color = surface.sourceRadiance + surface.transmission * surface.query.environmentRadiance;
        TransparencyCaptureSurface(key,densePixel,transparencyFrame,flags,0u,
            TransparencyTransport(color*coverage,vec3(1.0-coverage)),coverage,coverage,
            TransparencyGeometryMotion(),length(positionWS-cameraPosition.xyz),motionPolicy,slot);
        return;
    }
    TransparencyRadianceQueryPayload payload = TransparencyRadianceQueryPayload(surface.query.positionAndMinimumDistance,
        surface.query.directionAndMaximumDistance, vec4(surface.query.environmentRadiance, SceneColorLod(surface.roughness)),
        surface.query.policy);
    if (transparencyFrame.queryPayloadOffsetWords == 0u || !TransparencyRadianceQueryPayloadValid(payload))
    {
        atomicOr(transparencyMetadata[transparencyFrame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS], 1u);
        return;
    }
    TransparencyCaptureSurface(key, densePixel, transparencyFrame, flags, 0u,
        TransparencyScreenQueryTransport(surface.sourceRadiance,surface.transmission,
            surface.query.environmentRadiance,coverage,surface.query.policy.w),
        coverage, coverage, TransparencyGeometryMotion(), length(positionWS-cameraPosition.xyz),
        motionPolicy, slot);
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
