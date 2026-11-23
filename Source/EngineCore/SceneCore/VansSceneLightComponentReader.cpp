#include "VansSceneLightComponentReader.h"

#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <cstddef>
#include <cmath>

namespace Vans
{
namespace
{
const VansSerializedValue* ReadObjectField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	return field && field->kind == VansSerializedValue::Kind::Object ? field : nullptr;
}

std::optional<std::array<float, 3>> ReadOptionalColorField(const VansSerializedValue& object)
{
	const VansSerializedValue* found = FindObjectField(object, "color");
	if (!found || found->kind != VansSerializedValue::Kind::Array || found->arrayItems.size() < 3)
		return std::nullopt;

	for (std::size_t index = 0; index < 3; ++index)
	{
		const VansSerializedValue& item = found->arrayItems[index];
		if (item.kind != VansSerializedValue::Kind::Float && item.kind != VansSerializedValue::Kind::Int)
			return std::nullopt;
	}

	return std::array<float, 3>{
		static_cast<float>(ReadSerializedNumber(found->arrayItems[0])),
		static_cast<float>(ReadSerializedNumber(found->arrayItems[1])),
		static_cast<float>(ReadSerializedNumber(found->arrayItems[2]))
	};
}

std::optional<float> ReadOptionalFloatField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	if (!found)
		return std::nullopt;
	if (found->kind == VansSerializedValue::Kind::Float || found->kind == VansSerializedValue::Kind::Int)
		return static_cast<float>(ReadSerializedNumber(*found));
	return std::nullopt;
}

std::optional<int> ReadOptionalIntField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	if (!found || found->kind != VansSerializedValue::Kind::Int)
		return std::nullopt;
	return static_cast<int>(found->intValue);
}

std::optional<uint32_t> ReadOptionalUIntField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	if (!found || found->kind != VansSerializedValue::Kind::Int || found->intValue < 0)
		return std::nullopt;
	return static_cast<uint32_t>(found->intValue);
}

std::optional<bool> ReadOptionalBoolField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	return found && found->kind == VansSerializedValue::Kind::Bool
		? std::optional<bool>(found->boolValue)
		: std::nullopt;
}

std::optional<std::string> ReadOptionalStringField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	return found && found->kind == VansSerializedValue::Kind::String
		? std::optional<std::string>(found->stringValue)
		: std::nullopt;
}

std::optional<std::string> ReadOptionalResolutionField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	if (!found)
		return std::nullopt;
	if (found->kind == VansSerializedValue::Kind::String)
		return found->stringValue;
	if (found->kind == VansSerializedValue::Kind::Int)
		return std::to_string(found->intValue);
	return std::nullopt;
}

VansSceneLightShadowConfig DecodeShadowConfig(const VansSerializedValue& lightNode)
{
	VansSceneLightShadowConfig config;
	config.castShadows = ReadOptionalBoolField(lightNode, "castShadows");
	config.policy = ReadOptionalStringField(lightNode, "shadowPolicy");
	config.priority = ReadOptionalIntField(lightNode, "shadowPriority");
	config.resolution = ReadOptionalResolutionField(lightNode, "shadowResolution");
	config.updateMode = ReadOptionalStringField(lightNode, "shadowUpdateMode");
	config.fallback = ReadOptionalStringField(lightNode, "shadowFallback");
	config.maxShadowDistance = ReadOptionalFloatField(lightNode, "shadowMaxDistance");
	config.nearPlaneOverride = ReadOptionalFloatField(lightNode, "shadowNearPlane");
	config.depthBiasTexels = ReadOptionalFloatField(lightNode, "shadowDepthBiasTexels");
	config.normalBiasTexels = ReadOptionalFloatField(lightNode, "shadowNormalBiasTexels");
	config.sourceRadius = ReadOptionalFloatField(lightNode, "shadowSourceRadius");
	config.affectsVolumetricFog = ReadOptionalBoolField(lightNode, "shadowAffectsFog");
	config.affectsGI = ReadOptionalBoolField(lightNode, "shadowAffectsGI");
	config.shadowCasterMask = ReadOptionalUIntField(lightNode, "shadowCasterMask");
	return config;
}
}

VansSceneLightCookieConfig DecodeCookieConfig(const VansSerializedValue& lightNode)
{
    VansSceneLightCookieConfig c;
    const auto* node = ReadObjectField(lightNode, "cookie");
    if (!node) return c;
    c.enabled = ReadOptionalBoolField(*node, "enabled").value_or(false);
    if (const auto* texture = ReadObjectField(*node, "texture"))
        c.textureGuid = ReadOptionalStringField(*texture, "guid").value_or("");
    c.strength = ReadOptionalFloatField(*node, "strength").value_or(1.0f);
    c.sizeX = ReadOptionalFloatField(*node, "sizeX").value_or(10.0f);
    c.sizeY = ReadOptionalFloatField(*node, "sizeY").value_or(10.0f);
    c.scaleX = ReadOptionalFloatField(*node, "scaleX").value_or(1.0f);
    c.scaleY = ReadOptionalFloatField(*node, "scaleY").value_or(1.0f);
    c.offsetX = ReadOptionalFloatField(*node, "offsetX").value_or(0.0f);
    c.offsetY = ReadOptionalFloatField(*node, "offsetY").value_or(0.0f);
    c.rotationDegrees = ReadOptionalFloatField(*node, "rotationDegrees").value_or(0.0f);
    c.repeat = ReadOptionalBoolField(*node, "repeat").value_or(false);
    c.useAlpha = ReadOptionalBoolField(*node, "useAlpha").value_or(false);
    return c;
}

bool VansSceneLightComponentReader::ReadDirectionalLight(
	const VansSerializedValue& lightNode, VansSceneDirectionalLightComponentConfig& outConfig,
	std::string& outError)
{
	if (lightNode.kind != VansSerializedValue::Kind::Object)
	{ outError = "DirectionalLight.data must be an object"; return false; }
	VansSceneDirectionalLightComponentConfig config;
	const auto* scale = FindObjectField(lightNode, "sceneDirectScale");
	if (!scale || (scale->kind != VansSerializedValue::Kind::Float && scale->kind != VansSerializedValue::Kind::Int) ||
		!TryNormalizeSceneDirectScale(ReadSerializedNumber(*scale), config.sceneDirectScale))
	{ outError = "DirectionalLight.sceneDirectScale is required and must be finite within [0, 1]"; return false; }
	config.cookie = DecodeCookieConfig(lightNode);
	config.color = ReadOptionalColorField(lightNode);
	config.intensity = ReadOptionalFloatField(lightNode, "intensity");
	outConfig = std::move(config);
	return true;
}

VansScenePointLightComponentConfig VansSceneLightComponentReader::ReadPointLight(
	const VansSerializedValue& lightNode)
{
	VansScenePointLightComponentConfig config;
	config.cookie = DecodeCookieConfig(lightNode);
	config.color = ReadOptionalColorField(lightNode);
	config.intensity = ReadOptionalFloatField(lightNode, "intensity");
	config.radius = ReadOptionalFloatField(lightNode, "radius");
	config.iesProfileGuid = ReadOptionalStringField(lightNode, "ies_profile_guid");
	config.shadow = DecodeShadowConfig(lightNode);
	return config;
}

VansSceneSpotLightComponentConfig VansSceneLightComponentReader::ReadSpotLight(
	const VansSerializedValue& lightNode)
{
	VansSceneSpotLightComponentConfig config;
	config.cookie = DecodeCookieConfig(lightNode);
	config.color = ReadOptionalColorField(lightNode);
	config.intensity = ReadOptionalFloatField(lightNode, "intensity");
	config.radius = ReadOptionalFloatField(lightNode, "radius");
	config.innerCutoffDegrees = ReadOptionalFloatField(lightNode, "innercutoff");
	config.outerCutoffDegrees = ReadOptionalFloatField(lightNode, "outerCutoff");
	config.iesProfileGuid = ReadOptionalStringField(lightNode, "ies_profile_guid");
	config.iesIntensityScale = ReadOptionalFloatField(lightNode, "ies_intensity_scale");
	config.shadow = DecodeShadowConfig(lightNode);
	return config;
}

bool VansSceneLightComponentReader::ReadRectLight(
    const VansSerializedValue& lightNode,
    VansSceneRectLightComponentConfig& outConfig, std::string& outError)
{
    if (lightNode.kind != VansSerializedValue::Kind::Object)
    { outError = "RectLight.data must be an object"; return false; }
    for (const char* removed : {"intensity", "attenuation_exp"})
        if (FindObjectField(lightNode, removed))
        { outError = std::string("RectLight.") + removed + " is removed; use luminousFluxLumens and the shared range window"; return false; }
    VansSceneRectLightComponentConfig config;
    config.cookie = DecodeCookieConfig(lightNode);
    config.color = ReadOptionalColorField(lightNode);
    if (FindObjectField(lightNode,"color") && !config.color)
    { outError="RectLight.color must contain three finite nonnegative numbers"; return false; }
    if (config.color) for (float channel : *config.color)
        if (!std::isfinite(channel) || channel < 0.0f)
        { outError="RectLight.color must contain finite nonnegative numbers"; return false; }
    for (const char* field : {"luminousFluxLumens", "width", "height", "range", "texture_lod_bias"})
    {
        const auto number=ReadOptionalFloatField(lightNode,field);
        if (FindObjectField(lightNode,field) && (!number || !std::isfinite(*number)))
        { outError=std::string("RectLight.")+field+" must be finite"; return false; }
        if (number && ((std::string(field)=="luminousFluxLumens" && *number<0.0f) ||
            ((std::string(field)=="width" || std::string(field)=="height" || std::string(field)=="range") && *number<=0.0f)))
        { outError=std::string("RectLight.")+field+" is outside the physical range"; return false; }
    }
    config.luminousFluxLumens = ReadOptionalFloatField(lightNode, "luminousFluxLumens");
    config.width = ReadOptionalFloatField(lightNode, "width");
    config.height = ReadOptionalFloatField(lightNode, "height");
    config.range = ReadOptionalFloatField(lightNode, "range");
    config.twoSided = ReadOptionalBoolField(lightNode, "two_sided");
    config.textureLodBias = ReadOptionalFloatField(lightNode, "texture_lod_bias");
    config.emissiveTextureGuid = ReadOptionalStringField(lightNode, "emissive_texture_guid");
    config.shadow = DecodeShadowConfig(lightNode);
    outConfig=std::move(config);
    return true;
}

}
