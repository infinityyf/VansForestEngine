#ifndef VANS_SIMPLE_COLOR_SURFACE_GLSL
#define VANS_SIMPLE_COLOR_SURFACE_GLSL
#include "../../Common/VansDrawSubmission.glsl"
#include "../../Common/TangentNormal.glsl"
// @ForestSurface
vec4 EvaluateSimpleColorSurface(vec2 uv, vec3 normalWorld, vec3 positionWorld)
{
    vec3 viewDir = normalize(cameraPosition.xyz - positionWorld);
    float NdotV = max(dot(normalize(normalWorld), viewDir), 0.0);
    float rim = 1.0 - NdotV;
    SurfaceData data = ForestSurface(VansGetDrawData().materialIndex, uv, positionWorld,
        vec3(1.0), 0.5, 0.4 + 0.4 * rim, 1.0);
    return vec4(data.baseColor, data.opacity);
}
#endif
