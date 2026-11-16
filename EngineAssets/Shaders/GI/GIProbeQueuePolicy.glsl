#ifndef GI_PROBE_QUEUE_POLICY_GLSL
#define GI_PROBE_QUEUE_POLICY_GLSL
#include "GIProbeFrustum.h"

// The interpolation support can intersect the view even when its probe center
// is outside. Test homogeneous Vulkan planes (0 <= z <= w), without a distance cut.
bool GI_ProbeSupportInView(mat4 viewProjection, vec3 center, vec3 extent)
{
    mat4 rows = transpose(viewProjection);
    for (uint side = 0u; side < 6u; ++side)
    {
        vec4 plane = side == 4u ? rows[2] :
            (side == 5u ? rows[3] - rows[2] : rows[3] + (side % 2u == 0u ? rows[side / 2u] : -rows[side / 2u]));
        if (dot(plane, vec4(center, 1.0)) + dot(abs(plane.xyz), extent) < 0.0) return false;
    }
    return true;
}

uint GI_ProbeUpdateCategory(bool visible, bool cold, bool geometryDirty, bool lightingDirty,
    bool upgrade, bool support, bool expired)
{
    if (visible && cold) return 0u;
    if (visible && geometryDirty) return 1u;
    if (visible && lightingDirty) return 2u;
    if (visible && upgrade) return 3u;
    if (visible) return 4u;
    if (geometryDirty || lightingDirty || support) return 5u;
    if (cold || expired) return 6u;
    return 7u;
}

uint GI_ProbeUpdateBucket(uint category, uint age, float distanceBand)
{
    // Keep the existing 8 * 32 buckets and the high demand flag bits separate.
    // Waiting takes precedence over distance; equal buckets keep cursor rotation.
    return category * 32u + (3u - min(age / 8u, 3u)) * 8u + min(uint(distanceBand), 7u);
}

bool GI_ProbeRelocationRetryDue(bool fixedWorld,bool published,bool contributes,
    bool geometryDirty,uint frame,uint lastAttempt)
{
    // 已确认不参与插值的墙内探针不能每帧占满 cold 队列；保留有界重试。
    // 首次检查和几何变化立即执行，正常可贡献探针不受此间隔影响。
    const uint retryInterval=8u;
    return !fixedWorld || !published || contributes || geometryDirty || frame-lastAttempt>=retryInterval;
}
#endif
