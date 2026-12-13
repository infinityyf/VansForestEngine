#ifndef VANS_RECT_LIGHT_VOLUME_GLSL
#define VANS_RECT_LIGHT_VOLUME_GLSL
#include "../Lights/RectLightData.glsl"

float RectLightSolidAnglePrimitive(float x, float y, float distanceToPlane)
{
    return atan(x * y, distanceToPlane * sqrt(x * x + y * y + distanceToPlane * distanceToPlane));
}

// 介质接收的是 Le*dOmega，没有表面余弦；有限矩形在近场也不超过 2*pi。
float RectLightSolidAngle(RectLightData light, vec3 positionWS)
{
    vec3 delta = positionWS - light.position_halfW.xyz;
    float signedDistance = dot(delta, light.normal_halfH.xyz);
    if ((light.color_twoSided.w <= 0.5 && signedDistance <= 0.0) ||
        signedDistance == 0.0 || light.position_halfW.w <= 0.0 || light.normal_halfH.w <= 0.0)
        return 0.0;
    float distanceToPlane = abs(signedDistance);
    vec2 center = vec2(dot(delta, light.right_range.xyz), dot(delta, light.up_intensity.xyz));
    vec2 low = -vec2(light.position_halfW.w, light.normal_halfH.w) - center;
    vec2 high = vec2(light.position_halfW.w, light.normal_halfH.w) - center;
    return clamp(RectLightSolidAnglePrimitive(high.x, high.y, distanceToPlane) -
        RectLightSolidAnglePrimitive(low.x, high.y, distanceToPlane) -
        RectLightSolidAnglePrimitive(high.x, low.y, distanceToPlane) +
        RectLightSolidAnglePrimitive(low.x, low.y, distanceToPlane), 0.0, 6.28318530718);
}

#endif
