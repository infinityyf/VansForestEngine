#ifndef GI_PROBE_STATE_DATA_GLSL_INCLUDED
#define GI_PROBE_STATE_DATA_GLSL_INCLUDED

struct GIProbeState
{
    // xyz：下一次追踪的目标偏移；w：本次实际追踪位置的几何贡献资格（0/1）。
    vec4 relocationAndConfidence;
    // xyz：最近一次实际追踪偏移；w：封闭实体/地形背面球面比例，不包含薄体素。
    vec4 traceOffsetAndBackface;
    // x：0 待首次更新、1 已发布；y：更新帧；z：已发布完整球面的方向数（100/400）。
    // w：clipmap 模式为近距背面数；fixed-world 模式为发布时的物理 slot generation。
    uvec4 metadata;
};

bool GI_ProbeContributes(GIProbeState state)
{
    return state.metadata.x == 1u && state.relocationAndConfidence.w > 0.0;
}

// 几何缓存只有在相同追踪位置才允许复用，等待时间不代表新样本。
bool GI_ProbeTraceOriginChanged(GIProbeState state, float cell)
{
    return length(state.relocationAndConfidence.xyz - state.traceOffsetAndBackface.xyz) > max(cell * 0.002, 1e-6);
}


#endif
