#include "../Transparency/TransparencyFragment.glsl"
#include "../Transparency/TransparencyMotion.glsl"
layout(location=15) flat in uint fragCapturePrimitiveBase;
void CaptureParticleSurface(vec4 color, uint flags, float blendAlpha)
{
    uint token = fragCapturePrimitiveBase + uint(gl_PrimitiveID);
    TransparencyRecordFragment(gl_FragCoord.z, token, VANS_TRANSPARENCY_KIND_PARTICLE | flags, 0u,
        TransparencyTransport(color.rgb * color.a, vec3(1.0-blendAlpha)),
        clamp(color.a, 0.0, 1.0), blendAlpha, TransparencyGeometryMotion(), length(fragWorldPos-cameraPosition.xyz), TransparencyGeometryMotionPolicy());
}
