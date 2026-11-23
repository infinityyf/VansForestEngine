#ifndef VANS_RECT_LIGHT_EMISSION_GLSL
#define VANS_RECT_LIGHT_EMISSION_GLSL
#include "../Lighting/RectLightGeometry.glsl"


// ── Diffuse UV 计算：角度 UV（P→光源中心方向在 R/U 平面的投影） ─────────────
// 用 P 到 light center 的方向在光源坐标 R/U 上分解，不依赖 halfW/halfH，
// 全场景范围内 UV 连续变化（类似球面投影），不会因大场景全部 clamp 到边缘。
// outSolidAngle：仍用辐照度向量模长近似（用于 LOD 计算），与 UV 独立。
vec2 ComputeRectLightIrradianceUV(RectLightData rl, vec3 P, out float outSolidAngle)
{
    vec3 center = rl.position_halfW.xyz;
    vec3 R      = rl.right_range.xyz;
    vec3 U      = rl.up_intensity.xyz;
    float halfW = rl.position_halfW.w;
    float halfH = rl.normal_halfH.w;

    // ── Solid angle（LOD 用）：辐照度向量模长 ────────────────────────────
    vec3 Rv = rl.right_range.xyz;
    vec3 Uv = rl.up_intensity.xyz;
    vec3 v0 = center - Rv * halfW - Uv * halfH - P;
    vec3 v1 = center + Rv * halfW - Uv * halfH - P;
    vec3 v2 = center + Rv * halfW + Uv * halfH - P;
    vec3 v3 = center - Rv * halfW + Uv * halfH - P;
    vec3 L0 = v0 * inversesqrt(max(dot(v0, v0), 1e-20));
    vec3 L1 = v1 * inversesqrt(max(dot(v1, v1), 1e-20));
    vec3 L2 = v2 * inversesqrt(max(dot(v2, v2), 1e-20));
    vec3 L3 = v3 * inversesqrt(max(dot(v3, v3), 1e-20));
    vec3 I = RectLightIntegrateEdgeVector(L0, L1)
           + RectLightIntegrateEdgeVector(L1, L2)
           + RectLightIntegrateEdgeVector(L2, L3)
           + RectLightIntegrateEdgeVector(L3, L0);
    outSolidAngle = length(I);

    // ── UV：P 到光源中心方向在 R/U 平面上的角度分量 ─────────────────────
    // 相比投影法（需在 1×1m 足迹内才有变化），角度法在全场景范围都有 UV 变化。
    // 正下方 → (0.5, 0.5)；偏右 → u > 0.5；偏上 → v > 0.5
    vec3 delta = center - P;
    vec3 toLight = delta * inversesqrt(max(dot(delta, delta), 1e-20));
    float u = 1.0 - (dot(toLight, R) * 0.5 + 0.5);  // X-flip：P 在光源右侧时 toLight 指左，需翻转
    float v = dot(toLight, U) * 0.5 + 0.5;
    return clamp(vec2(u, v), 0.0, 1.0);
}

// 共用发光纹理过滤尺度；颜色由现有纹理格式在线性空间解码。
float RectLightEmissionBaseLod(float solidAngle)
{
    return max(0.0, 0.5 * log2(max(3.14159 / max(solidAngle, 1e-6), 1.0)));
}
#endif
