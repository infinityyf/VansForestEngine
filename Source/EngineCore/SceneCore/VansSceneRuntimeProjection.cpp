#include "VansSceneRuntimeProjection.h"
#include "VansSceneRuntimeSnapshot.h"
#include "../AssetCore/Serialization/VansSerializedObjectReference.h"

#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/VansAssetMeta.h"
#include "../AssetCore/VansAssetReference.h"
#include "../AssetCore/VansMaterialAuthoringAsset.h"
#include "../AssetCore/VansShaderAuthoringAsset.h"
#include "../AssetCore/VansSkinProfile.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../AudioCore/VansAudioReverbEnvironment.h"
#include "../AssetCore/VansAssetObjectRepository.h"
#include "../TerrainCore/VansTerrainAsset.h"
#include "../Util/VansLog.h"
#include "../ScriptCore/VansScriptComponentReader.h"
#include "../ScriptCore/VansScriptUIComponentReader.h"
#include "VansSceneAnimationComponentReader.h"
#include "VansSceneAuthoringEntityProjection.h"
#include "VansSceneCameraMediaComponentReader.h"
#include "VansSceneContentBuildPlan.h"
#include "VansSceneEnvironmentNodeConfigReader.h"
#include "VansSceneLightComponentReader.h"
#include "VansSceneParticleComponentReader.h"
#include "VansScenePhysicsComponentReader.h"
#include "VansSceneNavigationComponentReader.h"
#include "VansSceneReflectionProbeConfigReader.h"
#include "VansSceneRenderSettingsConfigReader.h"
#include "VansSceneTimelineComponentReader.h"
#include "VansComponentTypeCatalog.h"
#include "VansSceneSchema.h"
#include "VansSceneVehicleComponentReader.h"
#include "Serialization/VansVegetationConfigCodec.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <optional>
#include <unordered_map>

namespace Vans
{
std::array<float, 3> ProjectSceneQuaternionToEulerDegrees(
	const std::array<float, 4>& rotationXYZW,
	bool yawOnly)
{
	glm::quat rotation(
		rotationXYZW[3], rotationXYZW[0], rotationXYZW[1], rotationXYZW[2]);
	const float length = glm::length(rotation);
	if (std::isfinite(length) && length > 1.0e-6f)
		rotation = glm::normalize(rotation);

	// glm::eulerAngles may represent a 137-degree Yaw as (180, 43, 180).
	// 对显式声明 yawOnly 的 AI 角色保持单一 Yaw 分支，避免后续只更新 Y
	// 时出现转向反号；未配置角色完全保留通用 Euler 投影。
	if (yawOnly)
	{
		const float yaw = std::remainder(
			glm::degrees(2.0f * std::atan2(rotation.y, rotation.w)), 360.0f);
		return { 0.0f, yaw, 0.0f };
	}

	const glm::vec3 euler = glm::degrees(glm::eulerAngles(rotation));
	return { euler.x, euler.y, euler.z };
}

namespace
{
std::array<float, 3> ProjectEntityRotationDegrees(
	const std::array<float, 4>& rotationXYZW,
	bool yawOnly,
	bool characterController)
{
	auto degrees = ProjectSceneQuaternionToEulerDegrees(rotationXYZW, yawOnly);
	// CCT owns world-Y heading. Use the equivalent Euler branch with upright
	// roll so changing only Y cannot mirror heading after a rotated scene import.
	// Preserve the authored model pose and the explicit AI yawOnly policy.
	if (characterController && !yawOnly && std::abs(degrees[2]) > 90.0f)
	{
		degrees[0] = std::remainder(degrees[0] + 180.0f, 360.0f);
		degrees[1] = std::remainder(180.0f - degrees[1], 360.0f);
		degrees[2] = std::remainder(degrees[2] + 180.0f, 360.0f);
	}
	return degrees;
}

std::string LowerAsciiCopy(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return value;
}

std::string RuntimeAssetNameFromGuid(const std::string& guid, const VansAssetObjectRepository& repository)
{
	if (guid.empty())
		return {};

	VansAssetGuid parsedGuid;
	if (!VansAssetGuid::TryParse(guid, parsedGuid))
		return {};
	if (const auto meta = repository.ResolveLatest<VansAssetMeta>(parsedGuid))
	{
		const std::string runtimeName = meta->ReadStringSetting("runtimeName");
		if (!runtimeName.empty())
			return runtimeName;
	}
	if (const auto shader = repository.ResolveLatest<VansShaderAuthoringAsset>(parsedGuid);
		shader && !shader->name.empty())
		return shader->name;
	return guid;
}

bool ValidateTimelineAssetReference(
	const std::string& guidText,
	const VansSceneAssetRecordResolver& resolveAssetRecord,
	std::string& outError)
{
	if (guidText.empty())
	{
		outError = "Timeline asset reference has no GUID";
		return false;
	}

	VansAssetGuid guid;
	if (!VansAssetGuid::TryParse(guidText, guid))
	{
		outError = "Timeline asset reference has an invalid GUID: " + guidText;
		return false;
	}

	std::optional<VansAssetRecord> record = resolveAssetRecord(guid);
	if (!record)
	{
		outError = "Timeline asset GUID is not indexed: " + guidText;
		return false;
	}
	if (record->type != VansAssetType::Timeline || record->state == VansAssetState::Missing)
	{
		outError = "Timeline asset GUID is missing or has the wrong asset type: " + guidText;
		return false;
	}
	if (record->sourcePath.empty() && record->artifactPath.empty())
	{
		outError = "Timeline asset has no readable source or artifact path: " + guidText;
		return false;
	}

	return true;
}

std::string RuntimeAssetNameFromGuidReference(
	const VansSerializedValue& reference, const VansAssetObjectRepository& repository)
{
	VansAssetGuid guid;
	if (!TryReadAssetGuidReference(reference, guid))
		return {};
	return RuntimeAssetNameFromGuid(guid.ToString(), repository);
}

std::string AssetGuidFromExactReference(const VansSerializedValue& reference)
{
	VansAssetGuid guid;
	return TryReadAssetGuidReference(reference, guid) ? guid.ToString() : std::string{};
}

VansSerializedValue Vec3MaterialValue(const glm::vec3& value)
{
	return VansSerializedValue::Array({
		VansSerializedValue::Float(value.x),
		VansSerializedValue::Float(value.y),
		VansSerializedValue::Float(value.z)
	});
}

void SetSerializedObjectFieldIfMissing(
	VansSerializedValue& object,
	const std::string& name,
	VansSerializedValue value)
{
	if (object.kind != VansSerializedValue::Kind::Object || FindObjectField(object, name) != nullptr)
		return;
	SetSerializedObjectField(object, name, std::move(value));
}

VansSerializedValue BuildSkinProfileMaterialParametersValue(const VansSkinProfile& profile)
{
	const std::string basePreset = profile.basePreset.empty() ? "custom" : profile.basePreset;
	return VansSerializedValue::Object({
		{ "skinProfile", VansSerializedValue::String(basePreset) },
		{ "scatterColor", Vec3MaterialValue(profile.scatterColor) },
		{ "scatterAmount", VansSerializedValue::Float(profile.scatterAmount) },
		{ "roughness", VansSerializedValue::Float(profile.roughness) },
		{ "normalStrength", VansSerializedValue::Float(profile.normalStrength) },
		{ "specularScale", VansSerializedValue::Float(profile.specularScale) },
		{ "transmissionScale", VansSerializedValue::Float(profile.transmissionScale) },
		{ "primaryRoughnessScale", VansSerializedValue::Float(profile.primaryRoughnessScale) },
		{ "secondaryRoughnessScale", VansSerializedValue::Float(profile.secondaryRoughnessScale) },
		{ "skinIor", VansSerializedValue::Float(profile.skinIor) },
		{ "specularLobeMix", VansSerializedValue::Float(profile.specularLobeMix) },
		{ "diffusionRadiusScale", VansSerializedValue::Float(profile.diffusionRadiusScale) },
		{ "thinnessScale", VansSerializedValue::Float(profile.thinnessScale) },
		{ "transmissionDepthScale", VansSerializedValue::Float(profile.transmissionDepthScale) },
		{ "ambientScatterScale", VansSerializedValue::Float(profile.ambientScatterScale) },
		{ "profileScatterRadius", Vec3MaterialValue(profile.scatterRadiusScale) },
		{ "boundaryColorBleed", VansSerializedValue::Float(profile.boundaryColorBleed) },
		{ "skinProfileLutLayer", VansSerializedValue::Int(std::clamp(profile.profileLutLayer, -1, 15)) }
	});
}

bool TryMergeSkinProfileAsset(VansSerializedValue& material,
	const VansSerializedValue& reference, const VansAssetObjectRepository& repository)
{
	VansAssetGuid guid;
	if (!TryReadAssetGuidReference(reference, guid))
		return false;
	const std::string guidText = guid.ToString();

	const auto profile = repository.ResolveLatest<VansSkinProfile>(guid);
	if (!profile)
	{
		VANS_LOG_WARN("[SceneRuntimeProjection] Skin Profile is not loaded: " << guidText);
		return false;
	}

	const VansSerializedValue profileParameters = BuildSkinProfileMaterialParametersValue(*profile);
	std::vector<VansSerializedValue> inheritedFields;
	for (const auto& [name, value] : profileParameters.objectFields)
	{
		if (name == "skinProfile")
			continue;
		if (material.kind == VansSerializedValue::Kind::Object && FindObjectField(material, name) == nullptr)
		{
			SetSerializedObjectField(material, name, value);
			inheritedFields.push_back(VansSerializedValue::String(name));
		}
	}
	SetSerializedObjectField(
		material,
		"skinProfile",
		VansSerializedValue::String(profile->basePreset.empty() ? "custom" : profile->basePreset));
	SetSerializedObjectField(material, "skinProfileAssetGuid", VansSerializedValue::String(guidText));
	SetSerializedObjectField(material, "skinProfileInheritedFields", VansSerializedValue::Array(std::move(inheritedFields)));
	return true;
}

VansSerializedValue RuntimeShaderAssetFromReference(
	const VansSerializedValue& reference, const VansAssetObjectRepository& repository)
{
	if (reference.kind != VansSerializedValue::Kind::Object)
		return VansSerializedValue::Object({});

	VansAssetGuid guid;
	if (!TryReadAssetGuidReference(reference, guid))
		return VansSerializedValue::Object({});
	const std::string guidText = guid.ToString();

	const auto shader = repository.ResolveLatest<VansShaderAuthoringAsset>(guid);
	if (!shader)
	{
		VANS_LOG_ERROR("[SceneRuntimeProjection] Shader asset is not loaded: " << guidText);
		return VansSerializedValue::Object({});
	}
	return shader->root.kind == VansSerializedValue::Kind::Object
		? shader->root
		: VansSerializedValue::Object({});
}

VansSerializedValue SerializedObjectOrEmpty(const VansSerializedValue& value)
{
	return value.kind == VansSerializedValue::Kind::Object
		? value
		: VansSerializedValue::Object({});
}

VansSerializedValue MergeShaderParameterDefaults(
	const VansSerializedValue& shader,
	const VansSerializedValue& materialParameters)
{
	VansSerializedValue merged = VansSerializedValue::Object({});
	if (const VansSerializedValue* parameters = FindObjectField(shader, "parameters");
		parameters && parameters->kind == VansSerializedValue::Kind::Object)
	{
		merged = *parameters;
	}

	if (materialParameters.kind == VansSerializedValue::Kind::Object)
	{
		for (const auto& [name, value] : materialParameters.objectFields)
		{
			VansSerializedValue* existing = FindObjectField(merged, name);
			if (existing && existing->kind == VansSerializedValue::Kind::Object &&
				value.kind == VansSerializedValue::Kind::Object)
			{
				for (const auto& [field, overrideValue] : value.objectFields)
					SetSerializedObjectField(*existing, field, overrideValue);
			}
			else
			{
				SetSerializedObjectField(merged, name, value);
			}
		}
	}
	return merged;
}

VansSerializedValue MergeShaderTextureDefaults(
	const VansSerializedValue& shader,
	const VansSerializedValue& materialTextures,
	const VansAssetObjectRepository& repository)
{
	VansSerializedValue merged = VansSerializedValue::Object({});
	if (const VansSerializedValue* textures = FindObjectField(shader, "textures");
		textures && textures->kind == VansSerializedValue::Kind::Object)
	{
		merged = *textures;
	}

	if (materialTextures.kind == VansSerializedValue::Kind::Object)
	{
		for (const auto& [name, value] : materialTextures.objectFields)
		{
			VansSerializedValue* existing = FindObjectField(merged, name);
			if (!existing || existing->kind != VansSerializedValue::Kind::Object)
			{
				SetSerializedObjectField(merged, name, VansSerializedValue::Object({}));
				existing = FindObjectField(merged, name);
			}
			if (!existing)
				continue;

			if (value.kind == VansSerializedValue::Kind::Object && FindObjectField(value, "guid"))
			{
				SetSerializedObjectField(
					*existing,
					"value",
					VansSerializedValue::String(RuntimeAssetNameFromGuidReference(value, repository)));
			}
		}
	}
	return merged;
}

std::string RuntimeTextureNameFromAssetReference(const VansSerializedValue& reference)
{
	VansAssetGuid guid;
	return TryReadAssetGuidReference(reference, guid)
		? guid.ToString()
		: std::string{};
}

VansSerializedValue RuntimeMaterialShaderValue(
	const VansSerializedValue& shader, const VansAssetObjectRepository& repository)
{
	if (shader.kind == VansSerializedValue::Kind::Object && FindObjectField(shader, "guid"))
		return VansSerializedValue::String(RuntimeAssetNameFromGuidReference(shader, repository));
	return VansSerializedValue::Null();
}

VansSceneMaterialConfig ProjectMaterialAsset(VansAssetGuid guid,
	const VansMaterialAuthoringAsset& asset, const VansAssetObjectRepository& repository)
{
	const std::string materialType = MaterialAuthoringTypeOrDefault(asset.materialType);
	const bool customShaderMaterial = IsCustomShaderMaterialAuthoringType(materialType);
	const VansSerializedValue shaderAsset = asset.shader.IsNull()
		? VansSerializedValue::Object({})
		: RuntimeShaderAssetFromReference(asset.shader, repository);
	VansSerializedValue material = customShaderMaterial
		? VansSerializedValue::Object({})
		: SerializedObjectOrEmpty(asset.parameters);
    // Cloth 保留 typed 参数边界，不把身份、Shader 与纹理槽混进参数解析。
    if (materialType == "cloth")
        material = VansSerializedValue::Object({{"parameters", asset.parameters}});
	SetSerializedObjectField(material, "name", VansSerializedValue::String(guid.ToString()));
	SetSerializedObjectField(material, "type", VansSerializedValue::String(materialType));

	if (!customShaderMaterial && LowerAsciiCopy(materialType) == "skin")
	{
		if (const VansSerializedValue* skinProfile = FindObjectField(material, "skinProfile"))
		{
			const VansSerializedValue skinProfileReference = *skinProfile;
			TryMergeSkinProfileAsset(material, skinProfileReference, repository);
		}
		else if (const VansSerializedValue* skinProfilePreset =
			FindObjectField(material, "skinProfilePreset");
			skinProfilePreset && skinProfilePreset->kind == VansSerializedValue::Kind::String)
		{
			SetSerializedObjectField(material, "skinProfile", *skinProfilePreset);
			EraseSerializedObjectField(material, "skinProfilePreset");
		}
	}

	if (!asset.shader.IsNull())
	{
		VansSerializedValue shaderValue = RuntimeMaterialShaderValue(asset.shader, repository);
		if (!shaderValue.IsNull())
			SetSerializedObjectField(material, "shader", std::move(shaderValue));
	}

	if (asset.shaderPasses.kind == VansSerializedValue::Kind::Object)
	{
		VansSerializedValue shaderPasses = VansSerializedValue::Object({});
		for (const auto& [passName, shaderRef] : asset.shaderPasses.objectFields)
		{
			if (shaderRef.kind == VansSerializedValue::Kind::Object && FindObjectField(shaderRef, "guid"))
				SetSerializedObjectField(
					shaderPasses,
					passName,
					VansSerializedValue::String(RuntimeAssetNameFromGuidReference(shaderRef, repository)));
		}
		SetSerializedObjectField(material, "shaderPasses", std::move(shaderPasses));
	}

	if (IsTransparentMaterialAuthoringType(materialType) && asset.textures.kind == VansSerializedValue::Kind::Array)
	{
		std::vector<VansSerializedValue> runtimeTextures;
		for (const VansSerializedValue& entry : asset.textures.arrayItems)
		{
			if (entry.kind != VansSerializedValue::Kind::Object)
				continue;

			const std::string slot = ReadSerializedStringField(entry, "slot");
			std::string textureName;
			if (const VansSerializedValue* texture = FindObjectField(entry, "texture"))
				textureName = RuntimeTextureNameFromAssetReference(*texture);
			if (!slot.empty() && !textureName.empty())
			{
				runtimeTextures.push_back(VansSerializedValue::Object({
					{ "slot", VansSerializedValue::String(slot) },
					{ "texture", VansSerializedValue::String(textureName) }
				}));
			}
		}
		SetSerializedObjectField(material, "textures", VansSerializedValue::Array(std::move(runtimeTextures)));
	}
	else if (asset.textures.kind == VansSerializedValue::Kind::Object)
	{
		if (customShaderMaterial)
		{
			SetSerializedObjectField(
				material,
				"customTextures",
				MergeShaderTextureDefaults(shaderAsset, asset.textures, repository));
		}
		else
		{
			for (const auto& [slot, reference] : asset.textures.objectFields)
			{
				const std::string textureName = RuntimeTextureNameFromAssetReference(reference);
				if (!textureName.empty())
					SetSerializedObjectField(
						material,
						slot + "_texture",
						VansSerializedValue::String(textureName));
			}
		}
	}

	if (customShaderMaterial)
	{
		SetSerializedObjectField(
			material,
			"customParameters",
			MergeShaderParameterDefaults(shaderAsset, asset.parameters));
	}
	else if (asset.customParameters.kind == VansSerializedValue::Kind::Object)
	{
		SetSerializedObjectField(material, "customParameters", asset.customParameters);
	}

	if (asset.customTextures.kind == VansSerializedValue::Kind::Object)
	{
		VansSerializedValue& customTextures = EnsureSerializedObjectField(material, "customTextures");

		for (const auto& [slot, reference] : asset.customTextures.objectFields)
		{
			if (reference.kind == VansSerializedValue::Kind::Object && FindObjectField(reference, "guid"))
			{
				SetSerializedObjectField(
					customTextures,
					slot,
					VansSerializedValue::String(RuntimeAssetNameFromGuidReference(reference, repository)));
			}
		}
	}

	VansSceneMaterialConfig config;
	config.root = std::move(material);
	return config;
}

bool IsLightComponentType(const std::string& type)
{
	return VansComponentTypeCatalog::HasTrait(type, VansComponentTypeTrait::Light);
}

bool IsCameraMediaComponentType(const std::string& type)
{
	return VansComponentTypeCatalog::HasTrait(type, VansComponentTypeTrait::CameraMedia);
}

bool IsParticleComponentType(const std::string& type)
{
	return VansComponentTypeCatalog::HasTrait(type, VansComponentTypeTrait::Particle);
}

bool IsMultiMeshRootComponentType(const std::string& type)
{
	return VansComponentTypeCatalog::HasTrait(type, VansComponentTypeTrait::MultiMeshRoot);
}

bool IsAnimationComponentType(const std::string& type)
{
	return VansComponentTypeCatalog::HasTrait(type, VansComponentTypeTrait::Animation);
}

const VansSerializedValue* FindSerializedObjectField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	return field && field->kind == VansSerializedValue::Kind::Object ? field : nullptr;
}

const VansSerializedValue* FindSerializedArrayField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	return field && field->kind == VansSerializedValue::Kind::Array ? field : nullptr;
}

const VansSerializedValue* FindComponent(const VansSerializedValue& entity, const char* type)
{
	const VansSerializedValue* components = FindSerializedArrayField(entity, "components");
	if (!components)
		return nullptr;

	for (const VansSerializedValue& component : components->arrayItems)
	{
		if (ReadSerializedStringField(component, "type") == type)
			return &component;
	}
	return nullptr;
}

std::optional<std::uint32_t> ReadSerializedUInt32Field(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	if (!field)
		return std::nullopt;

	if (field->kind == VansSerializedValue::Kind::Int && field->intValue >= 0)
		return static_cast<std::uint32_t>(field->intValue);
	if (field->kind == VansSerializedValue::Kind::Float && field->floatValue >= 0.0)
		return static_cast<std::uint32_t>(field->floatValue);
	return std::nullopt;
}

float ReadFloatFieldClamped(
	const VansSerializedValue& object,
	const char* key,
	float fallback,
	float minValue,
	float maxValue)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	if (!field)
		return fallback;
	const double value = ReadSerializedNumber(*field, fallback);
	return std::clamp(static_cast<float>(value), minValue, maxValue);
}

int ReadIntFieldClamped(
	const VansSerializedValue& object,
	const char* key,
	int fallback,
	int minValue,
	int maxValue)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	if (!field)
		return fallback;
	int value = fallback;
	if (field->kind == VansSerializedValue::Kind::Int)
		value = static_cast<int>(field->intValue);
	else if (field->kind == VansSerializedValue::Kind::Float)
		value = static_cast<int>(field->floatValue);
	return std::clamp(value, minValue, maxValue);
}

std::array<float, 3> ReadSerializedFloat3ArrayField(
	const VansSerializedValue& object,
	const char* key,
	const std::array<float, 3>& fallback)
{
	const VansSerializedValue* value = FindObjectField(object, key);
	if (!value || value->kind != VansSerializedValue::Kind::Array || value->arrayItems.size() < 3)
		return fallback;

	return std::array<float, 3>{
		static_cast<float>(ReadSerializedNumber(value->arrayItems[0], fallback[0])),
		static_cast<float>(ReadSerializedNumber(value->arrayItems[1], fallback[1])),
		static_cast<float>(ReadSerializedNumber(value->arrayItems[2], fallback[2]))
	};
}

std::array<float, 2> ReadSerializedFloat2ArrayField(
	const VansSerializedValue& object,
	const char* key,
	const std::array<float, 2>& fallback)
{
	const VansSerializedValue* value = FindObjectField(object, key);
	if (!value || value->kind != VansSerializedValue::Kind::Array || value->arrayItems.size() < 2)
		return fallback;
	return {
		static_cast<float>(ReadSerializedNumber(value->arrayItems[0], fallback[0])),
		static_cast<float>(ReadSerializedNumber(value->arrayItems[1], fallback[1]))
	};
}

std::array<float, 3> ClampFloat3(
	const std::array<float, 3>& value,
	float minValue,
	float maxValue)
{
	return std::array<float, 3>{
		std::clamp(value[0], minValue, maxValue),
		std::clamp(value[1], minValue, maxValue),
		std::clamp(value[2], minValue, maxValue)
	};
}

bool ReadLocalFogMapping2D(
	const VansSerializedValue* value,
	const char* fieldName,
	VansLocalFogTextureMapping2DConfig& mapping)
{
	if (!value)
		return true;
	bool valid = true;
	const std::string projection = ReadSerializedStringField(
		*value, "projection", ToString(mapping.projection));
	if (!TryParseLocalFogTextureProjection(projection, mapping.projection))
	{
		VANS_LOG_ERROR("[LocalVolumetricFog] " << fieldName
			<< ".mapping.projection must be 'localXZ'");
		valid = false;
	}
	mapping.tiling = ReadSerializedFloat2ArrayField(*value, "tiling", mapping.tiling);
	mapping.offset = ReadSerializedFloat2ArrayField(*value, "offset", mapping.offset);
	const std::string addressMode = ReadSerializedStringField(
		*value, "addressMode", ToString(mapping.addressMode));
	if (!TryParseLocalFogTextureAddressMode(addressMode, mapping.addressMode))
	{
		VANS_LOG_ERROR("[LocalVolumetricFog] " << fieldName
			<< ".mapping.addressMode is invalid: " << addressMode);
		valid = false;
	}
	return valid;
}

void ReadLocalFogScalarLayer(
	const VansSerializedValue& componentData,
	const char* fieldName,
	VansLocalFogScalarDensityLayerConfig& layer)
{
	const VansSerializedValue* value = FindSerializedObjectField(componentData, fieldName);
	if (!value)
		return;
	bool valid = true;
	layer.enabled = ReadSerializedBoolField(*value, "enabled", layer.enabled);
	if (const VansSerializedValue* source = FindSerializedObjectField(*value, "source"))
	{
		if (const VansSerializedValue* asset = FindSerializedObjectField(*source, "asset"))
			layer.source.assetGuid = ReadSerializedStringField(*asset, "guid");
		const std::string channels = ReadSerializedStringField(
			*source, "channels", ToString(layer.source.channel));
		if (!TryParseLocalFogScalarTextureChannels(
			channels, layer.source.channel))
		{
			VANS_LOG_ERROR("[LocalVolumetricFog] " << fieldName
				<< ".source.channels must be one of r/g/b/a");
			valid = false;
		}
	}
	valid = ReadLocalFogMapping2D(
		FindSerializedObjectField(*value, "mapping"), fieldName, layer.mapping) && valid;
	const std::array<float, 2> inputRange = ReadSerializedFloat2ArrayField(
		*value, "inputRange", { layer.inputMinimum, layer.inputMaximum });
	layer.inputMinimum = inputRange[0];
	layer.inputMaximum = inputRange[1];
	layer.influence = ReadFloatFieldClamped(
		*value, "influence", layer.influence, 0.0f, 1.0f);
	layer.lodBias = ReadFloatFieldClamped(
		*value, "lodBias", layer.lodBias, -16.0f, 16.0f);
	layer.invert = ReadSerializedBoolField(*value, "invert", layer.invert);
	if (!valid)
		layer.enabled = false;
}

void ReadLocalFogFlow(
	const VansSerializedValue& componentData,
	VansLocalFogFlowConfig& flow)
{
	const VansSerializedValue* value = FindSerializedObjectField(componentData, "flow");
	if (!value)
		return;
	bool valid = true;
	flow.enabled = ReadSerializedBoolField(*value, "enabled", flow.enabled);
	if (const VansSerializedValue* source = FindSerializedObjectField(*value, "source"))
	{
		if (const VansSerializedValue* asset = FindSerializedObjectField(*source, "asset"))
			flow.source.assetGuid = ReadSerializedStringField(*asset, "guid");
		std::string defaultChannels = ToString(flow.source.xChannel);
		defaultChannels += ToString(flow.source.zChannel);
		const std::string channels = ReadSerializedStringField(*source, "channels", defaultChannels);
		VansLocalFogTextureChannel xChannel = flow.source.xChannel;
		VansLocalFogTextureChannel zChannel = flow.source.zChannel;
		if (!TryParseLocalFogVector2TextureChannels(
			channels, xChannel, zChannel))
		{
			VANS_LOG_ERROR("[LocalVolumetricFog] flow.source.channels must contain two distinct r/g/b/a channels");
			valid = false;
		}
		else
		{
			flow.source.xChannel = xChannel;
			flow.source.zChannel = zChannel;
		}
	}
	valid = ReadLocalFogMapping2D(
		FindSerializedObjectField(*value, "mapping"), "flow", flow.mapping) && valid;
	flow.fallbackDirectionLocalXZ = ReadSerializedFloat2ArrayField(
		*value, "fallbackDirectionLocalXZ", flow.fallbackDirectionLocalXZ);
	flow.speedMetersPerSecond = ReadFloatFieldClamped(
		*value, "speedMetersPerSecond", flow.speedMetersPerSecond, 0.0f, 100000.0f);
	flow.loopDistanceMeters = ReadFloatFieldClamped(
		*value, "loopDistanceMeters", flow.loopDistanceMeters, 0.01f, 100000.0f);
	flow.phaseOffset01 = ReadFloatFieldClamped(
		*value, "phaseOffset01", flow.phaseOffset01, -100000.0f, 100000.0f);
	flow.lodBias = ReadFloatFieldClamped(
		*value, "lodBias", flow.lodBias, -16.0f, 16.0f);
	if (!valid)
		flow.enabled = false;
}

VansSceneTransformConfig BuildAuthoringObjectTransform(
	const VansSerializedValue* transformComponent,
	bool yawOnly,
	bool characterController)
{
	VansSceneTransformConfig transform;
	if (!transformComponent || !ReadSerializedBoolField(*transformComponent, "enabled", true))
		return transform;

	const VansSerializedValue* data = FindSerializedObjectField(*transformComponent, "data");
	if (!data)
		return transform;

	transform.position = ReadSerializedFloat3ArrayField(*data, "position", transform.position);
	transform.scale = ReadSerializedFloat3ArrayField(*data, "scale", transform.scale);

	const VansSerializedValue* rotation = FindObjectField(*data, "rotation");
	if (rotation && rotation->kind == VansSerializedValue::Kind::Array && rotation->arrayItems.size() == 4)
	{
		transform.rotation = ProjectEntityRotationDegrees({
			static_cast<float>(ReadSerializedNumber(rotation->arrayItems[0], 0.0)),
			static_cast<float>(ReadSerializedNumber(rotation->arrayItems[1], 0.0)),
			static_cast<float>(ReadSerializedNumber(rotation->arrayItems[2], 0.0)),
			static_cast<float>(ReadSerializedNumber(rotation->arrayItems[3], 1.0)) },
			yawOnly, characterController);
	}

	return transform;
}

std::string ReadObjectReferenceGuid(const VansSerializedValue& reference)
{
	if (reference.kind == VansSerializedValue::Kind::String)
		return reference.stringValue;
	return ReadSerializedStringField(reference, "guid");
}

std::string ResolveMaterialOverride(const VansSerializedValue& data)
{
	const VansSerializedValue* overrides = FindSerializedObjectField(data, "materialOverrides");
	if (!overrides)
		return {};

	auto readGuid = [&](const std::string& key) -> std::string
	{
		const VansSerializedValue* binding = FindObjectField(*overrides, key);
		return binding && binding->kind == VansSerializedValue::Kind::Object
			? ReadSerializedStringField(*binding, "guid")
			: std::string{};
	};

	std::string materialGuid = readGuid("default");
	if (!materialGuid.empty())
		return materialGuid;

	materialGuid = readGuid("0");
	if (!materialGuid.empty())
		return materialGuid;

	if (const VansSerializedValue* submesh = FindSerializedObjectField(data, "submesh"))
	{
		const std::string slotName = ReadSerializedStringField(*submesh, "slotName");
		if (!slotName.empty())
		{
			materialGuid = readGuid(slotName);
			if (!materialGuid.empty())
				return materialGuid;
		}
	}

	if (!overrides->objectFields.empty())
	{
		const VansSerializedValue& binding = overrides->objectFields.front().second;
		if (binding.kind == VansSerializedValue::Kind::Object)
			return ReadSerializedStringField(binding, "guid");
	}
	return {};
}

std::unordered_map<std::string, std::string> DecodeSubmeshMaterialOverrides(const VansSerializedValue& data)
{
	std::unordered_map<std::string, std::string> overrides;
	const VansSerializedValue* overrideValue = FindSerializedObjectField(data, "submeshMaterialOverrides");
	if (!overrideValue)
		return overrides;

	for (const auto& [slot, reference] : overrideValue->objectFields)
	{
		const std::string materialGuid = ReadObjectReferenceGuid(reference);
		if (!materialGuid.empty())
			overrides[slot] = materialGuid;
	}
	return overrides;
}

VansSceneModelMaterialBindings ReadModelMaterialBindings(const VansSerializedValue& data)
{
    return {ResolveMaterialOverride(data), DecodeSubmeshMaterialOverrides(data)};
}

bool TryBuildAuthoringRenderNode(
	const VansSerializedValue& entity,
	const VansSerializedValue* rendererComponent,
	const VansSerializedValue* animationComponent,
	const std::string& entityGuid,
	const std::string& parentEntityGuid,
	VansSceneRenderNodeConfig& outRender,
	bool& outSpecialRenderNode,
	bool& outRenderEnabled)
{
	outRender = {};
	outSpecialRenderNode = false;
	outRenderEnabled = true;

	if (!rendererComponent)
		return false;
	outRenderEnabled = ReadSerializedBoolField(*rendererComponent, "enabled", true);

	const VansSerializedValue* data = FindSerializedObjectField(*rendererComponent, "data");
	if (!data)
		return false;

	const VansSerializedValue* model = FindSerializedObjectField(*data, "model");
	const VansSerializedValue* animationData =
		animationComponent && ReadSerializedBoolField(*animationComponent, "enabled", true)
		? FindSerializedObjectField(*animationComponent, "data")
		: nullptr;

	outRender.entityGuid = entityGuid;
	outRender.parentEntityGuid = parentEntityGuid;
	outRender.name = animationData
		? ReadSerializedStringField(*animationData, "name", ReadSerializedStringField(entity, "name"))
		: ReadSerializedStringField(entity, "name");
	outRender.mesh = model ? ReadSerializedStringField(*model, "guid") : std::string{};
	outRender.materials = ReadModelMaterialBindings(*data);
	outRender.type = ReadSerializedStringField(*data, "renderType", "opaque");
	outRender.rayTracingMode = ReadSerializedStringField(*data, "rayTracingMode", "auto");
	outRender.renderLayer = ReadSerializedStringField(*data, "renderLayer", "Default");
	if (FindSerializedObjectField(*data, "decalSortPriority"))
		outRender.decalSortPriority = ReadIntFieldClamped(*data, "decalSortPriority", 0, -32768, 32767);
	if (const auto* pool = FindSerializedObjectField(*data, "impactPool"))
	{
		VansSceneImpactDecalConfig config;
		config.capacity = ReadSerializedUInt32Field(*pool, "capacity").value_or(0);
		const auto number = [&](const char* name, float fallback) {
			const auto* value = FindObjectField(*pool, name);
			return value ? static_cast<float>(ReadSerializedNumber(*value, fallback)) : fallback;
		};
		config.lifetimeSeconds = number("lifetimeSeconds", config.lifetimeSeconds);
		config.diameter = number("diameter", config.diameter);
		config.depth = number("depth", config.depth);
		config.minimumNormalDot = number("minimumNormalDot", config.minimumNormalDot);
		outRender.impactPool = config;
	}
	outRender.supportShadow = ReadSerializedBoolField(*data, "castShadows", true);
	outRender.shadowCasterMask = ReadSerializedUInt32Field(*data, "shadowCasterMask").value_or(0xffffffffu);

	if (const VansSerializedValue* submesh = FindSerializedObjectField(*data, "submesh"))
	{
		outRender.submesh = ReadSerializedUInt32Field(*submesh, "index").value_or(0u);
		outRender.submeshSlotName = ReadSerializedStringField(*submesh, "slotName");
	}

	const VansSerializedValue* renderRole = FindObjectField(*data, "renderRole");
	outSpecialRenderNode = renderRole && renderRole->kind == VansSerializedValue::Kind::String;
	if (outSpecialRenderNode && !outRenderEnabled)
		return false;
	return true;
}

void CollectAuthoringRuntimeComponentMetadata(
	const VansSerializedValue& entity,
	VansScriptComponentDescriptors& outScriptComponents,
	VansScriptUIComponentDescriptors& outUIComponents,
	std::unordered_map<std::string, std::string>& outComponentGuids)
{
	outScriptComponents.clear();
	outUIComponents.clear();

	const VansSerializedValue* authoringComponents = FindSerializedArrayField(entity, "components");
	if (!authoringComponents)
		return;

	for (const VansSerializedValue& component : authoringComponents->arrayItems)
	{
		const std::string type = ReadSerializedStringField(component, "type");
		if (type == "Transform" || type == "ModelRenderer")
			continue;

		const bool enabled = ReadSerializedBoolField(component, "enabled", true);
		const VansSerializedValue* dataValue = FindObjectField(component, "data");
		const std::string componentGuid = ReadSerializedStringField(component, "id");

		if (type == "Script")
		{
			if (enabled && dataValue)
			{
				VansScriptComponentDescriptor descriptor;
				if (VansScriptComponentReader::TryReadScriptComponent(
					*dataValue,
					componentGuid,
					enabled,
					descriptor))
				{
					outScriptComponents.push_back(std::move(descriptor));
				}
			}
			continue;
		}

		if (type == "UIController")
		{
			if (enabled && dataValue)
			{
				VansScriptUIComponentDescriptor descriptor;
				if (VansScriptUIComponentReader::TryReadUIComponent(
					*dataValue,
					componentGuid,
					enabled,
					descriptor))
				{
					outUIComponents.push_back(std::move(descriptor));
				}
			}
			if (!componentGuid.empty())
				outComponentGuids[CanonicalRuntimeComponentKeyForName("UIController")] = componentGuid;
			continue;
		}

		const std::string runtimeKey = VansComponentTypeCatalog::CanonicalRuntimeKey(type);
		if (!componentGuid.empty())
			outComponentGuids[CanonicalRuntimeComponentKeyForName(runtimeKey)] = componentGuid;
	}
}

bool ReadAuthoringLightComponents(const VansSerializedValue& entity,
	VansSceneLightComponentConfig& config, std::string& outError)
{
	config = {};
	const VansSerializedValue* authoringComponents = FindSerializedArrayField(entity, "components");
	if (!authoringComponents)
		return true;

	for (const VansSerializedValue& component : authoringComponents->arrayItems)
	{
		const std::string type = ReadSerializedStringField(component, "type");
		if (!IsLightComponentType(type))
			continue;

		VansSerializedValue emptyData = VansSerializedValue::Object({});
		const VansSerializedValue* data = FindSerializedObjectField(component, "data");
		const VansSerializedValue& lightData = data ? *data : emptyData;
		if (type == "DirectionalLight")
		{
			VansSceneDirectionalLightComponentConfig directional;
			if (!VansSceneLightComponentReader::ReadDirectionalLight(lightData, directional, outError)) return false;
			config.directionalLight = std::move(directional);
		}
		else if (type == "PointLight")
		{
			config.pointLight = VansSceneLightComponentReader::ReadPointLight(lightData);
			config.pointLight->enabled = ReadSerializedBoolField(component, "enabled", true);
		}
		else if (type == "SpotLight")
		{
			config.spotLight = VansSceneLightComponentReader::ReadSpotLight(lightData);
			config.spotLight->enabled = ReadSerializedBoolField(component, "enabled", true);
		}
		else if (type == "RectLight")
		{
			VansSceneRectLightComponentConfig rect;
			if (!VansSceneLightComponentReader::ReadRectLight(lightData, rect, outError)) return false;
			config.rectLight = std::move(rect);
		}
	}
	return true;
}

std::optional<VansSceneParticleComponentConfig> ReadAuthoringParticleComponent(
	const VansSerializedValue& entity)
{
	const VansSerializedValue* particleComponent = FindComponent(entity, "Particle");
	if (!particleComponent)
		return std::nullopt;

	VansSerializedValue emptyData = VansSerializedValue::Object({});
	const VansSerializedValue* data = FindSerializedObjectField(*particleComponent, "data");
	return VansSceneParticleComponentReader::ReadParticle(data ? *data : emptyData);
}

bool ReadAuthoringCameraMediaComponents(
	const VansSerializedValue& entity,
	VansSceneCameraMediaComponentConfig& outConfig,
	std::string& outError)
{
	VansSceneCameraMediaComponentConfig config;
	const VansSerializedValue* authoringComponents = FindSerializedArrayField(entity, "components");
	if (!authoringComponents)
	{
		outConfig = std::move(config);
		return true;
	}

	for (const VansSerializedValue& component : authoringComponents->arrayItems)
	{
		const std::string type = ReadSerializedStringField(component, "type");
		if (!IsCameraMediaComponentType(type))
			continue;

		VansSerializedValue emptyData = VansSerializedValue::Object({});
		const VansSerializedValue* data = FindSerializedObjectField(component, "data");
		const VansSerializedValue& componentData = data ? *data : emptyData;
		if (type == "Camera")
		{
			config.camera = VansSceneCameraMediaComponentReader::ReadCamera(componentData);
		}
		else if (type == "Audio")
		{
			if (const VansSerializedValue* source = FindObjectField(componentData, "source"))
			{
				std::optional<VansAssetGuid> guid;
				if (!TryReadOptionalAssetGuidReference(*source, guid))
				{
					outError = "Audio.source must be an object containing exactly one guid";
					return false;
				}
			}
			config.audio = VansSceneCameraMediaComponentReader::ReadAudio(
				componentData,
				[](const VansSerializedValue& source) { return AssetGuidFromExactReference(source); });
		}
		else if (type == "Video")
		{
			if (const VansSerializedValue* source = FindObjectField(componentData, "source"))
			{
				std::optional<VansAssetGuid> guid;
				if (!TryReadOptionalAssetGuidReference(*source, guid))
				{
					outError = "Video.source must be an object containing exactly one guid";
					return false;
				}
			}
			config.video = VansSceneCameraMediaComponentReader::ReadVideo(
				componentData,
				[](const VansSerializedValue& source) { return AssetGuidFromExactReference(source); });
		}
	}
	outConfig = std::move(config);
	return true;
}

bool ReadAuthoringAudioReverbZoneComponent(
	const VansSerializedValue& entity,
	std::optional<VansSceneAudioReverbZoneConfig>& outConfig,
	std::string& outError)
{
	outConfig.reset();
	const VansSerializedValue* zoneComponent = FindComponent(entity, "AudioVolume");
	std::string componentType = "AudioVolume";
	if (!zoneComponent)
	{
		zoneComponent = FindComponent(entity, "AudioReverbZone");
		componentType = "AudioReverbZone";
	}
	if (!zoneComponent || !ReadSerializedBoolField(*zoneComponent, "enabled", true))
		return true;

	VansSerializedValue emptyData = VansSerializedValue::Object({});
	const VansSerializedValue* data = FindSerializedObjectField(*zoneComponent, "data");
	const VansSerializedValue& zoneData = data ? *data : emptyData;

	VansSceneAudioReverbZoneConfig config;
	config.componentType = componentType;
	config.shape = VansEngine::AudioReverbZoneShapeToString(
		VansEngine::AudioReverbZoneShapeFromString(
			ReadSerializedStringField(zoneData, "shape", config.shape)));
	config.preset = VansEngine::AudioReverbPresetToString(
		VansEngine::AudioReverbPresetFromString(
			ReadSerializedStringField(zoneData, "preset", config.preset)));
	config.radius = ReadFloatFieldClamped(zoneData, "radius", config.radius, 0.01f, 100000.0f);
	config.halfExtents = ClampFloat3(
		ReadSerializedFloat3ArrayField(zoneData, "halfExtents", config.halfExtents),
		0.01f,
		100000.0f);
	config.fadeDistance = ReadFloatFieldClamped(zoneData, "fadeDistance", config.fadeDistance, 0.0f, 100000.0f);
	config.wetGain = ReadFloatFieldClamped(zoneData, "wetGain", config.wetGain, 0.0f, 1.0f);
	config.priority = ReadIntFieldClamped(zoneData, "priority", config.priority, -1000, 1000);
	config.presetParameters = VansEngine::GetAudioReverbPresetParameters(
		VansEngine::AudioReverbPresetFromString(config.preset));
	const bool inlineOverridePresetParameters = ReadSerializedBoolField(
		zoneData,
		"overridePresetParameters",
		false);
	if (inlineOverridePresetParameters)
	{
		config.overridePresetParameters = true;
		auto readPresetParameter = [&](const char* key, float fallback, float minValue, float maxValue)
		{
			const VansSerializedValue* field = FindObjectField(zoneData, key);
			if (!field)
				return fallback;
			return std::clamp(static_cast<float>(ReadSerializedNumber(*field, fallback)), minValue, maxValue);
		};
		config.presetParameters.density = readPresetParameter("density", config.presetParameters.density, 0.0f, 1.0f);
		config.presetParameters.diffusion = readPresetParameter("diffusion", config.presetParameters.diffusion, 0.0f, 1.0f);
		config.presetParameters.gain = readPresetParameter("gain", config.presetParameters.gain, 0.0f, 1.0f);
		config.presetParameters.gainHF = readPresetParameter("gainHF", config.presetParameters.gainHF, 0.0f, 1.0f);
		config.presetParameters.decayTime = readPresetParameter("decayTime", config.presetParameters.decayTime, 0.1f, 20.0f);
	}
	if (const VansSerializedValue* presetAsset = FindObjectField(zoneData, "presetAsset"))
	{
		std::optional<VansAssetGuid> guid;
		if (!TryReadOptionalAssetGuidReference(*presetAsset, guid))
		{
			outError = componentType + ".presetAsset must be an object containing exactly one guid";
			return false;
		}
		if (guid)
			config.presetAssetGuid = guid->ToString();
	}
	outConfig = std::move(config);
	return true;
}

std::optional<VansSceneLocalVolumetricFogComponentConfig>
ReadAuthoringLocalVolumetricFogComponentValue(const VansSerializedValue& component)
{
	if (ReadSerializedStringField(component, "type") != "LocalVolumetricFog")
		return std::nullopt;

	VansSerializedValue emptyData = VansSerializedValue::Object({});
	const VansSerializedValue* data = FindSerializedObjectField(component, "data");
	const VansSerializedValue& componentData = data ? *data : emptyData;

	VansSceneLocalVolumetricFogComponentConfig config;
	config.enabled = ReadSerializedBoolField(component, "enabled", true);
	config.visibilityDistanceMeters = ReadFloatFieldClamped(
		componentData, "visibilityDistanceMeters",
		config.visibilityDistanceMeters, 0.1f, 100000.0f);
	config.singleScatteringAlbedo = ClampFloat3(
		ReadSerializedFloat3ArrayField(componentData,
			"singleScatteringAlbedo", config.singleScatteringAlbedo),
		0.0f, 1.0f);
	config.anisotropy = ReadFloatFieldClamped(
		componentData, "anisotropy", config.anisotropy, -0.95f, 0.95f);
	config.emissivePerMeter = ClampFloat3(
		ReadSerializedFloat3ArrayField(componentData,
			"emissivePerMeter", config.emissivePerMeter),
		0.0f, 100000.0f);
	config.edgeFadeDistanceMeters = ReadFloatFieldClamped(
		componentData, "edgeFadeDistanceMeters",
		config.edgeFadeDistanceMeters, 0.0f, 100000.0f);
	config.castSmokeShadow = ReadSerializedBoolField(componentData, "castSmokeShadow", false);
	config.noiseScaleMeters = ReadFloatFieldClamped(componentData, "noiseScaleMeters", config.noiseScaleMeters, .01f, 1000.f);
	config.noiseStrength = ReadFloatFieldClamped(componentData, "noiseStrength", config.noiseStrength, 0.f, 1.f);
	config.noiseVelocity = ReadSerializedFloat3ArrayField(componentData, "noiseVelocity", config.noiseVelocity);
	config.rollSpeed = ReadFloatFieldClamped(componentData, "rollSpeed", config.rollSpeed, -20.f, 20.f);
	config.distanceFadeStartMeters = ReadFloatFieldClamped(
		componentData, "distanceFadeStartMeters",
		config.distanceFadeStartMeters, 0.0f, 1000000.0f);
	config.distanceFadeEndMeters = ReadFloatFieldClamped(
		componentData, "distanceFadeEndMeters",
		config.distanceFadeEndMeters,
		config.distanceFadeStartMeters + 0.01f, 1000000.0f);
	config.directLightingScale = ReadFloatFieldClamped(
		componentData, "directLightingScale",
		config.directLightingScale, 0.0f, 1000.0f);
	config.skyLightingScale = ReadFloatFieldClamped(
		componentData, "skyLightingScale",
		config.skyLightingScale, 0.0f, 1000.0f);
	config.receiveCloudShadows = ReadSerializedBoolField(
		componentData, "receiveCloudShadows", config.receiveCloudShadows);
	ReadLocalFogScalarLayer(componentData, "shapeMask", config.shapeMask);
	ReadLocalFogScalarLayer(componentData, "detailNoise", config.detailNoise);
	ReadLocalFogFlow(componentData, config.flow);
	NormalizeLocalVolumetricFogConfig(config);
	if (config.flow.enabled && config.detailNoise.enabled &&
		config.flow.speedMetersPerSecond > 1.0e-6f &&
		config.detailNoise.mapping.addressMode != VansLocalFogTextureAddressMode::Repeat)
	{
		VANS_LOG_ERROR("[LocalVolumetricFog] Flowed detailNoise requires addressMode 'repeat'; Flow is disabled for this component");
		config.flow.enabled = false;
	}
	return config;
}

std::optional<VansSceneLocalVolumetricFogComponentConfig>
ReadAuthoringLocalVolumetricFogComponent(const VansSerializedValue& entity)
{
	const VansSerializedValue* component = FindComponent(entity, "LocalVolumetricFog");
	return component
		? ReadAuthoringLocalVolumetricFogComponentValue(*component)
		: std::nullopt;
}

std::optional<VansSceneMultiMeshRootConfig> ReadAuthoringMultiMeshRootComponent(
	const VansSerializedValue& entity)
{
	const VansSerializedValue* rootComponent = FindComponent(entity, "MultiMeshRoot");
	if (!rootComponent)
		return std::nullopt;

	VansSceneMultiMeshRootConfig config;
	if (const VansSerializedValue* data = FindSerializedObjectField(*rootComponent, "data"))
	{
		if (const VansSerializedValue* model = FindSerializedObjectField(*data, "model"))
			config.modelGuid = ReadSerializedStringField(*model, "guid");
		config.submeshCount = ReadSerializedUInt32Field(*data, "submeshCount").value_or(0);
	}
	return config;
}

std::optional<VansSceneLodGroupComponentConfig> ReadAuthoringLodGroupComponent(
	const VansSerializedValue& entity)
{
	const VansSerializedValue* component = FindComponent(entity, "LODGroup");
	if (!component)
		return std::nullopt;
	VansSceneLodGroupComponentConfig config;
	const VansSerializedValue* data = FindSerializedObjectField(*component, "data");
	if (!data)
		return config;
	config.mode = ReadSerializedStringField(*data, "mode", config.mode);
	config.pixelErrorBudget = ReadFloatFieldClamped(*data, "pixelErrorBudget", 1.0f, 0.01f, 1000.0f);
	config.qualityBias = ReadFloatFieldClamped(*data, "qualityBias", 1.0f, 0.01f, 16.0f);
	config.hysteresis = ReadFloatFieldClamped(*data, "hysteresis", 0.1f, 0.0f, 0.49f);
	if (const VansSerializedValue* levels = FindSerializedArrayField(*data, "levels"))
	{
		for (const VansSerializedValue& levelValue : levels->arrayItems)
		{
			if (levelValue.kind != VansSerializedValue::Kind::Object)
				continue;
			VansSceneLodGroupLevelConfig level;
			level.screenHeight = ReadFloatFieldClamped(levelValue, "screenHeight", 0.0f, 0.0f, 1.0f);
			if (const VansSerializedValue* meshes = FindSerializedArrayField(levelValue, "meshes"))
				for (const VansSerializedValue& mesh : meshes->arrayItems)
					level.modelGuids.push_back(ReadSerializedString(mesh));
			if (const VansSerializedValue* errors = FindSerializedArrayField(levelValue, "errors"))
				for (const VansSerializedValue& error : errors->arrayItems)
					level.errors.push_back(std::max(0.0f, static_cast<float>(ReadSerializedNumber(error, 0.0))));
			config.levels.push_back(std::move(level));
		}
	}
	return config;
}

std::string ReadGameplayAssetReference(const VansSerializedValue& value)
{
	if (value.kind == VansSerializedValue::Kind::String) return value.stringValue;
	if (value.kind != VansSerializedValue::Kind::Object) return {};
	for (const char* key : { "assetGuid", "guid", "assetPath", "path" })
	{
		const std::string reference = ReadSerializedStringField(value, key);
		if (!reference.empty()) return reference;
	}
	if (const VansSerializedValue* asset = FindObjectField(value, "asset"))
		return ReadGameplayAssetReference(*asset);
	return {};
}

std::optional<VansGameplayActionHostSetup> ReadAuthoringActionHostComponent(
	const VansSerializedValue& entity)
{
	const VansSerializedValue* component = FindComponent(entity, "ActionHost");
	if (!component) component = FindComponent(entity, "GameplayActionHost");
	if (!component) return std::nullopt;
	VansGameplayActionHostSetup setup;
	setup.enabled = ReadSerializedBoolField(*component, "enabled", true);
	const VansSerializedValue* data = FindSerializedObjectField(*component, "data");
	if (!data) return setup;
	if (const VansSerializedValue* actionSets = FindSerializedArrayField(*data, "actionSets"))
		for (const VansSerializedValue& item : actionSets->arrayItems)
		{
			const std::string reference = ReadGameplayAssetReference(item);
			if (!reference.empty()) setup.actionSets.push_back(reference);
		}
	if (const VansSerializedValue* grants = FindSerializedArrayField(*data, "grants"))
		for (const VansSerializedValue& item : grants->arrayItems)
		{
			if (item.kind != VansSerializedValue::Kind::Object) continue;
			VansGameplayDirectGrant grant;
			if (const VansSerializedValue* action = FindObjectField(item, "action"))
				grant.action = ReadGameplayAssetReference(*action);
			if (const VansSerializedValue* extensions =
				FindSerializedArrayField(item, "extensions"))
				for (const VansSerializedValue& extension : extensions->arrayItems)
				{
					if (extension.kind != VansSerializedValue::Kind::Object) continue;
					const std::string type = ReadSerializedStringField(extension, "type");
					const VansSerializedValue* inputs = FindObjectField(extension, "inputs");
					if (!type.empty() && inputs &&
						inputs->kind == VansSerializedValue::Kind::Object)
						grant.extensions.push_back({ type, *inputs });
				}
			if (!grant.action.empty()) setup.grants.push_back(std::move(grant));
		}
	if (const VansSerializedValue* initializers = FindSerializedArrayField(*data, "initializers"))
		for (const VansSerializedValue& item : initializers->arrayItems)
		{
			if (item.kind != VansSerializedValue::Kind::Object) continue;
			VansGameplayHostInitializer initializer;
			initializer.type = ReadSerializedStringField(item, "type");
			if (const VansSerializedValue* inputs = FindObjectField(item, "inputs");
				inputs && inputs->kind == VansSerializedValue::Kind::Object)
				initializer.inputs = *inputs;
			if (!initializer.type.empty()) setup.initializers.push_back(std::move(initializer));
		}
	if (const VansSerializedValue* autoActivate = FindSerializedArrayField(*data, "autoActivate"))
		for (const VansSerializedValue& item : autoActivate->arrayItems)
		{
			const std::string reference = ReadGameplayAssetReference(item);
			if (!reference.empty()) setup.autoActivate.push_back(reference);
		}
	return setup;
}

std::optional<VansSceneAIAgentConfig> ReadAuthoringAIAgentComponent(
	const VansSerializedValue& entity)
{
	const VansSerializedValue* component = FindComponent(entity, "AIAgent");
	if (!component) return std::nullopt;
	VansSceneAIAgentConfig config;
	config.enabled = ReadSerializedBoolField(*component, "enabled", true);
	const VansSerializedValue* data = FindSerializedObjectField(*component, "data");
	if (!data) return config;
	if (const VansSerializedValue* asset = FindObjectField(*data, "behavior"))
	{
		const std::string reference = ReadGameplayAssetReference(*asset);
		VansAssetGuid guid;
		if (VansAssetGuid::TryParse(reference, guid))
			config.runtime.behaviorGuid = reference;
	}
	config.runtime.targetTag = ReadSerializedStringField(
		*data, "targetTag", config.runtime.targetTag);
	config.runtime.readyAnimationState = ReadSerializedStringField(
		*data, "readyAnimationState", config.runtime.readyAnimationState);
	config.runtime.movementParameter = ReadSerializedStringField(
		*data, "movementParameter", config.runtime.movementParameter);
	auto readFloat = [&](const char* name, float current)
	{
		const VansSerializedValue* value = FindObjectField(*data, name);
		return value ? static_cast<float>(ReadSerializedNumber(*value, current)) : current;
	};
	config.runtime.idleSpeedThreshold = std::max(0.0f,
		readFloat("idleSpeedThreshold", config.runtime.idleSpeedThreshold));
	config.runtime.runSpeedThreshold = std::max(config.runtime.idleSpeedThreshold,
		readFloat("runSpeedThreshold", config.runtime.runSpeedThreshold));
	if (const VansSerializedValue* value = FindObjectField(*data, "maxMovementState"))
	{
		config.runtime.maxMovementState = std::clamp(
			static_cast<int>(ReadSerializedNumber(*value, config.runtime.maxMovementState)),
			0, 2);
	}
	if (const VansSerializedValue* sight = FindObjectField(*data, "sight"))
	{
		config.runtime.sight.enabled = ReadSerializedBoolField(
			*sight, "enabled", config.runtime.sight.enabled);
		config.runtime.sight.blackboardKey = ReadSerializedStringField(
			*sight, "blackboardKey", config.runtime.sight.blackboardKey);
		if (const VansSerializedValue* value = FindObjectField(*sight, "range"))
			config.runtime.sight.range = std::max(0.0f,
				static_cast<float>(ReadSerializedNumber(*value, config.runtime.sight.range)));
		if (const VansSerializedValue* value = FindObjectField(*sight, "horizontalFovDegrees"))
			config.runtime.sight.horizontalFovDegrees = std::clamp(
				static_cast<float>(ReadSerializedNumber(
					*value, config.runtime.sight.horizontalFovDegrees)), 0.0f, 360.0f);
		if (const VansSerializedValue* value = FindObjectField(*sight, "eyeHeight"))
			config.runtime.sight.eyeHeight = std::max(0.0f,
				static_cast<float>(ReadSerializedNumber(*value, config.runtime.sight.eyeHeight)));
		if (const VansSerializedValue* value = FindObjectField(*sight, "loseTargetGraceSeconds"))
			config.runtime.sight.loseTargetGraceSeconds = std::max(0.0f,
				static_cast<float>(ReadSerializedNumber(
					*value, config.runtime.sight.loseTargetGraceSeconds)));
		config.runtime.sight.occlusionLayer = ReadSerializedStringField(
			*sight, "occlusionLayer", config.runtime.sight.occlusionLayer);
	}
	if (const VansSerializedValue* facing = FindObjectField(*data, "facing"))
	{
		config.runtime.facing.yawOnly = ReadSerializedBoolField(
			*facing, "yawOnly", config.runtime.facing.yawOnly);
	}
	if (const VansSerializedValue* timing = FindObjectField(*data, "timing"))
	{
		if (const VansSerializedValue* value = FindObjectField(*timing, "perceptionInterval"))
			config.runtime.timing.perceptionInterval = static_cast<float>(
				ReadSerializedNumber(*value, config.runtime.timing.perceptionInterval));
		if (const VansSerializedValue* value = FindObjectField(*timing, "decisionInterval"))
			config.runtime.timing.decisionInterval = static_cast<float>(
				ReadSerializedNumber(*value, config.runtime.timing.decisionInterval));
		if (const VansSerializedValue* value = FindObjectField(*timing, "maximumDeltaSeconds"))
			config.runtime.timing.maximumDeltaSeconds = static_cast<float>(
				ReadSerializedNumber(*value, config.runtime.timing.maximumDeltaSeconds));
	}
	return config;
}

bool AppendAuthoringEntityToContentPlan(
	const VansSerializedValue& entity,
	VansSceneContentBuildPlan& plan,
	const VansSceneAssetRecordResolver& resolveAssetRecord,
	std::string& outError)
{
	if (entity.kind != VansSerializedValue::Kind::Object)
		return true;

	const VansSerializedValue* transformComponent = FindComponent(entity, "Transform");
	const VansSerializedValue* rendererComponent = FindComponent(entity, "ModelRenderer");
	const VansSerializedValue* animationComponent = FindComponent(entity, "Animation");
	const std::string entityGuid = ReadSerializedStringField(entity, "id");
	std::optional<VansSceneParentReference> parentReference;
	if (const VansSerializedValue* parent = FindObjectField(entity, "parent");
		parent && parent->kind != VansSerializedValue::Kind::Null)
	{
		VansSceneParentReference parsed;
		std::string error;
		if (!TryReadSceneParentReference(*parent, parsed, error))
		{
			outError = std::move(error);
			return false;
		}
		parentReference = std::move(parsed);
	}
	const std::string parentEntityGuid = parentReference
		? parentReference->entityGuid.ToString() : std::string{};

	VansSceneRenderNodeConfig render;
	bool specialRenderNode = false;
	bool renderEnabled = true;
	const bool hasRender = TryBuildAuthoringRenderNode(
		entity,
		rendererComponent,
		animationComponent,
		entityGuid,
		parentEntityGuid,
		render,
		specialRenderNode,
		renderEnabled);

	if (specialRenderNode)
	{
		if (hasRender)
			plan.renderNodes.push_back(std::move(render));
		return true;
	}

	VansSceneObjectBuildConfig objectConfig;
	objectConfig.entityGuid = entityGuid;
	objectConfig.name = ReadSerializedStringField(entity, "name");
	objectConfig.parent = std::move(parentReference);
	objectConfig.active = ReadSerializedBoolField(entity, "active", true);
	objectConfig.aiAgent = ReadAuthoringAIAgentComponent(entity);
	const bool yawOnly = objectConfig.aiAgent &&
		objectConfig.aiAgent->runtime.facing.yawOnly;
	objectConfig.transform = BuildAuthoringObjectTransform(
		transformComponent, yawOnly, FindComponent(entity, "CharacterController") != nullptr);
	if (transformComponent)
	{
		const std::string transformGuid = ReadSerializedStringField(*transformComponent, "id");
		if (!transformGuid.empty())
			objectConfig.componentGuids[CanonicalRuntimeComponentKeyForName("Transform")] = transformGuid;
	}
	if (hasRender)
	{
		objectConfig.render = std::move(render);
		objectConfig.renderEnabled = renderEnabled;
		const std::string renderGuid = rendererComponent
			? ReadSerializedStringField(*rendererComponent, "id")
			: std::string{};
		if (!renderGuid.empty())
			objectConfig.componentGuids[CanonicalRuntimeComponentKeyForName("render")] = renderGuid;
	}

	VansScriptComponentDescriptors scriptComponents;
	VansScriptUIComponentDescriptors uiComponents;
	CollectAuthoringRuntimeComponentMetadata(
		entity,
		scriptComponents,
		uiComponents,
		objectConfig.componentGuids);
	objectConfig.uiComponents = std::move(uiComponents);
	objectConfig.multiMeshRoot = ReadAuthoringMultiMeshRootComponent(entity);
	objectConfig.lodGroup = ReadAuthoringLodGroupComponent(entity);
	objectConfig.physicsComponents = VansScenePhysicsComponentReader::ReadAuthoringComponents(entity);
    if (const auto* cloth = FindComponent(entity, "Cloth"))
    {
        const auto* data = FindSerializedObjectField(*cloth, "data");
        VansSceneClothConfig config;
        if (!data || !VansReadClothData(*data, config, outError)) return false;
        objectConfig.cloth = std::move(config);
        objectConfig.clothEnabled = ReadSerializedBoolField(*cloth, "enabled", true);
    }
    if (const auto* hair = FindComponent(entity, "HairPhysics"))
    {
        const auto* data = FindSerializedObjectField(*hair, "data");
        VansSceneHairPhysicsConfig config;
        if (!data || !VansReadHairPhysicsData(*data, config, outError)) return false;
        config.enabled = ReadSerializedBoolField(*hair, "enabled", true);
        objectConfig.hairPhysics = std::move(config);
    }
	objectConfig.vehicle = VansSceneVehicleComponentReader::ReadAuthoringComponent(entity);
	if (!ReadAuthoringLightComponents(entity, objectConfig.lightComponents, outError)) return false;
	if (!ReadAuthoringCameraMediaComponents(
		entity, objectConfig.cameraMediaComponents, outError))
		return false;
	if (!ReadAuthoringAudioReverbZoneComponent(
		entity, objectConfig.audioReverbZone, outError))
		return false;
	objectConfig.localVolumetricFog =
		ReadAuthoringLocalVolumetricFogComponent(entity);
	if (const auto* component = FindComponent(entity, "SparseVolume"))
	{
		if (!VansSceneRuntimeProjection::ProjectSparseVolumeComponent(
			*component, objectConfig.sparseVolume.emplace(), outError)) return false;
	}
    if(const auto* component=FindComponent(entity,"PostProcessVolume"))
    {
        const auto* data=FindSerializedObjectField(*component,"data");
        VansScenePostProcessVolumeConfig config;
        if(!data || !VansReadPostProcessVolumeData(*data,config,outError))return false;
        config.enabled=ReadSerializedBoolField(*component,"enabled",true);
        objectConfig.postProcessVolume=std::move(config);
    }
	objectConfig.animation = VansSceneAnimationComponentReader::ReadFromAuthoringEntity(entity);
	objectConfig.particle = ReadAuthoringParticleComponent(entity);
	if (!VansSceneTimelineComponentReader::ReadFromAuthoringEntity(
		entity, objectConfig.timeline, outError))
		return false;
	if (objectConfig.timeline && objectConfig.timeline->valid &&
		!ValidateTimelineAssetReference(objectConfig.timeline->timelineAssetGuid, resolveAssetRecord, outError))
		return false;
	objectConfig.actionHost = ReadAuthoringActionHostComponent(entity);
	if (!VansSceneNavigationComponentReader::ReadEntity(entity, objectConfig, outError)) return false;
	objectConfig.scriptComponents = std::move(scriptComponents);

	plan.objects.objects.push_back(std::move(objectConfig));
	return true;
}

bool AppendAuthoringEntitiesToContentPlan(
	const VansSerializedValue& entities,
	VansSceneContentBuildPlan& plan,
	const VansSceneAssetRecordResolver& resolveAssetRecord,
	std::string& outError)
{
	if (entities.kind != VansSerializedValue::Kind::Array)
	{
		outError = "Runtime Scene entity payload must be an array";
		return false;
	}

	plan.objects.objects.reserve(
		plan.objects.objects.size() + entities.arrayItems.size());
	for (const VansSerializedValue& entity : entities.arrayItems)
	{
		if (!AppendAuthoringEntityToContentPlan(entity, plan, resolveAssetRecord, outError))
		{
			if (outError.empty()) outError = "Invalid Scene entity";
			return false;
		}
	}
	return true;
}
}

bool VansSceneRuntimeProjection::ProjectSparseVolumeComponent(
	const VansSerializedValue& component, VansSceneSparseVolumeConfig& outConfig, std::string& outError)
{
	if (ReadSerializedStringField(component, "type") != "SparseVolume")
	{ outError="Expected SparseVolume"; return false; }
	const auto* data = FindSerializedObjectField(component, "data");
	if (!data) { outError="SparseVolume requires data"; return false; }
	VansSceneSparseVolumeConfig v;
	v.enabled=ReadSerializedBoolField(component,"enabled",true);
	if (const auto* reference=FindObjectField(*data,"source"))
	{
		std::optional<VansAssetGuid> guid;
		if (!TryReadOptionalAssetGuidReference(*reference,guid))
		{ outError="SparseVolume.source requires a single asset guid"; return false; }
		if (guid) v.source=guid->ToString();
	}
	v.nearMedia=ReadSerializedBoolField(*data,"nearMedia",v.nearMedia);
	v.playing=ReadSerializedBoolField(*data,"playing",v.playing);
	v.loop=ReadSerializedBoolField(*data,"loop",v.loop);
	v.castSmokeShadow=ReadSerializedBoolField(*data,"castSmokeShadow",v.castSmokeShadow);
	v.timeSeconds=ReadFloatFieldClamped(*data,"timeSeconds",v.timeSeconds,-1e6f,1e6f);
	v.playbackRate=ReadFloatFieldClamped(*data,"playbackRate",v.playbackRate,-64.f,64.f);
	v.firstFrame=ReadIntFieldClamped(*data,"firstFrame",0,0,16383);
	v.lastFrame=ReadIntFieldClamped(*data,"lastFrame",-1,-1,16383);
	if (v.lastFrame>=0 && v.lastFrame<v.firstFrame)
	{ outError="SparseVolume.lastFrame must be -1 or >= firstFrame"; return false; }
	v.extinctionPerMeter=ReadFloatFieldClamped(*data,"extinctionPerMeter",v.extinctionPerMeter,0.f,1000.f);
	v.albedo=ClampFloat3(ReadSerializedFloat3ArrayField(*data,"albedo",v.albedo),0.f,1.f);
	v.anisotropy=ReadFloatFieldClamped(*data,"anisotropy",v.anisotropy,-.95f,.95f);
	v.emission=ClampFloat3(ReadSerializedFloat3ArrayField(*data,"emission",v.emission),0.f,1000.f);
	v.emissionPower=ReadFloatFieldClamped(*data,"emissionPower",v.emissionPower,.1f,8.f);
	v.stepVoxels=ReadFloatFieldClamped(*data,"stepVoxels",v.stepVoxels,.25f,4.f);
	outConfig=std::move(v);
	return true;
}

bool VansSceneRuntimeProjection::ProjectLocalVolumetricFogComponent(
	const VansSerializedValue& component,
	VansSceneLocalVolumetricFogComponentConfig& outConfig)
{
	const auto projected = ReadAuthoringLocalVolumetricFogComponentValue(component);
	if (!projected)
		return false;
	outConfig = *projected;
	return true;
}

bool VansSceneRuntimeProjection::ProjectAuthoringEntity(
	const VansSerializedValue& entity,
	VansSceneAuthoringEntityProjection& outProjection)
{
	outProjection = {};
	if (entity.kind != VansSerializedValue::Kind::Object)
		return false;
	outProjection.entityGuid = ReadSerializedStringField(entity, "id");
	if (outProjection.entityGuid.empty())
		return false;
	outProjection.name = ReadSerializedStringField(entity, "name");
	outProjection.active = ReadSerializedBoolField(entity, "active", true);

	const VansSerializedValue* components = FindSerializedArrayField(entity, "components");
	if (!components)
		return true;
	const auto aiAgent = ReadAuthoringAIAgentComponent(entity);
	const bool yawOnly = aiAgent && aiAgent->runtime.facing.yawOnly;
	const bool characterController = FindComponent(entity, "CharacterController") != nullptr;
	for (const VansSerializedValue& component : components->arrayItems)
	{
		const std::string type = ReadSerializedStringField(component, "type");
		const bool enabled = ReadSerializedBoolField(component, "enabled", true);
		VansSceneAuthoringComponentProjection state;
		state.guid = ReadSerializedStringField(component, "id");
		state.type = type;
		state.enabled = enabled;
		state.unprojectedData = component;
		EraseSerializedObjectField(state.unprojectedData, "enabled");
		if (type == "LocalVolumetricFog")
			state.localVolumetricFogComponent = component;
		if (type == "SparseVolume")
		{
			state.sparseVolumeComponent = component;
			// A new source needs the scene resource plan. A seek or a lighting edit does not.
			if (auto* residual = FindObjectField(state.unprojectedData, "data"))
				for (const char* key : {"nearMedia", "playing", "loop", "castSmokeShadow", "timeSeconds",
					"playbackRate", "firstFrame", "lastFrame", "extinctionPerMeter", "albedo",
					"anisotropy", "emission", "emissionPower", "stepVoxels"})
					EraseSerializedObjectField(*residual, key);
		}
		if (type=="NavigationSurface" || type=="NavigationSource" || type=="NavigationModifier" || type=="NavigationAgent" || type=="NavigationObstacle" || type=="NavigationLink")
			if(const auto* navigationData=FindSerializedObjectField(component,"data")) state.navigationData=*navigationData;
		if (state.localVolumetricFogComponent || state.navigationData)
			EraseSerializedObjectField(state.unprojectedData, "data");

        if(type=="Cloth")
        {
            const auto* clothData=FindSerializedObjectField(component,"data");
            VansSceneClothConfig decoded;std::string error;
            if(!clothData || !VansReadClothData(*clothData,decoded,error))return false;
            state.clothData=*clothData;
            EraseSerializedObjectField(state.unprojectedData,"data");
        }
		const VansSerializedValue* data = FindSerializedObjectField(component, "data");
		if (type == "Transform" && enabled && data)
		{
			VansSceneAuthoringTransformProjection transform;
			const auto readFloat3 = [](const VansSerializedValue* value)
				-> std::optional<std::array<float, 3>>
			{
				if (!value || value->kind != VansSerializedValue::Kind::Array ||
					value->arrayItems.size() < 3)
					return std::nullopt;
				return std::array<float, 3>{
					static_cast<float>(ReadSerializedNumber(value->arrayItems[0])),
					static_cast<float>(ReadSerializedNumber(value->arrayItems[1])),
					static_cast<float>(ReadSerializedNumber(value->arrayItems[2])) };
			};
			transform.position = readFloat3(FindObjectField(*data, "position"));
			transform.scale = readFloat3(FindObjectField(*data, "scale"));
			if (const VansSerializedValue* rotation = FindObjectField(*data, "rotation"))
			{
				if (rotation->kind == VansSerializedValue::Kind::Array &&
					rotation->arrayItems.size() == 4)
				{
                    std::array<float,4> q{
                        static_cast<float>(ReadSerializedNumber(rotation->arrayItems[0])),
                        static_cast<float>(ReadSerializedNumber(rotation->arrayItems[1])),
                        static_cast<float>(ReadSerializedNumber(rotation->arrayItems[2])),
                        static_cast<float>(ReadSerializedNumber(rotation->arrayItems[3]))};
                    if(yawOnly || characterController)
                    {
                        const auto degrees=ProjectEntityRotationDegrees(q,yawOnly,characterController);
                        const auto native=glm::quat(glm::radians(glm::vec3(degrees[0],degrees[1],degrees[2])));
                        q={native.x,native.y,native.z,native.w};
                    }
                    transform.rotation=q;
				}
				else
                    if(const auto degrees=readFloat3(rotation))
                    {
                        const auto q=glm::quat(glm::radians(glm::vec3((*degrees)[0],(*degrees)[1],(*degrees)[2])));
                        transform.rotation=std::array<float,4>{q.x,q.y,q.z,q.w};
                    }
			}
            if (transform.position || transform.rotation || transform.scale)
				outProjection.transform = std::move(transform);
			if (auto* residual = FindObjectField(state.unprojectedData, "data"))
			{
				EraseSerializedObjectField(*residual, "position");
				EraseSerializedObjectField(*residual, "rotation");
				EraseSerializedObjectField(*residual, "scale");
			}
		}

		if (enabled && IsLightComponentType(type) && data)
		{
			VansSceneAuthoringLightProjection light;
			light.componentType = type;
			light.enabled = true;
			light.hasCookie = FindObjectField(*data, "cookie") != nullptr;
			if (type == "DirectionalLight")
			{
				VansSceneDirectionalLightComponentConfig directional; std::string error;
				if (!VansSceneLightComponentReader::ReadDirectionalLight(*data, directional, error)) return false;
				light.config = std::move(directional);
			}
			else if (type == "PointLight")
				light.config = VansSceneLightComponentReader::ReadPointLight(*data);
			else if (type == "SpotLight")
				light.config = VansSceneLightComponentReader::ReadSpotLight(*data);
			else
			{
				VansSceneRectLightComponentConfig rect; std::string error;
				if (!VansSceneLightComponentReader::ReadRectLight(*data, rect, error)) return false;
				light.config = std::move(rect);
			}
			outProjection.lights.push_back(std::move(light));
			if (auto* residual = FindObjectField(state.unprojectedData, "data"))
			{
				for (const char* field : {"color", "intensity", "cookie"}) EraseSerializedObjectField(*residual, field);
				if (type == "DirectionalLight") EraseSerializedObjectField(*residual, "sceneDirectScale");
				if (type == "PointLight" || type == "SpotLight") EraseSerializedObjectField(*residual, "radius");
				if (type == "SpotLight")
					for (const char* field : {"innercutoff", "outerCutoff"}) EraseSerializedObjectField(*residual, field);
				if (type == "RectLight")
					for (const char* field : {"luminousFluxLumens", "width", "height", "range", "two_sided", "castShadows"})
						EraseSerializedObjectField(*residual, field);
			}
		}

		outProjection.components.push_back(std::move(state));
	}
	return true;
}

VansSceneMaterialConfig VansSceneRuntimeProjection::ProjectMaterial(
	VansAssetGuid guid, const VansMaterialAuthoringAsset& asset,
	const VansAssetObjectRepository& repository)
{
	return ProjectMaterialAsset(guid, asset, repository);
}

bool VansSceneRuntimeProjection::ProjectModelRenderer(const VansSerializedValue& sceneRoot,
    const std::string& entityGuid, VansSceneRenderNodeConfig& outRender)
{
    outRender = {};
    const auto* entities = FindObjectField(sceneRoot, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array || entityGuid.empty())
        return false;
    const auto entity = std::find_if(entities->arrayItems.begin(), entities->arrayItems.end(),
        [&](const auto& value) { return ReadSerializedStringField(value, "id") == entityGuid; });
    if (entity == entities->arrayItems.end())
        return false;
    bool special = false;
    bool enabled = true;
    return TryBuildAuthoringRenderNode(*entity, FindComponent(*entity, "ModelRenderer"),
        FindComponent(*entity, "Animation"), entityGuid, {}, outRender, special, enabled) && !special;
}

std::vector<VansSceneRenderNodeConfig> VansSceneRuntimeProjection::ProjectModelRenderers(const VansSerializedValue& sceneRoot)
{
    std::vector<VansSceneRenderNodeConfig> renderers;
    if (const auto* entities = FindSerializedArrayField(sceneRoot, "entities"))
    {
        for (const auto& entity : entities->arrayItems)
        {
            VansSceneRenderNodeConfig render;
            bool special = false;
            bool enabled = true;
            if (TryBuildAuthoringRenderNode(entity, FindComponent(entity, "ModelRenderer"),
                    FindComponent(entity, "Animation"), ReadSerializedStringField(entity, "id"), {},
                    render, special, enabled))
                renderers.push_back(std::move(render));
        }
    }
    return renderers;
}

bool VansSceneRuntimeProjection::ProjectAuthoringEntityFromSceneRoot(
	const VansSerializedValue& sceneRoot,
	const std::string& entityGuid,
	VansSceneAuthoringEntityProjection& outProjection)
{
	outProjection = {};
	if (entityGuid.empty())
		return false;
	const VansSerializedValue* entities = FindSerializedArrayField(sceneRoot, "entities");
	if (!entities)
		return false;
	for (const VansSerializedValue& entity : entities->arrayItems)
		if (ReadSerializedStringField(entity, "id") == entityGuid)
			return ProjectAuthoringEntity(entity, outProjection);
	return false;
}

bool VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(
	const VansSerializedValue& entities,
	const VansSceneAssetRecordResolver& resolveAssetRecord,
	VansSceneContentBuildPlan& outPlan,
	std::string& outError)
{
	outPlan = {};
	outError.clear();
	if (!resolveAssetRecord)
	{
		outError = "Runtime Scene projection requires an asset record resolver";
		return false;
	}
	const SceneDiagnostics diagnostics = VansSceneSchema::ValidateEntityComponents(entities);
	const auto diagnostic = std::find_if(
		diagnostics.begin(), diagnostics.end(), [](const SceneDiagnostic& value)
		{
			return value.severity == SceneDiagnosticSeverity::Error;
		});
	if (diagnostic != diagnostics.end())
	{
		outError = diagnostic->message;
		return false;
	}
	if (!AppendAuthoringEntitiesToContentPlan(
		entities, outPlan, resolveAssetRecord, outError))
	{
		outPlan = {};
		return false;
	}
	outPlan.valid = true;
	return true;
}

bool VansSceneRuntimeProjection::BuildRuntimeSceneContentPlan(
	const VansValidatedSceneSnapshot& document,
	const VansSceneProjectContext& project,
	VansSceneContentBuildPlan& outPlan,
	std::string& outError,
	const std::vector<std::string>& materialGuids)
{
	outPlan = {};
	outError.clear();
	if (!project.findAssetRecord || !document.IsCurrentFor(project))
	{
		outError = "Runtime Scene projection requires a validated document for the current project";
		return false;
	}

	const auto& sceneRoot = document.Root();
	const VansSerializedValue* entities = FindSerializedArrayField(sceneRoot, "entities");

	const VansSerializedValue* settings = FindSerializedObjectField(sceneRoot, "settings");
	if (!settings)
	{
		outError = "Scene document is missing /settings";
		return false;
	}
	if (!VansSceneRenderSettingsConfigReader::Read(*settings, outPlan.renderSettings, outError))
	{
		outPlan = {};
		return false;
	}
	if (!VansSceneReflectionProbeConfigReader::Read(sceneRoot, outPlan.reflectionProbes, outError))
	{
		outPlan = {};
		return false;
	}
	if (!ReadSceneCrowdConfig(*settings, outPlan.crowd, outError))
		return false;

	const auto& repository = project.repository;
	for (const auto& guidText : materialGuids)
	{
		VansAssetGuid guid;
		const auto asset = VansAssetGuid::TryParse(guidText, guid)
			? repository.ResolveLatest<VansMaterialAuthoringAsset>(guid) : nullptr;
		if (!asset)
		{
			outError = "Required scene material is not loaded: " + guidText;
			return false;
		}
		outPlan.materials.push_back(ProjectMaterial(guid, *asset, repository));
	}

	if (!AppendAuthoringEntitiesToContentPlan(
		*entities, outPlan, project.findAssetRecord, outError))
	{
		outPlan = {};
		return false;
	}

	if (settings)
	{
		if (const VansSerializedValue* terrain = FindSerializedObjectField(*settings, "terrain"))
		{
			VansSceneTerrainNodeConfig resolvedTerrain =
				VansSceneEnvironmentNodeConfigReader::ReadTerrain(*terrain);
			VansAssetGuid terrainGuid;
			if (!resolvedTerrain.valid ||
				!VansAssetGuid::TryParse(resolvedTerrain.assetGuid, terrainGuid))
			{
				outError = "Scene terrain must reference a valid ProjectAsset terrain GUID";
				outPlan = {};
				return false;
			}
			resolvedTerrain.asset = repository.ResolveLatest<VansTerrainAsset>(terrainGuid);
			if (!resolvedTerrain.asset || !resolvedTerrain.asset->HasPixelData())
			{
				outError = "Scene terrain asset is not loaded in the object repository: " +
					resolvedTerrain.assetGuid;
				outPlan = {};
				return false;
			}
			outPlan.terrain = std::move(resolvedTerrain);
		}
		if (const VansSerializedValue* vegetation = FindSerializedObjectField(*settings, "vegetation"))
		{
			VansAssetGuid vegetationGuid;
			const std::string guidText =
				VansVegetationConfigCodec::ReadReferenceGuid(*vegetation);
			if (!VansAssetGuid::TryParse(guidText, vegetationGuid))
			{
				outError = "Scene vegetation reference must contain a valid asset GUID";
				outPlan = {};
				return false;
			}
			const std::shared_ptr<const VansVegetationConfigAsset> asset =
				repository.ResolveLatest<VansVegetationConfigAsset>(vegetationGuid);
			VansPcgRecipeAsset resolvedVegetation;
			if (!asset || !VansVegetationConfigCodec::ResolveReference(
				*vegetation, *asset, resolvedVegetation, outError))
			{
				if (outError.empty())
					outError = "Scene vegetation asset is not loaded in the object repository: " + guidText;
				outPlan = {};
				return false;
			}
			outPlan.vegetation = std::move(resolvedVegetation);
		}
		if (const VansSerializedValue* splines = FindSerializedObjectField(*settings, "pcgSplines"))
		{
			SerializedObjectReferenceValue reference;
			if (!TryReadSerializedObjectReference(*splines, reference) || reference.domain != "ProjectAsset" ||
				reference.assetType != "pcgSpline" || !VansAssetGuid::TryParse(reference.guid, outPlan.splineAssetGuid))
			{
				outError = "Scene pcgSplines must reference a pcgSpline asset."; outPlan = {}; return false;
			}
			outPlan.splines = repository.ResolveLatest<VansPcgSplineAsset>(outPlan.splineAssetGuid);
			if (!outPlan.splines || !outPlan.terrain || outPlan.splines->terrain.ToString() != outPlan.terrain->assetGuid)
			{
				outError = "Scene splines must bind the scene's terrain asset."; outPlan = {}; return false;
			}
		}
		if (const VansSerializedValue* water = FindSerializedObjectField(*settings, "water"))
			outPlan.water = VansSceneEnvironmentNodeConfigReader::ReadWater(*water);
	}

	outPlan.valid = true;
	return true;
}

}
