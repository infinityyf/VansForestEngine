#ifndef GI_WORLD_SCATTER_DATA_GLSL
#define GI_WORLD_SCATTER_DATA_GLSL
#include "../GI/GIRegionCapacity.h"
// 与命中和照明共享工作表 arena.x 的全帧射线地址，不再维护第二份区域前缀。
// 总容量为全局帧射线预算；关闭世界 GI 时不存在。
// Trace 写入反照率/float32 距离；Lighting 读取后复用为散射辐射，Atlas 只读 RGB。
// 是否完整由 radiance.w 表示；未知数据不能作为零散射发布。
#ifndef GI_WORLD_SCATTER_BINDING
#define GI_WORLD_SCATTER_BINDING 7
#endif
layout(set=GI_WORLD_SET,binding=GI_WORLD_SCATTER_BINDING,std430) buffer GIWorldScatterBuffer
{
    vec4 gwScatterEvents[];
};
#endif
