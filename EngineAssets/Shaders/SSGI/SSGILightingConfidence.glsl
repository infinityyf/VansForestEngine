#ifndef SSGI_LIGHTING_CONFIDENCE_GLSL
#define SSGI_LIGHTING_CONFIDENCE_GLSL

bool SSGI_IsFinite(vec4 value)
{
    return !any(isnan(value)) && !any(isinf(value));
}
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

// 方向缓存的 [0,.5) 保留实际的部分覆盖。仍低于重要性引导要求的完整样本门槛。
float SSGI_DirectionalAvailability(float signal)
{
    return abs(signal) >= 0.5 ? 1.0 : clamp(signal * 2.0, 0.0, 1.0);
}

// 完整采样沿用原置信度编码。缺测使用 FP16 可精确保存的另一半负整数区间。
float SSGI_EncodeReconstructionSignal(float confidence, float response, float availability)
{
    if (availability >= 0.999) return SSGI_EncodeLightingSignal(confidence, response, false);
    uint coverage = uint(round(clamp(availability, 0.0, 1.0) * 15.0));
    // The zero bin is reserved for missing light. Tiny real support stays provisional.
    coverage = max(coverage, uint(availability > 0.0));
    uint screen = uint(round(clamp(confidence, 0.0, 1.0) * 7.0));
    uint correction = uint(round(clamp(response, 0.0, 1.0) * 7.0));
    return -float(1025u + coverage * 64u + correction * 8u + screen);
}

vec3 SSGI_DecodeReconstructionSignal(float signal)
{
    if (signal >= -1024.0) return vec3(SSGI_DecodeLightingSignal(signal, false), 1.0);
    uint packed = uint(round(-signal)) - 1025u;
    return vec3(float(packed & 7u) / 7.0, float((packed >> 3u) & 7u) / 7.0, float(packed >> 6u) / 15.0);
}

// 正值是观测历史长度。负整数还记录连续缺测帧，保证保留时限跨重投影生效。
const float SSGI_HISTORY_HOLD_FRAMES = 8.0;
const float SSGI_PROVISIONAL_LIGHTING = -0.5;
float SSGI_EncodeHeldHistory(float length, float age)
{
    return -((round(length) - 1.0) * SSGI_HISTORY_HOLD_FRAMES + age);
}

vec2 SSGI_DecodeHistory(float signal)
{
    if (signal > 0.0) return vec2(round(signal * 255.0), 0.0);
    if (signal > -1.0) return vec2(0.0);
    float packed = -signal - 1.0;
    return vec2(floor(packed / SSGI_HISTORY_HOLD_FRAMES) + 1.0, mod(packed, SSGI_HISTORY_HOLD_FRAMES) + 1.0);
}

float SSGI_ContributionResponse(vec3 current, vec3 correction)
{
    // 相同辐照度样本计算前后贡献，排除四条屏幕射线的随机噪声和 known 位变化。
    vec3 previous = current - correction;
    float scale = max(max(length(current), length(previous)), 0.01);
    return smoothstep(0.1, 0.5, length(correction) / scale);
}
#endif
