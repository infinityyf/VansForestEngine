#include "../Transparency/TransparencyRecordLayout.h"
#include "../Common/CameraData.glsl"
layout(location=0) in vec3 inPosition;
layout(location=1) in vec4 inColor;
layout(location=2) in vec2 inUV;
layout(location=0) out vec4 fragColor;
layout(location=1) out vec2 fragUV;
layout(location=2) out vec3 fragWorldPos;
layout(push_constant) uniform RibbonParameters { vec4 parameters; 
#include "../Particle/ParticleCaptureDraw.glsl"
} ribbon;
#include "../Particle/ParticleCaptureVertex.glsl"
void main()
{
#ifdef VANS_PARTICLE_CAPTURE
    ExportParticleCaptureKey(ribbon.captureDraw);
#endif
    gl_Position = VPMatrix*vec4(inPosition,1);
#ifdef VANS_PARTICLE_CAPTURE
    if(transparencyFrame.mode==VANS_TRANSPARENCY_MODE_CAPTURE)
    {
    uint base=ribbon.captureDraw.z+uint(gl_VertexIndex)*4u;
    vec4 previous=vec4(inPosition,0.0);
    if(ribbon.captureDraw.w!=0u && base<=uint(particleHistory.length()) && 4u<=uint(particleHistory.length())-base)
        previous=uintBitsToFloat(uvec4(particleHistory[base],particleHistory[base+1u],particleHistory[base+2u],particleHistory[base+3u]));
    TransparencyExportWorldMotion(vec4(inPosition,1.0),vec4(previous.xyz,1.0),uint(previous.w));
    }
#endif
    fragColor = inColor; fragUV = inUV; fragWorldPos = inPosition;
}
