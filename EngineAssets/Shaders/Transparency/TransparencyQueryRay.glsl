#ifndef VANS_TRANSPARENCY_QUERY_RAY_GLSL
#define VANS_TRANSPARENCY_QUERY_RAY_GLSL
// Geometry, not camera-depth ordering, decides whether a retained sample can
// lie on a refracted ray. Callers own the screen footprint and opaque endpoint.
bool TransparencyQueryRayCandidate(vec3 origin, vec3 direction, float minimumDistance, float maximumDistance,
    vec3 candidate, float transverseTolerance, uint sourceToken, uint candidateToken, out float distance)
{
    distance = 0.0;
    if (sourceToken == candidateToken || any(isnan(origin)) || any(isinf(origin)) ||
        any(isnan(direction)) || any(isinf(direction)) || any(isnan(candidate)) || any(isinf(candidate)) ||
        isnan(minimumDistance) || isinf(minimumDistance) || isnan(maximumDistance) || isinf(maximumDistance) ||
        isnan(transverseTolerance) || isinf(transverseTolerance) || minimumDistance < 0.0 ||
        maximumDistance <= minimumDistance || transverseTolerance < 0.0 || abs(dot(direction,direction)-1.0) > 0.001) return false;
    vec3 delta = candidate-origin;
    distance = dot(delta,direction);
    vec3 transverse = delta-direction*distance;
    return distance > minimumDistance && distance <= maximumDistance &&
        dot(transverse,transverse) <= transverseTolerance*transverseTolerance;
}
#endif
