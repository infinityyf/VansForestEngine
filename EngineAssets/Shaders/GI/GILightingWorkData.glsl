#ifndef GI_LIGHTING_WORK_DATA_GLSL
#define GI_LIGHTING_WORK_DATA_GLSL
#include "GILightingWorkLayout.glsl"
#ifndef GI_LIGHTING_WORK_READONLY
#define GI_LIGHTING_WORK_READONLY
#define GI_LIGHTING_WORK_WRITABLE
#endif
layout(set=1,binding=GI_LIGHTING_META_BINDING,std430) GI_LIGHTING_WORK_READONLY buffer GILightingWorkMetadata
{ uint lightingMeta[]; };
// 前 N 个 uint 为桶 key，后 N 个 uint 为排列；N 是本帧实际射线数。
layout(set=1,binding=GI_LIGHTING_ORDER_BINDING,std430) GI_LIGHTING_WORK_READONLY buffer GILightingWorkOrder
{ uint lightingOrderValues[]; };
uint GI_LightingOrderLoad(uint index) { return lightingOrderValues[giProbeWork.arena.y+index]; }
#ifdef GI_LIGHTING_WORK_WRITABLE
void GI_LightingOrderStore(uint index,uint value) { lightingOrderValues[giProbeWork.arena.y+index]=value; }
#endif
#endif
