#ifndef VANS_TILE_LIGHT_CULLING_GLSL
#define VANS_TILE_LIGHT_CULLING_GLSL

// Project the view-space sphere's enclosing box after clipping its depth interval.
// Positive W makes projective extrema occur at the box corners. This remains
// conservative when the sphere crosses the near plane, including an off-axis camera.
// No opaque depth is used: transparent surfaces and volume lighting share this list.
bool ProjectTileLightSphere(mat4 projection, vec3 centerVS, float radius,
    float nearDistance, float farDistance, out vec4 bounds)
{
    bounds = vec4(0.0);
    float minDepth = max(-centerVS.z - radius, nearDistance);
    float maxDepth = min(-centerVS.z + radius, farDistance);
    if (radius <= 0.0 || maxDepth < minDepth) return false;
    bounds = vec4(1e30, -1e30, 1e30, -1e30);
    for (int corner = 0; corner < 8; ++corner)
    {
        vec3 p = vec3(centerVS.xy + vec2((corner & 1) == 0 ? -radius : radius,
            (corner & 2) == 0 ? -radius : radius),
            -((corner & 4) == 0 ? minDepth : maxDepth));
        vec4 clip = projection * vec4(p, 1.0);
        vec2 ndc = clip.xy / clip.w;
        bounds = vec4(min(bounds.x, ndc.x), max(bounds.y, ndc.x),
            min(bounds.z, ndc.y), max(bounds.w, ndc.y));
    }
    return true;
}

const float TILE_LIGHT_BOUNDS_TOLERANCE = 2e-5;

bool TileLightBoundsIntersect(vec4 bounds, vec4 tileBounds)
{
    // Round outward at tangency; never exclude a light on a floating-point boundary.
    return bounds.y + TILE_LIGHT_BOUNDS_TOLERANCE >= tileBounds.x &&
        bounds.x - TILE_LIGHT_BOUNDS_TOLERANCE <= tileBounds.y &&
        bounds.w + TILE_LIGHT_BOUNDS_TOLERANCE >= tileBounds.z &&
        bounds.z - TILE_LIGHT_BOUNDS_TOLERANCE <= tileBounds.w;
}

vec4 TileLightTileBounds(uvec2 tile, vec2 ndcTileSize)
{
    float minX = -1.0 + float(tile.x) * ndcTileSize.x;
    float maxX = minX + ndcTileSize.x;
    float maxY = 1.0 - float(tile.y) * ndcTileSize.y;
    float minY = 1.0 - float(tile.y + 1u) * ndcTileSize.y;
    return vec4(minX, maxX, minY, maxY);
}

uint TileLightFallbackBoundary(uint tileCount, vec2 ndcTileSize,
    bool horizontal, bool entering, float limit)
{
    uint first = 0u;
    uint end = tileCount;
    while (first < end)
    {
        uint mid = first + (end - first) / 2u;
        vec4 tile = TileLightTileBounds(horizontal ? uvec2(mid, 0u) : uvec2(0u, mid), ndcTileSize);
        bool before = horizontal
            ? (entering ? tile.y < limit : tile.x <= limit)
            : (entering ? tile.z > limit : tile.w >= limit);
        if (before) first = mid + 1u;
        else end = mid;
    }
    return first;
}

// 记录原投影相交的整数瓦片范围，使用投影记录中剩余的两个字。
uvec2 TileLightPackFallbackSpan(vec4 bounds, uvec2 grid, vec2 ndcTileSize)
{
    const float margin = TILE_LIGHT_BOUNDS_TOLERANCE;
    uint left = TileLightFallbackBoundary(grid.x, ndcTileSize, true, true, bounds.x - margin);
    uint right = TileLightFallbackBoundary(grid.x, ndcTileSize, true, false, bounds.y + margin);
    uint top = TileLightFallbackBoundary(grid.y, ndcTileSize, false, true, bounds.w + margin);
    uint bottom = TileLightFallbackBoundary(grid.y, ndcTileSize, false, false, bounds.z - margin);
    return uvec2(left | (top << 16u), right | (bottom << 16u));
}

bool TileLightFallbackSpanContains(uvec2 span, uvec2 tile)
{
    uvec2 first = uvec2(span.x & 65535u, span.x >> 16u);
    uvec2 end = uvec2(span.y & 65535u, span.y >> 16u);
    return all(greaterThanEqual(tile, first)) && all(lessThan(tile, end));
}

vec2 TileLightSphereAxisSlopes(float center, float depth, float radius,
    vec2 clippedDepth, vec2 clippedRadius)
{
    vec2 minimum = (vec2(center) - clippedRadius) / clippedDepth;
    vec2 maximum = (vec2(center) + clippedRadius) / clippedDepth;
    vec2 bounds = vec2(min(minimum.x, minimum.y), max(maximum.x, maximum.y));
    // 在两个裁剪截面之外，极值只能出现在从相机出发的切线上。
    vec2 c = vec2(center, depth);
    float distanceSquared = dot(c, c);
    float radiusSquared = radius * radius;
    if (distanceSquared > radiusSquared)
    {
        float invDistanceSquared = 1.0 / distanceSquared;
        vec2 midpoint = c * (1.0 - radiusSquared * invDistanceSquared);
        vec2 offset = vec2(-depth, center) *
            (radius * sqrt(distanceSquared - radiusSquared) * invDistanceSquared);
        float depthMargin = 8e-6 * max(1.0, abs(depth) + radius);
        for (int side = 0; side < 2; ++side)
        {
            vec2 tangent = side == 0 ? midpoint - offset : midpoint + offset;
            if (tangent.y > 0.0 && tangent.y >= clippedDepth.x - depthMargin &&
                tangent.y <= clippedDepth.y + depthMargin)
            {
                float slope = tangent.x / tangent.y;
                bounds = vec2(min(bounds.x, slope), max(bounds.y, slope));
            }
        }
    }
    return bounds;
}

bool ProjectTileLightSphereTight(mat4 projection, vec3 centerVS, float radius,
    float nearDistance, float farDistance, out vec4 bounds)
{
    // 标准及偏轴透视中 clip.w=-z，屏幕坐标只依赖各自的轴与深度。
    if (projection[0].y != 0.0 || projection[1].x != 0.0 ||
        projection[0].w != 0.0 || projection[1].w != 0.0 ||
        projection[2].w != -1.0 || projection[3].w != 0.0 ||
        projection[3].x != 0.0 || projection[3].y != 0.0 || nearDistance <= 0.0)
        return ProjectTileLightSphere(projection, centerVS, radius, nearDistance, farDistance, bounds);

    bounds = vec4(0.0);
    float depth = -centerVS.z;
    if (radius <= 0.0 || min(depth + radius, farDistance) < max(depth - radius, nearDistance))
        return false;

    // 将相机变换及截面运算的舍入误差限制在扩大后的支持球内。
    float centerScale = max(max(abs(centerVS.x), abs(centerVS.y)), abs(depth));
    float paddedRadius = radius + max(1e-5, 8e-6 * max(centerScale, radius));
    vec2 clippedDepth = vec2(max(depth - paddedRadius, nearDistance),
        min(depth + paddedRadius, farDistance));
    vec2 delta = abs(clippedDepth - vec2(depth));
    vec2 clippedRadius = sqrt(max(vec2(0.0), (paddedRadius - delta) * (paddedRadius + delta)));
    vec2 x = TileLightSphereAxisSlopes(centerVS.x, depth, paddedRadius, clippedDepth, clippedRadius) *
        projection[0].x - projection[2].x;
    vec2 y = TileLightSphereAxisSlopes(centerVS.y, depth, paddedRadius, clippedDepth, clippedRadius) *
        projection[1].y - projection[2].y;
    bounds = vec4(min(x.x, x.y), max(x.x, x.y), min(y.x, y.y), max(y.x, y.y));
    bounds += vec4(-1.0, 1.0, -1.0, 1.0) * (8e-6 * max(abs(bounds), vec4(1.0)));
    if (any(isnan(bounds)) || any(isinf(bounds)))
        return ProjectTileLightSphere(projection, centerVS, radius, nearDistance, farDistance, bounds);
    return true;
}
#endif
