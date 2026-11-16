#ifndef GI_PROBE_FRUSTUM_H
#define GI_PROBE_FRUSTUM_H

#ifdef __cplusplus
namespace VansGraphics {
using glm::mat4; using glm::vec2; using glm::vec3; using glm::vec4;
using glm::dot; using glm::length; using glm::transpose;
#endif

// Vulkan 无 jitter 六平面，只有 10 微米的世界空间数值容差，不扩张探针支持体。
#ifdef __cplusplus
inline
#endif
bool GI_ProbeCenterInView(mat4 viewProjection, vec3 center)
{
    mat4 rows = transpose(viewProjection);
    for (int side = 0; side < 6; ++side)
    {
        vec4 plane = side == 4 ? rows[2] :
            (side == 5 ? rows[3] - rows[2] : rows[3] + (side % 2 == 0 ? rows[side / 2] : -rows[side / 2]));
#ifdef __cplusplus
        float magnitude = length(vec3(plane));
        float signedDistance = dot(plane, vec4(center, 1.0f));
        if (!std::isfinite(magnitude) || !std::isfinite(signedDistance)) return false;
#else
        float magnitude = length(plane.xyz);
        float signedDistance = dot(plane, vec4(center, 1.0));
        if (isnan(magnitude) || isinf(magnitude) || isnan(signedDistance) || isinf(signedDistance)) return false;
#endif
        if (magnitude <= 0.0 || signedDistance < -0.00001 * magnitude) return false;
    }
    return true;
}

// 只扩大已请求 source 的允许支撑域。jitter guard 是当前帧的 NDC 偏移绝对值，
// 只扩左右上下；supportRadius 为最终 stencil reach（已含 relocation）+ receiver bias。
#ifdef __cplusplus
inline
#endif
bool GI_ProbeCenterInSupportView(mat4 viewProjection, vec3 center, float supportRadius, vec2 ndcGuard)
{
#ifdef __cplusplus
    if (!std::isfinite(supportRadius) || !std::isfinite(ndcGuard.x) || !std::isfinite(ndcGuard.y)) return false;
#else
    if (isnan(supportRadius) || isinf(supportRadius) || any(isnan(ndcGuard)) || any(isinf(ndcGuard))) return false;
#endif
    if (supportRadius < 0.0 || ndcGuard.x < 0.0 || ndcGuard.y < 0.0) return false;
    mat4 rows = transpose(viewProjection);
    for (int side = 0; side < 6; ++side)
    {
        vec4 plane = side == 4 ? rows[2] :
            (side == 5 ? rows[3] - rows[2] : rows[3] + (side % 2 == 0 ? rows[side / 2] : -rows[side / 2]));
        if (side < 4) plane += rows[3] * ndcGuard[side / 2];
#ifdef __cplusplus
        float magnitude = length(vec3(plane));
        float signedDistance = dot(plane, vec4(center, 1.0f));
        if (!std::isfinite(magnitude) || !std::isfinite(signedDistance)) return false;
#else
        float magnitude = length(plane.xyz);
        float signedDistance = dot(plane, vec4(center, 1.0));
        if (isnan(magnitude) || isinf(magnitude) || isnan(signedDistance) || isinf(signedDistance)) return false;
#endif
        if (magnitude <= 0.0) return false;
        float expandedDistance = (supportRadius + float(0.00001)) * magnitude;
#ifdef __cplusplus
        if (!std::isfinite(expandedDistance)) return false;
#else
        if (isnan(expandedDistance) || isinf(expandedDistance)) return false;
#endif
        if (signedDistance < -expandedDistance) return false;
    }
    return true;
}

#ifdef __cplusplus
}
#endif
#endif
