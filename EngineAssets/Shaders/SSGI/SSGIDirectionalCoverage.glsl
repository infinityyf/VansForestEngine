#ifndef SSGI_DIRECTIONAL_COVERAGE_GLSL
#define SSGI_DIRECTIONAL_COVERAGE_GLSL
#include "SSGIDirectionalGeometry.glsl"
#include "SSGIDirectionalSampling.glsl"

const float SSGI_MIN_PROBE_SUPPORT=0.2;

ivec2 SSGI_UniformProbeAnchor(ivec2 cache,ivec2 size)
{
    return min(cache*int(SSGI_DIRECTIONAL_TILE_SIZE)+ivec2(SSGI_DIRECTIONAL_TILE_SIZE/2u),size-1);
}

bool SSGI_UniformProbeSurfaceValid(vec4 position,float depth,float farPlane)
{
    return position.w>0.0 && position.w<farPlane && depth<0.9999;
}

float SSGI_UniformProbeCoverage(ivec2 pixel,vec4 position,vec3 geometry,float farPlane,
    vec4 probePositions[4],vec4 probeSurfaces[4],out float weights[4])
{
    vec2 fraction=fract((vec2(pixel)-float(SSGI_DIRECTIONAL_TILE_SIZE/2u))/float(SSGI_DIRECTIONAL_TILE_SIZE));
    float support=0.0,tolerance=SSGI_PlaneTolerance(position);
    for(uint tap=0u;tap<4u;++tap)
    {
        vec2 blend=mix(1.0-fraction,fraction,vec2(tap&1u,tap>>1u));
        vec3 delta=probePositions[tap].xyz-position.xyz;
        vec3 probeNormal=probeSurfaces[tap].xyz;
        float match=probePositions[tap].w>0.0 && probeSurfaces[tap].w<farPlane?
            smoothstep(0.85,0.98,dot(geometry,probeNormal))*
            min(SSGI_PlaneWeight(delta,geometry,tolerance),SSGI_PlaneWeight(delta,probeNormal,tolerance)):0.0;
        weights[tap]=match*blend.x*blend.y;
        support+=weights[tap];
    }
    return support;
}
#endif
