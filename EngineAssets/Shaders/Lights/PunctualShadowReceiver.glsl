#ifndef VANS_PUNCTUAL_SHADOW_RECEIVER_GLSL
#define VANS_PUNCTUAL_SHADOW_RECEIVER_GLSL

struct PunctualShadowReceiver
{
    vec2 uv;
    float depth;
    vec2 depthGradient;
    float depthBias;
    float planeClearance;
};

// 透视阴影的 texel 世界尺寸随接收深度和视角变化，不能用灯光 range 代替。
float PunctualShadowWorldTexel(mat4 matrix, vec3 positionWS, float inverseResolution)
{
    vec3 rowX = vec3(matrix[0][0], matrix[1][0], matrix[2][0]);
    vec3 rowY = vec3(matrix[0][1], matrix[1][1], matrix[2][1]);
    float w = dot(vec4(matrix[0][3], matrix[1][3], matrix[2][3], matrix[3][3]),
        vec4(positionWS, 1.0));
    return 2.0 * abs(w) * inverseResolution / max(min(length(rowX), length(rowY)), 1e-6);
}

PunctualShadowReceiver BuildPunctualShadowReceiver(mat4 matrix,
    vec3 positionWS, vec3 biasedPositionWS, vec3 normalWS,
    vec3 lightDirectionWS, vec4 biasParameters)
{
    vec4 originalClip = matrix * vec4(positionWS, 1.0);
    vec3 originalNdc = originalClip.xyz / originalClip.w;
    vec4 clip = matrix * vec4(biasedPositionWS, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    PunctualShadowReceiver receiver;
    receiver.uv = ndc.xy * 0.5 + 0.5;
    receiver.depth = ndc.z * 0.5 + 0.5;
    receiver.depthGradient = vec2(0.0);

    // 平面经透视投影后在 NDC 内仍为平面；不用屏幕导数，计算/GI 消费者共用。
    if (dot(normalWS, normalWS) > 1e-8)
    {
        vec3 axis = abs(normalWS.y) < 0.999 ? vec3(0, 1, 0) : vec3(1, 0, 0);
        vec3 tangent = normalize(cross(normalWS, axis));
        vec4 a = matrix * vec4(tangent, 0.0);
        vec4 b = matrix * vec4(cross(normalWS, tangent), 0.0);
        vec3 plane = cross(a.xyz - originalNdc * a.w, b.xyz - originalNdc * b.w);
        float minimumZ = max(length(plane) * 1e-4, 1e-12);
        float z = plane.z < 0.0 ? -max(-plane.z, minimumZ) : max(plane.z, minimumZ);
        receiver.depthGradient = clamp(-plane.xy / z * biasParameters.x,
            vec2(-0.25), vec2(0.25));
    }
    receiver.planeClearance = max(originalNdc.z * 0.5 + 0.5 +
        dot(receiver.depthGradient, (receiver.uv - (originalNdc.xy * 0.5 + 0.5)) /
            biasParameters.x) - receiver.depth, 0.0);

    // 作者深度偏移仍以 texel 为单位，经实际投影转换，避免固定 NDC 偏移造成脱离。
    vec4 towardLight = matrix * vec4(lightDirectionWS, 0.0);
    float depthPerMeter = abs((towardLight.z - ndc.z * towardLight.w) / clip.w) * 0.5;
    receiver.depthBias = max(depthPerMeter * biasParameters.y *
        PunctualShadowWorldTexel(matrix, biasedPositionWS, biasParameters.x), 2e-7);
    return receiver;
}

// 每个 PCF tap 补偿接收平面；硬件四邻域共享一个比较值，只补尚未覆盖的误差。
float PunctualShadowComparisonDepthUnclamped(PunctualShadowReceiver receiver,
    vec2 texelOffset, vec2 fraction)
{
    vec2 g = receiver.depthGradient;
    float minimumDelta = min(-fraction.x * g.x, (1.0 - fraction.x) * g.x) +
        min(-fraction.y * g.y, (1.0 - fraction.y) * g.y);
    float residual = max(-minimumDelta - receiver.planeClearance, 0.0);
    return receiver.depth + dot(g, texelOffset) - receiver.depthBias - residual;
}

float PunctualShadowComparisonDepth(PunctualShadowReceiver receiver,
    vec2 texelOffset, vec2 fraction)
{
    return clamp(PunctualShadowComparisonDepthUnclamped(receiver, texelOffset, fraction), 0.0, 1.0);
}

#endif
