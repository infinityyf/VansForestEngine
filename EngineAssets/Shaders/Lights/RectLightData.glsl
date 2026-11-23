#ifndef VANS_RECT_LIGHT_DATA_GLSL
#define VANS_RECT_LIGHT_DATA_GLSL

// std430布局与96字节VansRectLightGPU一致；只包含prepared数据，不携带作者流明。
struct RectLightData
{
    vec4 position_halfW; // xyz中心，w为世界空间半宽
    vec4 normal_halfH; // xyz发光法线，w为世界空间半高
    vec4 right_range; // xyz右轴，w为中心距离range
    vec4 up_intensity; // xyz上轴，w为发光辐亮度Le
    vec4 color_twoSided; // rgb颜色调制，w为单双面标记
    uint shadowMetaIndex;
    float padding0;
    float textureSlot;
    float texLodBias;
};

// Exact zero-support rejection before cookies, BRDF evaluation and shadow fetches.
// Uses the same center-distance window and emitting plane as the area-light kernels.
bool RectLightAffectsPosition(RectLightData light, vec3 positionWS)
{
    vec3 delta = positionWS - light.position_halfW.xyz;
    float range = light.right_range.w;
    float facing = dot(light.normal_halfH.xyz, delta);
    return range > 0.0 && dot(delta, delta) < range * range &&
        light.position_halfW.w > 0.0 && light.normal_halfH.w > 0.0 &&
        (light.color_twoSided.w > 0.5 ? facing != 0.0 : facing > 0.0);
}

bool RectLightMayReachReceiverSide(RectLightData light, vec3 positionWS, vec3 normalWS)
{
    vec3 center = light.position_halfW.xyz;
    vec3 right = light.right_range.xyz * light.position_halfW.w;
    vec3 up = light.up_intensity.xyz * light.normal_halfH.w;
    float highestCorner = dot(normalWS, center - positionWS) + abs(dot(normalWS, right)) + abs(dot(normalWS, up));
    // The LTC path forms world-space corners before subtraction. Keep near-horizon
    // candidates within the rounding error of either corner construction.
    float scale = dot(abs(normalWS), abs(center) + abs(positionWS) + abs(right) + abs(up));
    float roundingMargin = max(1e-6, scale * (1.0 / 524288.0));
    return !(highestCorner < -roundingMargin);
}

#endif
