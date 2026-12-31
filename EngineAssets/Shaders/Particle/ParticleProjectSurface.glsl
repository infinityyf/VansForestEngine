// Project fragments supply only the material function. The particle system owns
// atlas sampling, transparency identity, motion and the pass-specific composite.
#include "ParticleSurface.glsl"
// Optional samplers. Active reads require detailGuid / maskGuid in projectShader.
layout(set=1,binding=1) uniform sampler2D particleDetailTex;
layout(set=1,binding=2) uniform sampler2D particleMaskTex;
layout(push_constant) uniform ParticleMaterial
{
    layout(offset=16) vec4 slots[4];
} particleMaterial;

vec4 ShadeParticle(vec4 color, vec2 uv, vec3 position, vec4 inputs[4]);

#ifdef VANS_PARTICLE_CAPTURE
#include "ParticleTransparency.glsl"
layout(early_fragment_tests) in;
#else
layout(location=0) out vec4 outColor;
#endif

void main()
{
    vec4 color=ShadeParticle(EvaluateParticleSurface(),fragUV,fragWorldPos,particleMaterial.slots);
    color.a=clamp(color.a,0.0,1.0);
    if (color.a<0.001) discard;
#ifdef VANS_PARTICLE_CAPTURE
    CaptureParticleSurface(color,VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND,color.a);
#else
    vec2 uv=gl_FragCoord.xy/max(ScreenParams.xy,vec2(1.0));
    outColor=vec4(CompositeAtmosphereSurfaceRadiance(uv,fragWorldPos,color.rgb),color.a);
#endif
}
