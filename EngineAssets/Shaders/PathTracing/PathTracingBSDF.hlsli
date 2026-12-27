#ifndef VANS_PATH_TRACING_BSDF
#define VANS_PATH_TRACING_BSDF

static const float PT_PI = 3.14159265358979323846;

uint PTRandomBits(inout uint state)
{
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float PTRandom(inout uint state) { return float(PTRandomBits(state) >> 8u) * (1.0 / 16777216.0); }
float2 PTRandom2(inout uint state) { float x = PTRandom(state); return float2(x, PTRandom(state)); }
float PTMax(float3 value) { return max(value.x, max(value.y, value.z)); }
float PTLuminance(float3 value) { return dot(value, float3(0.2126, 0.7152, 0.0722)); }

float3 PTFresnel(float3 f0, float cosine)
{
    float x = 1.0 - saturate(cosine), x2 = x * x;
    return f0 + (1.0 - f0) * (x2 * x2 * x);
}
float PTMIS(float pdf, float competingPdf)
{
    // 先缩放，避免高亮小光源的密度平方溢出。
    float denominator = max(pdf, competingPdf);
    if (denominator <= 0.0) return 0.0;
    float a = pdf / denominator, b = competingPdf / denominator;
    return a * a / (a * a + b * b);
}
void PTBasis(float3 normal, out float3 tangent, out float3 bitangent)
{
    tangent = normalize(cross(abs(normal.z) < 0.999 ? float3(0, 0, 1) : float3(0, 1, 0), normal));
    bitangent = cross(normal, tangent);
}
float3 PTCosineHemisphere(float2 u)
{
    float radius = sqrt(u.x), angle = 2.0 * PT_PI * u.y;
    return float3(radius * cos(angle), radius * sin(angle), sqrt(max(0.0, 1.0 - u.x)));
}
float3 PTUniformSphere(float2 u)
{
    float z = 1.0 - 2.0 * u.x, radius = sqrt(max(0.0, 1.0 - z * z)), angle = 2.0 * PT_PI * u.y;
    return float3(radius * cos(angle), radius * sin(angle), z);
}

struct PTMaterial
{
    float3 baseColor;
    float metallic;
    float roughness;
    float specular;
    float leafMask;
    float terrainAO;
};
float3 PTF0(PTMaterial material)
{ return lerp((0.08 * material.specular).xxx, material.baseColor, material.metallic); }
float PTSpecularProbability(PTMaterial material, float noV)
{
    float3 f = PTFresnel(PTF0(material), noV);
    float reflection = max(PTLuminance(f), 0.0);
    float diffuse = PTLuminance(material.baseColor * (1.0 - material.metallic) * (1.0 - f));
    return reflection + diffuse > 0.0 ? saturate(reflection / (reflection + diffuse)) : 0.0;
}
float PTGGXD(float3 halfVector, float alpha)
{
    // Avoid catastrophic cancellation at near-mirror roughness and normal incidence.
    float a2 = alpha * alpha;
    float denominator = dot(halfVector.xy, halfVector.xy) + a2 * halfVector.z * halfVector.z;
    return a2 / (PT_PI * denominator * denominator);
}
float PTGGXG1(float cosine, float alpha)
{
    return 2.0 * cosine / max(cosine + sqrt(alpha * alpha + (1.0 - alpha * alpha) * cosine * cosine), 1e-20);
}
// Heitz 2018 VNDF：采样与 PDF 使用相同的 alpha=roughness²、Smith G1。
float3 PTSampleVisibleGGX(float3 view, float2 alpha, float2 u)
{
    float3 stretched = normalize(float3(alpha * view.xy, view.z));
    float length2 = dot(stretched.xy, stretched.xy);
    float3 t1 = length2 > 0.0 ? float3(-stretched.y, stretched.x, 0.0) * rsqrt(length2) : float3(1, 0, 0);
    float3 t2 = cross(stretched, t1);
    float radius = sqrt(u.x), angle = 2.0 * PT_PI * u.y;
    float diskX = radius * cos(angle), diskY = radius * sin(angle);
    float blend = 0.5 * (1.0 + stretched.z);
    diskY = (1.0 - blend) * sqrt(max(0.0, 1.0 - diskX * diskX)) + blend * diskY;
    float3 normal = diskX * t1 + diskY * t2 + sqrt(max(0.0, 1.0 - diskX * diskX - diskY * diskY)) * stretched;
    return normalize(float3(alpha * normal.xy, max(normal.z, 0.0)));
}
// 返回 f*cos(theta)。离散镜面不进入连续方向密度。
float3 PTDiffuse(PTMaterial material, float3 view, float3 light)
{
    float3 f0 = PTF0(material);
    float3 transmission = (1.0 - PTFresnel(f0, view.z)) * (1.0 - PTFresnel(f0, light.z));
    return material.baseColor * (1.0 - material.metallic) * transmission * (light.z / PT_PI);
}
float3 PTEvaluateBSDF(PTMaterial material, float3 view, float3 light, out float pdf)
{
    pdf = 0.0;
    if (view.z <= 0.0 || light.z <= 0.0) return 0.0;
    float probability = PTSpecularProbability(material, view.z);
    float3 halfVector = normalize(view + light);
    float3 f = PTFresnel(PTF0(material), dot(view, halfVector));
    // 漫反射穿过表面的入射/出射界面；对称项维持互易性，避免掠射白炉增能。
    float3 value = PTDiffuse(material, view, light);
    pdf = (1.0 - probability) * light.z / PT_PI;
    if (material.roughness > 0.0)
    {
        float alpha = max(material.roughness * material.roughness, 1e-4);
        float distribution = PTGGXD(halfVector, alpha);
        float g1 = PTGGXG1(view.z, alpha), g2 = g1 * PTGGXG1(light.z, alpha);
        value += f * (distribution * g2 / (4.0 * view.z));
        pdf += probability * distribution * g1 / (4.0 * view.z);
    }
    return value;
}
struct PTBSDFSample
{
    float3 direction;
    float3 weight;
    float pdf;
    bool delta;
#ifdef PT_WITH_REGIR
    bool sampledSpecular;
#endif
};
PTBSDFSample PTSampleBSDF(PTMaterial material, float3 view, inout uint random)
{
    PTBSDFSample result = (PTBSDFSample)0;
    if (view.z <= 0.0) return result;
    float probability = PTSpecularProbability(material, view.z);
    bool specular = PTRandom(random) < probability;
#ifdef PT_WITH_REGIR
    result.sampledSpecular = specular;
#endif
    if (specular && material.roughness == 0.0)
    {
        result.direction = float3(-view.xy, view.z);
        result.weight = PTFresnel(PTF0(material), view.z) / probability;
        result.pdf = probability;
        result.delta = true;
        return result;
    }
    result.direction = specular ? reflect(-view, PTSampleVisibleGGX(view,
        max(material.roughness * material.roughness, 1e-4), PTRandom2(random))) : PTCosineHemisphere(PTRandom2(random));
    float3 value = PTEvaluateBSDF(material, view, result.direction, result.pdf);
    result.weight = result.pdf > 0.0 ? value / result.pdf : 0.0;
    return result;
}
#endif
