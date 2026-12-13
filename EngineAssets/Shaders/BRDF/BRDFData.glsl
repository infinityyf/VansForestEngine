#ifndef COMMON_BRDF_INCLUDED
#define COMMON_BRDF_INCLUDED

#include "../Common/Common.glsl"
#include "PBRSpecular.glsl"

//brdf data set
#if !defined(PBRDataSetBind)
    #define PBRDataSetBind 0
#endif
#if !defined(PBRDataBinding)
    #define PBRDataBinding 2
#endif

// 1. 定义材质结构体 (注意对齐)
struct MaterialPayload
{
    vec4 albedo;
    float roughness;
    float metallic;
    float ao;
    float padding; // 显式填充：vec4(16) + 3*float(12) = 28。数组元素需要按最大成员(16)对齐，因此补齐到32。
};

// layout(set=PBRDataSetBind, binding=0) uniform MaterialData
// {
//     vec4 albedo;
//     float roughness;
//     float metallic;
//     float ao;
// };

layout(set=PBRDataSetBind, binding=PBRDataBinding, std430) readonly buffer MaterialData
{
    MaterialPayload materials[];
} materialDataBuffer;


#if !defined(PBRLutSetBind)
    #define PBRLutSetBind 0
#endif
//intergration lut
layout(set=PBRLutSetBind, binding=3) uniform sampler2D BRDFLUT;
//pbr texture set
layout(set=PBRLutSetBind, binding=4) uniform samplerCube PreConvDiffuseEnvironment;
layout(set=PBRLutSetBind, binding=5) uniform samplerCube PreConvSpecularEnvironment;
layout(set=PBRLutSetBind, binding=6) buffer shCoefficientsBuffer 
{
    float shCoefficients[27];
};
// Pre-integrated skin scattering LUT
// U = NdotL * 0.5 + 0.5,  V = curvature [0..1]
layout(set = PBRLutSetBind, binding = 7) uniform sampler2D SkinPreIntegratedLUT;
// Profile-indexed skin scattering LUT array. Layer contents initially mirror binding 7.
layout(set = PBRLutSetBind, binding = 19) uniform sampler2DArray SkinProfilePreIntegratedLUTArray;

// =============================================================================
// LTC (Linearly Transformed Cosines) LUTs for area-light BRDF.
//   Source data : selfshadow/ltc_code (MIT)
//   Format      : RGBA16F, 64x64, runtime-uploaded from embedded float arrays.
//   Parametrisation (matches selfshadow/ltc_code ltc.js row-major layout):
//      uv.x = roughness              in [0, 1]  (column axis)
//      uv.y = sqrt(1 - NoV)          in [0, 1]  (row axis)
//   LTC1: inverse LTC matrix coefficients (m11, m13, m22, m31)
//   LTC2: amplitude (R), GGX Fresnel/horizon term (G), sphere-clip threshold (B)
// =============================================================================
layout(set = PBRLutSetBind, binding = 11) uniform sampler2D LTC1;
layout(set = PBRLutSetBind, binding = 12) uniform sampler2D LTC2;

#include "ReflectionProbeData.glsl"

// Map (NoV, roughness) to the LTC LUT's UV space.
// Convention matches selfshadow/ltc_code and the generated LTCData:
//   uv.x = roughness           (column direction in ltc.js row-major data)
//   uv.y = sqrt(1 - NoV)       (row direction, puts samples near grazing angles)
vec2 LTC_Coords(float NoV, float roughness)
{
    float u = clamp(roughness, 0.0, 1.0);
    float v = sqrt(clamp(1.0 - NoV, 0.0, 1.0));
    // Half-texel offset for stable LINEAR sampling at edges (kLUTSize = 64).
    const float kLUTSize = 64.0;
    return vec2(u, v) * ((kLUTSize - 1.0) / kLUTSize) + (0.5 / kLUTSize);
}

// Sample the inverse LTC matrix coefficients (m11, m13, m22, m31).
vec4 LTC_SampleMatrix(float NoV, float roughness)
{
#ifdef VANS_GLASS_FIXED_LIGHTING_MIP
    return textureLod(LTC1, LTC_Coords(NoV, roughness), 0.0);
#else
    return texture(LTC1, LTC_Coords(NoV, roughness));
#endif
}

// Sample the LTC amplitude / Fresnel / sphere-clip terms.
//   .r = amplitude, .g = GGX Fresnel, .b = sphere-clip threshold
vec4 LTC_SampleAmp(float NoV, float roughness)
{
#ifdef VANS_GLASS_FIXED_LIGHTING_MIP
    return textureLod(LTC2, LTC_Coords(NoV, roughness), 0.0);
#else
    return texture(LTC2, LTC_Coords(NoV, roughness));
#endif
}

struct BRDFData
{
    vec3 albedo;
    vec3 normal;
    vec3 geometricNormal;
    float roughness;
    float metallic;
    float ao;
    vec3 fresnel0;
    vec3 viewDirection;
    vec3 positionWS;
    vec3 indirectDiffuse;
    vec4 indirectSpecular; // rgba: color, a: mask
};

float DistributionTrowbridgeReitzGGX(vec3 normal, vec3 halfvector, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(normal, halfvector), 0.0);
    float NdotH2 = NdotH * NdotH;

    float num = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;

    return num / denom;
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;

    float num = NdotV;
    float denom = NdotV * (1.0 - k) + k;

    return num / denom;
}

float GeometrySmith(vec3 normal, vec3 viewDir, vec3 lightDir, float roughness)
{
    float NdotV = max(dot(normal, viewDir), 0.0);
    float NdotL = max(dot(normal, lightDir), 0.0);
    // float ggx2 = DistributionTrowbridgeReitzGGX(normal, viewDir, roughness);
    // float ggx1 = DistributionTrowbridgeReitzGGX(normal, lightDir, roughness);
    float G1 = GeometrySchlickGGX(NdotV, roughness);
    float G2 = GeometrySchlickGGX(NdotL, roughness);

    return G1 * G2;
}

vec3 FresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(1.0 - cosTheta, 5.0);
}   

float GetMipLevelFromRoughness(float roughness)
{
    return clamp(roughness, 0.0, 1.0) *
        float(max(textureQueryLevels(PreConvSpecularEnvironment) - 1, 0));
}


float D_GGX(float NoH, float Roughness)
{
	Roughness = pow(Roughness,4);
	float D = (NoH * Roughness - NoH) * NoH + 1;
	return Roughness / (PI * D*D);
}

float Vis_SmithGGXCorrelated(float NoL, float NoV, float Roughness)
{
    // 高度相关Smith GGX可见性项（Height-Correlated Smith GGX）
    // 参考: Heitz 2014, "Understanding the Masking-Shadowing Function in Microfacet-Based BRDFs"
    // Vis = 0.5 / (NoL*sqrt(a²+NoV²*(1-a²)) + NoV*sqrt(a²+NoL²*(1-a²)))
    NoL = clamp(NoL, 0.0, 1.0);
    NoV = clamp(NoV, 0.0, 1.0);
    float a  = Roughness * Roughness;
    float a2 = a * a;

    // 修正: 各自使用自己的 NoV²/NoL²，而非乘法交换律导致的相同值
    float radV = a2 + NoV * NoV * (1.0 - a2);
    float radL = a2 + NoL * NoL * (1.0 - a2);

    float LambdaV = NoV * sqrt(max(radV, 0.0));
    float LambdaL = NoL * sqrt(max(radL, 0.0));

    float denom = LambdaL + LambdaV;
    const float EPS = 1e-6;
    if (denom <= EPS) return 0.0;

    // 修正: 移除多余的 /PI — V-term 不含 1/PI，D_GGX 已经包含
    return 0.5 / denom;
}

float SSR_BRDF(vec3 V, vec3 L, vec3 N, float Roughness)
{
	vec3 halfSum = L + V;
	float halfLengthSquared = dot(halfSum, halfSum);
	if (!(halfLengthSquared > 1e-8)) return 0.0;
	vec3 H = halfSum * inversesqrt(halfLengthSquared);

	float NoH = clamp(dot(N, H), 0.0, 1.0);
	float NoL = max(dot(N, L), 0);
	float NoV = max(dot(N, V), 0);

	float D = D_GGX(NoH, Roughness);
	float G = Vis_SmithGGXCorrelated(NoL, NoV, Roughness);

	return max(0, D * G);
}

void AmbientBRDF(BRDFData brdf, vec3 viewDirection, inout vec3 diffuse, inout vec3 specular)
{
    float NdotV = max(dot(brdf.normal, viewDirection), 0.0);
    vec3 F = fresnelSchlickRoughness(NdotV, brdf.fresnel0, brdf.roughness);

    //vec3 F = fresnelSchlickRoughness(NdotV, F0, brdf.roughness);
    vec3 kS = F;
    vec3 kD = 1.0 - kS;
    kD *= 1.0 - brdf.metallic;
    
    vec3 reflection = reflect(-viewDirection, brdf.normal);
	diffuse = brdf.indirectDiffuse * brdf.ao * kD * brdf.albedo;

    vec2 intergrationUV = vec2(NdotV, brdf.roughness);
    intergrationUV.y = 1 - intergrationUV.y;
    vec2 environmentBRDF = texture(BRDFLUT, intergrationUV).rg;

    // Roughness fade: SSR quality degrades on rough surfaces — smoothly
    // fall back to the pre-filtered cubemap which is always correct.
    float ssrFade = 1.0 - smoothstep(reflectionProbeLightingParams.x, reflectionProbeLightingParams.y, brdf.roughness);
    float ssrWeight = clamp(brdf.indirectSpecular.a * ssrFade, 0.0, 1.0);
	vec3 prefilteredColor = brdf.indirectSpecular.rgb;
	if (ssrWeight < 1.0)
	{
		ReflectionProbeSample probeSample = SampleReflectionProbes(
			brdf.positionWS, brdf.normal, reflection, brdf.roughness);
		vec3 probeAndSky = probeSample.specular;
		if (probeSample.coverage < 1.0)
		{
			float lod = GetMipLevelFromRoughness(brdf.roughness);
			vec3 skySpecular = SampleSkySpecularCube(PreConvSpecularEnvironment, reflection, lod);
			#ifdef AMBIENT_SKY_CACHE_ENABLED
				AmbientSkyTransmittanceSample skyVisibility = SampleAmbientSkyTransmittance(brdf.positionWS, reflection, brdf.roughness);
				skySpecular *= skyVisibility.visibility;
			#endif
			probeAndSky = mix(skySpecular, probeSample.specular, probeSample.coverage);
		}
		prefilteredColor = mix(probeAndSky, brdf.indirectSpecular.rgb, ssrWeight);
	}
    // LUT 已积分 Fresnel，镜面项用 F0 重建，避免重复放大掠射角反射。
    specular = prefilteredColor * (brdf.fresnel0 * environmentBRDF.x + environmentBRDF.y) * brdf.ao;
}

void DirectBRDF(BRDFData brdf, vec3 lightDirection, inout vec3 diffuse, inout vec3 specular)
{
    vec3 viewDirection = brdf.viewDirection;
    vec3 halfVector = normalize(lightDirection + viewDirection);
    float NdotH = max(dot(brdf.normal, halfVector), 0.0);
    float NdotL = max(dot(brdf.normal, lightDirection), 0.0);
    float NdotV = max(dot(brdf.normal, viewDirection), 0.0);
    float VdotH = max(dot(viewDirection, halfVector), 0.0);
    float roughness = clamp(brdf.roughness, 0.045, 1.0);

    if (NdotL <= 0.0 || NdotV <= 0.0)
    {
        diffuse = vec3(0.0);
        specular = vec3(0.0);
        return;
    }

    vec3 F0 = brdf.fresnel0;
    F0 = mix(F0, brdf.albedo, brdf.metallic);

    vec3 F = FresnelSchlick(VdotH, F0);
    float D = DistributionTrowbridgeReitzGGX(brdf.normal, halfVector, roughness);
    float G = GeometrySmith(brdf.normal, viewDirection, lightDirection, roughness);

    vec3 kS = F;
    vec3 kD = vec3(1.0) - kS;
    kD *= 1.0 - brdf.metallic;

    diffuse = vec3(NdotL/ PI) * brdf.albedo * kD;

    vec3 numerator = D * G * F;
    float denominator = 4.0 * max(NdotL, 0.001) * max(NdotV, 0.001);
    specular = (numerator / denominator) * NdotL;
}
#endif // COMMON_BRDF_INCLUDED
