#include "VansMaterial.h"
#include "VansRenderSceneSnapshot.h"
#include "VansShaderManager.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "../Util/VansLog.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <type_traits>
using namespace VansGraphics;

namespace
{
std::string NormalizeSkinProfileName(std::string value)
{
	std::string normalized;
	normalized.reserve(value.size());
	for (char c : value)
	{
		const unsigned char uc = static_cast<unsigned char>(c);
		if (std::isalnum(uc))
			normalized.push_back(static_cast<char>(std::tolower(uc)));
	}

	if (normalized.empty() || normalized == "default" || normalized == "standard")
		return "neutral";
	if (normalized == "light" || normalized == "pale")
		return "fair";
	if (normalized == "brown" || normalized == "deep")
		return "dark";
	if (normalized == "ear" || normalized == "lip" || normalized == "thinarea")
		return "thin";
	if (normalized == "closeup" || normalized == "hero")
		return "cinematic";
	return normalized;
}

void AssignSkinProfile(
	VansBasePBRParam& legacy,
	VansSkinGPUParam& params,
	const glm::vec3& scatterColor,
	float scatterAmount,
	float roughness,
	float normalStrength,
	float specularScale,
	float transmissionScale,
	const glm::vec4& lobeIOR,
	const glm::vec4& profileControls,
	const glm::vec4& profileShape,
	const glm::vec4& profileLUT)
{
	legacy.m_albedo = scatterColor;
	legacy.m_roughness = roughness;
	legacy.m_metallic = normalStrength;
	legacy.m_ao = scatterAmount;
	legacy.padding = specularScale;
	params.scatterColorAmount = glm::vec4(scatterColor, scatterAmount);
	params.roughnessNormalSpecular = glm::vec4(roughness, normalStrength, specularScale, transmissionScale);
	params.lobeIOR = lobeIOR;
	params.profileControls = profileControls;
	params.profileShape = profileShape;
	params.profileLUT = profileLUT;
}

bool BuildSkinProfilePresetPayload(
	const std::string& normalizedProfile,
	VansBasePBRParam& legacy,
	VansSkinGPUParam& params)
{
	if (normalizedProfile == "custom")
		return true;

	if (normalizedProfile == "neutral")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.34f, 0.22f), 0.65f,
			0.62f, 0.35f, 1.0f, 1.0f,
			glm::vec4(0.75f, 1.75f, 1.4f, 0.72f),
			glm::vec4(1.0f, 1.0f, 1.0f, 0.35f),
			glm::vec4(1.0f, 1.0f, 1.0f, 1.0f),
			glm::vec4(0.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "fair")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.42f, 0.30f), 0.72f,
			0.58f, 0.38f, 1.05f, 1.15f,
			glm::vec4(0.70f, 1.85f, 1.4f, 0.74f),
			glm::vec4(1.20f, 1.12f, 0.90f, 0.42f),
			glm::vec4(1.15f, 1.05f, 0.90f, 1.10f),
			glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "medium")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(0.92f, 0.30f, 0.20f), 0.62f,
			0.64f, 0.35f, 0.95f, 0.95f,
			glm::vec4(0.78f, 1.75f, 1.4f, 0.70f),
			glm::vec4(1.00f, 0.95f, 1.05f, 0.32f),
			glm::vec4(1.00f, 0.90f, 0.75f, 1.00f),
			glm::vec4(2.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "dark")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(0.72f, 0.24f, 0.18f), 0.52f,
			0.68f, 0.32f, 0.90f, 0.75f,
			glm::vec4(0.82f, 1.90f, 1.4f, 0.68f),
			glm::vec4(0.85f, 0.85f, 1.20f, 0.24f),
			glm::vec4(0.85f, 0.75f, 0.62f, 0.80f),
			glm::vec4(3.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "thin")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.30f, 0.18f), 0.85f,
			0.54f, 0.42f, 1.10f, 1.60f,
			glm::vec4(0.66f, 1.65f, 1.4f, 0.76f),
			glm::vec4(1.45f, 1.65f, 0.65f, 0.50f),
			glm::vec4(1.35f, 1.15f, 0.90f, 1.25f),
			glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "cinematic")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.36f, 0.24f), 0.72f,
			0.58f, 0.45f, 1.15f, 1.20f,
			glm::vec4(0.68f, 1.95f, 1.42f, 0.78f),
			glm::vec4(1.30f, 1.15f, 0.90f, 0.45f),
			glm::vec4(1.20f, 1.00f, 0.82f, 1.20f),
			glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	return false;
}

bool ReadMaterialVec3(const VansMaterialParameterValue& value, glm::vec3& out)
{
	return std::visit([&](const auto& typedValue) -> bool
		{
			using T = std::decay_t<decltype(typedValue)>;
			if constexpr (std::is_same_v<T, glm::vec3>)
			{
				out = typedValue;
				return true;
			}
			else if constexpr (std::is_same_v<T, glm::vec4>)
			{
				out = glm::vec3(typedValue);
				return true;
			}
			else
			{
				return false;
			}
		}, value);
}

bool ReadMaterialFloat(const VansMaterialParameterValue& value, float& out)
{
	return std::visit([&](const auto& typedValue) -> bool
		{
			using T = std::decay_t<decltype(typedValue)>;
			if constexpr (std::is_same_v<T, float>)
			{
				out = typedValue;
				return true;
			}
			else if constexpr (std::is_same_v<T, std::int32_t> || std::is_same_v<T, std::uint32_t>)
			{
				out = static_cast<float>(typedValue);
				return true;
			}
			else
			{
				return false;
			}
		}, value);
}

bool ReadMaterialBool(const VansMaterialParameterValue& value, bool& out)
{
	if (const auto* enabled = std::get_if<bool>(&value))
	{
		out = *enabled;
		return true;
	}
	return false;
}

bool ReadMaterialString(const VansMaterialParameterValue& value, std::string& out)
{
	if (const auto* text = std::get_if<std::string>(&value))
	{
		out = *text;
		return true;
	}
	return false;
}

glm::vec4 ReadMaterialVec4Value(const VansMaterialParameterValue& value)
{
	return std::visit([](const auto& typedValue) -> glm::vec4
		{
			using T = std::decay_t<decltype(typedValue)>;
			if constexpr (std::is_same_v<T, float>)
				return glm::vec4(typedValue, 0.0f, 0.0f, 0.0f);
			else if constexpr (std::is_same_v<T, std::int32_t> || std::is_same_v<T, std::uint32_t>)
				return glm::vec4(static_cast<float>(typedValue), 0.0f, 0.0f, 0.0f);
			else if constexpr (std::is_same_v<T, glm::vec2>)
				return glm::vec4(typedValue, 0.0f, 0.0f);
			else if constexpr (std::is_same_v<T, glm::vec3>)
				return glm::vec4(typedValue, 0.0f);
			else if constexpr (std::is_same_v<T, glm::vec4>)
				return typedValue;
			else
				return glm::vec4(0.0f);
		}, value);
}

float Saturate(float value)
{
	return std::clamp(value, 0.0f, 1.0f);
}

uint8_t FloatToUNorm8(float value)
{
	return static_cast<uint8_t>(std::lround(Saturate(value) * 255.0f));
}

float LerpFloat(float a, float b, float t)
{
	return a + (b - a) * t;
}

float SkinLUTChannelResponse(
	float ndotl,
	float curvature,
	float scatterAmount,
	float scatterTint,
	float scatterRadius,
	float boundaryColorBleed,
	float transmissionDepthScale)
{
	const float profileCurvature = Saturate(curvature);
	const float channelRadius = std::clamp(scatterRadius, 0.05f, 4.0f);
	const float radiusResponse = 1.0f - std::exp(-channelRadius * 0.65f);
	const float thinness = profileCurvature * profileCurvature;
	const float wrap = std::clamp(0.08f + radiusResponse * (0.22f + 0.48f * thinness), 0.05f, 0.92f);
	const float wrappedDiffuse = Saturate((ndotl + wrap) / (1.0f + wrap));
	const float lambert = Saturate(ndotl);
	const float terminator = std::exp(-std::max(ndotl, 0.0f) * (2.0f + channelRadius)) *
		Saturate(-ndotl + wrap) * thinness;
	const float backScatter = terminator *
		std::exp(-std::max(-ndotl, 0.0f) * std::clamp(transmissionDepthScale, 0.05f, 4.0f) /
			(0.20f + channelRadius * 0.18f));
	const float scatterWeight = Saturate(scatterAmount) * Saturate(0.35f + 0.65f * profileCurvature);
	const float boundaryTint = std::clamp(boundaryColorBleed, 0.0f, 2.0f) * scatterWeight * thinness;
	const float tinted = wrappedDiffuse * LerpFloat(1.0f, std::max(scatterTint, 0.0f), Saturate(boundaryTint));
	const float scattered = Saturate(tinted + backScatter * std::max(scatterTint, 0.0f) * 0.42f);
	return LerpFloat(lambert, scattered, scatterWeight);
}
}

// ============================================================
// VansMaterial pass shader accessors.
// ============================================================
bool VansGraphics::IsDynamicSkinProfileLUTLayer(int layer)
{
	return layer >= VANS_FIRST_DYNAMIC_SKIN_PROFILE_LUT_LAYER &&
		layer < VANS_SKIN_PROFILE_LUT_LAYER_COUNT;
}

VansGraphics::VansSkinProfileLUTFingerprint VansGraphics::BuildSkinProfileLUTFingerprint(
	const VansSkinGPUParam& profile)
{
	auto quantize = [](float value)
	{
		if (!std::isfinite(value))
			value = 0.0f;
		return static_cast<int32_t>(std::lround(std::clamp(value, -8.0f, 8.0f) * 2048.0f));
	};

	return {
		quantize(profile.scatterColorAmount.r),
		quantize(profile.scatterColorAmount.g),
		quantize(profile.scatterColorAmount.b),
		quantize(profile.scatterColorAmount.w),
		quantize(profile.profileControls.x),
		quantize(profile.profileControls.z),
		quantize(profile.profileShape.r),
		quantize(profile.profileShape.g),
		quantize(profile.profileShape.b),
		quantize(profile.profileShape.w)
	};
}

std::string VansGraphics::NormalizeSkinProfilePresetName(std::string profileName)
{
	return NormalizeSkinProfileName(std::move(profileName));
}

bool VansGraphics::ResolveSkinProfilePresetPayload(
	const std::string& profileName,
	VansBasePBRParam& legacy,
	VansSkinGPUParam& params)
{
	return BuildSkinProfilePresetPayload(NormalizeSkinProfileName(profileName), legacy, params);
}

const char* VansGraphics::GetBuiltInSkinProfileLUTLayerName(int layer)
{
	switch (layer)
	{
	case 0: return "neutral";
	case 1: return "fair";
	case 2: return "medium";
	case 3: return "dark";
	default: return nullptr;
	}
}

bool VansGraphics::GenerateSkinProfileLUTPixels(
	const VansSkinGPUParam& profile,
	int width,
	int height,
	std::vector<uint8_t>& outPixels)
{
	if (width <= 0 || height <= 0)
		return false;

	outPixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 255u);

	const glm::vec3 scatterTint = glm::max(glm::vec3(profile.scatterColorAmount), glm::vec3(0.0f));
	const float scatterAmount = std::clamp(profile.scatterColorAmount.w, 0.0f, 1.0f);
	const float diffusionRadius = std::clamp(profile.profileControls.x, 0.05f, 4.0f);
	const float transmissionDepthScale = std::clamp(profile.profileControls.z, 0.05f, 4.0f);
	const glm::vec3 scatterRadius = glm::clamp(
		glm::vec3(profile.profileShape) * diffusionRadius,
		glm::vec3(0.05f),
		glm::vec3(4.0f));
	const float boundaryColorBleed = std::clamp(profile.profileShape.w, 0.0f, 2.0f);

	for (int y = 0; y < height; ++y)
	{
		const float curvature = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
		for (int x = 0; x < width; ++x)
		{
			const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
			const float ndotl = u * 2.0f - 1.0f;
			const size_t offset = (static_cast<size_t>(y) * static_cast<size_t>(width) +
				static_cast<size_t>(x)) * 4u;

			outPixels[offset + 0u] = FloatToUNorm8(SkinLUTChannelResponse(
				ndotl, curvature, scatterAmount, scatterTint.r, scatterRadius.r,
				boundaryColorBleed, transmissionDepthScale));
			outPixels[offset + 1u] = FloatToUNorm8(SkinLUTChannelResponse(
				ndotl, curvature, scatterAmount, scatterTint.g, scatterRadius.g,
				boundaryColorBleed, transmissionDepthScale));
			outPixels[offset + 2u] = FloatToUNorm8(SkinLUTChannelResponse(
				ndotl, curvature, scatterAmount, scatterTint.b, scatterRadius.b,
				boundaryColorBleed, transmissionDepthScale));
			outPixels[offset + 3u] = 255u;
		}
	}

	return true;
}

bool VansGraphics::GenerateBuiltInSkinProfileLUTLayer(
	int layer,
	int width,
	int height,
	std::vector<uint8_t>& outPixels)
{
	const char* profileName = GetBuiltInSkinProfileLUTLayerName(layer);
	if (!profileName)
		return false;

	VansBasePBRParam legacy;
	VansSkinGPUParam params;
	if (!ResolveSkinProfilePresetPayload(profileName, legacy, params))
		return false;

	return GenerateSkinProfileLUTPixels(params, width, height, outPixels);
}

VansGraphicsShader* VansGraphics::VansMaterial::GetPassShader(const std::string& passName) const
{
	auto it = m_PassShaders.find(passName);
	return (it != m_PassShaders.end()) ? it->second : nullptr;
}

bool VansGraphics::VansMaterial::HasPass(const std::string& passName) const
{
	return m_PassShaders.count(passName) > 0;
}

// ============================================================
// Material subclass destructors release owned Vulkan resources.
// ============================================================

VansGraphics::VansTransparentMaterial::~VansTransparentMaterial()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_TransparentOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_TransparentOwnedLayout);
}

VansGraphics::VansSkinMaterial::~VansSkinMaterial()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_SkinOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_SkinOwnedLayout);
}

bool VansGraphics::VansSkinMaterial::ApplySkinProfilePreset(const std::string& profileName)
{
	const std::string normalizedProfile = NormalizeSkinProfileName(profileName);
	VansBasePBRParam legacy = m_BasePBRParam;
	VansSkinGPUParam params = m_SkinParams;
	if (!BuildSkinProfilePresetPayload(normalizedProfile, legacy, params))
		return false;

	m_SkinProfileName = normalizedProfile;
	m_BasePBRParam = legacy;
	m_SkinParams = params;
	m_UseExplicitSkinProfileLUTLayer = false;
	return true;
}

VansGraphics::VansSkinGPUParam VansGraphics::VansSkinMaterial::BuildGPUParam() const
{
	VansSkinGPUParam payload = m_SkinParams;
	payload.scatterColorAmount = glm::vec4(
		glm::max(m_BasePBRParam.m_albedo, glm::vec3(0.0f)),
		std::clamp(m_BasePBRParam.m_ao, 0.0f, 1.0f));
	payload.roughnessNormalSpecular = glm::vec4(
		std::clamp(m_BasePBRParam.m_roughness, 0.045f, 1.0f),
		std::clamp(m_BasePBRParam.m_metallic, 0.0f, 2.0f),
		std::clamp(m_BasePBRParam.padding, 0.0f, 4.0f),
		std::clamp(m_SkinParams.roughnessNormalSpecular.w, 0.0f, 4.0f));
	payload.lobeIOR = glm::vec4(
		std::clamp(m_SkinParams.lobeIOR.x, 0.1f, 4.0f),
		std::clamp(m_SkinParams.lobeIOR.y, 0.1f, 4.0f),
		std::clamp(m_SkinParams.lobeIOR.z, 1.0f, 2.5f),
		std::clamp(m_SkinParams.lobeIOR.w, 0.0f, 1.0f));
	payload.profileControls = glm::vec4(
		std::clamp(m_SkinParams.profileControls.x, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileControls.y, 0.10f, 4.0f),
		std::clamp(m_SkinParams.profileControls.z, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileControls.w, 0.0f, 1.0f));
	payload.profileShape = glm::vec4(
		std::clamp(m_SkinParams.profileShape.x, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileShape.y, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileShape.z, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileShape.w, 0.0f, 2.0f));
	payload.profileLUT = glm::vec4(
		std::clamp(
			m_SkinParams.profileLUT.x,
			-1.0f,
			static_cast<float>(VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1)),
		std::clamp(m_SkinParams.profileLUT.y, 0.0f, 1.0f),
		0.0f,
		0.0f);
	payload.debugControls = glm::vec4(
		std::clamp(m_SkinParams.debugControls.x, 0.0f, 16.0f),
		0.0f,
		0.0f,
		0.0f);
	return payload;
}

VansGraphics::VansClothMaterial::~VansClothMaterial()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_ClothOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_ClothOwnedLayout);
}

VansGraphics::VansClothGPUParam VansGraphics::VansClothMaterial::BuildGPUParam() const
{
    auto rgb = [](const std::array<float, 3>& v) { return glm::vec3(v[0], v[1], v[2]); };
    return {glm::vec4(rgb(m_Params.sheenColor), m_Params.sheenWeight),
        glm::vec4(rgb(m_Params.diffuseTransmittance), m_Params.sheenRoughness),
        glm::vec4(m_Params.specularWeight, m_Params.anisotropy,
            m_Params.fiberRotationRadians, m_Params.alphaCutoff),
        glm::uvec4(m_Params.alphaMode == Vans::VansClothAlphaMode::Mask ? 1u : 0u,
            m_Params.doubleSided ? 1u : 0u, m_FiberDirectionTexture ? 1u : 0u, 0u)};
}

VansGraphics::VansBasePBRParam VansGraphics::VansClothMaterial::BuildBasePBRParam() const
{
    return {glm::vec3(m_Params.albedo[0], m_Params.albedo[1], m_Params.albedo[2]),
        m_Params.roughness, 0.0f, m_Params.ao, 0.0f};
}

VansGraphics::VansHairMaterial::~VansHairMaterial()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_HairOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_HairOwnedLayout);
}

VansGraphics::VansSubsurfaceMaterial::~VansSubsurfaceMaterial()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_SubsurfaceOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_SubsurfaceOwnedLayout);
}

VansGraphics::VansGrassMaterial::~VansGrassMaterial()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_GrassOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_GrassOwnedLayout);
}

VansGraphics::VansMaterialManager::VansMaterialManager()
{
}

VansGraphics::VansMaterialManager::~VansMaterialManager()
{
	ClearRuntimeMaterialInstances();
	ClearRuntimeRenderTextures();
}

namespace
{
std::unique_ptr<VansGraphics::VansMaterial> CloneRuntimeMaterial(
	const VansGraphics::VansMaterial& source)
{
	using namespace VansGraphics;
	std::unique_ptr<VansMaterial> result;
	if (const auto* material = dynamic_cast<const VansPBRMaterial*>(&source))
		result = std::make_unique<VansPBRMaterial>(*material);
	else if (const auto* material = dynamic_cast<const VansEmissiveMaterial*>(&source))
		result = std::make_unique<VansEmissiveMaterial>(*material);
	else if (const auto* material = dynamic_cast<const VansDecalMaterial*>(&source))
		result = std::make_unique<VansDecalMaterial>(*material);
	else if (const auto* material = dynamic_cast<const VansSkinMaterial*>(&source))
	{
		auto clone = std::make_unique<VansSkinMaterial>(*material);
		clone->m_SkinOwnedLayout = VK_NULL_HANDLE;
		clone->m_SkinOwnedDescSets.clear();
		result = std::move(clone);
	}
	else if (const auto* material = dynamic_cast<const VansClothMaterial*>(&source))
	{
		auto clone = std::make_unique<VansClothMaterial>(*material);
		clone->m_ClothOwnedLayout = VK_NULL_HANDLE;
		clone->m_ClothOwnedDescSets.clear();
		result = std::move(clone);
	}
	else if (const auto* material = dynamic_cast<const VansSubsurfaceMaterial*>(&source))
	{
		auto clone = std::make_unique<VansSubsurfaceMaterial>(*material);
		clone->m_SubsurfaceOwnedLayout = VK_NULL_HANDLE;
		clone->m_SubsurfaceOwnedDescSets.clear();
		result = std::move(clone);
	}
	else if (const auto* material = dynamic_cast<const VansTransmissionMaterial*>(&source))
		result = std::make_unique<VansTransmissionMaterial>(*material);
	else if (source.m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER)
		result = std::make_unique<VansMaterial>(source);
	return result;
}

}

void VansGraphics::VansMaterialManager::InitializeRuntimeMaterialPools(
	std::size_t pbrInstanceCount,
	std::size_t customInstanceCount,
	VansTexture* fallbackTexture)
{
	ClearRuntimeMaterialInstances();
	m_FreeRuntimePBRIndices.clear();
	m_FreeRuntimeCustomIndices.clear();
	m_RuntimePbrFallback = fallbackTexture;
	const VansClothGPUParam defaultCloth{};
	const VansTreeLeafParamsGPU defaultTreeLeaf{};
	const VansSkinGPUParam defaultSkin{};
	for (std::size_t count = 0; count < pbrInstanceCount; ++count)
	{
		const int index = static_cast<int>(m_GlobalPBRParamData.size());
		m_GlobalPBRParamData.emplace_back();
		m_GlobalClothParamData.push_back(defaultCloth);
		m_GlobalTreeLeafParamData.push_back(defaultTreeLeaf);
		m_GlobalSkinParamData.push_back(defaultSkin);
		m_FreeRuntimePBRIndices.push_back(index);
	}
	for (std::size_t count = 0; count < customInstanceCount; ++count)
	{
		const int index = static_cast<int>(m_GlobalCustomMaterialParamData.size());
		m_GlobalCustomMaterialParamData.emplace_back();
		m_FreeRuntimeCustomIndices.push_back(index);
	}
	std::reverse(m_FreeRuntimePBRIndices.begin(), m_FreeRuntimePBRIndices.end());
	std::reverse(m_FreeRuntimeCustomIndices.begin(), m_FreeRuntimeCustomIndices.end());
	m_MaterialTextureBindingsChanged = true;
}

VansGraphics::VansMaterial* VansGraphics::VansMaterialManager::AcquireRuntimeMaterialInstance(
	const std::string& instanceKey,
	const VansMaterial& source)
{
	if (instanceKey.empty()) return nullptr;
	if (const auto found = m_RuntimeMaterialInstances.find(instanceKey);
		found != m_RuntimeMaterialInstances.end()) return found->second.material.get();

	std::unique_ptr<VansMaterial> clone = CloneRuntimeMaterial(source);
	if (!clone) return nullptr;
	const bool customPayload = source.m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER ||
		source.m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION || source.m_MaterialType == VansMaterialType::VAN_DECAL;
	std::vector<int>& freeIndices = customPayload ? m_FreeRuntimeCustomIndices : m_FreeRuntimePBRIndices;
	if (freeIndices.empty()) return nullptr;
	const int poolIndex = freeIndices.back();
	freeIndices.pop_back();
	clone->m_AssetName = "RuntimeTimelineMaterial:" + instanceKey;

	if (customPayload)
	{
		const int sourceIndex = source.m_MaterialIndex;
		if (sourceIndex < 0 || sourceIndex >= static_cast<int>(m_GlobalCustomMaterialParamData.size()))
		{
			freeIndices.push_back(poolIndex);
			return nullptr;
		}
		clone->m_MaterialIndex = poolIndex;
		m_GlobalCustomMaterialParamData[poolIndex] = m_GlobalCustomMaterialParamData[sourceIndex];
	}
	else
	{
		const int sourceIndex = source.GetGlobalMaterialIndex();
		if (sourceIndex < 0 || sourceIndex >= static_cast<int>(m_GlobalPBRParamData.size()))
		{
			freeIndices.push_back(poolIndex);
			return nullptr;
		}
		clone->SetGlobalMaterialIndex(poolIndex);
		m_GlobalPBRParamData[poolIndex] = m_GlobalPBRParamData[sourceIndex];
		m_GlobalClothParamData[poolIndex] = m_GlobalClothParamData[sourceIndex];
		m_GlobalTreeLeafParamData[poolIndex] = m_GlobalTreeLeafParamData[sourceIndex];
		m_GlobalSkinParamData[poolIndex] = m_GlobalSkinParamData[sourceIndex];
		if (auto* skinClone = dynamic_cast<VansSkinMaterial*>(clone.get()))
			ResolveSkinProfileLUTForMaterial(*skinClone, m_GlobalSkinParamData[poolIndex], nullptr);
		{
			std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
			const auto& textures = m_GlobalBindlessTable.Textures();
			for (int texture = 0; texture < 5; ++texture)
				SetGlobalBindlessTextureLocked(poolIndex * 5 + texture, textures[sourceIndex * 5 + texture]);
		}
	}

	VansMaterial* result = clone.get();
	m_RuntimeMaterialInstances.emplace(instanceKey,
		RuntimeMaterialInstance{ std::move(clone), poolIndex, customPayload });
	return result;
}

bool VansGraphics::VansMaterialManager::ReleaseRuntimeMaterialInstance(const std::string& instanceKey)
{
	const auto found = m_RuntimeMaterialInstances.find(instanceKey);
	if (found == m_RuntimeMaterialInstances.end()) return false;
	if (found->second.customPayload)
		m_FreeRuntimeCustomIndices.push_back(found->second.poolIndex);
	else
	{
		ReleaseSkinProfileLUTLayerForMaterial(found->second.poolIndex);
		RecyclePbrMaterialSlot(found->second.poolIndex);
	}
	m_RuntimeMaterialInstances.erase(found);
	return true;
}

bool VansGraphics::VansMaterialManager::AcquirePbrMaterialSlot(VansPBRMaterial& material)
{
	const std::array<VansTexture*, 5> bindings{material.m_BaseColorTexture, material.m_NormalTexture,
		material.m_MetalTexture, material.m_RoughnessTexture, material.m_AoTexture};
	if (material.GetGlobalMaterialIndex() >= 0 || m_FreeRuntimePBRIndices.empty() ||
		std::find(bindings.begin(), bindings.end(), nullptr) != bindings.end())
		return false;

	const int index = m_FreeRuntimePBRIndices.back();
	const auto first = static_cast<std::size_t>(index) * bindings.size();
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (first + bindings.size() > m_GlobalBindlessTable.Textures().size())
		return false;
	for (std::size_t slot = 0; slot < bindings.size(); ++slot)
		SetGlobalBindlessTextureLocked(first + slot, bindings[slot]);
	m_GlobalPBRParamData[index] = material.m_BasePBRParam;
	m_GlobalClothParamData[index] = {};
	m_GlobalTreeLeafParamData[index] = material.m_TreeLeafParams;
	m_GlobalSkinParamData[index] = {};
	m_FreeRuntimePBRIndices.pop_back();
	material.SetGlobalMaterialIndex(index);
	return true;
}

void VansGraphics::VansMaterialManager::ReleasePbrMaterialSlot(VansPBRMaterial& material)
{
	const int index = material.GetGlobalMaterialIndex();
	material.SetGlobalMaterialIndex(-1);
	if (index >= 0)
		RecyclePbrMaterialSlot(index);
}

void VansGraphics::VansMaterialManager::RecyclePbrMaterialSlot(int index)
{
	const auto first = static_cast<std::size_t>(index) * 5;
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (!m_RuntimePbrFallback || first + 5 > m_GlobalBindlessTable.Textures().size())
		return;
	for (std::size_t slot = 0; slot < 5; ++slot)
		SetGlobalBindlessTextureLocked(first + slot, m_RuntimePbrFallback);
	m_FreeRuntimePBRIndices.push_back(index);
}

void VansGraphics::VansMaterialManager::ClearRuntimeMaterialInstances()
{
	for (const auto& [_, instance] : m_RuntimeMaterialInstances)
	{
		if (!instance.customPayload)
			ReleaseSkinProfileLUTLayerForMaterial(instance.poolIndex);
	}
	m_RuntimeMaterialInstances.clear();
}

bool VansGraphics::VansMaterialManager::RegisterRuntimeRenderTexture(const std::string& name, VansTexture* texture, bool replaceExisting)
{
	const bool registered = m_RuntimeRenderTextureManager.Add(name, texture, replaceExisting);
	static const bool profileResourceIdentities = []
	{
		const char* value = std::getenv("FORESTENGINE_RENDER_RESOURCE_PROFILE");
		return value && value[0] == '1' && value[1] == '\0';
	}();
	// 仅在注册时输出真实资源身份，关联外部验证器的 VkImage 告警；默认关闭。
	if (registered && profileResourceIdentities && texture && texture->GetImage().GetImage() != VK_NULL_HANDLE)
	{
		auto& image = texture->GetImage();
		VANS_LOG("[RenderResourceIdentity] name='" << name << "' image=" << image.GetImage()
			<< " view=" << image.GetImageView() << " trackedLayout=" << image.GetImageLayout());
	}
	return registered;
}

VansTexture* VansGraphics::VansMaterialManager::GetRuntimeRenderTexture(const std::string& name) const
{
	return m_RuntimeRenderTextureManager.Get(name);
}

bool VansGraphics::VansMaterialManager::RemoveRuntimeRenderTexture(const std::string& name)
{
	return m_RuntimeRenderTextureManager.Remove(name);
}

void VansGraphics::VansMaterialManager::ClearRuntimeRenderTextures()
{
	m_RuntimeRenderTextureManager.Clear();
    m_SSGI.RefreshMemory(m_RuntimeRenderTextureManager);
    m_AmbientSkyCache.RefreshMemory(m_RuntimeRenderTextureManager);
	m_SSGI.history.Reset();
}

void VansGraphics::VansMaterialManager::ClearResolutionDependentRenderData(VkDevice device)
{
	m_SSGI.Destroy(device, m_RuntimeRenderTextureManager);
	const char* transientTextures[] =
	{
		RT_GTAO_RAW, RT_GTAO_RESULT, RT_GTAO_DEPTH, RT_GTAO_EDGES,
		RT_HZB_RESULT, RT_HZB_OCCLUSION_RESULT,
		RT_SCREEN_SPACE_SHADOW_RESULT, RT_CASCADE_SHADOW_MIN_MAX,
		RT_SSR_HIT_DISTANCE, RT_SSR_RESULT,
		RT_SSRAA_RESULT_A, RT_SSRAA_RESULT_B, RT_SSRAA_RESULT,
		RT_SSR_SURFACE_A, RT_SSR_SURFACE_B,
		RT_EXPOSURE_LUMINANCE, RT_EXPOSURE_CURRENT, RT_UPSCALER_EXPOSURE,
		RT_DOF_RESULT, RT_BLOOM_PREFILTER,
		RT_BLOOM_MIP0, RT_BLOOM_MIP1, RT_BLOOM_MIP2, RT_BLOOM_MIP3,
		RT_BLOOM_UP_MIP2, RT_BLOOM_UP_MIP1, RT_BLOOM_UP_MIP0,
		RT_BLOOM_BASE, RT_BLOOM_RESULT,
	};
	for (const char* name : transientTextures)
		RemoveRuntimeRenderTexture(name);

	m_ScreenSpaceShadowParamsCBBuffer.DestroyVulkanBuffer(device);
	for (TileLightFrameBuffers& frame : m_TileLightFrames)
	{
		frame.header.DestroyVulkanBuffer(device);
		frame.indices.DestroyVulkanBuffer(device);
		frame.projectedLights.DestroyVulkanBuffer(device);
	}
	m_TileLightBuildParamsCBBuffer.DestroyVulkanBuffer(device);
	m_SSRRayListBuffer.DestroyVulkanBuffer(device);
	m_SSRTraceControlBuffer.DestroyVulkanBuffer(device);
	for (VansVKBuffer& buffer : m_PostProcessParamsCBBuffer)
		buffer.DestroyVulkanBuffer(device);
	for (VansVKBuffer& buffer : m_ExposureAdaptParamsCBBuffer)
		buffer.DestroyVulkanBuffer(device);
	m_BloomParamsCBBuffer.DestroyVulkanBuffer(device);
	m_BloomShapeParamsCBBuffer.DestroyVulkanBuffer(device);
	for (VansVKBuffer& buffer : m_DepthOfFieldParamsCBBuffer)
		buffer.DestroyVulkanBuffer(device);

	auto* descMgr = VansVKDescriptorManager::GetInstance();
    m_GIReceiverVisibility.Destroy(device);

	for (VkDescriptorSetLayout& layout : m_HZBTexSetLayouts)
		descMgr->ReleaseDescriptorSetLayout(layout);
	m_HZBTexSetLayouts.clear();
	descMgr->DestroyDescriptorSet(m_HZBDescriptorSets);
	for (VkDescriptorSetLayout& layout : m_OcclusionHZBTexSetLayouts)
		descMgr->ReleaseDescriptorSetLayout(layout);
	m_OcclusionHZBTexSetLayouts.clear();
	descMgr->DestroyDescriptorSet(m_OcclusionHZBDescriptorSets);
	descMgr->DestroyDescriptorSet(m_SSRTraceDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_SSRTraceSetLayout);
	descMgr->DestroyDescriptorSet(m_ScreenSpaceShadowDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_ScreenSpaceShadowSetLayout);
	descMgr->DestroyDescriptorSet(m_CascadeShadowMinMaxDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_CascadeShadowMinMaxSetLayout);
	m_CascadeShadowMinMaxMipCount = 0;
	descMgr->DestroyDescriptorSet(m_MainCameraHiZCullDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_MainCameraHiZCullSetLayout);
	descMgr->DestroyDescriptorSet(m_SSRAADescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_SSRAASetLayout);
	descMgr->DestroyDescriptorSet(m_GTAODepthDescriptorSets);
    descMgr->ReleaseDescriptorSetLayout(m_GTAODepthSetLayout);
    descMgr->DestroyDescriptorSet(m_GTAOMainDescriptorSets);
    descMgr->ReleaseDescriptorSetLayout(m_GTAOMainSetLayout);
    descMgr->DestroyDescriptorSet(m_GTAODenoiseDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_GTAODenoiseSetLayout);
	descMgr->DestroyDescriptorSet(m_HIZSeedDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_HIZSeedSetLayout);
	descMgr->DestroyDescriptorSet(m_OcclusionHIZSeedDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_OcclusionHIZSeedSetLayout);
	descMgr->DestroyDescriptorSet(m_TileLightBuildDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_TileLightBuildSetLayout);
	descMgr->DestroyDescriptorSet(m_ExposureLuminanceDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_ExposureLuminanceSetLayout);
	descMgr->DestroyDescriptorSet(m_ExposureAdaptDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_ExposureAdaptSetLayout);
	descMgr->DestroyDescriptorSet(m_BloomPrefilterDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_BloomPrefilterSetLayout);
	descMgr->DestroyDescriptorSet(m_BloomDownsampleDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_BloomDownsampleSetLayout);
	descMgr->DestroyDescriptorSet(m_BloomUpsampleDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_BloomUpsampleSetLayout);
	descMgr->DestroyDescriptorSet(m_BloomShapeDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_BloomShapeSetLayout);
	descMgr->DestroyDescriptorSet(m_DepthOfFieldDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_DepthOfFieldSetLayout);

	m_HIZMipCount = 0;
}

void VansGraphics::VansMaterialManager::ReleaseSkinProfileLUTLayerForMaterial(int materialIndex)
{
	const auto found = m_SkinMaterialDynamicLUTLayers.find(materialIndex);
	if (found == m_SkinMaterialDynamicLUTLayers.end())
		return;

	const int layer = found->second;
	m_SkinMaterialDynamicLUTLayers.erase(found);
	for (auto& entry : m_SkinProfileDynamicLUTCache)
	{
		if (entry.layer == layer && entry.refCount > 0)
		{
			--entry.refCount;
			break;
		}
	}
}

void VansGraphics::VansMaterialManager::ResetSkinProfileLUTCache()
{
	m_SkinProfileDynamicLUTCache.clear();
	m_PendingSkinProfileLUTUploads.clear();
	m_SkinMaterialDynamicLUTLayers.clear();
}

bool VansGraphics::VansMaterialManager::ResolveSkinProfileLUTForMaterial(
	VansSkinMaterial& skin,
	VansSkinGPUParam& payload,
	VansVKCommandBuffer* immediateCommandBuffer)
{
	const int materialIndex = skin.m_MaterialIndex;
	if (materialIndex < 0)
		return false;

	const int requestedLayer = static_cast<int>(std::lround(payload.profileLUT.x));
	if (skin.m_UseExplicitSkinProfileLUTLayer && requestedLayer >= 0)
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = static_cast<float>(std::clamp(requestedLayer, 0, VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1));
		skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
		return true;
	}

	if (requestedLayer >= 0 && !IsDynamicSkinProfileLUTLayer(requestedLayer))
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = static_cast<float>(std::clamp(requestedLayer, 0, VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1));
		skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
		return true;
	}

	if (!m_SkinProfileLUTArray)
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = -1.0f;
		skin.m_SkinParams.profileLUT.x = -1.0f;
		return false;
	}

	auto findEntryByLayer = [&](int layer) -> SkinProfileLUTCacheEntry*
	{
		for (auto& entry : m_SkinProfileDynamicLUTCache)
		{
			if (entry.layer == layer)
				return &entry;
		}
		return nullptr;
	};
	auto findEntryByFingerprint = [&](const VansSkinProfileLUTFingerprint& fingerprint) -> SkinProfileLUTCacheEntry*
	{
		for (auto& entry : m_SkinProfileDynamicLUTCache)
		{
			if (entry.layer >= 0 && entry.fingerprint == fingerprint)
				return &entry;
		}
		return nullptr;
	};
	auto allocateEntry = [&](const VansSkinProfileLUTFingerprint& fingerprint) -> SkinProfileLUTCacheEntry*
	{
		for (auto& entry : m_SkinProfileDynamicLUTCache)
		{
			if (entry.refCount <= 0)
			{
				entry.fingerprint = fingerprint;
				entry.refCount = 0;
				return &entry;
			}
		}

		for (int layer = VANS_FIRST_DYNAMIC_SKIN_PROFILE_LUT_LAYER;
			layer < VANS_SKIN_PROFILE_LUT_LAYER_COUNT;
			++layer)
		{
			if (!findEntryByLayer(layer))
			{
				m_SkinProfileDynamicLUTCache.push_back({ fingerprint, layer, 0 });
				return &m_SkinProfileDynamicLUTCache.back();
			}
		}
		return nullptr;
	};
	auto uploadLayer = [&](int layer) -> bool
	{
		std::vector<uint8_t> pixels;
		if (!GenerateSkinProfileLUTPixels(
				payload,
				VANS_SKIN_PROFILE_LUT_SIZE,
				VANS_SKIN_PROFILE_LUT_SIZE,
				pixels))
		{
			return false;
		}

		if (immediateCommandBuffer)
		{
			return m_SkinProfileLUTArray->UpdateArrayLayerFromPixels(
				*immediateCommandBuffer,
				pixels.data(),
				VANS_SKIN_PROFILE_LUT_SIZE,
				VANS_SKIN_PROFILE_LUT_SIZE,
				layer, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
		}

		for (auto& pending : m_PendingSkinProfileLUTUploads)
		{
			if (pending.layer == layer)
			{
				pending.fingerprint = BuildSkinProfileLUTFingerprint(payload);
				pending.pixels = std::move(pixels);
				return true;
			}
		}
		m_PendingSkinProfileLUTUploads.push_back({
			BuildSkinProfileLUTFingerprint(payload),
			layer,
			std::move(pixels)
		});
		return true;
	};
	auto assignLayer = [&](SkinProfileLUTCacheEntry& entry)
	{
		++entry.refCount;
		m_SkinMaterialDynamicLUTLayers[materialIndex] = entry.layer;
		payload.profileLUT.x = static_cast<float>(entry.layer);
		skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
		return true;
	};
	auto fallbackToLegacyLUT = [&]()
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = -1.0f;
		skin.m_SkinParams.profileLUT.x = -1.0f;
		return false;
	};

	const VansSkinProfileLUTFingerprint fingerprint = BuildSkinProfileLUTFingerprint(payload);
	if (const auto current = m_SkinMaterialDynamicLUTLayers.find(materialIndex);
		current != m_SkinMaterialDynamicLUTLayers.end())
	{
		if (SkinProfileLUTCacheEntry* entry = findEntryByLayer(current->second))
		{
			if (entry->fingerprint == fingerprint)
			{
				payload.profileLUT.x = static_cast<float>(entry->layer);
				skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
				return true;
			}

			if (entry->refCount <= 1)
			{
				if (!uploadLayer(entry->layer))
					return fallbackToLegacyLUT();
				entry->fingerprint = fingerprint;
				entry->refCount = 1;
				payload.profileLUT.x = static_cast<float>(entry->layer);
				skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
				return true;
			}
		}

		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
	}

	if (requestedLayer >= 0 && IsDynamicSkinProfileLUTLayer(requestedLayer))
	{
		SkinProfileLUTCacheEntry* inheritedEntry = findEntryByLayer(requestedLayer);
		if (!inheritedEntry)
		{
			m_SkinProfileDynamicLUTCache.push_back({ fingerprint, requestedLayer, 0 });
			inheritedEntry = &m_SkinProfileDynamicLUTCache.back();
		}
		else if (inheritedEntry->refCount <= 0)
		{
			inheritedEntry->fingerprint = fingerprint;
		}
		return assignLayer(*inheritedEntry);
	}

	if (SkinProfileLUTCacheEntry* entry = findEntryByFingerprint(fingerprint))
		return assignLayer(*entry);

	SkinProfileLUTCacheEntry* entry = allocateEntry(fingerprint);
	if (!entry)
	{
		if (immediateCommandBuffer)
		{
			VANS_LOG_WARN("[SkinProfileLUT] Dynamic Skin profile LUT cache is full; material '"
				<< skin.m_AssetName << "' keeps legacy 2D LUT fallback.");
		}
		return fallbackToLegacyLUT();
	}

	if (!uploadLayer(entry->layer))
	{
		if (immediateCommandBuffer)
		{
			VANS_LOG_WARN("[SkinProfileLUT] Dynamic Skin profile LUT generation failed; material '"
				<< skin.m_AssetName << "' keeps legacy 2D LUT fallback.");
		}
		return fallbackToLegacyLUT();
	}

	return assignLayer(*entry);
}

bool VansGraphics::VansMaterialManager::RecordPendingSkinProfileLUTUploads(
	VansVKCommandBuffer& commandBuffer)
{
	if (m_PendingSkinProfileLUTUploads.empty())
		return true;
	if (!m_SkinProfileLUTArray)
	{
		m_PendingSkinProfileLUTUploads.clear();
		return false;
	}

	bool uploadedAll = true;
	for (const auto& pending : m_PendingSkinProfileLUTUploads)
	{
		uploadedAll &= m_SkinProfileLUTArray->RecordArrayLayerUploadFromPixels(
			commandBuffer,
			pending.pixels.data(),
			VANS_SKIN_PROFILE_LUT_SIZE,
			VANS_SKIN_PROFILE_LUT_SIZE,
			pending.layer, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
	}
	m_PendingSkinProfileLUTUploads.clear();
	return uploadedAll;
}

void VansGraphics::VansMaterialManager::SetGlobalBindlessTextureLocked(std::size_t index, VansTexture* texture)
{
	if (m_GlobalBindlessTable.Textures()[index] == texture)
		return;

	m_GlobalBindlessTable.ReplaceAlias(static_cast<std::uint32_t>(index), texture);
	for (const auto& weak : m_OtherBindlessTables)
		if (const auto table = weak.lock())
			table->UpdateLinkedSlot(static_cast<std::uint32_t>(index), texture);
	m_MaterialTextureBindingsChanged = true;
}

void VansGraphics::VansMaterialManager::MarkBindlessImageChanged(VansTexture& texture, bool contentChanged)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	m_GlobalBindlessTable.MarkImageChanged(texture);
	m_MaterialTextureBindingsChanged |= contentChanged;
	for (const auto& weak : m_OtherBindlessTables)
		if (const auto table = weak.lock())
			table->MarkImageChanged(texture);
}

std::shared_ptr<VansGraphics::VansVKBindlessTextureTable>
VansGraphics::VansMaterialManager::CreateBindlessTextureTable(const std::vector<VansMaterialTextureBinding>& bindings)
{
	auto table = std::make_shared<VansVKBindlessTextureTable>();
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	table->Link(bindings, m_GlobalBindlessTable);
	m_OtherBindlessTables.erase(std::remove_if(m_OtherBindlessTables.begin(), m_OtherBindlessTables.end(),
		[](const auto& entry) { return entry.expired(); }), m_OtherBindlessTables.end());
	m_OtherBindlessTables.push_back(table);
	return table;
}

bool VansGraphics::VansMaterialManager::ApplyBindlessTextureView(VansVKBindlessTextureTable& view,
	VkDevice device, VkDescriptorSet set, std::shared_ptr<VansVKBindlessTextureTable::Replica>& replica)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return view.Apply(device, set, replica);
}

void VansGraphics::VansMaterialManager::ReuseBindlessTextureViewReplicas(
	VansVKBindlessTextureTable& next, const VansVKBindlessTextureTable& previous)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	next.ReuseReplicas(previous);
}

void VansGraphics::VansMaterialManager::RefreshBindlessTextureView(VansVKBindlessTextureTable& view,
	const std::vector<VansMaterialTextureBinding>& bindings)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	view.RefreshDirectBindings(bindings);
}

bool VansGraphics::VansMaterialManager::BindlessTextureViewSamplesImage(
	const VansVKBindlessTextureTable& view, VkImageView image) const
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return std::any_of(view.Textures().begin(), view.Textures().end(), [image](VansTexture* texture)
	{
		return texture && texture->GetImage().GetImageView() == image;
	});
}

bool VansGraphics::VansMaterialManager::HasGlobalBindlessSlot(std::size_t index) const
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return index < m_GlobalBindlessTable.Textures().size() && index < MAX_BINDLESS_TEXTURES;
}

int VansGraphics::VansMaterialManager::FindCustomTextureBindingIndex(const VansMaterial& material, int slot) const
{
    const int materialIndex = material.GetGlobalMaterialIndex();
    if (materialIndex < 0 || static_cast<std::size_t>(materialIndex) >= m_GlobalCustomMaterialParamData.size() ||
        slot < 0 || slot >= VANS_CUSTOM_MATERIAL_TEXTURE_COUNT ||
        (material.m_MaterialType != VAN_CUSTOM_SHADER && material.m_MaterialType != VAN_PBR_TRANSMISSION &&
            material.m_MaterialType != VAN_DECAL))
        return -1;
    const auto& payload = m_GlobalCustomMaterialParamData[materialIndex];
    return slot < 4 ? payload.textureIndices[slot] : static_cast<int>(payload.values[5][slot - 4]);
}

bool VansGraphics::VansMaterialManager::UsesBindlessTexture(const VansTexture& texture) const
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (m_GlobalBindlessTable.UsesTexture(texture))
		return true;
	for (const auto& weak : m_OtherBindlessTables)
		if (const auto table = weak.lock(); table && table->UsesTexture(texture))
			return true;
	return false;
}

bool VansGraphics::VansMaterialManager::ReplaceGlobalBindlessTexture(std::size_t index, VansTexture* texture)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (!texture || index >= m_GlobalBindlessTable.Textures().size() || index >= MAX_BINDLESS_TEXTURES)
		return false;

	SetGlobalBindlessTextureLocked(index, texture);
	return true;
}

bool VansGraphics::VansMaterialManager::ReplacePbrTextureBindings(const VansPBRMaterial& material,
	const std::array<VansTexture*, 5>& before, const std::array<VansTexture*, 5>& after)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (material.m_MaterialIndex < 0)
		return false;
	const auto first = static_cast<std::size_t>(material.m_MaterialIndex) * after.size();
	const auto& textures = m_GlobalBindlessTable.Textures();
	if (first + after.size() > (std::min)(textures.size(), std::size_t{MAX_BINDLESS_TEXTURES}))
		return false;
	for (std::size_t i = 0; i < after.size(); ++i)
		if (!after[i] || textures[first + i] != before[i])
			return false;
	for (std::size_t i = 0; i < after.size(); ++i)
		SetGlobalBindlessTextureLocked(first + i, after[i]);
	return true;
}

void VansGraphics::VansMaterialManager::InitializeGlobalTextureBindings(std::vector<VansTexture*> textures)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	m_GlobalBindlessTable.Reset(std::move(textures));
}

void VansGraphics::VansMaterialManager::InvalidateGlobalBindlessReplicas()
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	m_GlobalBindlessTable.InvalidateReplicas();
}

bool VansGraphics::VansMaterialManager::ApplyGlobalBindlessBindings(
	VkDevice device, VkDescriptorSet set, std::uint32_t slot)
{
	return slot < m_GlobalBindlessReplicas.size() &&
		ApplyGlobalBindlessReplica(device, set, m_GlobalBindlessReplicas[slot]);
}

bool VansGraphics::VansMaterialManager::ApplyGlobalBindlessReplica(
	VkDevice device, VkDescriptorSet set, std::shared_ptr<VansVKBindlessTextureTable::Replica>& replica)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return IsBindlessTextureCountSupported(m_GlobalBindlessTable.Textures().size()) &&
		m_GlobalBindlessTable.Apply(device, set, replica);
}

void VansGraphics::VansMaterialManager::ClearScenePBRData(VkDevice device)
{
	ClearRuntimeMaterialInstances();
	ResetSkinProfileLUTCache();
	m_FreeRuntimePBRIndices.clear();
	m_FreeRuntimeCustomIndices.clear();
	auto deleteTexture = [](VansTexture*& texture)
	{
		delete texture;
		texture = nullptr;
	};

	// Clear CPU PBR arrays. Material objects are owned by VansScene.
    m_GIVoxelMaterials.reset();
	m_GlobalPBRParamData.clear();
	m_GlobalClothParamData.clear();
    m_GlobalHairParamData.clear();
	m_GlobalTreeLeafParamData.clear();
	m_GlobalSkinParamData.clear();
	m_GlobalCustomMaterialParamData.clear();
	m_MaterialTextureBindingsChanged = false;
	m_RuntimePbrFallback = nullptr;
	m_GlobalBindlessTable = {};
	m_GlobalBindlessReplicas = {};
	m_OtherBindlessTables.clear();
	m_AmbientSkyCache.Destroy(device, m_RuntimeRenderTextureManager);
	ClearResolutionDependentRenderData(device);
	ClearRuntimeRenderTextures();
	m_RectLightEmissiveArray = nullptr;
	deleteTexture(m_BRDFIntegralLUT);
	deleteTexture(m_SkinBSDFLUT);
	deleteTexture(m_SkinProfileLUTArray);
	deleteTexture(m_ClothBRDFLUT);
	deleteTexture(m_ClothLightingLUT);
    deleteTexture(m_GrassEnergyLUT);
	deleteTexture(m_LTC1);
	deleteTexture(m_LTC2);

	// Destroy GPU buffers.
	for (FrameMaterialBuffers& frame : m_FrameMaterialBuffers)
	{
		frame.pbr.DestroyVulkanBuffer(device);
		frame.cloth.DestroyVulkanBuffer(device);
		frame.hair.DestroyVulkanBuffer(device);
		frame.treeLeaf.DestroyVulkanBuffer(device);
		frame.skin.DestroyVulkanBuffer(device);
		frame.custom.DestroyVulkanBuffer(device);
	}
	m_SkyLighting.Destroy(device);

	// Release descriptor sets and layouts.
	auto descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_PunctualShadowDebugDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_PunctualShadowDebugSetLayout);
}

void VansGraphics::VansMaterialManager::RegisterGIVoxelMaterial(const VansPBRMaterial& material)
{
    const auto& p=material.m_BasePBRParam;
    const VansGIVoxelMaterial next{p.m_albedo,p.m_metallic,p.m_roughness,
        material.m_AlphaTestEnabled,material.m_AlphaCutoff,
        material.m_BaseColorTexture ? material.m_BaseColorTexture->GetSampledReference() : nullptr,
        std::clamp(material.m_TreeLeafParams.scattering.w,0.f,1.f)};
    if(m_GIVoxelMaterials)
    {
        const auto found=m_GIVoxelMaterials->find(&material);
        if(found!=m_GIVoxelMaterials->end() && found->second==next)return;
        if(!m_GIVoxelMaterials.unique())
            m_GIVoxelMaterials=std::make_shared<VansGIVoxelMaterialInputs>(*m_GIVoxelMaterials);
    }
    else m_GIVoxelMaterials=std::make_shared<VansGIVoxelMaterialInputs>();
    (*m_GIVoxelMaterials)[&material]=next;
}

void VansGraphics::VansMaterialManager::UnregisterGIVoxelMaterial(const VansPBRMaterial& material)
{
    if(!m_GIVoxelMaterials || !m_GIVoxelMaterials->count(&material))return;
    if(!m_GIVoxelMaterials.unique())
        m_GIVoxelMaterials=std::make_shared<VansGIVoxelMaterialInputs>(*m_GIVoxelMaterials);
    m_GIVoxelMaterials->erase(&material);
}

bool VansGraphics::VansMaterialManager::FlushMaterialPayload(VansMaterial& material)
{
    // 仅跟踪场景注册资产；临时 renderer instance 不进入体素材质表。
    auto* pbr=dynamic_cast<VansPBRMaterial*>(&material);
    if(pbr)
        if(m_GIVoxelMaterials && m_GIVoxelMaterials->count(pbr))RegisterGIVoxelMaterial(*pbr);
	const int index = material.GetGlobalMaterialIndex();
	if (index < 0)
		return false;

    if (auto* hair = dynamic_cast<VansHairMaterial*>(&material))
    {
        if (index >= static_cast<int>(m_GlobalHairParamData.size())) return false;
        m_GlobalHairParamData[index] = hair->BuildGPUParams();
        return true;
    }

	auto stagePbrPayload = [&](const VansBasePBRParam& payload) -> bool
	{
		if (index >= static_cast<int>(m_GlobalPBRParamData.size()))
			return false;
		m_GlobalPBRParamData[index] = payload;
		return true;
	};

	if (pbr)
	{
		if (index < static_cast<int>(m_GlobalTreeLeafParamData.size()))
			m_GlobalTreeLeafParamData[index] = pbr->m_TreeLeafParams;
		return stagePbrPayload(pbr->m_BasePBRParam);
	}
	if (auto* emissive = dynamic_cast<VansEmissiveMaterial*>(&material))
		return stagePbrPayload(emissive->m_BasePBRParam);

	if (auto* sss = dynamic_cast<VansSubsurfaceMaterial*>(&material))
		return stagePbrPayload(sss->m_BasePBRParam);
	if (auto* skin = dynamic_cast<VansSkinMaterial*>(&material))
	{
		const bool pbrUpdated = stagePbrPayload(skin->m_BasePBRParam);
		VansSkinGPUParam skinPayload = skin->BuildGPUParam();
		ResolveSkinProfileLUTForMaterial(*skin, skinPayload, nullptr);
		if (index >= static_cast<int>(m_GlobalSkinParamData.size()))
			return false;
		m_GlobalSkinParamData[index] = skinPayload;
		return pbrUpdated;
	}
	if (auto* cloth = dynamic_cast<VansClothMaterial*>(&material))
	{
		if (index >= static_cast<int>(m_GlobalClothParamData.size()) ||
			index >= static_cast<int>(m_GlobalPBRParamData.size()))
			return false;
		const VansClothGPUParam clothPayload = cloth->BuildGPUParam();
		const VansBasePBRParam pbrPayload = cloth->BuildBasePBRParam();
		const auto& previousPbr = m_GlobalPBRParamData[index];
		if (std::memcmp(&m_GlobalClothParamData[index], &clothPayload, sizeof(clothPayload)) != 0 ||
			previousPbr.m_albedo != pbrPayload.m_albedo || previousPbr.m_roughness != pbrPayload.m_roughness ||
			previousPbr.m_ao != pbrPayload.m_ao)
			++m_ClothLightingRevision;
		stagePbrPayload(pbrPayload);
		m_GlobalClothParamData[index] = clothPayload;
		return true;
	}

	if (index >= static_cast<int>(m_GlobalCustomMaterialParamData.size()))
		return false;
	auto& payload = m_GlobalCustomMaterialParamData[index];
	const bool keepsFifthTexture = std::any_of(material.m_CustomTextureSlots.begin(),
		material.m_CustomTextureSlots.end(), [&](const auto& entry)
		{
			const auto texture = material.m_CustomTextures.find(entry.first);
			return entry.second == 4 && texture != material.m_CustomTextures.end() && texture->second;
		});
	const float fifthTexture = payload.values[5].x;
	for (int valueIndex = 0; valueIndex < VANS_CUSTOM_MATERIAL_VEC4_COUNT; ++valueIndex)
		payload.values[valueIndex] = material.m_CustomMaterialPayload.values[valueIndex];
	if (keepsFifthTexture)
		payload.values[5].x = fifthTexture;
	return true;
}

VansGraphics::VansRenderMaterialFrameData
VansGraphics::VansMaterialManager::CaptureRenderMaterialFrameData(
	const std::vector<VansMaterial*>& activeMaterials)
{
	VANS_ASSERT_MAIN_THREAD();
	std::unordered_set<VansMaterial*> uniqueMaterials;
	uniqueMaterials.reserve(activeMaterials.size());
	for (VansMaterial* material : activeMaterials)
	{
		if (material && uniqueMaterials.insert(material).second)
			FlushMaterialPayload(*material);
	}

	const auto copyBytes = [](const auto& source, VansRenderMaterialBufferSnapshot& target)
	{
		using Element = typename std::decay_t<decltype(source)>::value_type;
		target.elementStride = static_cast<std::uint32_t>(sizeof(Element));
		target.bytes.resize(source.size() * sizeof(Element));
		if (!target.bytes.empty())
			std::memcpy(target.bytes.data(), source.data(), target.bytes.size());
	};

	VansRenderMaterialFrameData frameData;
	copyBytes(m_GlobalPBRParamData, frameData.pbr);
	copyBytes(m_GlobalClothParamData, frameData.cloth);
    copyBytes(m_GlobalHairParamData, frameData.hair);
	copyBytes(m_GlobalTreeLeafParamData, frameData.treeLeaf);
	copyBytes(m_GlobalSkinParamData, frameData.skin);
	copyBytes(m_GlobalCustomMaterialParamData, frameData.custom);
	{
		std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
		frameData.materialTextureBindingsChanged = m_MaterialTextureBindingsChanged;
		m_MaterialTextureBindingsChanged = false;
	}
	// 累积修订号随快照发布；跳过中间帧也不会丢失布料光照失效事件。
	frameData.clothLightingRevision = m_ClothLightingRevision;
    frameData.voxelMaterials = m_GIVoxelMaterials;
	frameData.prepared = true;
	return frameData;
}

bool VansGraphics::VansMaterialManager::UploadRenderMaterialFrameData(
	const VansRenderMaterialFrameData& frameData,
	std::uint32_t slot)
{
	VANS_ASSERT_NOT_MAIN_THREAD();
	if (!frameData.prepared || slot >= m_FrameMaterialBuffers.size())
		return false;
	FrameMaterialBuffers& target = m_FrameMaterialBuffers[slot];

	const auto upload = [](const VansRenderMaterialBufferSnapshot& source,
		VansVKBuffer& target, std::uint32_t expectedStride)
	{
		if (source.elementStride != expectedStride ||
			source.bytes.size() > static_cast<std::size_t>(target.GetBufferSize()) ||
			(!source.bytes.empty() && target.GetNativeBuffer() == VK_NULL_HANDLE))
		{
			return false;
		}
		if (!source.bytes.empty())
			target.UpdateMapped(source.bytes.data(), 0, source.bytes.size());
		return true;
	};

	if (!upload(frameData.pbr, target.pbr, sizeof(VansBasePBRParam)) ||
		!upload(frameData.cloth, target.cloth, sizeof(VansClothGPUParam)) ||
        !upload(frameData.hair, target.hair, sizeof(VansHairParamsGPU)) ||
		!upload(frameData.treeLeaf, target.treeLeaf, sizeof(VansTreeLeafParamsGPU)) ||
		!upload(frameData.skin, target.skin, sizeof(VansSkinGPUParam)) ||
		!upload(frameData.custom, target.custom, sizeof(VansCustomMaterialPayload)))
	{
		return false;
	}
	return true;
}

bool VansGraphics::VansMaterialManager::ApplyMaterialParameter(
	VansMaterial& material,
	const std::string& parameterPath,
	const VansMaterialParameterValue& value)
{
	const std::string key = parameterPath;
    if (auto* hair = dynamic_cast<VansHairMaterial*>(&material))
    {
        Vans::VansSerializedValue input;
        float scalar = 0.0f;
        bool boolean = false;
        if (key == "castShadows" && ReadMaterialBool(value, boolean))
            input = Vans::VansSerializedValue::Bool(boolean);
        else if (ReadMaterialFloat(value, scalar)) input = Vans::VansSerializedValue::Float(scalar);
        else return false;
        auto candidate = hair->m_Params;
        std::string error;
        if (!Vans::ApplyHairMaterialParameter(candidate, key, input, error)) return false;
        if (candidate.flowStrength > 0.0f && !hair->m_FlowTexture) return false;
        const auto previous = hair->m_Params;
        hair->m_Params = candidate;
        if (FlushMaterialPayload(*hair)) return true;
        hair->m_Params = previous;
        return false;
    }

	if (key.rfind("customParameters/", 0) == 0)
	{
		const std::string customName = key.substr(std::string("customParameters/").size());
		auto slot = material.m_CustomParameterSlots.find(customName);
		if (slot != material.m_CustomParameterSlots.end() &&
			slot->second >= 0 && slot->second < VANS_CUSTOM_MATERIAL_VEC4_COUNT)
		{
			material.m_CustomMaterialPayload.values[slot->second] = ReadMaterialVec4Value(value);
			FlushMaterialPayload(material);
			return true;
		}
	}
	if (material.m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER)
	{
		auto slot = material.m_CustomParameterSlots.find(key);
		if (slot != material.m_CustomParameterSlots.end() &&
			slot->second >= 0 && slot->second < VANS_CUSTOM_MATERIAL_VEC4_COUNT)
		{
			material.m_CustomMaterialPayload.values[slot->second] = ReadMaterialVec4Value(value);
			FlushMaterialPayload(material);
			return true;
		}
	}
	if (material.m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION)
	{
		glm::vec3 color;
		float scalar = 0.0f;
		bool changed = false;

		if ((key == "color" || key == "albedo" || key == "baseColor" || key == "basecolor") && ReadMaterialVec3(value, color))
		{
			material.m_CustomMaterialPayload.values[0].x = color.x;
			material.m_CustomMaterialPayload.values[0].y = color.y;
			material.m_CustomMaterialPayload.values[0].z = color.z;
			changed = true;
		}
		else if (key == "alphaCoverage" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[0].w = std::clamp(scalar, 0.0f, 1.0f);
			changed = true;
		}
		else if (key == "roughness" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[1].x = std::clamp(scalar, 0.0f, 1.0f);
			changed = true;
		}
		else if (key == "transmission" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[1].y = std::clamp(scalar, 0.0f, 1.0f);
			changed = true;
		}
		else if (key == "ior" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[1].z = std::max(scalar, 1.0001f);
			changed = true;
		}
		else if (key == "thickness" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[1].w = std::max(scalar, 0.0f);
			changed = true;
		}
		else if (key == "attenuationColor" && ReadMaterialVec3(value, color))
		{
			material.m_CustomMaterialPayload.values[2].x = color.x;
			material.m_CustomMaterialPayload.values[2].y = color.y;
			material.m_CustomMaterialPayload.values[2].z = color.z;
			changed = true;
		}
		else if (key == "attenuationDistance" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[2].w = std::max(scalar, 0.0f);
			changed = true;
		}
		else if (key == "normalScale" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[3].x = scalar;
			changed = true;
		}
		else if (key == "refractionStrength" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[3].y = std::clamp(scalar, 0.0f, 1.0f);
			changed = true;
		}
		else if (key == "reflectionStrength" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[3].z = std::clamp(scalar, 0.0f, 1.0f);
			changed = true;
		}
		else if (key == "refractionMode" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[3].w = std::clamp(scalar, 0.0f, 2.0f);
			changed = true;
		}
		else if (key == "scatteringColor" && ReadMaterialVec3(value, color))
		{
			material.m_CustomMaterialPayload.values[4].x = std::max(color.x, 0.0f);
			material.m_CustomMaterialPayload.values[4].y = std::max(color.y, 0.0f);
			material.m_CustomMaterialPayload.values[4].z = std::max(color.z, 0.0f);
			changed = true;
		}
		else if (key == "scatteringStrength" && ReadMaterialFloat(value, scalar))
		{
			material.m_CustomMaterialPayload.values[4].w = std::max(scalar, 0.0f);
			changed = true;
		}

		if (changed)
		{
			FlushMaterialPayload(material);
			return true;
		}
	}
	if (auto* pbr = dynamic_cast<VansPBRMaterial*>(&material))
	{
		if (key.rfind("leaf/", 0) == 0)
		{
			Vans::VansSerializedValue input;
			glm::vec3 color;
			float scalar;
			if (key == "leaf/subsurfaceColor" && ReadMaterialVec3(value, color))
				input = Vans::VansSerializedValue::Array({Vans::VansSerializedValue::Float(color.x),
					Vans::VansSerializedValue::Float(color.y), Vans::VansSerializedValue::Float(color.z)});
			else if (ReadMaterialFloat(value, scalar)) input = Vans::VansSerializedValue::Float(scalar);
			else return false;
			auto parameters = pbr->m_TreeLeafParams.Parameters();
			std::string error;
			if (!Vans::ApplyTreeLeafMaterialParameter(parameters, key.substr(5), input, error)) return false;
			pbr->m_TreeLeafParams = VansTreeLeafParamsGPU(parameters);
			FlushMaterialPayload(material);
			return true;
		}
		if (material.m_MaterialType == VansMaterialType::VAN_PBR)
		{
			bool alphaTestEnabled = false;
			if (key == "alphaTest" && ReadMaterialBool(value, alphaTestEnabled))
			{
				struct AlphaTestPassBinding
				{
					const char* passName;
					const char* enabledShaderName;
					const char* disabledShaderName;
					VansGraphicsShader* shader = nullptr;
					bool replace = false;
				};

				AlphaTestPassBinding bindings[] = {
					{ VansPass::GBUFFER, "UnlitAlphaTest", "Unlit" },
					{ VansPass::SHADOW, "ShadowAlphaTest", "Shadow" },
					{ VansPass::PUNCTUAL_SHADOW, "PunctualShadowAlphaTest", "PunctualShadow" },
				};

				for (AlphaTestPassBinding& binding : bindings)
				{
					if (!material.HasPass(binding.passName))
						continue;

					const auto overrideIt = material.m_PassShaderOverrides.find(binding.passName);
					if (overrideIt != material.m_PassShaderOverrides.end() &&
						overrideIt->second != binding.enabledShaderName &&
						overrideIt->second != binding.disabledShaderName)
					{
						// 显式自定义 Pass 由其自身负责 Alpha Test，不覆盖用户路由。
						continue;
					}

					binding.shader = VansShaderManager::Get().FindGraphicsShader(
						alphaTestEnabled ? binding.enabledShaderName : binding.disabledShaderName);
					if (!binding.shader)
						return false;
					binding.replace = true;
				}

				pbr->m_AlphaTestEnabled = alphaTestEnabled;
				pbr->m_BasePBRParam.padding = alphaTestEnabled ? pbr->m_AlphaCutoff : 0.0f;
				for (const AlphaTestPassBinding& binding : bindings)
				{
					if (!binding.replace)
						continue;
					material.m_PassShaderOverrides[binding.passName] =
						alphaTestEnabled ? binding.enabledShaderName : binding.disabledShaderName;
					material.m_PassShaders[binding.passName] = binding.shader;
				}
				FlushMaterialPayload(material);
				return true;
			}

			float alphaCutoff = 0.0f;
			if (key == "alphaCutoff" && ReadMaterialFloat(value, alphaCutoff))
			{
				pbr->m_AlphaCutoff = std::clamp(alphaCutoff, 0.0f, 1.0f);
				pbr->m_BasePBRParam.padding = pbr->m_AlphaTestEnabled ? pbr->m_AlphaCutoff : 0.0f;
				FlushMaterialPayload(material);
				return true;
			}
		}

		glm::vec3 color;
		if ((key == "albedo" || key == "baseColor" || key == "basecolor") && ReadMaterialVec3(value, color))
		{
			pbr->m_BasePBRParam.m_albedo = color;
			FlushMaterialPayload(material);
			return true;
		}
		float scalar = 0.0f;
		if (key == "roughness" && ReadMaterialFloat(value, scalar))
		{
			pbr->m_BasePBRParam.m_roughness = scalar;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "metallic" && ReadMaterialFloat(value, scalar))
		{
			pbr->m_BasePBRParam.m_metallic = scalar;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "ao" && ReadMaterialFloat(value, scalar))
		{
			pbr->m_BasePBRParam.m_ao = scalar;
			FlushMaterialPayload(material);
			return true;
		}
	}
	else if (auto* skin = dynamic_cast<VansSkinMaterial*>(&material))
	{
		std::string profileName;
		if ((key == "skinProfile" || key == "skinProfileName" || key == "profile") &&
			ReadMaterialString(value, profileName))
		{
			if (!skin->ApplySkinProfilePreset(profileName))
				return false;
			skin->m_UseExplicitSkinProfileLUTLayer = false;
			FlushMaterialPayload(material);
			return true;
		}
		glm::vec3 color;
		auto markSkinProfileLUTDirty = [&]()
		{
			if (!skin->m_UseExplicitSkinProfileLUTLayer)
				skin->m_SkinParams.profileLUT.x = -1.0f;
		};
		if ((key == "scatterColor" || key == "subsurfaceColor" || key == "sssColor") && ReadMaterialVec3(value, color))
		{
			skin->m_BasePBRParam.m_albedo = glm::max(color, glm::vec3(0.0f));
			markSkinProfileLUTDirty();
			FlushMaterialPayload(material);
			return true;
		}
		float scalar = 0.0f;
		if (key == "roughness" && ReadMaterialFloat(value, scalar))
		{
			skin->m_BasePBRParam.m_roughness = std::clamp(scalar, 0.045f, 1.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "normalStrength" && ReadMaterialFloat(value, scalar))
		{
			skin->m_BasePBRParam.m_metallic = std::clamp(scalar, 0.0f, 2.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "scatterAmount" || key == "subsurfaceAmount" || key == "sssAmount") && ReadMaterialFloat(value, scalar))
		{
			skin->m_BasePBRParam.m_ao = std::clamp(scalar, 0.0f, 1.0f);
			markSkinProfileLUTDirty();
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "specularScale" && ReadMaterialFloat(value, scalar))
		{
			skin->m_BasePBRParam.padding = std::clamp(scalar, 0.0f, 4.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "transmissionScale" || key == "backTransmissionScale") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.roughnessNormalSpecular.w = std::clamp(scalar, 0.0f, 4.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "primaryRoughnessScale" && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.lobeIOR.x = std::clamp(scalar, 0.1f, 4.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "secondaryRoughnessScale" && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.lobeIOR.y = std::clamp(scalar, 0.1f, 4.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "ior" || key == "skinIor") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.lobeIOR.z = std::clamp(scalar, 1.0f, 2.5f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "specularLobeMix" || key == "primaryLobeWeight") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.lobeIOR.w = std::clamp(scalar, 0.0f, 1.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "diffusionRadiusScale" || key == "scatterRadiusScale" || key == "skinScatterRadius") &&
			ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.profileControls.x = std::clamp(scalar, 0.05f, 4.0f);
			markSkinProfileLUTDirty();
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "thinnessScale" || key == "skinThinnessScale") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.profileControls.y = std::clamp(scalar, 0.10f, 4.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "transmissionDepthScale" || key == "opticalDepthScale" || key == "skinOpticalDepthScale") &&
			ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.profileControls.z = std::clamp(scalar, 0.05f, 4.0f);
			markSkinProfileLUTDirty();
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "ambientScatterScale" || key == "skinAmbientScatterScale") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.profileControls.w = std::clamp(scalar, 0.0f, 1.0f);
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "scatterRadiusRGB" || key == "profileScatterRadius") &&
			ReadMaterialVec3(value, color))
		{
			skin->m_SkinParams.profileShape.x = std::clamp(color.x, 0.05f, 4.0f);
			skin->m_SkinParams.profileShape.y = std::clamp(color.y, 0.05f, 4.0f);
			skin->m_SkinParams.profileShape.z = std::clamp(color.z, 0.05f, 4.0f);
			markSkinProfileLUTDirty();
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "boundaryColorBleed" || key == "skinBoundaryBleed") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.profileShape.w = std::clamp(scalar, 0.0f, 2.0f);
			markSkinProfileLUTDirty();
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "skinProfileLutLayer" || key == "profileLutLayer" || key == "skinLutLayer") &&
			ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.profileLUT.x = std::clamp(
				scalar,
				-1.0f,
				static_cast<float>(VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1));
			skin->m_UseExplicitSkinProfileLUTLayer = skin->m_SkinParams.profileLUT.x >= 0.0f;
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "skinDebugView" || key == "debugView") && ReadMaterialFloat(value, scalar))
		{
			skin->m_SkinParams.debugControls.x = std::clamp(scalar, 0.0f, 16.0f);
			FlushMaterialPayload(material);
			return true;
		}
	}
	else if (auto* sss = dynamic_cast<VansSubsurfaceMaterial*>(&material))
	{
		glm::vec3 color;
		if ((key == "subsurfaceColor" || key == "color" || key == "albedo" || key == "baseColor" || key == "basecolor") &&
			ReadMaterialVec3(value, color))
		{
			sss->m_SubsurfaceColor = color;
			sss->m_BasePBRParam.m_albedo = color;
			FlushMaterialPayload(material);
			return true;
		}
		float scalar = 0.0f;
		if ((key == "subsurfacePower" || key == "scatteringDistance") && ReadMaterialFloat(value, scalar))
		{
			sss->m_SubsurfacePower = std::max(scalar, 0.01f);
			sss->m_BasePBRParam.m_roughness = sss->m_SubsurfacePower;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "thickness" && ReadMaterialFloat(value, scalar))
		{
			sss->m_Thickness = std::max(scalar, 0.0f);
			sss->m_BasePBRParam.m_metallic = sss->m_Thickness;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "subsurfaceAmount" && ReadMaterialFloat(value, scalar))
		{
			sss->m_SubsurfaceAmount = std::clamp(scalar, 0.0f, 1.0f);
			sss->m_BasePBRParam.m_ao = sss->m_SubsurfaceAmount;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "curvatureInfluence" && ReadMaterialFloat(value, scalar))
		{
			sss->m_CurvatureInfluence = scalar;
			// Retained as a no-op legacy parameter. Curvature is not thickness
			// and must not alter the physical diffusion profile or IOR payload.
			return true;
		}
		if (key == "ior" && ReadMaterialFloat(value, scalar))
		{
			sss->m_IOR = std::clamp(scalar, 1.0f, 2.5f);
			sss->m_BasePBRParam.padding = sss->m_IOR;
			FlushMaterialPayload(material);
			return true;
		}
	}
    else if (auto* decal = dynamic_cast<VansDecalMaterial*>(&material))
    {
        auto& payload = decal->m_CustomMaterialPayload;
        glm::vec3 color;
        float scalar = 0.0f;
        if (key == "albedo" && ReadMaterialVec3(value, color))
            payload.values[0] = glm::vec4(color, payload.values[0].w);
        else if (ReadMaterialFloat(value, scalar))
        {
            const float unit = std::clamp(scalar, 0.0f, 1.0f);
            if (key == "opacity") payload.values[0].w = unit;
            else if (key == "roughness") payload.values[1].x = unit;
            else if (key == "colorWeight") payload.values[1].y = unit;
            else if (key == "normalWeight") payload.values[1].z = unit;
            else if (key == "roughnessWeight") payload.values[1].w = unit;
            else if (key == "sortPriority") payload.values[2].x = std::round(std::clamp(scalar, -32768.0f, 32767.0f));
            else return false;
        }
        else return false;
        FlushMaterialPayload(material);
        return true;
    }
	else if (auto* emissive = dynamic_cast<VansEmissiveMaterial*>(&material))
	{
		glm::vec3 color;
		if ((key == "albedo" || key == "color") && ReadMaterialVec3(value, color))
		{
			emissive->m_BasePBRParam.m_albedo = color;
			FlushMaterialPayload(material);
			return true;
		}
		if ((key == "emissive" || key == "emissive_color") && ReadMaterialVec3(value, color) &&
			material.m_MaterialType == VansMaterialType::VAN_EMISSIVE)
		{
			emissive->m_BasePBRParam.m_albedo = color;
			FlushMaterialPayload(material);
			return true;
		}
		float scalar = 0.0f;
		if ((key == "intensity" || key == "emissiveIntensity" || key == "emissive_intensity") &&
			ReadMaterialFloat(value, scalar))
		{
			if (material.m_MaterialType == VansMaterialType::VAN_PBR_EMISSIVE)
				emissive->m_BasePBRParam.padding = std::max(scalar, 0.0f);
			else
			{
				emissive->m_BasePBRParam.m_roughness = scalar;
				emissive->m_BasePBRParam.padding = -1.0f - std::max(scalar, 0.0f);
			}
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "roughness" && ReadMaterialFloat(value, scalar))
		{
			emissive->m_BasePBRParam.m_roughness = scalar;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "metallic" && ReadMaterialFloat(value, scalar))
		{
			emissive->m_BasePBRParam.m_metallic = scalar;
			FlushMaterialPayload(material);
			return true;
		}
		if (key == "ao" && ReadMaterialFloat(value, scalar))
		{
			emissive->m_BasePBRParam.m_ao = scalar;
			FlushMaterialPayload(material);
			return true;
		}
	}
    else if (auto* cloth = dynamic_cast<VansClothMaterial*>(&material))
    {
        Vans::VansSerializedValue input;
        glm::vec3 color;
        float scalar;
        bool boolean;
        std::string text;
        if ((key == "doubleSided" || key == "gpuSkinning") && ReadMaterialBool(value, boolean))
            input = Vans::VansSerializedValue::Bool(boolean);
        else if (key == "alphaMode" && ReadMaterialString(value, text))
            input = Vans::VansSerializedValue::String(text);
        else if (ReadMaterialVec3(value, color))
            input = Vans::VansSerializedValue::Array({Vans::VansSerializedValue::Float(color.x),
                Vans::VansSerializedValue::Float(color.y), Vans::VansSerializedValue::Float(color.z)});
        else if (ReadMaterialFloat(value, scalar)) input = Vans::VansSerializedValue::Float(scalar);
        else return false;
        auto candidate = cloth->m_Params;
        std::string error;
        if (!Vans::ApplyClothMaterialParameter(candidate, key, input, error)) return false;
        if (candidate.alphaMode == Vans::VansClothAlphaMode::Mask && !cloth->m_OpacityTexture)
            return false;
        const auto previous = cloth->m_Params;
        cloth->m_Params = candidate;
        if (FlushMaterialPayload(material)) return true;
        cloth->m_Params = previous;
        return false;
    }

	if (auto* grass = dynamic_cast<VansGrassMaterial*>(&material))
	{
		float scalar = 0.0f;
		if (key == "aoStrength" && ReadMaterialFloat(value, scalar))
		{
			grass->m_GrassParams.aoStrength = std::clamp(scalar, 0.0f, 1.0f);
			return true;
		}
		if (key == "normalStrength" && ReadMaterialFloat(value, scalar))
		{
			grass->m_GrassParams.normalStrength = std::clamp(scalar, 0.0f, 2.0f);
			return true;
		}
		if (key == "transmissionStrength" && ReadMaterialFloat(value, scalar))
		{
			grass->m_GrassParams.transmissionStrength = std::clamp(scalar, 0.0f, 1.0f);
			return true;
		}
        if (key == "indirectDiffuseStrength" && ReadMaterialFloat(value, scalar))
        {
            grass->m_GrassParams.indirectDiffuseStrength = std::clamp(scalar, 0.0f, 2.0f);
            return true;
        }
	}

	return false;
}

VansGraphics::VansScreenSpacePunctualShadowSettings
VansGraphics::VansMaterialManager::GetScreenSpacePunctualShadowSettings() const
{
	VansScreenSpacePunctualShadowSettings settings;
	settings.maxTraceDistance = m_ScreenSpaceShadowParams.punctualRayParams.x;
	settings.thickness = m_ScreenSpaceShadowParams.punctualRayParams.y;
	settings.normalBias = m_ScreenSpaceShadowParams.punctualRayParams.z;
	settings.maxSteps = static_cast<uint32_t>((std::max)(m_ScreenSpaceShadowParams.punctualRayParams.w, 1.0f));
	settings.strength = m_ScreenSpaceShadowParams.fadeParams.w;
	return settings;
}

void VansGraphics::VansMaterialManager::ApplyScreenSpacePunctualShadowSettings(
	const VansScreenSpacePunctualShadowSettings& settings)
{
	m_ScreenSpaceShadowParams.punctualRayParams = glm::vec4(
		glm::clamp(settings.maxTraceDistance, 0.25f, 50.0f),
		glm::clamp(settings.thickness, 0.005f, 1.0f),
		glm::clamp(settings.normalBias, 0.001f, 0.25f),
		static_cast<float>(glm::clamp(settings.maxSteps, 8u, 128u)));
	m_ScreenSpaceShadowParams.fadeParams.w = glm::clamp(settings.strength, 0.0f, 1.0f);

	if (m_ScreenSpaceShadowParamsCBBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
	{
		m_ScreenSpaceShadowParamsCBBuffer.SetBufferData(
			&m_ScreenSpaceShadowParams,
			0,
			sizeof(m_ScreenSpaceShadowParams));
	}
}

void VansGraphics::VansMaterialManager::SetScreenSpaceShadowExtent(uint32_t width, uint32_t height)
{
	width = (std::max)(width, 1u);
	height = (std::max)(height, 1u);
	m_ScreenSpaceShadowParams.screenSize = glm::vec4(
		static_cast<float>(width),
		static_cast<float>(height),
		1.0f / static_cast<float>(width),
		1.0f / static_cast<float>(height));

	if (m_ScreenSpaceShadowParamsCBBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
	{
		m_ScreenSpaceShadowParamsCBBuffer.SetBufferData(
			&m_ScreenSpaceShadowParams,
			0,
			sizeof(m_ScreenSpaceShadowParams));
	}
}

void VansGraphics::VansClothMaterial::BuildClothTextureDescriptors()
{
    static_assert(CLOTH_TEXTURE_BINDING_COUNT == Vans::VansClothTextureSlots.size());
    VansDescriptorSetLayoutFactory::CreateAndAllocate_ClothTexture(m_ClothOwnedLayout, m_ClothOwnedDescSets);
    if (!RefreshClothTextureDescriptors())
        throw std::runtime_error("Cloth texture descriptor initialization failed");
}

bool VansGraphics::VansClothMaterial::RefreshClothTextureDescriptors()
{
    if (m_ClothOwnedLayout == VK_NULL_HANDLE || m_ClothOwnedDescSets.empty()) return false;
    // 无方向图仍绑定有效资源，是否采样由扩展参数的存在标记决定。
    const std::array<VansTexture*, CLOTH_TEXTURE_BINDING_COUNT> textures{
        m_BaseColorTexture, m_NormalTexture, m_RoughnessTexture, m_AoTexture,
        m_SheenMaskTexture, m_FiberDirectionTexture ? m_FiberDirectionTexture : m_NormalTexture,
        m_OpacityTexture ? m_OpacityTexture : m_AoTexture};
    if (std::any_of(textures.begin(), textures.end(), [](const auto* texture) { return texture == nullptr; }))
        return false;
    auto* manager = VansVKDescriptorManager::GetInstance();
    manager->BeginDescriptorUpdate();
    for (uint32_t binding = 0; binding < textures.size(); ++binding)
    {
        auto& image = textures[binding]->GetImage();
        manager->WriteImageDescriptor(m_ClothOwnedDescSets[0], binding,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    }
    manager->CommitDescriptorUpdates();
    return true;
}

void VansGraphics::VansTransparentMaterial::CreateTransparentDescriptorLayout(const std::vector<VkDescriptorSetLayoutBinding>& bindings)
{
	VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
		bindings,
		m_TransparentOwnedLayout,
		m_TransparentOwnedDescSets);
}

namespace
{
using MaterialImageBinding = std::pair<uint32_t, VansGraphics::VansTexture*>;

void QueueMaterialImage(VansGraphics::VansVKDescriptorManager& manager, VkDescriptorSet set,
    uint32_t binding, VansGraphics::VansTexture* texture)
{
    if (!texture)
        return;
    auto& image = texture->GetImage();
    manager.WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
}

void WriteMaterialImages(const std::vector<VkDescriptorSet>& sets,
    std::initializer_list<MaterialImageBinding> bindings)
{
    if (sets.empty())
        return;
    auto& manager = *VansGraphics::VansVKDescriptorManager::GetInstance();
    manager.BeginDescriptorUpdate();
    for (const auto set : sets)
        for (const auto& [binding, texture] : bindings)
            QueueMaterialImage(manager, set, binding, texture);
    manager.CommitDescriptorUpdates();
}

void WriteTransparentTextures(const VansGraphics::VansTransparentMaterial& material)
{
    if (material.m_TransparentOwnedDescSets.empty())
        return;
    auto& manager = *VansGraphics::VansVKDescriptorManager::GetInstance();
    manager.BeginDescriptorUpdate();
    for (uint32_t i = 0; i < material.m_TransparentTextures.size(); ++i)
        QueueMaterialImage(manager, material.m_TransparentOwnedDescSets.front(), i, material.m_TransparentTextures[i]);
    manager.CommitDescriptorUpdates();
}

void WriteSkinTextures(const VansGraphics::VansSkinMaterial& material)
{
    using namespace VansGraphics;
    WriteMaterialImages(material.m_SkinOwnedDescSets, {
        {SKIN_TEXTURE_BINDING_ALBEDO, material.m_BaseColorTexture},
        {SKIN_TEXTURE_BINDING_NORMAL, material.m_NormalTexture},
        {SKIN_TEXTURE_BINDING_ROUGHNESS, material.m_RoughnessTexture},
        {SKIN_TEXTURE_BINDING_CAVITY, material.m_CavityTexture},
        {SKIN_TEXTURE_BINDING_SCATTER_MASK, material.m_ScatterMaskTexture},
        {SKIN_TEXTURE_BINDING_THICKNESS, material.m_ThicknessTexture}});
}

void WriteHairTextures(const VansGraphics::VansHairMaterial& material)
{
    using namespace VansGraphics;
    // 没有 flow 时复用已绑定法线图，提供有效的采样描述符。
    WriteMaterialImages(material.m_HairOwnedDescSets, {
        {HAIR_TEXTURE_BINDING_ALBEDO, material.m_AlbedoTexture},
        {HAIR_TEXTURE_BINDING_ALPHA, material.m_AlphaTexture},
        {HAIR_TEXTURE_BINDING_NORMAL, material.m_NormalTexture},
        {HAIR_TEXTURE_BINDING_ROUGHNESS, material.m_RoughnessTexture},
        {HAIR_TEXTURE_BINDING_AO, material.m_AOTexture},
        {HAIR_TEXTURE_BINDING_FLOW, material.m_FlowTexture ? material.m_FlowTexture : material.m_NormalTexture}});
}

void WriteSubsurfaceTextures(const VansGraphics::VansSubsurfaceMaterial& material)
{
    using namespace VansGraphics;
    WriteMaterialImages(material.m_SubsurfaceOwnedDescSets, {
        {SUBSURFACE_TEXTURE_BINDING_ALBEDO, material.m_BaseColorTexture},
        {SUBSURFACE_TEXTURE_BINDING_NORMAL, material.m_NormalTexture},
        {SUBSURFACE_TEXTURE_BINDING_THICKNESS, material.m_ThicknessTexture},
        {SUBSURFACE_TEXTURE_BINDING_ROUGHNESS, material.m_RoughnessTexture}});
}
}

void VansGraphics::VansMaterial::RefreshOwnedTextureDescriptorsAtIdle()
{
    if (auto* transparent = dynamic_cast<VansTransparentMaterial*>(this))
        WriteTransparentTextures(*transparent);
    else if (auto* skin = dynamic_cast<VansSkinMaterial*>(this))
        WriteSkinTextures(*skin);
    else if (auto* hair = dynamic_cast<VansHairMaterial*>(this))
        WriteHairTextures(*hair);
    else if (auto* subsurface = dynamic_cast<VansSubsurfaceMaterial*>(this))
        WriteSubsurfaceTextures(*subsurface);
    else if (auto* grass = dynamic_cast<VansGrassMaterial*>(this))
        for (const auto set : grass->m_GrassOwnedDescSets)
            grass->WriteGrassTextureDescriptors(set);
}

void VansGraphics::VansTransparentMaterial::BuildTransparentTextureDescriptors()
{
    // binding 按作者态纹理顺序排列。空材质仍创建有效的 Set 1。
    std::vector<VkDescriptorSetLayoutBinding> bindings(m_TransparentTextures.size());
    for (uint32_t i = 0; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    CreateTransparentDescriptorLayout(bindings);
    WriteTransparentTextures(*this);
}

void VansGraphics::VansSkinMaterial::BuildSkinTextureDescriptors()
{
    VansDescriptorSetLayoutFactory::CreateAndAllocate_SkinTexture(m_SkinOwnedLayout, m_SkinOwnedDescSets);
    WriteSkinTextures(*this);
}

VansGraphics::VansHairParamsGPU VansGraphics::VansHairMaterial::BuildGPUParams() const
{
    return { glm::vec4(m_Params.longitudinalRoughness, m_Params.azimuthalRoughness,
        glm::radians(m_Params.cuticleTiltDegrees), m_Params.normalScale),
        glm::vec4(m_Params.coverageCutoff, m_Params.coverageScale, m_Params.flowStrength,
            m_Params.castShadows ? 1.0f : 0.0f),
        glm::vec4(m_Params.aoStrength, 0.0f, 0.0f, 0.0f) };
}

void VansGraphics::VansHairMaterial::BuildHairDescriptors(VansMaterialManager& materialManager)
{
    VansDescriptorSetLayoutFactory::CreateAndAllocate_HairTexture(
        m_HairOwnedLayout, m_HairOwnedDescSets, VansCommandRecordingConfig::MaximumFramesInFlight);
    if (m_HairOwnedDescSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
        std::any_of(m_HairOwnedDescSets.begin(), m_HairOwnedDescSets.end(),
            [](VkDescriptorSet set) { return set == VK_NULL_HANDLE; }))
        throw std::runtime_error("Failed to allocate per-slot Hair material descriptors");

    WriteHairTextures(*this);
    auto& manager = *VansVKDescriptorManager::GetInstance();
    manager.BeginDescriptorUpdate();
    for (std::size_t slot = 0; slot < m_HairOwnedDescSets.size(); ++slot)
    {
        const auto& buffer = materialManager.m_FrameMaterialBuffers.at(slot).hair;
        manager.WriteBufferDescriptor(m_HairOwnedDescSets[slot], HAIR_TEXTURE_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()}});
    }
    manager.CommitDescriptorUpdates();
}

void VansGraphics::VansSubsurfaceMaterial::BuildSubsurfaceTextureDescriptors()
{
    VansDescriptorSetLayoutFactory::CreateAndAllocate_SubsurfaceTexture(m_SubsurfaceOwnedLayout, m_SubsurfaceOwnedDescSets);
    WriteSubsurfaceTextures(*this);
}

void VansGraphics::VansGrassMaterial::BuildGrassTextureDescriptors()
{
	VansDescriptorSetLayoutFactory::CreateAndAllocate_GrassTexture(m_GrassOwnedLayout, m_GrassOwnedDescSets);
	WriteGrassTextureDescriptors(m_GrassOwnedDescSets[0]);
}

void VansGraphics::VansGrassMaterial::WriteGrassTextureDescriptors(VkDescriptorSet set) const
{
	auto* descManager = VansVKDescriptorManager::GetInstance();
	descManager->BeginDescriptorUpdate();

	if (m_AlbedoTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_ALBEDO,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_AlbedoTexture->GetImage().GetSampler(),
				m_AlbedoTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_NormalTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_NORMAL,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_NormalTexture->GetImage().GetSampler(),
				m_NormalTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_RoughnessTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_ROUGHNESS,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_RoughnessTexture->GetImage().GetSampler(),
				m_RoughnessTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_TranslucencyTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_TRANSLUCENCY,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_TranslucencyTexture->GetImage().GetSampler(),
				m_TranslucencyTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_AOTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_AO,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_AOTexture->GetImage().GetSampler(),
				m_AOTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	descManager->CommitDescriptorUpdates();
}
