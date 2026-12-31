#include "../Transparency/TransparencyRecordLayout.h"
#include "../Common/CameraData.glsl"
layout(location=0) in vec2 inLocalPos;
layout(location=1) in vec2 inUV;
layout(location=2) in vec3 instWorldPos;
layout(location=3) in float instSize;
layout(location=4) in vec4 instColor;
layout(location=5) in float instRotation;
layout(location=6) in float instFrameIndex;
layout(location=7) in uvec2 instCardData;
layout(push_constant) uniform CardParameters { vec4 sheet; vec4 style; vec4 material; vec4 breakup; 
#include "../Particle/ParticleCaptureDraw.glsl"
} card;
layout(location=0) out vec4 fragColor;
layout(location=1) out vec2 fragUV;
layout(location=2) out vec3 fragWorldPos;
layout(location=3) out vec2 fragNextUV;
layout(location=4) out float fragPhase;
layout(location=5) out vec2 fragLocalUV;
layout(location=6) out vec2 fragCardData;
vec3 DecodeNormal(vec2 oct)
{
    vec3 n=vec3(oct,1.0-abs(oct.x)-abs(oct.y));
    if(n.z<0.0) n.xy=(1.0-abs(n.yx))*mix(vec2(-1),vec2(1),greaterThanEqual(n.xy,vec2(0)));
    return normalize(n);
}
vec2 SheetUV(float frame)
{
    float columns=max(card.sheet.x,1.0);
    float bounded=clamp(frame,0.0,columns*max(card.sheet.y,1.0)-1.0);
    return (inUV+vec2(mod(bounded,columns),floor(bounded/columns)))/max(card.sheet.xy,vec2(1));
}
#include "../Particle/ParticleCaptureVertex.glsl"
void main()
{
#ifdef VANS_PARTICLE_CAPTURE
    ExportParticleCaptureKey(card.captureDraw);
#endif
    vec3 right=vec3(ViewMatrix[0][0],ViewMatrix[1][0],ViewMatrix[2][0]);
    vec3 up=vec3(ViewMatrix[0][1],ViewMatrix[1][1],ViewMatrix[2][1]);
    vec3 normal=DecodeNormal(unpackSnorm2x16(instCardData.x));
    if(card.sheet.z>0.5)
    {
        if(card.sheet.z>1.5)
        {
            up=vec3(0,1,0)-normal*normal.y;
            if(dot(up,up)<0.00001) up=vec3(0,0,-1)-normal*(-normal.z);
            up=normalize(up); right=normalize(cross(up,normal));
        }
        else
        {
            right=cross(normal,cameraPosition.xyz-instWorldPos);
            if(dot(right,right)<0.00001) right=cross(normal,abs(normal.z)<0.9 ? vec3(0,0,1) : vec3(1,0,0));
            right=normalize(right); up=normal;
        }
    }
    float c=cos(instRotation),s=sin(instRotation);
    vec2 local=vec2(c*inLocalPos.x-s*inLocalPos.y,s*inLocalPos.x+c*inLocalPos.y);
    local.y+=card.sheet.w;
    vec3 world=instWorldPos+instSize*(right*local.x+up*local.y/max(card.style.x,0.01));
    vec2 axisUV=vec2(inLocalPos.x,(inLocalPos.y+card.sheet.w)/max(card.style.x,0.01));
    if (card.sheet.z<0.0)
        world=instWorldPos+ParticleAxisOffset(axisUV,right,up,
            vec3(ViewMatrix[0][2],ViewMatrix[1][2],ViewMatrix[2][2]),c,s,instSize,instCardData.x);
    gl_Position=VPMatrix*vec4(world,1);
#ifdef VANS_PARTICLE_CAPTURE
    if(transparencyFrame.mode==VANS_TRANSPARENCY_MODE_CAPTURE)
    {
    ParticlePreviousInstance previous=ReadPreviousParticle(card.captureDraw);
    vec3 previousRight=vec3(LastViewMatrix[0][0],LastViewMatrix[1][0],LastViewMatrix[2][0]);
    vec3 previousUp=vec3(LastViewMatrix[0][1],LastViewMatrix[1][1],LastViewMatrix[2][1]);
    vec3 previousNormal=DecodeNormal(unpackSnorm2x16(previous.card.x));
    if(card.sheet.z>0.5)
    {
        if(card.sheet.z>1.5)
        {
            previousUp=vec3(0,1,0)-previousNormal*previousNormal.y;
            if(dot(previousUp,previousUp)<0.00001) previousUp=vec3(0,0,-1)-previousNormal*(-previousNormal.z);
            previousUp=normalize(previousUp);previousRight=normalize(cross(previousUp,previousNormal));
        }
        else
        {
            vec3 previousCamera=uintBitsToFloat(uvec3(particleHistory[0],particleHistory[1],particleHistory[2]));
            previousRight=cross(previousNormal,previousCamera-previous.position);
            if(dot(previousRight,previousRight)<0.00001) previousRight=cross(previousNormal,abs(previousNormal.z)<0.9 ? vec3(0,0,1) : vec3(1,0,0));
            previousRight=normalize(previousRight);previousUp=previousNormal;
        }
    }
    float previousC=cos(previous.rotation),previousS=sin(previous.rotation);
    vec2 previousLocal=vec2(previousC*inLocalPos.x-previousS*inLocalPos.y,previousS*inLocalPos.x+previousC*inLocalPos.y);
    previousLocal.y+=card.sheet.w;
    vec3 previousWorld=previous.position+previous.size*(previousRight*previousLocal.x+previousUp*previousLocal.y/max(card.style.x,0.01));
    if (card.sheet.z<0.0)
        previousWorld=previous.position+ParticleAxisOffset(axisUV,previousRight,previousUp,
            vec3(LastViewMatrix[0][2],LastViewMatrix[1][2],LastViewMatrix[2][2]),
            previousC,previousS,previous.size,previous.card.x);
    TransparencyExportWorldMotion(vec4(world,1),vec4(previousWorld,1),previous.policy);
    }
#endif
    fragUV=SheetUV(floor(instFrameIndex));
    fragNextUV=SheetUV(floor(instFrameIndex)+1.0);
    fragPhase=fract(instFrameIndex);
    fragWorldPos=world;
    fragColor=instColor;
    fragLocalUV=inUV;
    fragCardData=unpackHalf2x16(instCardData.y);
}
