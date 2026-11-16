#ifndef GI_RECEIVER_VISIBILITY_PROBE_REUSE_GLSL
#define GI_RECEIVER_VISIBILITY_PROBE_REUSE_GLSL
// 回收槽位会在发布前清除 previousStates，即使本帧用相同偏移重新发布也不复用。
// 重叠槽位保留原状态；屏幕历史按 Probe 的实际位置判断复用，无需整层失效编号。
bool GI_ReceiverProbeUnmoved(uint key)
{
    uint region = GI_ReceiverProbeRegion(key), probe = GI_ReceiverProbeIndex(key);
    uint address=GI_ProbeStateAddress(region,probe);
    if(address==GI_INVALID_ADDRESS)return false;
    GIProbeState a = currentStates[nonuniformEXT(region)].states[address];
    GIProbeState b = previousStates[nonuniformEXT(region)].states[address];
    if(GI_LayoutIsFixedWorld() && (a.metadata.w!=b.metadata.w || a.metadata.w!=GI_ProbeSlotGeneration(region,probe)))return false;
    return a.metadata.x == 1u && b.metadata.x == 1u &&
        all(equal(a.traceOffsetAndBackface.xyz, b.traceOffsetAndBackface.xyz));
}
// 相同槽直接命中；候选顺序变化时每次比较四个身份，找到后才读取发布状态。
void GI_ReuseProbeIntersection(GIReceiverVisibilityRecord old, GIReceiverVisibilityRecord wanted,
    uint count, out uint known, out uint visible)
{
    known = 0u; visible = 0u;
    for (uint i = 0u; i < count; ++i)
    {
        uint probe = GI_ReceiverProbe(wanted, i);
        uint j=i;
        if((old.metadata.z&(1u<<i))==0u || GI_ReceiverProbe(old,i)!=probe)
        {
            j=16u;
            for(uint block=0u;block<4u;++block)
            {
                uvec4 match=uvec4(equal(old.probes[block],uvec4(probe)));
                uint mask=(match.x|(match.y<<1u)|(match.z<<2u)|(match.w<<3u))&
                    ((old.metadata.z>>(block*4u))&15u);
                if(mask!=0u) {j=block*4u+uint(findLSB(mask));break;}
            }
        }
        if(j==16u || !GI_ReceiverProbeUnmoved(probe)) continue;
        known |= 1u << i;
        if((old.metadata.w&(1u<<j))!=0u) visible |= 1u << i;
    }
}
#endif
