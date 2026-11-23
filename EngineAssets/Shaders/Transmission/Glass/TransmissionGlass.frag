#version 450
#extension GL_GOOGLE_include_directive : require
#define VANS_SURFACE_COOKIES
#extension GL_EXT_nonuniform_qualifier : enable

#include "TransmissionGlassSurface.glsl"
#include "../../Transparency/TransparencyFrame.glsl"
#include "../../Transparency/TransparencyMetadata.glsl"
layout(location = 0) out vec4 outColor;
layout(set=1,binding=14) uniform sampler2D sceneBackgroundColor;
void main()
{
    if (VansGetDrawData().passUser0 != 0)
    {
        uvec2 pixel = uvec2(gl_FragCoord.xy);
        if (any(greaterThanEqual(pixel, uvec2(transparencyFrame.width, transparencyFrame.height)))) discard;
        uvec2 tile = pixel / VANS_TRANSPARENCY_TILE_SIZE;
        uint page = transparencyMetadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile.y * transparencyFrame.tileColumns + tile.x];
        if (page != VANS_TRANSPARENCY_OVERFLOW_PAGE) discard;
    }
    GlassSurfaceEvaluation surface;
    EvaluateGlassSurface(true, surface);
    vec2 uv=gl_FragCoord.xy/max(ScreenParams.xy,vec2(1.0));
    vec3 ray=positionWS-cameraPosition.xyz;
    float distance=length(ray);
    vec3 S=vec3(0.0),tau=vec3(0.0);
    if(distance>1.0e-5) ExtractViewMediaInterval(uv,ray/distance,distance,S,tau);
    vec3 T=exp(-min(tau,vec3(80.0)));
    vec3 background=SceneBackgroundQueryRadiance(sceneBackgroundColor,surface.query.policy.xy,
        SceneColorLod(surface.roughness),surface.query.environmentRadiance,S,T,
        surface.query.policy.z<1.5 && surface.query.policy.w>0.0);
    float weight=surface.query.policy.w;
    vec3 source=surface.sourceRadiance+surface.transmission*surface.query.environmentRadiance*(1.0-weight);
    vec3 color=SceneBackgroundQuerySurface(source,surface.transmission*weight,1.0,background,S,T);
    outColor=vec4(color*surface.coverage,surface.coverage);
}
