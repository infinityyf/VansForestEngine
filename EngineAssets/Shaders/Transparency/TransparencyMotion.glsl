#ifndef VANS_TRANSPARENCY_MOTION_GLSL
#define VANS_TRANSPARENCY_MOTION_GLSL
#include "TransparencyMotionMath.glsl"
#include "TransparencyFrame.glsl"
#if defined(GL_VERTEX_SHADER)
layout(location=12) out vec4 transparencyCurrentClip;
layout(location=13) out vec4 transparencyPreviousClip;
layout(location=14) out vec2 transparencyMotionConfidence;
void TransparencyExportWorldMotion(vec4 currentWorld,vec4 previousWorld,uint policy)
{
    transparencyCurrentClip=vec4(0.0);transparencyPreviousClip=vec4(0.0);
    transparencyMotionConfidence=vec2(0.0);
    if(transparencyFrame.mode!=VANS_TRANSPARENCY_MODE_CAPTURE) return;
    transparencyCurrentClip=UnjitteredVPMatrix*currentWorld;
    transparencyPreviousClip=LastUnjitteredVPMatrix*previousWorld;
    transparencyMotionConfidence=vec2((policy&VANS_TRANSPARENCY_MOTION_VALID)!=0u ? 1.0 : 0.0,
        (policy&VANS_TRANSPARENCY_MOTION_UNSTABLE)!=0u ? 1.0 : 0.0);
}
#ifdef VANS_TRANSPARENCY_GEOMETRY_MOTION
void TransparencyExportGeometryMotion(vec4 currentWorld,vec4 originalLocal,uint transformIndex,uint featureMask)
{
    if(transparencyFrame.mode!=VANS_TRANSPARENCY_MODE_CAPTURE)
    { TransparencyExportWorldMotion(currentWorld,vec4(0.0),0u);return; }
    vec4 previousLocal=originalLocal;
    VansApplyPreviousVertexPositionDeformation(previousLocal,featureMask);
    TransparencyExportWorldMotion(currentWorld,ModelBuffer.transforms[transformIndex].PrevModelMatrix*previousLocal,
        VANS_TRANSPARENCY_MOTION_VALID);
}
#endif
#elif defined(GL_FRAGMENT_SHADER)
layout(location=12) in vec4 transparencyCurrentClip;
layout(location=13) in vec4 transparencyPreviousClip;
layout(location=14) in vec2 transparencyMotionConfidence;
bool TransparencyGeometryMotionValid()
{ return TransparencyMotionClipsValid(transparencyCurrentClip,transparencyPreviousClip,transparencyMotionConfidence); }
vec2 TransparencyGeometryMotion()
{ return TransparencyMotionFromClips(transparencyCurrentClip,transparencyPreviousClip,transparencyMotionConfidence); }
uint TransparencyGeometryMotionPolicy()
{ return TransparencyMotionPolicyFromClips(transparencyCurrentClip,transparencyPreviousClip,transparencyMotionConfidence); }
#endif
#endif
