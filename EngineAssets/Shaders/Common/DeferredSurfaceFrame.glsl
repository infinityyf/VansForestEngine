#ifndef VANS_DEFERRED_SURFACE_FRAME
#define VANS_DEFERRED_SURFACE_FRAME

layout(location = 1) in vec3 normal_ws;
layout(location = 2) in vec3 tangent_ws;
layout(location = 3) in vec3 bitangent_ws;
layout(location = 13) flat in float modelOrientation;

// 在插值后恢复正交切线基，保留 UV 手性。退化时使用与几何法线不平行的轴。
mat3 VansDeferredFrame()
{
    float n2 = dot(normal_ws, normal_ws);
    vec3 n = n2 > 1e-16 ? normal_ws * inversesqrt(n2) : vec3(0, 0, 1);
    vec3 t = tangent_ws - n * dot(n, tangent_ws);
    if (dot(t, t) < 1e-16)
        t = cross(abs(n.z) < 0.9 ? vec3(0, 0, 1) : vec3(0, 1, 0), n);
    t = normalize(t);
    vec3 b = cross(n, t);
    return mat3(t, dot(b, bitangent_ws) < 0.0 ? -b : b, n);
}

vec3 VansDeferredNormal(mat3 frame, vec3 normalTS)
{
    float len2 = dot(normalTS, normalTS);
    return len2 > 1e-16 ? frame * (normalTS * inversesqrt(len2)) : frame[2];
}
#endif
