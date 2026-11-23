#include "../ReflectionProbeCapture/ReflectionProbeSun.glsl"
#include "../ReflectionProbeCapture/ReflectionProbePunctual.glsl"

vec3 OffscreenSunRadiance()
{
    return max(captureSun.color.rgb * captureSun.directionIntensity.w, vec3(0.0));
}

vec3 OffscreenDirectDiffuse(vec3 position, vec3 normal, float footprint, vec3 albedo)
{
    vec3 L = captureSun.directionIntensity.xyz;
    float NoL = max(dot(normal, L), 0.0);
    vec3 diffuse = vec3(0.0);
    if (NoL > 0.0 && captureSun.directionIntensity.w > 0.0)
        diffuse = OffscreenSunRadiance() * SampleLightCookie(0, position, footprint) *
            (NoL * DirectionalShadow(position, normal));

    for (int lightIndex = 0; lightIndex < capturePunctual.info.x; ++lightIndex)
    {
        vec3 lightDirection;
        vec3 radiance = CapturePunctualRadiance(lightIndex, position, normal, normal, footprint, false, lightDirection);
        diffuse += radiance * max(dot(normal, lightDirection), 0.0);
    }
    diffuse *= INV_PI;
    // 矩形灯共享 J=E/pi，不能再随点光路径除一次pi。
    for (int lightIndex = 0; lightIndex < capturePunctual.info.w; ++lightIndex)
        diffuse += CaptureRectDiffuseRadiance(lightIndex, position, normal, normal, footprint);
    return diffuse * clamp(albedo, vec3(0.0), vec3(1.0));
}
