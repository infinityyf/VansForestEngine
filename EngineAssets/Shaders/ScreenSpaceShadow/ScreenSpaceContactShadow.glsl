#ifndef VANS_SCREEN_SPACE_CONTACT_SHADOW_GLSL
#define VANS_SCREEN_SPACE_CONTACT_SHADOW_GLSL

struct ContactShadowRay
{
    vec2 startUV;
    vec2 deltaUV;
    vec2 inverseW;
    vec2 depthOverW;
    vec2 travelOverW;
    vec4 receiverPlane;
    float pixelSpan;
};

// 当前相机采用透视投影。先裁剪近面/视口，再在屏幕中线性前进；Q/w 与 1/w 保持透视正确。
bool BuildContactShadowRay(mat4 view, mat4 projection, vec3 positionWS, vec3 geometricNormalWS,
    vec3 lightDirectionWS, float normalBias, float maximumDistance, float nearPlane,
    ivec2 size, out ContactShadowRay ray)
{
    vec4 surfaceVS = view * vec4(positionWS, 1.0);
    vec3 normalVS = mat3(view) * geometricNormalWS;
    vec4 startVS = view * vec4(positionWS + geometricNormalWS * normalBias, 1.0);
    vec3 directionVS = mat3(view) * lightDirectionWS;
    float clipDepth = max(nearPlane, 1e-4) * 1.001;
    if (-startVS.z <= clipDepth || maximumDistance <= 0.0) return false;
    float distance = maximumDistance;
    if (directionVS.z > 1e-6)
        distance = min(distance, (-clipDepth - startVS.z) / directionVS.z);
    if (distance <= 1e-5) return false;
    vec4 endVS = startVS + vec4(directionVS * distance, 0.0);
    vec4 startClip = projection * startVS;
    vec4 endClip = projection * endVS;
    if (startClip.w <= 1e-6 || endClip.w <= 1e-6) return false;
    ray.inverseW = 1.0 / vec2(startClip.w, endClip.w);
    ray.startUV = vec2(startClip.x, -startClip.y) * ray.inverseW.x * 0.5 + 0.5;
    vec2 endUV = vec2(endClip.x, -endClip.y) * ray.inverseW.y * 0.5 + 0.5;
    if (any(lessThan(ray.startUV, vec2(0.0))) || any(greaterThan(ray.startUV, vec2(1.0)))) return false;
    ray.deltaUV = endUV - ray.startUV;
    ray.depthOverW = -vec2(startVS.z, endVS.z) * ray.inverseW;
    ray.travelOverW = vec2(0.0, distance * ray.inverseW.y);

    float exitFraction = 1.0;
    for (int axis = 0; axis < 2; ++axis)
    {
        float delta = ray.deltaUV[axis];
        if (abs(delta) > 1e-8)
            exitFraction = min(exitFraction,
                ((delta > 0.0 ? 1.0 : 0.0) - ray.startUV[axis]) / delta);
    }
    exitFraction = clamp(exitFraction, 0.0, 1.0);
    ray.deltaUV *= exitFraction;
    ray.inverseW.y = mix(ray.inverseW.x, ray.inverseW.y, exitFraction);
    ray.depthOverW.y = mix(ray.depthOverW.x, ray.depthOverW.y, exitFraction);
    ray.travelOverW.y = mix(ray.travelOverW.x, ray.travelOverW.y, exitFraction);
    vec2 span = abs(ray.deltaUV) * vec2(size);
    ray.pixelSpan = max(span.x, span.y);

    // 深度对应的像素中心到原接收平面的有符号距离，无须逐步重建世界坐标。
    float nx = normalVS.x / projection[0][0];
    float ny = normalVS.y / projection[1][1];
    ray.receiverPlane = vec4(2.0 * nx, -2.0 * ny,
        nx * (projection[2][0] - 1.0) + ny * (projection[2][1] + 1.0) - normalVS.z,
        dot(normalVS, surfaceVS.xyz));
    return ray.pixelSpan >= 0.5;
}

// 先在齐次深度中测试区间，未命中的步数不执行透视除法。
bool ContactShadowDepthInterval(ContactShadowRay ray, float fraction, float halfStep,
    float sceneDepth, float depthBias, float thickness, out float nearDepth)
{
    vec2 f = clamp(vec2(fraction - halfStep, fraction + halfStep), vec2(0.0), vec2(1.0));
    vec2 k = mix(vec2(ray.inverseW.x), vec2(ray.inverseW.y), f);
    vec2 q = mix(vec2(ray.depthOverW.x), vec2(ray.depthOverW.y), f);
    bool ascending = ray.depthOverW.y * ray.inverseW.x >= ray.depthOverW.x * ray.inverseW.y;
    float nearQ = ascending ? q.x : q.y;
    float nearK = ascending ? k.x : k.y;
    float farQ = ascending ? q.y : q.x;
    float farK = ascending ? k.y : k.x;
    nearDepth = 0.0;
    if (farQ <= (sceneDepth + depthBias) * farK || nearQ >= (sceneDepth + thickness) * nearK)
        return false;
    nearDepth = nearQ / nearK;
    return true;
}

float ContactShadowReceiverPlaneDistance(ContactShadowRay ray, vec2 pixelUV, float depth)
{
    return dot(ray.receiverPlane.xyz, vec3(pixelUV, 1.0)) * depth - ray.receiverPlane.w;
}

#endif
