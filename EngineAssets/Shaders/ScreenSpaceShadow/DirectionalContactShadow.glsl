#ifndef VANS_DIRECTIONAL_CONTACT_SHADOW_GLSL
#define VANS_DIRECTIONAL_CONTACT_SHADOW_GLSL

float EdgeFade(vec2 uv)
{
    vec2 p = uv * uSSS.screenSize.xy;
    vec2 d = min(p, uSSS.screenSize.xy - p);
    return clamp(min(d.x, d.y) / max(uSSS.fadeParams.x, 1.0), 0.0, 1.0);
}

float TraceDirectionalScreenShadow(vec3 originWS, vec3 facingNormalWS, vec3 geometricNormalWS,
    float receiverDepth, float receiverFootprint)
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
    for (int i = 0; i < steps; ++i)
    {
        float fraction = clamp((float(i) + 0.5 + jitter * 0.5) * inverseSteps, 0.0, 1.0);
        float inverseW = mix(ray.inverseW.x, ray.inverseW.y, fraction);
        float travelOverW = mix(ray.travelOverW.x, ray.travelOverW.y, fraction);
        if (travelOverW < minimumTravel * inverseW) continue;
        vec2 uv = ray.startUV + ray.deltaUV * fraction;
        ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
        float sceneDepth = texelFetch(hizDepth, texel, 0).r;
        if (sceneDepth <= 0.0 || sceneDepth >= 99999.0) continue;
        float nearDepth;
        if (ContactShadowDepthInterval(ray, fraction, inverseSteps * 0.5,
            sceneDepth, depthBias, thickness, nearDepth))
        {
            vec2 pixelUV = (vec2(texel) + 0.5) / vec2(size);
            // 排除接收平面背后的采样，逐渐接纳刚超出误差带的命中。
            float planeDistance = ContactShadowReceiverPlaneDistance(ray, pixelUV, sceneDepth);
            if (planeDistance <= planeTolerance) continue;
            float penetration = max(nearDepth - sceneDepth, depthBias);
            float hitWeight = (1.0 - smoothstep(depthBias, thickness, penetration)) *
                smoothstep(planeTolerance, planeTolerance * 2.0, planeDistance);
            float travel = travelOverW / inverseW;
            float distanceFade = 1.0 - smoothstep(0.65, 1.0, travel / max(maximumDistance, 1e-6));
            return 1.0 - hitWeight * distanceFade * fade;
        }
    }
    return 1.0;
}

#endif
