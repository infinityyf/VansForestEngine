// =============================================================================
// RectLightLTC.glsl  —  Linearly Transformed Cosines for rectangular area lights
//
// Reference:
//   - Heitz, Dupuy, Hill, Neubelt 2016: "Real-Time Polygonal-Light Shading with
//     Linearly Transformed Cosines" (https://eheitzresearch.wordpress.com/415-2/)
//   - selfshadow/ltc_code MIT-licensed reference implementation.
//
// Dependencies (must be #included before this file):
//   - LightsData.glsl     (RectLightData, GetRectLight, GetRectLightCount)
//   - BRDFData.glsl       (LTC1 / LTC2 samplers + LTC_SampleMatrix / LTC_SampleAmp)
//
// Convention:
//   rl.normal_halfH.xyz  = "light forward" — the direction the rect radiates.
//   The 4 rectangle corners are p ± rl.right * halfW ± rl.up * halfH.
//   Front face is the side the normal points away from (i.e. surface point is
//   in front when dot(rl.normal, surface - rl.position) > 0).
// =============================================================================

#ifndef RECT_LIGHT_LTC_GLSL
#define RECT_LIGHT_LTC_GLSL

// ── Polygon irradiance integral (Heitz et al. 2016, "Real-Time Polygonal-Light
//    Shading with Linearly Transformed Cosines", listing 1) ─────────────────
#include "RectLightGeometry.glsl"

#include "../Lights/RectLightEmission.glsl"

// Method A-Spec：镜面反射方向与光源平面求交，用于低粗糙度 specular tinting。
// outValid：交点在光源正面且射线前向时为 true，否则应回退到辐照度 UV。
vec2 ComputeRectLightSpecularUV(RectLightData rl, vec3 N, vec3 V, vec3 P, out bool outValid)
{
    vec3 center = rl.position_halfW.xyz;
    vec3 R      = rl.right_range.xyz;
    vec3 U      = rl.up_intensity.xyz;
    vec3 lightN = rl.normal_halfH.xyz;
    float halfW = rl.position_halfW.w;
    float halfH = rl.normal_halfH.w;

    // 镜面反射方向（从着色点射出）
    vec3 reflDir = reflect(-V, N);

    float denom = dot(reflDir, lightN);
    outValid = false;
    if (abs(denom) < 1e-5) return vec2(0.5);

    float t = dot(center - P, lightN) / denom;
    if (t <= 0.0) return vec2(0.5);  // 交点在背面

    outValid = true;
    vec3 hit   = P + reflDir * t;
    vec3 delta = hit - center;
    float u = dot(delta, R) / halfW * 0.5 + 0.5;
    float v = 1.0 - (dot(delta, U) / halfH * 0.5 + 0.5);  // Y-flip
    return clamp(vec2(u, v), 0.0, 1.0);
}

// 面光源 LTC 主入口。
// 参数：
//   rl              已加载的 RectLightData
//   N               surface normal (world)
//   V               view dir (world, surface→camera)
//   P               surface position (world)
//   roughness       perceptual roughness in [0,1]
//   diffuseColor    Lambert albedo
//   F0              Fresnel reflectance at normal incidence
// 输出：
//   outDiffuse / outSpecular 已乘以光源 color * Le，但**未乘**阴影。
void EvaluateRectLightLTC(
    RectLightData rl,
    vec3 N, vec3 V, vec3 P,
    float roughness, vec3 diffuseColor, vec3 F0,
    out vec3 outDiffuse, out vec3 outSpecular)
{
    outDiffuse = vec3(0.0);
    outSpecular = vec3(0.0);

    vec3 center = rl.position_halfW.xyz;
    vec3 toLight = center - P;
    float distSq = dot(toLight, toLight);
    float range = rl.right_range.w;
    if (range <= 0.0 || distSq >= range * range) return;

    // 单面光源：背面贡献为 0（facing <= 0 表示 P 在光源法线反方向，即光源背面）
    bool twoSided = rl.color_twoSided.w > 0.5;
    float facing = dot(rl.normal_halfH.xyz, -toLight);
    if ((!twoSided && facing <= 0.0) || facing == 0.0 ||
        rl.position_halfW.w <= 0.0 || rl.normal_halfH.w <= 0.0) return;

    // 4 角点（顺时针 / 逆时针均可，IntegrateEdge 是有向的）
    vec3 R = rl.right_range.xyz;
    vec3 U = rl.up_intensity.xyz;
    float halfW = rl.position_halfW.w;
    float halfH = rl.normal_halfH.w;
    vec3 p0 = center - R * halfW - U * halfH;
    vec3 p1 = center + R * halfW - U * halfH;
    vec3 p2 = center + R * halfW + U * halfH;
    vec3 p3 = center - R * halfW + U * halfH;

    float NoV = clamp(dot(N, V), 0.0, 1.0);

    // ── 高光：使用 LTC1 矩阵 ─────────────────────────────────────────────
    // LTC1 纹理通道：(r,g,b,a) = (m11, m31, m13, m33)，m22 恒为 1（已除以 m22 归一）
    // M^-1 布局：| m11   0   m13 |     selfshadow/ltc_code 参考实现一致
    //            |  0    1    0  |
    //            | m31   0   m33 |
    // GLSL mat3(col0, col1, col2) 列主序：
    vec4 t1 = LTC_SampleMatrix(NoV, roughness);
    mat3 Minv = mat3(
        vec3(t1.x, 0.0, t1.y),   // col 0 = (m11,  0,  m31)
        vec3(0.0,  1.0, 0.0),    // col 1 = (0,    1,   0 )  [m22 恒为 1]
        vec3(t1.z, 0.0, t1.w)    // col 2 = (m13,  0,  m33)
    );

    // LTC2.x = amplitude, LTC2.y = GGX Fresnel/horizon term
    vec4 t2 = LTC_SampleAmp(NoV, roughness);
    vec3 specFresnel = F0 * t2.x + (1.0 - F0) * t2.y;

    // 双面只改变发光面的绕序；不能把接收面背后的多边形镜像到正半球。
    bool backFace = twoSided && facing < 0.0;
    float specPolygon = LTC_EvaluateRect(Minv, N, V, P, p0, p1, p2, p3, backFace);
    float diffPolygon = RectLightDiffuseGeometry(rl, N, P);

    // specFresnel = F0 * t2.x + (1-F0) * t2.y 已将 amplitude(t2.x) 嵌入 F0 权重项，
    // amplitude 只应用一次。去掉单独的 specPolygon *= t2.x 避免双重放大（→ 高光溢出变白）。

    // 共用半径窗口；LTC 角积分之外不再次除距离平方。
    float atten = RectLightRangeWindow(distSq, range);
    vec3 baseTint = rl.color_twoSided.rgb * rl.up_intensity.w * atten;

    // diffuse/specular 分别持有独立的 lightTerm，默认相同（均匀色光源）
    vec3 diffLightTerm = baseTint;
    vec3 specLightTerm = baseTint;

#ifdef RECT_LIGHT_EMISSIVE_ENABLED
    // Diffuse 用辐照度向量 UV（能量加权，与视角无关）
    // Specular 用镜面反射方向 UV（低粗糙度时正确反映贴图细节），按粗糙度^2 混合回辐照度 UV
    int texSlot = int(rl.textureSlot);
    if (texSlot >= 0)
    {
        float solidAngle;
        vec2 irradianceUV = ComputeRectLightIrradianceUV(rl, P, solidAngle);

        float maxMip = float(textureQueryLevels(rectLightEmissive) - 1);
        // Diffuse LOD：只由立体角（距离/尺寸）决定，diffuse 是视角无关积分，与粗糙度无关。
        float baseLod  = RectLightEmissionBaseLod(solidAngle);
        float diffLod  = clamp(baseLod + rl.texLodBias, 0.0, maxMip);
        // Specular LOD：在 baseLod 基础上叠加粗糙度偏移（粗糙度越高 → mip 越高 → 越模糊）
        float specLod  = clamp(baseLod + roughness * maxMip * 0.5 + rl.texLodBias, 0.0, maxMip);

        // Specular UV：镜面反射方向与光源平面求交
        // 粗糙度低（< 0.5）且交点有效时用反射 UV，否则回退到辐照度 UV。
        // 不在两套 UV 空间之间做线性 mix——不同坐标系直接插值会造成 UV 滑移/拉伸。
        // 模糊效果由 LOD 控制，而非混合 UV。
        bool specUVValid;
        vec2 specUV      = ComputeRectLightSpecularUV(rl, N, V, P, specUVValid);
        bool useSpecUV   = specUVValid && (roughness < 0.5);
        vec2 finalSpecUV = useSpecUV ? specUV : irradianceUV;

        vec3 diffTexColor = textureLod(rectLightEmissive, vec3(irradianceUV,  float(texSlot)), diffLod).rgb;
        // 光源 diffuse 发光分布不由接收面 roughness 改写。
        vec3 specTexColor = textureLod(rectLightEmissive, vec3(finalSpecUV,   float(texSlot)), specLod).rgb;

        diffLightTerm = diffTexColor * baseTint;
        specLightTerm = specTexColor * baseTint;
    }
#endif // RECT_LIGHT_EMISSIVE_ENABLED

    // 能量守恒：specular 拿走了 specFresnel 的能量，diffuse 需乘以 (1 - specFresnel)。
    // 低粗糙度金属 specFresnel 趋近于 1 → diffuse 趋近于 0，符合 PBR 能量守恒。
    vec3 diffEnergyConserve = vec3(1.0) - specFresnel;
    // 1/π 已经隐含在 LTC 拟合中（参考 Frostbite / Filament 实现）
    outDiffuse  = diffuseColor * diffEnergyConserve * diffPolygon * diffLightTerm;
    outSpecular = specFresnel  * specPolygon * specLightTerm;
}

#endif // RECT_LIGHT_LTC_GLSL
