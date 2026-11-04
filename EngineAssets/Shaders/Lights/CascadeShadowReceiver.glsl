#ifndef VANS_CASCADE_SHADOW_RECEIVER_GLSL
#define VANS_CASCADE_SHADOW_RECEIVER_GLSL

// 主视图有光栅/接收几何差异；离屏消费者保留原有数值余量。
#ifndef VANS_CASCADE_NUMERIC_BIAS_TEXELS
#define VANS_CASCADE_NUMERIC_BIAS_TEXELS 0.1
#endif

struct CascadeProjection
{
    vec2 uv;
    float depth;
    float valid;
};

// depthGradient 按阴影 texel 计量；depthBias 只处理数值和栅格误差。
struct CascadeReceiver
{
    CascadeProjection projection;
    vec2 depthGradient;
    float depthBias;
    float planeClearance;
};

CascadeProjection ProjectCascadeMatrix(mat4 matrix, vec3 positionWS)
{
    vec4 clip = matrix * vec4(positionWS, 1.0);
    vec3 ndc = clip.xyz / max(abs(clip.w), 1e-6);
    CascadeProjection p;
    p.depth = ndc.z * 0.5 + 0.5;
    p.uv = vec2(ndc.x, -ndc.y) * 0.5 + 0.5;
    p.valid = all(greaterThan(p.uv, vec2(0.0))) &&
              all(lessThan(p.uv, vec2(1.0))) && p.depth > 0.0 && p.depth < 1.0 ? 1.0 : 0.0;
    return p;
}

CascadeReceiver BuildCascadeReceiverMatrix(mat4 matrix, vec3 positionWS,
    vec3 geometricNormalWS, ivec2 size, float worldTexel, float depthScale, float normalOffsetWorld)
{
    vec3 n = geometricNormalWS * inversesqrt(max(dot(geometricNormalWS, geometricNormalWS), 1e-12));
    vec3 rowX = vec3(matrix[0][0], matrix[1][0], matrix[2][0]);
    vec3 rowY = vec3(matrix[0][1], matrix[1][1], matrix[2][1]);
    vec3 rowZ = vec3(matrix[0][2], matrix[1][2], matrix[2][2]);
    vec3 lightDirection = -normalize(rowZ);
    float signedNdotL = dot(n, lightDirection);
    n *= signedNdotL < 0.0 ? -1.0 : 1.0;
    float ndl = abs(signedNdotL);
    float offsetWorld = normalOffsetWorld * sqrt(max(1.0 - ndl * ndl, 0.0));
    vec3 right = rowX * (worldTexel * float(size.x) * 0.5);
    vec3 up = rowY * (worldTexel * float(size.y) * 0.5);

    CascadeReceiver receiver;
    CascadeProjection original = ProjectCascadeMatrix(matrix, positionWS);
    receiver.projection = ProjectCascadeMatrix(matrix, positionWS + n * offsetWorld);
    // 仅在几乎完全平行时限制分母，避免退化平面生成无穷比较深度。
    receiver.depthGradient = clamp(worldTexel * depthScale *
        vec2(dot(n, right), -dot(n, up)) / max(ndl, 1e-4), vec2(-0.25), vec2(0.25));
    // 数值余量与真实法线偏移分离，调用路径按其接收几何误差选择。
    receiver.depthBias = max(worldTexel * depthScale * VANS_CASCADE_NUMERIC_BIAS_TEXELS, 2e-7);
    receiver.planeClearance = max(original.depth + dot(receiver.depthGradient,
        (receiver.projection.uv - original.uv) * vec2(size)) - receiver.projection.depth, 0.0);
    return receiver;
}

float CascadeReceiverDepth(CascadeReceiver receiver, vec2 texelOffset)
{
    return receiver.projection.depth + dot(receiver.depthGradient, texelOffset) - receiver.depthBias;
}

// 硬件 PCF 内部四个 texel 共享比较深度，只补足法线偏移尚未覆盖的局部误差。
float CascadeComparisonDepth(CascadeReceiver receiver, vec2 sampleUV, ivec2 size)
{
    vec2 f = fract(sampleUV * vec2(size) - 0.5);
    vec2 g = receiver.depthGradient;
    float minimumDelta = min(-f.x * g.x, (1.0 - f.x) * g.x) +
                         min(-f.y * g.y, (1.0 - f.y) * g.y);
    float residual = max(-minimumDelta - receiver.planeClearance, 0.0);
    return CascadeReceiverDepth(receiver,
        (sampleUV - receiver.projection.uv) * vec2(size)) - residual;
}

float CompareCascadeReceiverTexel(sampler2DArray shadowMap, ivec2 texel,
    int cascade, CascadeReceiver receiver, ivec2 size)
{
    texel = clamp(texel, ivec2(0), size - 1);
    float reference = CascadeReceiverDepth(receiver,
        vec2(texel) + 0.5 - receiver.projection.uv * vec2(size));
    return texelFetch(shadowMap, ivec3(texel, cascade), 0).r < reference ? 0.0 : 1.0;
}

float CompareCascadeReceiverBilinear(sampler2DArray shadowMap, vec2 uv,
    int cascade, CascadeReceiver receiver, ivec2 size)
{
    vec2 position = uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(position));
    vec2 f = fract(position);
    float a = CompareCascadeReceiverTexel(shadowMap, base, cascade, receiver, size);
    float b = CompareCascadeReceiverTexel(shadowMap, base + ivec2(1, 0), cascade, receiver, size);
    float c = CompareCascadeReceiverTexel(shadowMap, base + ivec2(0, 1), cascade, receiver, size);
    float d = CompareCascadeReceiverTexel(shadowMap, base + ivec2(1, 1), cascade, receiver, size);
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// 小半影只访问局部 4×4 texel，逐 texel 补偿平面，避免 24 次双线性查询重复读取。
float FilterCascadeReceiverTent(sampler2DArray shadowMap, int cascade,
    CascadeReceiver receiver, ivec2 size)
{
    vec2 position = receiver.projection.uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(position));
    vec2 f = fract(position);
    float visibility = 0.0;
    float weightSum = 0.0;
    for (int y = -1; y <= 2; ++y)
    for (int x = -1; x <= 2; ++x)
    {
        vec2 weight = max(vec2(1.5) - abs(vec2(x, y) - f), vec2(0.0));
        float w = weight.x * weight.y;
        visibility += w * CompareCascadeReceiverTexel(shadowMap, base + ivec2(x, y), cascade, receiver, size);
        weightSum += w;
    }
    return visibility / max(weightSum, 1e-6);
}

#endif
