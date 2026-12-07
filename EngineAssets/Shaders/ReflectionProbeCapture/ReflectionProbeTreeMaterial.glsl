#include "ReflectionProbeCaptureLighting.glsl"
#include "ReflectionProbeCaptureMaterial.glsl"
#include "ReflectionProbeTreeDraw.glsl"
#include "../BRDF/TreeLeafData.glsl"

vec4 ShadeCaptureTree(vec3 worldPosition, vec3 geometricNormal, vec3 N, vec3 albedo,
    float roughness, float metallic, float ao, float translucency, float footprint,
    TreeLeafMaterialPayload leaf, float sunVisibility)
{
    bool thinLeaf = translucency > 0.001;
    vec3 baseColor = max(albedo, vec3(0.0));
    vec3 transmission = baseColor * max(leaf.subsurfaceColorAndStrength.rgb, vec3(0.0)) * translucency;
    CaptureFoliage foliage = CaptureFoliage(transmission, leaf.scattering.x, leaf.scattering.y,
        thinLeaf ? max(leaf.scattering.z, 0.0) : 1.0, thinLeaf);
    vec3 radiance = ShadeCaptureSurface(worldPosition, geometricNormal, N, baseColor,
        clamp(roughness, 0.045, 1.0), thinLeaf ? 0.0 : clamp(metallic, 0.0, 1.0),
        clamp(ao, 0.0, 1.0), footprint, foliage, sunVisibility, vec3(0.04));
    return vec4(max(radiance, vec3(0.0)), 1.0);
}
