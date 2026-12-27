#ifndef VANS_PT_PARTICLE
#include "../Atmosphere/AtmosphereMediaComposition.glsl"
#else
#include "../Atmosphere/AtmosphereCommon.glsl"

// The path tracer has no raster aerial, cloud or froxel textures. Integrate
// foreground height fog only up to the particle, never to the opaque depth.
void ExtractViewMediaInterval(vec2 uv, vec3 ray, float distanceMeters, out vec3 scatter, out vec3 tau)
{
    float t = min(distanceMeters,uAtmosphere.heightFogDistanceParameters.z);
    AtmosphereMedium m = EvaluateHeightFogSegmentMedium(ray,0.0,t);
    tau = m.extinction*t;
    scatter = m.heightFogEmissive*(1.0-exp(-tau))/max(m.extinction,vec3(1e-8));
}
vec3 CompositeAtmosphereSurfaceRadiance(vec2 uv, vec3 world, vec3 color)
{
    vec3 ray = world-cameraPosition.xyz;
    float t = length(ray);
    vec3 scatter, tau;
    ExtractViewMediaInterval(uv,ray/max(t,1e-6),t,scatter,tau);
    return scatter+color*exp(-tau);
}
#endif
