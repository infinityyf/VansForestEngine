#ifndef VANS_GI_CONSUMER_PARAMETERS_GLSL
#define VANS_GI_CONSUMER_PARAMETERS_GLSL

#include "GIRegionCapacity.h"

struct GIRegionParams
{
    vec4 volumeMin;
    vec4 volumeSizeAndBias;
    vec4 traceParams;
    vec4 gridDimensionsAndPriority;
};

// 与 VansSSGIParameters 对齐；各入口保留自己的 uniform block 和 binding。
#define GI_CONSUMER_PARAMETER_FIELDS \
    vec4 screenSize; \
    vec4 regionInfo; \
    GIRegionParams regions[GI_MAX_REGION_COUNT]; \
    vec4 deferredProbeDebug; \
    vec4 directionalReconstruction;

#endif
