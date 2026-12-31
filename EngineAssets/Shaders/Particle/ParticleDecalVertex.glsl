#include "../Transparency/TransparencyRecordLayout.h"
#include "../Common/CameraData.glsl"
layout(location=0) in vec2 corner;
layout(location=2) in vec3 center;
layout(location=3) in float size;
layout(location=4) in vec4 tint;
layout(location=5) in float angle;
layout(location=0) flat out vec4 centerSize;
layout(location=1) flat out vec4 color;
layout(location=2) flat out vec2 rotation;
layout(push_constant) uniform StampParams
{
    vec4 data;
#include "ParticleCaptureDraw.glsl"
} stamp;
#include "ParticleCaptureVertex.glsl"
#ifdef VANS_PARTICLE_CAPTURE
layout(location=3) flat out vec4 oldCenter;
layout(location=4) flat out vec3 oldRotation;
#endif
void main()
{
    centerSize=vec4(center,abs(size));
    color=tint;
    rotation=vec2(cos(angle),sin(angle));
    // Conservative screen rectangle of the same world-space box used by the coverage planner.
    vec2 low=vec2(1.0), high=vec2(-1.0);
    bool crossesEye=false, inFront=false;
    for (int i=0;i<8;++i)
    {
        vec3 signs=mix(vec3(-1),vec3(1),notEqual(ivec3(i)&ivec3(1,2,4),ivec3(0)));
        vec4 clip=VPMatrix*vec4(center+abs(size)*signs,1);
        if (clip.w<=0.00001) {crossesEye=true; continue;}
        vec2 ndc=clip.xy/clip.w;
        low=min(low,ndc); high=max(high,ndc);
        inFront=true;
    }
    if (crossesEye) {low=vec2(-1);high=vec2(1);}
    vec2 xy=mix(clamp(low,-1.0,1.0),clamp(high,-1.0,1.0),corner+.5);
    gl_Position=vec4(inFront ? xy : vec2(-2),0,1);
#ifdef VANS_PARTICLE_CAPTURE
    ExportParticleCaptureKey(stamp.captureDraw);
    oldCenter=vec4(0);
    oldRotation=vec3(0);
    if (transparencyFrame.mode==VANS_TRANSPARENCY_MODE_CAPTURE)
    {
        ParticlePreviousInstance old=ReadPreviousParticle(stamp.captureDraw);
        oldCenter=vec4(old.position,abs(old.size));
        oldRotation=vec3(cos(old.rotation),sin(old.rotation),float(old.policy));
    }
#endif
}
