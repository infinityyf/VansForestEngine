#include "../Transparency/TransparencyRecordLayout.h"

#include "../Common/CameraData.glsl"

// ── Quad 顶点（binding 0，per-vertex） ────────────────────────────────────
layout(location = 0) in vec3 inLocalPos;   // 贴片绑定 vec2，缺失的 Z 按 Vulkan 规则补零
layout(location = 1) in vec2 inUV;         // 基础 UV

// ── 实例数据（binding 1，per-instance） ──────────────────────────────────
// 与 VansParticleInstanceData 保持一一对应（48 字节 stride）
layout(location = 2) in vec3  instWorldPos;    // m_WorldPosition
layout(location = 3) in float instSize;        // m_Size
layout(location = 4) in vec4  instColor;       // m_Color (rgba)
layout(location = 5) in float instRotation;    // m_Rotation（弧度）
layout(location = 6) in float instFrameIndex;  // m_FrameIndex（精灵动画帧）
layout(location = 7) in uvec2 instPadding;

// ── 输出到片元着色器 ─────────────────────────────────────────────────────
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragUV;
layout(location = 2) out vec3 fragWorldPos;

// ── Push Constants（精灵表列/行数） ─────────────────────────────────────
layout(push_constant) uniform ParticlePushConst
{
    // 精灵动画表参数：(列数, 行数, 未用, 未用)
    vec4 spriteSheetParams;
#include "../Particle/ParticleCaptureDraw.glsl"
} pushConst;

#include "../Particle/ParticleCaptureVertex.glsl"
vec3 ParticleModelWorld(vec3 center,float size,float angle)
{
    float c=cos(angle),s=sin(angle);
    vec2 xy=mat2(c,s,-s,c)*inLocalPos.xy;
    return center+size*vec3(xy,inLocalPos.z);
}
void main()
{
#ifdef VANS_PARTICLE_CAPTURE
    ExportParticleCaptureKey(pushConst.captureDraw);
#endif
    // 相机的右向量和上向量（世界空间 Billboard）
    vec3 camRight = vec3(ViewMatrix[0][0], ViewMatrix[1][0], ViewMatrix[2][0]);
    vec3 camUp    = vec3(ViewMatrix[0][1], ViewMatrix[1][1], ViewMatrix[2][1]);

    // 旋转局部坐标（绕相机朝向旋转）
    float cosR = cos(instRotation);
    float sinR = sin(instRotation);
    vec2  rotLocal = vec2(
        inLocalPos.x * cosR - inLocalPos.y * sinR,
        inLocalPos.x * sinR + inLocalPos.y * cosR
    );

    // 世界空间 Billboard 扩展
    vec3 worldPos = instWorldPos
        + camRight * rotLocal.x * instSize
        + camUp    * rotLocal.y * instSize;

    bool projected = pushConst.spriteSheetParams.z < 0.0;
    bool mesh = pushConst.spriteSheetParams.z > 0.0;
    if (mesh) worldPos=ParticleModelWorld(instWorldPos,instSize,instRotation);
    else if (projected)
        worldPos = instWorldPos + ParticleAxisOffset(inLocalPos.xy,camRight,camUp,
            vec3(ViewMatrix[0][2],ViewMatrix[1][2],ViewMatrix[2][2]),cosR,sinR,instSize,instPadding.x);
    gl_Position = VPMatrix * vec4(worldPos, 1.0);
#ifdef VANS_PARTICLE_CAPTURE
    if(transparencyFrame.mode==VANS_TRANSPARENCY_MODE_CAPTURE)
    {
    ParticlePreviousInstance previous=ReadPreviousParticle(pushConst.captureDraw);
    vec3 old=mesh ? ParticleModelWorld(previous.position,previous.size,previous.rotation)
                  : PreviousBillboardWorld(previous,inLocalPos.xy,false,projected);
    TransparencyExportWorldMotion(vec4(worldPos,1.0),vec4(old,1.0),previous.policy);
    }
#endif

    // ── 精灵动画 UV 偏移 ─────────────────────────────────────────────────
    float cols      = max(pushConst.spriteSheetParams.x, 1.0);
    float rows      = max(pushConst.spriteSheetParams.y, 1.0);
    float totalFrames = cols * rows;
    int   frame     = int(mod(instFrameIndex, totalFrames));
    float col       = float(frame  % int(cols));
    float row       = float(frame  / int(cols));

    vec2 frameSize  = vec2(1.0 / cols, 1.0 / rows);
    fragUV = (inUV + vec2(col, row)) * frameSize;

    fragColor = instColor;
    fragWorldPos = worldPos;
}
