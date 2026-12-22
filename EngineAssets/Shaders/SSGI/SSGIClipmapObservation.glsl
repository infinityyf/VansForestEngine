#ifndef SSGI_CLIPMAP_OBSERVATION_INCLUDED
#define SSGI_CLIPMAP_OBSERVATION_INCLUDED

// 只限制一次观测引入的正增量，单位与场景线性的漫反射出射辐亮度一致。
// 基线很暗时保留普通反弹光；持续命中的亮方向可以逐次增长到原始 HDR 值。
const vec3 SSGI_CLIPMAP_LUMA = vec3(.2126, .7152, .0722);
const float SSGI_CLIPMAP_MIN_RISE = .125;
const float SSGI_CLIPMAP_BASELINE_RISE = 4.0;

vec4 SSGI_LimitClipmapObservation(vec4 observation, float alpha, float baselineY,
                                  vec3 previousLighting, bool sourceInvalidated)
{
    // 观测为 (vL, v)。退回世界基线的部分不计入尖峰，黑色遮挡和下降沿原样通过。
    float rise = alpha * (dot(observation.rgb, SSGI_CLIPMAP_LUMA) - observation.a * baselineY);
    float stepLimit = max(SSGI_CLIPMAP_MIN_RISE, SSGI_CLIPMAP_BASELINE_RISE * baselineY);
    if (rise <= stepLimit) return observation;

    // 混合后的增量为 (1-alpha)*old + rise。失配来源不能为新样本提供亮度额度。
    float old = sourceInvalidated ? 0.0 : dot(previousLighting, SSGI_CLIPMAP_LUMA) - baselineY;
    float positive = max(old, 0.0);
    float available = positive + max(positive, stepLimit) - (1.0 - alpha) * old;
    // 同比缩放预乘颜色和替换率，只回退本次过量部分，保留已有历史的衰减。
    if (rise > available) observation *= available / rise;
    return observation;
}

#endif
