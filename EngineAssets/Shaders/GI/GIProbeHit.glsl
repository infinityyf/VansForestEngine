#ifndef GI_PROBE_HIT_GLSL_INCLUDED
#define GI_PROBE_HIT_GLSL_INCLUDED
const uint GI_PROBE_HIT_UNSPECIFIED=0u;
const uint GI_PROBE_HIT_OPAQUE=1u;
const uint GI_PROBE_HIT_TERRAIN=2u;
const uint GI_PROBE_HIT_VOXEL=3u;

// normal.w 的符号保留正背面，绝对值明确命中来源；半精度可无损保存这些整数。
// 裁剪薄片、布料与未知硬件材质沿用 0，不提供封闭实体证据。
float GI_ProbeHitFacing(uint kind,bool backface)
{ return float(kind)*(backface?-1.0:1.0); }

bool GI_ProbeClosedBackface(float facing)
{
    return facing==-float(GI_PROBE_HIT_OPAQUE) || facing==-float(GI_PROBE_HIT_TERRAIN);
}
#endif
