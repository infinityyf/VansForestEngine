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

// 运动矢量不含 jitter，偏移差由相机帧数据提供。
vec2 SSRPreviousUV(vec2 uv, vec2 velocity, vec2 historyJitterDeltaUV)
{
    return uv - velocity + historyJitterDeltaUV;
}

struct SSRRaySequence
{
    float rotation;
    uint scramble;
};

SSRRaySequence SSRPrepareRaySequence(ivec2 pixel)
{
    uint frame = (uint(FrameIndex) >> 2u) & 7u;
    ivec2 phase = ivec2(113u * frame, 71u * frame);
    uint seed = PixelSeedHash(pixel + phase);
    uint scramble = PixelSeedHash(pixel + ivec2(37u * frame + 31u, 89u * frame + 173u));
    return SSRRaySequence(float(seed & 65535u) / 65536.0, scramble & 65535u);
}

vec2 SSRHammersley(SSRRaySequence sequence, uint index)
{
    return vec2(fract(float(index) / float(SSR_GLOSSY_RAYS) + sequence.rotation),
        float((bitfieldReverse(index) >> 16u) ^ sequence.scramble) / 65536.0);
}

struct SSRGlossyLobe
{
    vec3 stretchedView;
    float alpha;
    float bound;
};

SSRGlossyLobe SSRPrepareGlossyLobe(vec3 tangentView, float roughness)
{
    float alpha = roughness * roughness;
    vec3 stretchedView = normalize(vec3(alpha * tangentView.xy, tangentView.z));
    float s = 1.0 + length(tangentView.xy);
    float s2 = s * s;
    float a2 = alpha * alpha;
    float bound = s2 * (1.0 - a2) / (s2 + a2 * tangentView.z * tangentView.z);
    return SSRGlossyLobe(stretchedView, alpha, bound);
}

// Same spherical-cap GGX samples; only the pixel-invariant preparation is shared.
vec3 SSRGlossyDirection(mat3 basis, vec3 tangentView, SSRGlossyLobe lobe, vec2 samplePoint)
{
    float z = mix(1.0, -lobe.bound * lobe.stretchedView.z, samplePoint.y);
    float radial = sqrt(max(1.0 - z*z, 0.0));
    float phi = TWO_PI * samplePoint.x;
    vec3 halfway = vec3(radial * cos(phi), radial * sin(phi), z) + lobe.stretchedView;
    vec3 microNormal = normalize(vec3(lobe.alpha * halfway.xy, max(halfway.z, 0.0)));
    return basis * reflect(-tangentView, microNormal);
}

#endif
