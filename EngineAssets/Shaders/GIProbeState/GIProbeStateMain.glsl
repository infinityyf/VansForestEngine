#extension GL_GOOGLE_include_directive : require

#include "../Common/Common.glsl"
#include "../GI/GIProbeUpdateCommon.glsl"
#include "../GI/GIProbeHit.glsl"
#define GI_WORK_SET 0
#define GI_WORK_BINDING 3
#define GI_LAYOUT_SET 0
#define GI_LAYOUT_BINDING 4
#include "../GI/GIProbeLayoutData.glsl"
#include "../GI/GIProbeWorkData.glsl"

#include "../GI/GIProbeStateDispatchLayout.h"
layout(local_size_x = GI_PROBE_STATE_WORKGROUP_SIZE_X, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer HitPositionBuffer { float hitDistance[]; } hitPositions;
layout(set = 0, binding = 1, std430) readonly buffer HitNormalBuffer { f16vec4 hitNormal[]; } hitNormals;

#include "../GI/GIProbeStateData.glsl"
layout(set = 0, binding = 2, std430) buffer ProbeStateBuffer { GIProbeState states[]; } probeStates;

layout(set = 0, binding = 5, std430) writeonly buffer ProbeFeedbackBuffer { uvec4 records[]; } feedback;
#ifdef GI_WORLD_ENABLED
layout(set = 0, binding = 6, std430) readonly buffer RadianceBuffer { f16vec4 values[]; } radiance;
#endif

#include "../GI/GIProbeDispatch.glsl"

shared vec4 geometryReduction[GI_PROBE_STATE_WORKGROUP_SIZE_X];
shared uvec4 statusReduction[GI_PROBE_STATE_WORKGROUP_SIZE_X];
shared uvec2 nearestRayReduction[GI_PROBE_STATE_WORKGROUP_SIZE_X];

void main()
{
    uint activeLinear = gl_WorkGroupID.x + gl_WorkGroupID.y * gl_NumWorkGroups.x;
    if (activeLinear >= giProbeWork.header.x) return;
    uint lane=gl_LocalInvocationIndex;
    uvec4 work = giProbeWork.entries[activeLinear].scheduling;
    if((work.w&GI_WORK_DEFERRED)!=0u)
    {
        if(lane==0u)feedback.records[activeLinear]=uvec4(work.x,GI_FEEDBACK_DEFERRED,GI_WorkRayCount(activeLinear),work.z);
        return;
    }
    uint rays = GI_WorkRayCount(activeLinear);
    uint reuseStatus=((work.w&GI_WORK_REUSE_GEOMETRY)!=0u?GI_FEEDBACK_GEOMETRY_REUSED:0u)|
        ((work.w&GI_WORK_STARTUP)!=0u?GI_FEEDBACK_STARTUP:0u);
    uint offset = GI_WorkRayOffset(activeLinear);
    uint stateAddress=GI_ProbeStateAddress(giProbeWork.header.z,work.x);
    GIProbeState state = probeStates.states[stateAddress];
    if((work.w&GI_WORK_SUPPORT_VALIDATED)==0u && !GI_ProbeUpdateEligible(giProbeWork.header.z,work.x,state.relocationAndConfidence.xyz))
    {
        if(lane==0u)feedback.records[activeLinear]=uvec4(work.x,GI_FEEDBACK_DEFERRED,GI_WorkRayCount(activeLinear),work.z);
        return;
    }
    float cell = giProbeWork.header.w != 0u ? GI_LayoutPosition(giProbeWork.header.z, work.x).w :
        min(giDispatch.gridParams.x, min(giDispatch.gridParams.y, giDispatch.gridParams.z));
    float clearance=cell*.1;
    vec3 spacing=giProbeWork.header.w!=0u?vec3(cell):giDispatch.gridParams.xyz;
    float localReach=length(spacing*.45);
    vec4 geometry=vec4(localReach,localReach,0,0);
    uvec4 status=uvec4(0);
    uvec2 nearestRay=uvec2(0xffffffffu);
    // 一个工作组处理一个 probe，连续线程读取连续方向；恢复的完整几何同样参与状态归约。
    for(uint ray=lane;ray<rays;ray+=GI_PROBE_STATE_WORKGROUP_SIZE_X)
    {
        float distance=hitPositions.hitDistance[offset+ray];
#ifdef GI_WORLD_ENABLED
        if(distance<-1.5)
        {
            status.y=1u;status.z=1u;status.x|=GI_TraceFailureStatus(distance);
        }
        float validity=float(radiance.values[offset+ray].w);
        uint lightingFailure=GI_LightingFailureStatus(validity);
        status.y|=validity<0.0?1u:0u;
        status.z|=(lightingFailure&GI_FEEDBACK_PRIMARY_FAILURE_MASK)!=0u?1u:0u;
        status.x|=lightingFailure;
#endif
        if(distance<0.0)continue;
        float facing=float(hitNormals.hitNormal[offset+ray].w);
        bool backface=facing<0.0;
        if(backface)
        {
            // 薄体素仍参与原有局部 relocation，但不能证明 probe 位于封闭建筑内部。
            if(GI_ProbeClosedBackface(facing))geometry.z+=GI_ProbeRaySolidAngle(ray,rays);
            if(distance<clearance)++status.w;
            if(distance<geometry.y){geometry.y=distance;nearestRay.y=ray;}
        }
        else if(distance<geometry.x){geometry.x=distance;nearestRay.x=ray;}
    }
    geometryReduction[lane]=geometry;statusReduction[lane]=status;nearestRayReduction[lane]=nearestRay;
    barrier();
    for(uint width=GI_PROBE_STATE_WORKGROUP_SIZE_X/2u;width>0u;width>>=1u)
    {
        if(lane<width)
        {
            vec4 right=geometryReduction[lane+width];uvec2 rightRay=nearestRayReduction[lane+width];
            vec4 left=geometryReduction[lane];uvec2 leftRay=nearestRayReduction[lane];
            // 相同距离仍选择原顺序中最小 ray index，保留 relocation 的确定性。
            if(right.x<left.x || (right.x==left.x && rightRay.x<leftRay.x))
                {left.x=right.x;leftRay.x=rightRay.x;}
            if(right.y<left.y || (right.y==left.y && rightRay.y<leftRay.y))
                {left.y=right.y;leftRay.y=rightRay.y;}
            left.z+=right.z;
            geometryReduction[lane]=left;nearestRayReduction[lane]=leftRay;
            statusReduction[lane].xyz|=statusReduction[lane+width].xyz;
            statusReduction[lane].w+=statusReduction[lane+width].w;
        }
        barrier();
    }
    if(lane!=0u)return;
    uint failures=statusReduction[0].x;
    bool incomplete=statusReduction[0].y!=0u;
#ifdef GI_WORLD_ENABLED
    if(incomplete)
    {feedback.records[activeLinear]=uvec4(work.x,failures|reuseStatus,rays,work.z);return;}
#endif
    // 几何缓存可先于照明完成；重试必须按缓存的实际追踪位置重新发布分类和偏移。
    // 缓存恢复已经核对当前目标偏移，不可把旧照明状态当成本次几何结果。
    vec3 traceOffset = state.relocationAndConfidence.xyz;
    // 只修正局部表面间隙。远处几何不能驱动采样原点持续漂移。
    uint closeBackfaces=statusReduction[0].w;
    float backfaceSolidAngle=geometryReduction[0].z;
    float closestFront=geometryReduction[0].x,closestBack=geometryReduction[0].y;
    vec3 frontDirection=nearestRayReduction[0].x!=0xffffffffu?GI_ProbeRayDirection(nearestRayReduction[0].x,rays):vec3(0);
    vec3 backDirection=nearestRayReduction[0].y!=0xffffffffu?GI_ProbeRayDirection(nearestRayReduction[0].y,rays):vec3(0);
    // miss 同样属于球面覆盖；少数远处背面不能被放大成墙内证据。
    float ratio = backfaceSolidAngle / (4.0 * PI);
    vec3 target = traceOffset;
    // 背面表面在射线前方，脱离局部实体应沿射线越过表面；正面则沿反方向留出间隙。
    if (closestBack < closestFront)
        target += backDirection * (closestBack + clearance);
    else if (closestFront < clearance)
        target -= frontDirection * (clearance - closestFront);
    // 约束整体位移，保留方向；达到间隙后保持原点，不再追逐远处命中或拉回初始点。
    float normalizedDistance = length(target / spacing);
    if (normalizedDistance > 0.45) target *= 0.45 / normalizedDistance;
    bool moved = length(target - traceOffset) > cell * 0.002;
    // 这里只累计几何采样历史；改灯不能重新预热距离可见性。
    // 图集发布在本次实际追踪位置，目标偏移仅供下一批射线使用。
    // 完整发布与几何贡献资格分离。墙内 Probe 继续更新和 relocation，逃出后正常恢复。
    // 封闭实体与地形背面统一分类；世界体素薄层已经在球面积分时排除。
    float contributes = ratio > 0.25 ? 0.0 : 1.0;
    state.traceOffsetAndBackface = vec4(traceOffset, ratio);
    state.relocationAndConfidence = vec4(moved ? target : traceOffset, contributes);
    state.metadata = uvec4(1u, giProbeWork.arena.z, rays, closeBackfaces);
    if(GI_LayoutIsFixedWorld())state.metadata.w=GI_ProbeSlotGeneration(giProbeWork.header.z,work.x);
    probeStates.states[stateAddress] = state;
    uint feedbackStatus=GI_FEEDBACK_COMPLETE;
    feedback.records[activeLinear] = uvec4(work.x, feedbackStatus|reuseStatus, rays, work.z);
}
