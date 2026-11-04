#ifndef GI_PROBE_WORK_DATA_GLSL_INCLUDED
#define GI_PROBE_WORK_DATA_GLSL_INCLUDED
#include "GIProbeFeedbackStatus.glsl"

#include "GIProbeWorkTypes.glsl"

// 每项都是完整 probe 更新，统一射线步长，共享有上限的射线缓存。
#ifndef GI_WORK_ACCESS
#define GI_WORK_ACCESS readonly
#endif
layout(set = GI_WORK_SET, binding = GI_WORK_BINDING, std430) GI_WORK_ACCESS buffer GIProbeWorkBuffer
{
    uvec4 header; // 更新数、每 probe 射线数、区域 ID、自动布局标志
    uvec4 arena; // shared ray base, shared lighting-order base, nonzero frame serial, reserved
    uvec4 traceCommand; // GPU-generated VkTraceRaysIndirectCommandKHR
    uvec4 worldCommand; // GPU-generated VkDispatchIndirectCommand for world trace
    uvec4 commitCommand; // GPU-generated VkDispatchIndirectCommand for cache commit
    uvec4 probeCommand; // admitted probes: restore, atlas and state
    uvec4 lightingCommand; // padded lighting-input groups
    uvec4 prefixCommand; // one group for a nonempty lighting list
    GIProbeWorkEntry entries[]; // 32 B；反馈继续使用原有 16 B 身份。
} giProbeWork;

ivec3 GI_WorkProbeCoordinate(uint physicalIndex, ivec3 dimensions)
{
    uint width = uint(dimensions.x);
    uint height = uint(dimensions.y);
    return ivec3(physicalIndex % width, (physicalIndex / width) % height, physicalIndex / (width * height));
}

uint GI_WorkRayOffset(uint entry)
{
    return giProbeWork.arena.x + entry * giProbeWork.header.y;
}
// 暂存步长与完整球面样本数分离；100 方向不能读取相邻 400 槽的未写入部分。
uint GI_WorkRayCount(uint entry)
{
    return (giProbeWork.entries[entry].scheduling.w&GI_WORK_STARTUP)!=0u?
        min(giProbeWork.header.y,100u):giProbeWork.header.y;
}
// 仅调试查询使用；生产更新通过 dispatch ID 直接寻址。
uint GI_FindWorkEntry(uint physicalIndex)
{
    // GPU 工作表按优先级排列；预览查询不能再假设 probe ID 升序。
    for(uint index=0u;index<giProbeWork.header.x;++index)
        if(giProbeWork.entries[index].scheduling.x==physicalIndex)return index;
    return 0xffffffffu;
}
#endif
