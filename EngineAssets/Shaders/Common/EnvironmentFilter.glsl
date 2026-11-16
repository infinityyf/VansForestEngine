#ifndef ENVIRONMENT_FILTER_GLSL
#define ENVIRONMENT_FILTER_GLSL

vec2 EnvironmentHammersley(uint index, uint sampleCount)
{
    return vec2(float(index) / float(max(sampleCount, 1u)),
        RadicalInverse_VdC(index));
}

vec3 SampleEnvironmentGGXHalfVector(vec2 xi, vec3 normal, float roughness)
{
    float alpha = roughness * roughness;
    float phi = 2.0 * PI * xi.x;
    float cosTheta = sqrt((1.0 - xi.y) /
        max(1.0 + (alpha * alpha - 1.0) * xi.y, 1.0e-6));
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
    vec3 halfVector = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    vec3 up = abs(normal.z) < 0.999
        ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, normal));
    vec3 bitangent = cross(normal, tangent);
    return normalize(tangent * halfVector.x +
        bitangent * halfVector.y + normal * halfVector.z);
}


// 每条积分样本代表 1/(N*pdf) 立体角。按覆盖面积读取辐射 mip，避免
// HDR 太阳被少量点采样重复成孤立亮斑；不裁剪辐射能量，也不模糊材质。
float EnvironmentSampleLod(vec3 direction, float pdf, uint sampleCount,
    float faceResolution, float maxLod)
{
    vec3 d = abs(direction);
    float major = max(max(d.x, d.y), d.z);
    float texelSolidAngle = 4.0 * major * major * major /
        (faceResolution * faceResolution);
    float sampleSolidAngle = 1.0 / max(float(sampleCount) * pdf, 1e-8);
    return clamp(0.5 * log2(sampleSolidAngle / texelSolidAngle), 0.0, maxLod);
}
#endif
