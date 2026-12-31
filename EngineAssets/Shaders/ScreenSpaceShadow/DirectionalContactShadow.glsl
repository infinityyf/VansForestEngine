#ifndef VANS_DIRECTIONAL_CONTACT_SHADOW_GLSL
#define VANS_DIRECTIONAL_CONTACT_SHADOW_GLSL

float EdgeFade(vec2 uv)
{
    vec2 p = uv * uSSS.screenSize.xy;
    vec2 d = min(p, uSSS.screenSize.xy - p);
    return clamp(min(d.x, d.y) / max(uSSS.fadeParams.x, 1.0), 0.0, 1.0);
}

// 复用裁剪后的太阳射线，仅在草根附近补查细叶。沿光线的实际距离和横向偏差都通过世界位置核对。
float GrassGroundSunOcclusion(ContactShadowRay ray, ivec2 size, vec3 origin, vec3 normal, vec3 lightDirection,
    out float grassProximity)
{
    float nearestGrassSq = 1.0;
    const float reach = 0.25;
    float end = min(1.0, reach * ray.inverseW.x /
        max(ray.travelOverW.y + reach * (ray.inverseW.x - ray.inverseW.y), 1e-6));
    float blocked = 0.0;
    const int taps = 8;
    for (int i = 0; i < taps; ++i)
    {
        vec2 uv = ray.startUV + ray.deltaUV * (end * (float(i) + 0.5) / float(taps));
        ivec2 q = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
        if (int(round(texelFetch(receiverMaterialInput, q, 0).z)) != MATERIAL_ID_GRASS) continue;
        vec4 leaf = texelFetch(gbuffer2Input, q, 0);
        vec3 delta = leaf.xyz - origin;
        nearestGrassSq = min(nearestGrassSq, dot(delta, delta));
        float travel = dot(delta, lightDirection);
        if (leaf.w <= 0.0 || travel <= 0.0) continue;
        vec3 lateral = delta - travel * lightDirection;
        float hit = 1.0 - smoothstep(0.008 * 0.008, 0.035 * 0.035, dot(lateral, lateral));
        blocked = max(blocked, hit * GrassGroundWeight(delta, normal));
    }
    // 排除屏幕上重叠、实则远离接收面的草。保持原补遮挡的权重与范围。
    grassProximity = 1.0 - smoothstep(reach * reach, 2.0 * reach * reach, nearestGrassSq);
    return blocked;
}

float TraceDirectionalScreenShadow(vec3 originWS, vec3 facingNormalWS, vec3 geometricNormalWS,
    float receiverDepth, float receiverFootprint, float groundFade)
{
    vec3 lightDirection = normalize(uDirectionLight.direction.xyz);
    float facingLight = min(dot(facingNormalWS, lightDirection), dot(geometricNormalWS, lightDirection));
    float normalFade = smoothstep(0.0, 0.25, facingLight);
    float fade = (1.0 - smoothstep(uSSS.fadeParams.y * 0.8, uSSS.fadeParams.y, receiverDepth)) *
        clamp(uSSS.fadeParams.z, 0.0, 1.0) * normalFade;
    if (fade <= 0.0) return 1.0;

    float maximumDistance = uSSS.directionalRayParams.x;
    float normalBias = min(max(uSSS.directionalRayParams.z, 0.0), max(0.001, receiverFootprint * 0.5));
    float depthBias = max(0.0005, normalBias * 0.2);
    float thickness = max(uSSS.directionalRayParams.y, depthBias * 2.0);
    // 以接收面的像素足迹估算误差，并限制对微小遮挡物的影响。
    float planeTolerance = clamp(receiverFootprint * 0.75, 0.001, 0.020);
    ivec2 size = textureSize(hizDepth, 0);
    ContactShadowRay ray;
    if (!BuildContactShadowRay(ViewMatrix, ProjectionMatrix, originWS, geometricNormalWS,
        lightDirection, normalBias, maximumDistance, NearPlane, size, ray)) return 1.0;
    fade *= EdgeFade(ray.startUV);
    if (fade <= 0.0) return 1.0;

    int maximumSteps = max(int(uSSS.directionalRayParams.w), 1);
    // 保留原采样密度和最高步数；短射线不再强制六次重复读取。
    int steps = clamp(int(ray.pixelSpan * 0.75), 1, maximumSteps);
    float inverseSteps = 1.0 / float(steps);
    float minimumTravel = max(normalBias * 0.5, 0.002);
    float jitter = RandomInterLeaved(ray.startUV * vec2(size)) - 0.5;
    // 提前复用补遮挡的 8 个材质判断，只在射线穿过近处草叶时调整步距。
    float grassProximity = 0.0;
    float grassOcclusion = 0.0;
    if (groundFade > 0.0)
        grassOcclusion = GrassGroundSunOcclusion(ray, size, originWS, geometricNormalWS, lightDirection, grassProximity);
    float grassBlend = groundFade * grassProximity;
    jitter *= 1.0 - 0.7 * grassBlend;
    float focus = grassBlend * clamp(ray.pixelSpan * inverseSteps * 0.6 - 1.0, 0.0, 4.0);
    float occlusion = 0.0;
    for (int i = 0; i < steps; ++i)
    {
        float fraction = clamp((float(i) + 0.5 + jitter * 0.5) * inverseSteps, 0.0, 1.0);
        // t = u / (1 + focus * (1 - u))，区间半宽随 dt/du 缩放。
        float warp = 1.0 / (1.0 + focus * (1.0 - fraction));
        fraction *= warp;
        float halfSpan = inverseSteps * 0.5 * (1.0 + focus) * warp * warp;
        float inverseW = mix(ray.inverseW.x, ray.inverseW.y, fraction);
        float travelOverW = mix(ray.travelOverW.x, ray.travelOverW.y, fraction);
        if (travelOverW < minimumTravel * inverseW) continue;
        vec2 uv = ray.startUV + ray.deltaUV * fraction;
        ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
        float sceneDepth = texelFetch(hizDepth, texel, 0).r;
        if (sceneDepth <= 0.0 || sceneDepth >= 99999.0) continue;
        float nearDepth;
        if (ContactShadowDepthInterval(ray, fraction, halfSpan,
            sceneDepth, depthBias, thickness, nearDepth))
        {
            vec2 pixelUV = (vec2(texel) + 0.5) / vec2(size);
            // 排除接收平面背后的采样，逐渐接纳刚超出误差带的命中。
            float planeDistance = ContactShadowReceiverPlaneDistance(ray, pixelUV, sceneDepth);
            if (planeDistance <= planeTolerance) continue;
            float penetration = max(nearDepth - sceneDepth, depthBias);
            float hitWeight = 1.0 - smoothstep(depthBias, thickness, penetration);
            if (grassBlend > 0.0)
            {
                // 步区间只做粗筛。用采样中心的穿透深度降低擦边命中的权重。
                float depth = mix(ray.depthOverW.x, ray.depthOverW.y, fraction) / inverseW;
                float delta = depth - sceneDepth;
                float width = thickness * 0.2;
                float confidence = smoothstep(depthBias - width, depthBias + width, delta) *
                    (1.0 - smoothstep(depthBias, thickness * 0.54, delta));
                hitWeight = mix(hitWeight, confidence, grassBlend);
            }
            hitWeight *= smoothstep(planeTolerance, planeTolerance * 2.0, planeDistance);
            float travel = travelOverW / inverseW;
            float distanceFade = 1.0 - smoothstep(0.65, 1.0, travel / max(maximumDistance, 1e-6));
            // 弱命中继续查找，过渡带逐渐恢复首次命中即退出。
            float signal = hitWeight * distanceFade;
            if (occlusion > 0.0) signal *= grassBlend;
            occlusion = max(occlusion, signal);
            if (occlusion >= 0.70 * grassBlend) break;
        }
    }
    occlusion = max(occlusion, 0.75 * groundFade * grassOcclusion);
    return 1.0 - occlusion * fade;
}

#endif
