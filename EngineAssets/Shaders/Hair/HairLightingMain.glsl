#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "HairSurface.glsl"
#include "../Atmosphere/AtmosphereMediaComposition.glsl"
#ifdef HAIR_MEDIA_PREFIX
#include "HairMediaPrefix.glsl"
#endif
layout(location=0) in vec2 fragUV;
layout(location=1) in vec3 normalWS;
layout(location=2) in vec3 tangentWS;
layout(location=3) in vec3 bitangentWS;
layout(location=4) in vec3 positionWS;
layout(location=0) out vec4 outHairColor;
layout(early_fragment_tests) in;
void main()
{
    float alpha=HairCoverage(fragUV);
    if(alpha<=0.0001) discard;
    vec3 rawRadiance=EvaluateHairSurfaceRadiance(fragUV,normalWS,tangentWS,bitangentWS,positionWS);
    vec3 radiance;
#ifdef HAIR_MEDIA_PREFIX
    // Deliberately unmapped tiles have no prefix. Do not invalidate other tiles.
    if (TransparencyTilePage(uvec2(gl_FragCoord.xy),transparencyFrame.tileColumns)<transparencyFrame.activeTileCapacity)
    {
        if (!CompositeHairMediaRadiance(rawRadiance,radiance)) discard;
    }
    else
#endif
        radiance=CompositeAtmosphereSurfaceRadiance(gl_FragCoord.xy/ScreenParams.xy,positionWS,rawRadiance);
    // ShortCut 近层加权颜色；总覆盖率由所有片元累计，不会因近层容量截断。
    outHairColor=vec4(radiance*alpha,alpha);
}
