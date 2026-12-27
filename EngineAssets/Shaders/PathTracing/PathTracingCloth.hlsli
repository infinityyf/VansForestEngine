// Adapt the existing cloth evaluator and its energy LUT to the current material set.
struct ClothMaterialPayload { float4 sheenColorWeight, transmittanceRoughness, surface; uint4 flags; };
[[vk::binding(16, 1)]] StructuredBuffer<ClothMaterialPayload> clothMaterials;
[[vk::combinedImageSampler]] [[vk::binding(8, 1)]] SamplerState clothSampler;
typedef float4 vec4;
void BuildStableClothFrame(float3 n, out float3 t, out float3 b) { PTBasis(n, t, b); }
float3 PTVector(float s) { return s; }
float3 PTVector(float x, float y, float z) { return float3(x, y, z); }
float2 PTClothSize(Texture2D<float4> lut)
{
    uint width, height;
    lut.GetDimensions(width, height);
    return float2(width, height);
}
#define CLOTH_DATA_INCLUDED
#define layout(s,b) [[vk::combinedImageSampler]] [[vk::binding(8, 1)]]
#define sampler2D Texture2D<float4>
#define textureSize(t,l) PTClothSize(t)
#define texture(t,uv) t.SampleLevel(clothSampler, uv, 0)
#define PI PT_PI
#define vec3(...) PTVector(__VA_ARGS__)
#define mix lerp
#include "../BRDF/ClothBSDF.glsl"
#include "../Cloth/ClothCoverage.glsl"
#undef mix
#undef vec3
#undef PI
#undef texture
#undef textureSize
#undef sampler2D
#undef layout
#undef CLOTH_DATA_INCLUDED

// Fiber is the local X axis. The two cosine hemispheres share one probability
// budget with the anisotropic visible-normal reflection proposal.
struct PTCloth
{
    ClothMaterialPayload data;
    float2 alpha;
    float transmission, reflection;
};
PTCloth PTResolveCloth(ClothMaterialPayload data, float roughness, float mask)
{
    PTCloth c;
    data.sheenColorWeight.w *= mask;
    c.data = data;
    ClothAnisotropicRoughness(roughness, data.surface.y, c.alpha.x, c.alpha.y);
    c.transmission = PTLuminance(data.transmittanceRoughness.rgb);
    c.reflection = (1.0 - c.transmission) * 0.25 * data.surface.x;
    return c;
}
float3 PTEvaluateCloth(PTCloth c, PTMaterial m, float3 v, float3 l, out float pdf, out float3 diffuse)
{
    diffuse = 0;
    float3 specular = 0;
    ClothShadingData surface = {m.baseColor, float3(0,0,1), v, m.roughness};
    DirectBRDF_Cloth(surface, c.data, float3(1,0,0), l, diffuse, specular);
    pdf = abs(l.z) / PT_PI * (l.z < 0.0 ? c.transmission : 1.0 - c.transmission - c.reflection);
    if (l.z > 0.0 && c.reflection > 0.0)
    {
        float3 h = normalize(v + l);
        float3 stretched = float3(h.xy / c.alpha, h.z);
        float d = dot(stretched, stretched);
        float g = v.z + length(float3(c.alpha * v.xy, v.z));
        pdf += c.reflection / (2.0 * g * PT_PI * c.alpha.x * c.alpha.y * d * d);
    }
    return diffuse + specular;
}
PTBSDFSample PTSampleCloth(PTCloth c, PTMaterial m, float3 v, inout uint random, out float3 diffuse)
{
    diffuse = 0;
    PTBSDFSample result = (PTBSDFSample)0;
    float select = PTRandom(random);
    float2 u = PTRandom2(random);
    if (select < c.reflection)
    {
        result.direction = reflect(-v, PTSampleVisibleGGX(v, c.alpha, u));
        if (result.direction.z <= 0.0) return (PTBSDFSample)0;
    }
    else
    {
        result.direction = PTCosineHemisphere(u);
        if (select < c.reflection + c.transmission) result.direction.z *= -1.0;
    }
    float3 value = PTEvaluateCloth(c, m, v, result.direction, result.pdf, diffuse);
    result.weight = result.pdf > 0.0 ? value / result.pdf : 0.0;
    return result;
}
