#ifdef VANS_PARTICLE_CAPTURE
#include "../Transparency/TransparencyMotion.glsl"
layout(location=15) flat out uint fragCapturePrimitiveBase;
layout(std430,set=1,binding=4) readonly buffer ParticleRenderHistory { uint particleHistory[]; };
struct ParticlePreviousInstance { vec3 position;float size;float rotation;uvec2 card;uint policy; };
ParticlePreviousInstance ReadPreviousParticle(uvec4 draw)
{
    ParticlePreviousInstance value=ParticlePreviousInstance(vec3(0.0),0.0,0.0,uvec2(0u),0u);
    uint base=draw.z+uint(gl_InstanceIndex)*13u;
    if(draw.w==0u || base>uint(particleHistory.length()) || 13u>uint(particleHistory.length())-base) return value;
    value.position=uintBitsToFloat(uvec3(particleHistory[base],particleHistory[base+1u],particleHistory[base+2u]));
    value.size=uintBitsToFloat(particleHistory[base+3u]);value.rotation=uintBitsToFloat(particleHistory[base+8u]);
    value.card=uvec2(particleHistory[base+10u],particleHistory[base+11u]);value.policy=particleHistory[base+12u];return value;
}
vec3 PreviousBillboardWorld(ParticlePreviousInstance value,vec2 local,bool normalized)
{
    vec3 right=vec3(LastViewMatrix[0][0],LastViewMatrix[1][0],LastViewMatrix[2][0]);
    vec3 up=vec3(LastViewMatrix[0][1],LastViewMatrix[1][1],LastViewMatrix[2][1]);
    if(normalized) { right=normalize(right);up=normalize(up); }
    float c=cos(value.rotation),s=sin(value.rotation);
    vec2 rotated=vec2(local.x*c-local.y*s,local.x*s+local.y*c);
    return value.position+right*rotated.x*value.size+up*rotated.y*value.size;
}
void ExportParticleCaptureKey(uvec4 draw)
{
    fragCapturePrimitiveBase=draw.x+uint(gl_InstanceIndex)*draw.y;
    transparencyCurrentClip=vec4(0.0);transparencyPreviousClip=vec4(0.0);transparencyMotionConfidence=vec2(0.0);
}
#endif
