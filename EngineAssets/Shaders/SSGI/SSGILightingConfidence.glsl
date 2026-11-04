#ifndef SSGI_LIGHTING_CONFIDENCE_GLSL
#define SSGI_LIGHTING_CONFIDENCE_GLSL
// 正值保留原 confidence 精度；仅贡献纠正时，负整数在 FP16 中无损保存
// 6 bit 屏幕置信度与 4 bit 局部响应。Cache 的零值仍只表示无表面。
float SSGI_EncodeLightingSignal(float confidence, float response, bool cache)
{
    uint correction = uint(round(clamp(response, 0.0, 1.0) * 15.0));
    confidence = clamp(confidence, 0.0, 1.0);
    if (correction == 0u) return confidence + (cache ? 1.0 : 0.0);
    return -float(1u + uint(round(confidence * 63.0)) + correction * 64u);
}
vec2 SSGI_DecodeLightingSignal(float signal, bool cache)
{
    if (signal >= 0.0) return vec2(clamp(signal - (cache ? 1.0 : 0.0), 0.0, 1.0), 0.0);
    uint packed = uint(round(-signal)) - 1u;
    return vec2(float(packed & 63u) / 63.0, float(packed >> 6u) / 15.0);
}
float SSGI_ContributionResponse(vec3 current, vec3 correction)
{
    // 相同辐照度样本计算前后贡献，排除四条屏幕射线的随机噪声和 known 位变化。
    vec3 previous = current - correction;
    float scale = max(max(length(current), length(previous)), 0.01);
    return smoothstep(0.1, 0.5, length(correction) / scale);
}
#endif
