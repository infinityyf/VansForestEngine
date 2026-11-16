#ifndef VANS_SSR_RAY_GLSL
#define VANS_SSR_RAY_GLSL

const float SSR_MIRROR_ROUGHNESS = 0.1;
const uint SSR_GLOSSY_RAYS = 4u;
#define SSR_CAMERA_HISTORY_RESET (FrameParams.w > 0.5)

bool SSRValidReceiver(vec4 position, vec3 normal, float roughness)
{
    return position.w > 0.0 && dot(normal, normal) >= 0.25 &&
        !any(isnan(position)) && !any(isinf(position)) && !any(isinf(normal)) &&
        roughness >= 0.0 && roughness <= 1.0;
}

vec2 SSRProjectUV(mat4 matrix, vec4 world)
{
    vec4 clip = matrix * world;
    return clip.xy / clip.w * vec2(0.5, -0.5) + 0.5;
}

// 运动矢量不含 jitter。当前和历史使用各自的投影偏移。
vec2 SSRPreviousUV(vec2 uv, vec4 world, vec2 velocity)
{
    vec2 jitter = SSRProjectUV(VPMatrix, world) - SSRProjectUV(UnjitteredVPMatrix, world);
    vec2 previousJitter = SSRProjectUV(LastVPMatrix, world) - SSRProjectUV(LastUnjitteredVPMatrix, world);
    return uv - velocity + previousJitter - jitter;
}

vec2 SSRHammersley(ivec2 pixel, uint index)
{
    uint frame = uint(FrameIndex) & 7u;
    ivec2 phase = ivec2(113u * frame, 71u * frame);
    uint seed = PixelSeedHash(pixel + phase);
    uint scramble = PixelSeedHash(pixel + ivec2(37u * frame + 31u, 89u * frame + 173u));
    return vec2(fract(float(index) / float(SSR_GLOSSY_RAYS) + float(seed & 65535u) / 65536.0),
        float((bitfieldReverse(index) >> 16u) ^ (scramble & 65535u)) / 65536.0);
}

// 球冠法采样 GGX 可见法线。限制球冠下界可减少指向地平线下的反射样本。
vec3 SSRGlossyDirection(mat3 basis, vec3 tangentView, float roughness, vec2 samplePoint)
{
    float alpha = roughness * roughness;
    vec3 stretchedView = normalize(vec3(alpha * tangentView.xy, tangentView.z));
    float s = 1.0 + length(tangentView.xy);
    float s2 = s * s;
    float a2 = alpha * alpha;
    float bound = s2 * (1.0 - a2) / (s2 + a2 * tangentView.z * tangentView.z);
    float z = mix(1.0, -bound * stretchedView.z, samplePoint.y);
    float radial = sqrt(max(1.0 - z*z, 0.0));
    float phi = TWO_PI * samplePoint.x;
    vec3 halfway = vec3(radial * cos(phi), radial * sin(phi), z) + stretchedView;
    vec3 microNormal = normalize(vec3(alpha * halfway.xy, max(halfway.z, 0.0)));
    return basis * reflect(-tangentView, microNormal);
}

#endif
