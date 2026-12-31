// 同时用于当前帧和上一帧。各帧使用自己上传的轴与对应相机，保持历史运动一致。
vec3 ParticleLongAxis(vec3 right, vec3 up, vec3 viewZ, float c, float s, uint packedAxis)
{
    vec2 span = unpackHalf2x16(packedAxis);
    return (up*c-right*s)*span.x + viewZ*span.y;
}

vec3 ParticleAxisOffset(vec2 local, vec3 right, vec3 up, vec3 viewZ, float c, float s,
                        float width, uint packedAxis)
{
    return (right*c+up*s)*(width*local.x) + ParticleLongAxis(right,up,viewZ,c,s,packedAxis)*local.y;
}

#ifdef VANS_PARTICLE_CAPTURE
#include "../Transparency/TransparencyMotion.glsl"
layout(location=15) flat out uint fragCapturePrimitiveBase;
layout(std430,set=1,binding=4) readonly buffer ParticleRenderHistory { uint particleHistory[]; };
struct ParticlePreviousInstance { vec3 position;float size;float rotation;uvec2 card;uint policy; };
ParticlePreviousInstance ReadPreviousParticle(uvec4 draw)
{
    ParticlePreviousInstance value=ParticlePreviousInstance(vec3(0.0),0.0,0.0,uvec2(0u),0u);
    uint stride=draw.w==2u ? 6u : 13u;
    uint base=draw.z+uint(gl_InstanceIndex)*stride;
    if(draw.w==0u || base>uint(particleHistory.length()) || stride>uint(particleHistory.length())-base) return value;
    value.position=uintBitsToFloat(uvec3(particleHistory[base],particleHistory[base+1u],particleHistory[base+2u]));
    value.size=uintBitsToFloat(particleHistory[base+3u]);
    if (draw.w==2u)
    {
        value.rotation=uintBitsToFloat(particleHistory[base+4u]);
        value.policy=particleHistory[base+5u];
        return value;
    }
    value.rotation=uintBitsToFloat(particleHistory[base+8u]);
    value.card=uvec2(particleHistory[base+10u],particleHistory[base+11u]);value.policy=particleHistory[base+12u];return value;
}
vec3 PreviousBillboardWorld(ParticlePreviousInstance value,vec2 local,bool normalized,bool projected)
{
    vec3 right=vec3(LastViewMatrix[0][0],LastViewMatrix[1][0],LastViewMatrix[2][0]);
    vec3 up=vec3(LastViewMatrix[0][1],LastViewMatrix[1][1],LastViewMatrix[2][1]);
    if(normalized) { right=normalize(right);up=normalize(up); }
    float c=cos(value.rotation),s=sin(value.rotation);
    if (projected)
        return value.position+ParticleAxisOffset(local,right,up,
            vec3(LastViewMatrix[0][2],LastViewMatrix[1][2],LastViewMatrix[2][2]),c,s,value.size,value.card.x);
    vec2 rotated=vec2(local.x*c-local.y*s,local.x*s+local.y*c);
    return value.position+right*rotated.x*value.size+up*rotated.y*value.size;
}
void ExportParticleCaptureKey(uvec4 draw)
{
    fragCapturePrimitiveBase=draw.x+uint(gl_InstanceIndex)*draw.y;
    transparencyCurrentClip=vec4(0.0);transparencyPreviousClip=vec4(0.0);transparencyMotionConfidence=vec2(0.0);
}
#endif
