#ifndef VANS_HAIR_CAPTURE_MAIN_GLSL
#define VANS_HAIR_CAPTURE_MAIN_GLSL

#if HAIR_CAPTURE_LOCAL_RADIANCE
#extension GL_EXT_nonuniform_qualifier : require
#include "../HairSurface.glsl"
#else
#include "../../Common/CameraData.glsl"
#include "../HairMaterial.glsl"
#endif
#include "../../Transparency/TransparencyFragment.glsl"
#include "../../Transparency/TransparencyMotion.glsl"
layout(location=0) in vec2 fragUV;
layout(location=4) in vec3 positionWS;
#if HAIR_CAPTURE_LOCAL_RADIANCE
layout(location=1) in vec3 normalWS;
layout(location=2) in vec3 tangentWS;
layout(location=3) in vec3 bitangentWS;
#endif
layout(early_fragment_tests) in;
void main()
{
    float alpha = HairCoverage(fragUV);
    if (alpha <= 0.0001) discard;
    float opticalDepth = -log(max(1.0-alpha, 1e-7));
    uint token = uint(VansGetDrawData().passUser0) + uint(gl_PrimitiveID);
    TransparencyTransport surface = TransparencyIdentity();
#if HAIR_CAPTURE_LOCAL_RADIANCE
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_CAPTURE && transparencyFrame.suffixEntryCount != 0u)
    {
        // Camera-only tiles shade after the third-layer depth test. Queries need every retained layer.
        uint page = TransparencyTilePage(uvec2(gl_FragCoord.xy), transparencyFrame.tileColumns);
        if (!TransparencyUsesPackedRecords(transparencyFrame) || (page < transparencyFrame.activeTileCapacity &&
            TransparencyPageNeedsRadiance(page, transparencyFrame.suffixOffsetWords)))
        {
            vec3 radiance = EvaluateHairSurfaceRadiance(fragUV,normalWS,tangentWS,bitangentWS,positionWS);
            surface = TransparencyTransport(radiance*alpha,vec3(1.0-alpha));
        }
    }
#endif
    TransparencyRecordFragment(gl_FragCoord.z, token, VANS_TRANSPARENCY_KIND_HAIR, floatBitsToUint(opticalDepth),
        surface, alpha, alpha, TransparencyGeometryMotion(), length(positionWS-cameraPosition.xyz), TransparencyGeometryMotionPolicy());
}
#endif
