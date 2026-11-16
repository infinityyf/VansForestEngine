#ifndef SSGI_DIRECTIONAL_GEOMETRY_GLSL
#define SSGI_DIRECTIONAL_GEOMETRY_GLSL
#include "SSGISurface.glsl"
vec3 SSGI_DirectionalGeometricNormal(sampler2D positions,sampler2D normals,ivec2 pixel,
    ivec2 size,vec4 center,vec3 shading,out float footprint)
{
    ivec2 a=max(pixel-ivec2(1,0),ivec2(0)),b=min(pixel+ivec2(1,0),size-1);
    ivec2 c=max(pixel-ivec2(0,1),ivec2(0)),d=min(pixel+ivec2(0,1),size-1);
    vec3 dx=SSGI_SurfaceDerivative(center,texelFetch(positions,a,0),texelFetch(positions,b,0),
        shading,texelFetch(normals,a,0).xyz,texelFetch(normals,b,0).xyz);
    vec3 dy=SSGI_SurfaceDerivative(center,texelFetch(positions,c,0),texelFetch(positions,d,0),
        shading,texelFetch(normals,c,0).xyz,texelFetch(normals,d,0).xyz);
    footprint=max(length(dx),length(dy));return SSGI_NormalFromDerivatives(dx,dy,shading);
}
#endif
