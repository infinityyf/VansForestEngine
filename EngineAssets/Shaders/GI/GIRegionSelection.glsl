#include "GIRegionCapacity.h"
#ifndef GI_REGION_SELECTION_GLSL
#define GI_REGION_SELECTION_GLSL
// 表面与悬空接收点共用边界和优先级规则。
// 空间边界权重与 probe 发布/遮挡支持分离，合法黑色不会触发天空补光。
#ifndef GI_BLEND_REGION_COUNT
#define GI_BLEND_REGION_COUNT uint(regionInfo.x)
#define GI_BLEND_REGION_MIN(region) regions[region].volumeMin.xyz
#define GI_BLEND_REGION_SIZE(region) regions[region].volumeSizeAndBias.xyz
#define GI_BLEND_REGION_FADE(region) regions[region].traceParams.z
#define GI_BLEND_REGION_PRIORITY(region) regions[region].gridDimensionsAndPriority.w
#endif
#ifndef GI_BLEND_REGION_ALLOWED
#define GI_BLEND_REGION_ALLOWED(region) true
#endif
uint GI_SelectRegions(vec3 worldPosition, out uint order[GI_MAX_REGION_COUNT],
    out float weights[GI_MAX_REGION_COUNT])
{
    uint count = 0u;
    uint regionCount = min(GI_BLEND_REGION_COUNT, GI_MAX_REGION_COUNT);
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    if (GI_LayoutIsFixedWorld()) regionCount = GI_LayoutRegionCount();
#endif
    for (uint region = 0u; region < regionCount; ++region)
    {
        if (!GI_BLEND_REGION_ALLOWED(region)) continue;
        vec3 minimum = GI_BLEND_REGION_MIN(region), size = GI_BLEND_REGION_SIZE(region);
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
        GI_LayoutBlendBounds(region, minimum, size);
#endif
        if (!GI_IsInsideVolume(worldPosition, minimum, size)) continue;
        float weight = GI_VolumeFade(worldPosition, minimum, size, max(GI_BLEND_REGION_FADE(region), 0.0));
        if (weight <= 0.0) continue;
        uint slot = count;
        while (slot > 0u)
        {
            uint previous = order[slot - 1u];
            float priority = GI_BLEND_REGION_PRIORITY(region);
            float previousPriority = GI_BLEND_REGION_PRIORITY(previous);
            if (priority < previousPriority || (priority == previousPriority && weight <= weights[slot - 1u])) break;
            order[slot] = previous; weights[slot] = weights[slot - 1u]; --slot;
        }
        order[slot] = region; weights[slot] = weight; ++count;
    }
    return count;
}
#endif
