#ifdef VANS_PARTICLE_GI
#extension GL_EXT_nonuniform_qualifier : require
#endif
#include "../Transparency/TransparencyRecordLayout.h"

#include "../Common/CameraData.glsl"
#include "ParticleFrameSelection.glsl"

// ── Quad 顶点（binding 0，per-vertex）────────────────────────────────────
layout(location = 0) in vec3 inLocalPos;
layout(location = 1) in vec2 inUV;

// ── 实例数据（binding 1，per-instance）──────────────────────────────────
layout(location = 2) in vec3  instWorldPos;
layout(location = 3) in float instSize;
layout(location = 4) in vec4  instColor;
layout(location = 5) in float instRotation;
layout(location = 6) in float instFrameIndex;
layout(location = 7) in uvec2 instPadding;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragUV;
layout(location = 2) out vec3 fragWorldPos;
layout(location = 3) flat out vec3 fragBillboardRight;
layout(location = 4) flat out vec3 fragBillboardUp;
layout(location = 5) flat out vec3 fragBillboardForward;
layout(location = 16) flat out vec3 fragFramePair;

layout(push_constant) uniform ParticleSixWayPushConst
{
    vec4 spriteSheetParams;     // x: columns, y: rows
    vec4 sixWayParams0;         // x: direct, y: ambient, z: emissive, w: absorption
    vec4 sixWayParams1;         // x: remapMin, y: remapMax, z: alphaCutoff
    vec4 sixWaySampling;        // x: receive shadows, y: blend frames
#include "../Particle/ParticleCaptureDraw.glsl"
} pushConst;

#include "../Particle/ParticleCaptureVertex.glsl"
#ifdef VANS_PARTICLE_GI
#include "ParticleSixWayGI.glsl"
#endif
void main()
{
#ifdef VANS_PARTICLE_CAPTURE
    ExportParticleCaptureKey(pushConst.captureDraw);
#endif
    vec3 camRight = normalize(vec3(ViewMatrix[0][0], ViewMatrix[1][0], ViewMatrix[2][0]));
    vec3 camUp    = normalize(vec3(ViewMatrix[0][1], ViewMatrix[1][1], ViewMatrix[2][1]));
    vec3 camForward = normalize(-vec3(ViewMatrix[0][2], ViewMatrix[1][2], ViewMatrix[2][2]));

    float cosR = cos(instRotation);
    float sinR = sin(instRotation);
    vec2 rotLocal = vec2(
        inLocalPos.x * cosR - inLocalPos.y * sinR,
        inLocalPos.x * sinR + inLocalPos.y * cosR
    );

    vec3 worldPos = instWorldPos
        + camRight * rotLocal.x * instSize
        + camUp    * rotLocal.y * instSize;

    bool projected = pushConst.spriteSheetParams.z < 0.0;
    bool model=pushConst.spriteSheetParams.z>0.5;
    if (model)
        worldPos=instWorldPos+instSize*vec3(rotLocal,inLocalPos.z);
    else if (projected)
        worldPos = instWorldPos + ParticleAxisOffset(inLocalPos.xy,camRight,camUp,
            vec3(ViewMatrix[0][2],ViewMatrix[1][2],ViewMatrix[2][2]),cosR,sinR,instSize,instPadding.x);
    gl_Position = VPMatrix * vec4(worldPos, 1.0);
#ifdef VANS_PARTICLE_CAPTURE
    if(transparencyFrame.mode==VANS_TRANSPARENCY_MODE_CAPTURE)
    {
    ParticlePreviousInstance previous=ReadPreviousParticle(pushConst.captureDraw);
    vec3 oldWorld;
    if (model)
    {
        float c=cos(previous.rotation),s=sin(previous.rotation);
        oldWorld=previous.position+previous.size*vec3(mat2(c,s,-s,c)*inLocalPos.xy,inLocalPos.z);
    }
    else oldWorld=PreviousBillboardWorld(previous,inLocalPos.xy,true,projected);
    TransparencyExportWorldMotion(vec4(worldPos,1.0),vec4(oldWorld,1.0),previous.policy);
    }
#endif

    float cols = max(pushConst.spriteSheetParams.x, 1.0);
    float rows = max(pushConst.spriteSheetParams.y, 1.0);
    fragFramePair = ParticleFramePair(instFrameIndex, cols * rows, pushConst.sixWaySampling.y > 0.5);
    fragUV = inUV;
    if (model)
    {
        // MeshLit 继续使用原图的网格 UV 和寻址模式，数组视图只暴露一层。
        float frame = fragFramePair.x;
        fragUV = (inUV + vec2(mod(frame,cols),floor(frame/cols))) / vec2(cols,rows);
        fragFramePair = vec3(0);
    }

    fragColor = instColor;
    fragWorldPos = worldPos;
    // 方向图跟随面片旋转，正 Z 是沿相机视线的背面。
    fragBillboardRight = camRight * cosR + camUp * sinR;
    fragBillboardUp = camUp * cosR - camRight * sinR;
    fragBillboardForward = camForward;
    if (model)
    {
        fragBillboardRight=vec3(1,0,0);
        fragBillboardUp=vec3(0,1,0);
        fragBillboardForward=vec3(0,0,1);
    }
    else if (projected)
    {
        vec3 axis = ParticleLongAxis(camRight,camUp,-camForward,cosR,sinR,instPadding.x);
        if (dot(axis,axis)>1.e-12)
        {
            fragBillboardUp = normalize(axis);
            fragBillboardForward = normalize(cross(fragBillboardUp,fragBillboardRight));
        }
    }
#ifdef VANS_PARTICLE_GI
#ifdef VANS_PARTICLE_CAPTURE
    if (transparencyFrame.mode == VANS_TRANSPARENCY_MODE_CAPTURE)
#endif
    {
        float height = projected ? length(unpackHalf2x16(instPadding.x)) : abs(instSize);
        vec3 extent = 0.5 * (abs(fragBillboardRight * instSize) + abs(fragBillboardUp * height));
        if (!model && ParticleRequiresLocalGI(instWorldPos, extent, max(abs(instSize), height)))
        {
            for (int i = 0; i < 6; ++i) particleIndirect[i] = vec4(0.0);
            particleIndirect[0].w = -1.0;
        }
        else
            ParticleSampleIndirect(worldPos, mat3(fragBillboardRight, fragBillboardUp, fragBillboardForward), particleIndirect);
    }
#endif
}
