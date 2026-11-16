#ifndef TERRAIN_NORMAL_FRAME_GLSL
#define TERRAIN_NORMAL_FRAME_GLSL

mat3 TerrainCotangentFrame(vec3 normal, vec3 worldPosition, vec2 uv)
{
    vec3 dp1 = dFdx(worldPosition);
    vec3 dp2 = dFdy(worldPosition);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);

    vec3 dp2Perp = cross(dp2, normal);
    vec3 dp1Perp = cross(normal, dp1);
    vec3 tangent = dp2Perp * duv1.x + dp1Perp * duv2.x;
    vec3 bitangent = dp2Perp * duv1.y + dp1Perp * duv2.y;
    float frameLength = max(dot(tangent, tangent), dot(bitangent, bitangent));
    if (frameLength <= 1e-8)
    {
        vec3 fallbackTangent = cross(vec3(0.0, 0.0, 1.0), normal);
        float fallbackLength = dot(fallbackTangent, fallbackTangent);
        fallbackTangent = fallbackLength <= 1e-8
            ? vec3(1.0, 0.0, 0.0)
            : fallbackTangent * inversesqrt(fallbackLength);
        return mat3(fallbackTangent, cross(normal, fallbackTangent), normal);
    }

    float inverseLength = inversesqrt(frameLength);
    return mat3(tangent * inverseLength, bitangent * inverseLength, normal);
}

#endif
