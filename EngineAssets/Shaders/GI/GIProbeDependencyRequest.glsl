#ifndef GI_PROBE_DEPENDENCY_REQUEST_GLSL
#define GI_PROBE_DEPENDENCY_REQUEST_GLSL
#ifndef GI_DEPENDENCY_FRAME
#define GI_DEPENDENCY_FRAME giProbeWork.arena.z
#endif
// 仅照明生产者注册下一帧支持需求。它不分配 slot，不追踪，也不改变任何光照发布。
void GI_RequestTransportProbe(uint region,uint probe)
{
    if(!GI_LayoutIsFixedWorld() || region!=0u || probe>=GI_LayoutProbeCount(region))return;
    uint directory=giLayout[GI_PROBE_LAYOUT_STATE].words[4].x;
    uvec4 auxiliary=giLayout[GI_PROBE_LAYOUT_STATE].words[directory+2u];
    uint header=directory+auxiliary.w;
    uint stamps=directory+giLayout[GI_PROBE_LAYOUT_STATE].words[header].z;
    uint stamp=atomicExchange(giLayout[GI_PROBE_LAYOUT_STATE].words[stamps+probe/4u][probe%4u],GI_DEPENDENCY_FRAME);
    if(stamp==GI_DEPENDENCY_FRAME)return;
    uint index=atomicAdd(giLayout[GI_PROBE_LAYOUT_STATE].words[header].x,1u);
    uint capacity=giLayout[GI_PROBE_LAYOUT_STATE].words[header].y;
    if(index<capacity)giLayout[GI_PROBE_LAYOUT_STATE].words[header+1u+index/4u][index%4u]=probe;
    else atomicAdd(giLayout[GI_PROBE_LAYOUT_STATE].words[header].w,1u);
}
#define GI_REQUEST_TRANSPORT_PROBE(region,probe) GI_RequestTransportProbe(region,probe)
#endif
