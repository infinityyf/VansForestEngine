#ifndef VANS_TRANSPARENCY_SURFACE_MEDIA_GLSL
#define VANS_TRANSPARENCY_SURFACE_MEDIA_GLSL
#include "TransparencyMediaPrefix.glsl"
TransparencyTransport TransparencyQuerySurfacePrefix(vec2 uv, VansTransparencySurfaceRecordGPU surface,uint phase)
{
    if (transparencyFrame.mediaPrefixOffsetWords != 0u)
        return TransparencyReadMediaPrefix(transparencyFrame.mediaPrefixOffsetWords+
            surface.mediaPrefixIndex*VANS_TRANSPARENCY_MEDIA_QUERY_WORDS);
    vec3 world = CameraWorldPositionFromDeviceDepth(uv, uintBitsToFloat(surface.orderedDepth));
    vec3 ray = world-cameraPosition.xyz;
    float distance = uintBitsToFloat(surface.rayDistanceBits);
    if (distance <= 1.0e-5) return TransparencyIdentity();
    vec3 scattering, tau;
    ExtractViewMediaInterval(uv, normalize(ray), distance, scattering, tau);
    return TransparencyTransport(scattering, exp(-min(tau, vec3(80.0))));
}
#endif
