#ifndef GI_PROBE_SKY_TRACE_GLSL
#define GI_PROBE_SKY_TRACE_GLSL

// 只补追能在预算内离开固定世界区域的射线。两种求交都检查完整路径。
float GI_ProbeTraceDistance(uint region, vec3 origin, vec3 direction)
{
    float base = giDispatch.traceParams.x;
    float maximum = giDispatch.gridParams.w;
    if (maximum <= base)
        return base;

    vec3 minimum = GI_LayoutRegionMin(region).xyz;
    vec3 upper = minimum + GI_LayoutRegionSize(region).xyz;
    vec3 baseEndpoint = origin + direction * base;
    if (any(lessThan(baseEndpoint, minimum)) || any(greaterThan(baseEndpoint, upper)))
        return base;

    // 补偿浮点误差，使实际采样终点落在区域边界之外。
    vec3 toFace = mix(origin - minimum, upper - origin, greaterThan(direction, vec3(0.0))) + 0.01;
    vec3 exitAt = toFace / max(abs(direction), vec3(1e-20));
    float exitDistance = min(exitAt.x, min(exitAt.y, exitAt.z));
    return exitDistance > base && exitDistance <= maximum ? exitDistance : base;
}

#endif
