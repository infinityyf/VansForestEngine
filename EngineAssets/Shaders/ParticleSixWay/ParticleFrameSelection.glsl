// 寿命模式已在模拟端钳制到最后一帧。循环模式保留末帧小数，下一层从零开始。
vec3 ParticleFramePair(float phase, float count, bool interpolate)
{
    float frame = mod(phase, count);
    float first = floor(frame);
    return vec3(first, first + 1.0 < count ? first + 1.0 : 0.0,
        interpolate && count > 1.0 ? fract(frame) : 0.0);
}
