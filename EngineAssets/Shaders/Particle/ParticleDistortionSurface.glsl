#include "ParticleSurface.glsl"
layout(set=1,binding=1) uniform sampler2D depthImage;
layout(set=1,binding=2) uniform sampler2D opaqueRadiance;
layout(push_constant) uniform OffsetParams {vec4 data;} offsetParams;
#ifdef VANS_PARTICLE_CAPTURE
#include "ParticleTransparency.glsl"
layout(early_fragment_tests) in;
#else
layout(location=0) out vec4 outColor;
#endif
void main()
{
    vec4 field=texture(particleTex,fragUV);
    vec2 offset=field.rg*2.0-1.0;
    // Treat both 127 and 128 as neutral bytes in a linear RG field.
    offset=sign(offset)*max(abs(offset)-vec2(1.0/255.0+1e-6),vec2(0));
    offset*=offsetParams.data.w;
    float alpha=clamp(field.a*fragColor.a,0.0,1.0);
    if (alpha<.004 || dot(offset,offset)<1e-6) discard;
    vec2 size=max(ScreenParams.xy,vec2(1));
    vec2 uv=gl_FragCoord.xy/size;
    vec2 target=clamp(gl_FragCoord.xy+offset,vec2(.5),size-.5)/size;
    // Do not pull foreground silhouettes into a surface behind them.
    float z=textureLod(depthImage,target,0).r;
    if (z+1e-6 < gl_FragCoord.z) discard;
    vec3 radiance=textureLod(opaqueRadiance,target,0).rgb;
#ifdef VANS_PARTICLE_CAPTURE
    CaptureParticleSurface(vec4(radiance,alpha),VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND,alpha);
#else
    outColor=vec4(CompositeAtmosphereSurfaceRadiance(uv,fragWorldPos,radiance),alpha);
#endif
}
