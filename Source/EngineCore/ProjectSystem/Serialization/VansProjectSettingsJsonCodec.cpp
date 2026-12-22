#include "VansProjectSettingsJsonCodec.h"
#include "../../RenderCore/UpscalingCore/VansUpscaleResolutionPolicy.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <climits>
#include <string>
#include <unordered_set>

namespace VansGraphics
{
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansRenderOutputConfig, width, height)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansCommandRecordingConfig,
	parallelEnabled, framesInFlight, asyncComputeEnabled)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansSceneFeatures, terrain, vegetation, pcg, water, hair, decals,
	clouds, weather, punctualShadows, occlusion, temporalUpscaling, ssgi, ssr, physicalSky)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansLightingFeatures,
	skin, cloth, subsurface, foliageTransmission, rectLight, localReflectionProbe)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansRenderStartupResources,
	cascadeResolution, punctualAtlasResolution, worldShadowResolution, textureStreamingBudgetMiB, textureMipBias, uploadStagingMiB,
	maxSceneHeight, heapBlockMiB, minimumSwapchainImages, rayTracing, lightingFeatures, depthOfField, debugPreviews, automaticMipBias, features)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(VansAtmosphereQualityConfig,
	transmittanceWidth, transmittanceHeight, multiScatteringWidth,
	multiScatteringHeight, skyViewWidth, skyViewHeight,
	farAerialTileSize, farAerialSlices, farAerialMaxDistanceMeters,
	transmittanceSamples, multiScatteringSamples, skyViewSamples,
	farAerialSamplesPerSlice)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(VansNearMediaQualityConfig,
	tileSize, slices, nearDistanceMeters,
	farDistanceMeters, sliceDistributionPower, temporalReprojection,
	historyWeight, lightTransmittanceSamples, lightTransmittanceMaxDistanceMeters)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(VansCloudShadowQualityConfig,
	clipmapCount, resolution, nearCoverageMeters,
	farCoverageMeters, rayMarchSamples, clipmapCrossFadeFraction)
}

namespace Vans
{
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansProjectMainCameraHiZCullSettings,
	enabled, enableOpaque, enableHair, enableTransparent, enableDecal, enableForwardOpaquePreAtmosphere,
	depthBiasMeters, cameraMotionDisableDistance, cameraMotionDisableAngleRadians,
	forceVisibleFramesAfterChange, refreshCulledEveryNFrames, maxScreenCoverageForCull)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(VansCameraLensLimits,
	minimumFieldOfView, maximumFieldOfView, minimumNearClip, minimumClipSeparation)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VansUserSettings,
	mode, width, height, refresh, upscaler, quality, outputWidth, outputHeight, present, fps, backgroundFps)

bool VansProjectSettingsJsonCodec::DecodeUserSettings(const std::string& bytes, VansUserSettings& requests, std::string& error)
{
	using Json = nlohmann::json;
	static const Json fields = VansUserSettings{};
	std::size_t keys = 0;
	const auto root = Json::parse(bytes, [&](int, Json::parse_event_t event, Json&) {
		if (event == Json::parse_event_t::key) ++keys;
		return true;
	}, false);
	if (!root.is_object() || keys != root.size() || bytes.find('\0') != std::string::npos)
	{
		error = "Malformed or duplicate settings";
		return false;
	}
	for (const auto& [key, value] : root.items())
	{
		const auto field = fields.find(key);
		if (field != fields.end() && (field->is_string()
			? value.is_string() && !value.get_ref<const std::string&>().empty() &&
				value.get_ref<const std::string&>().find('\0') == std::string::npos
			: value.is_number_unsigned() && value <= INT_MAX))
			continue;
		error = "Invalid preference: " + key;
		return false;
	}
	root.get_to(requests);
	return true;
}

nlohmann::json VansProjectSettingsJsonCodec::EncodeUserSettings(const VansUserSettings& requests)
{
	static const nlohmann::json defaults = VansUserSettings{};
	nlohmann::json root = requests;
	for (const auto& [key, value] : defaults.items())
		if (root.at(key) == value) root.erase(key);
	return root;
}

bool VansProjectSettingsJsonCodec::DecodeRenderSettings(
	const nlohmann::json& root,
	VansProjectRenderSettingsData& settings,
	std::vector<std::string>& warnings,
	std::string& error)
{
	warnings.clear();
	error.clear();
	try
	{
		if (!root.is_object())
		{
			error = "Render settings root must be an object";
			return false;
		}
		const std::uint32_t schemaVersion = root.at("schemaVersion").get<std::uint32_t>();
		if (schemaVersion != 2u)
		{
			error = "Unsupported render settings schemaVersion=" +
				std::to_string(schemaVersion) + "; expected 2";
			return false;
		}
		if (!root.contains("upscaler") || !root["upscaler"].is_object())
		{
			error = "Missing required object: upscaler";
			return false;
		}
		settings.projectRenderPasses.clear();
		const auto streaming = ParseTextureStreamingMode(root.value("textureStreaming", std::string("Disabled")));
		if (!streaming)
		{
			error = "textureStreaming must be Disabled, ExplicitNodes, or SupportedDomains";
			return false;
		}
		settings.textureStreaming = *streaming;
		if (root.contains("projectRenderPasses"))
		{
			const auto& passes = root.at("projectRenderPasses");
			if (!passes.is_array() || passes.size() > 64)
			{
				error = "projectRenderPasses must be an array of at most 64 GUID references";
				return false;
			}
			for (const auto& reference : passes)
			{
				VansAssetGuid guid;
				if (!reference.is_object() || reference.size() != 1 || !reference.contains("guid") ||
					!reference.at("guid").is_string() || !VansAssetGuid::TryParse(reference.at("guid").get<std::string>(), guid) ||
					std::find(settings.projectRenderPasses.begin(), settings.projectRenderPasses.end(), guid) != settings.projectRenderPasses.end())
				{
					error = "projectRenderPasses contains an invalid or duplicate GUID reference";
					return false;
				}
				settings.projectRenderPasses.push_back(guid);
			}
		}
		const nlohmann::json& upscaler = root["upscaler"];
		const std::string backendValue = upscaler.at("backend").get<std::string>();
		const std::string qualityValue = upscaler.at("quality").get<std::string>();
		if (!ParseUpscalerBackend(backendValue, settings.upscalerSettings.backend))
		{
			error = "Invalid upscaler.backend '" + backendValue +
				"'; expected Off, FSR, or DLSS";
			return false;
		}
		if (!ParseUpscaleQuality(qualityValue, settings.upscalerSettings.quality))
		{
			error = "Invalid upscaler.quality '" + qualityValue +
				"'; expected NativeAA, Quality, Balanced, Performance, or UltraPerformance";
			return false;
		}
		settings.upscalerSettings.fsrSharpness =
			upscaler.at("fsrSharpness").get<float>();
		settings.upscalerSettings.fsrDebugView =
			upscaler.at("fsrDebugView").get<bool>();
		if (!VansGraphics::VansUpscaleResolutionPolicy::ValidateConfig(
			settings.upscalerSettings, error))
			return false;

		settings.transparencySettings = {};
		if (root.contains("transparency"))
		{
			const auto& transparency = root.at("transparency");
			if (!transparency.is_object() || !transparency.contains("enabled") || !transparency.at("enabled").is_boolean())
			{
				error = "transparency requires a boolean enabled field";
				return false;
			}
			settings.transparencySettings.enabled = transparency.at("enabled").get<bool>();
			for (const auto& field : transparency.items())
				if (field.key() != "enabled" && field.key() != "captureBudgetMiB")
				{
					error = "Unknown transparency field: " + field.key();
					return false;
				}
			if (transparency.contains("captureBudgetMiB"))
			{
				const auto& budget = transparency.at("captureBudgetMiB");
				if ((!budget.is_number_unsigned() && !budget.is_number_integer()) ||
					budget.get<std::uint64_t>() == 0u || budget.get<std::uint64_t>() > UINT32_MAX)
				{
					error = "transparency.captureBudgetMiB must be a positive 32-bit integer";
					return false;
				}
				settings.transparencySettings.captureBudgetMiB = budget.get<std::uint32_t>();
			}
		}
		if (root.contains("outputResolution"))
		{
			if (!root["outputResolution"].is_object())
			{
				error = "outputResolution must be an object";
				return false;
			}
			root.at("outputResolution").get_to(settings.renderOutputSettings);
			if (!VansGraphics::VansUpscaleResolutionPolicy::ValidateOutputExtent(
				{ settings.renderOutputSettings.width, settings.renderOutputSettings.height },
				true, 0u, error))
				return false;
		}

		if (root.contains("commandRecording") && root["commandRecording"].is_object())
		{
			const nlohmann::json& commandRecording = root["commandRecording"];
			if (commandRecording.contains("frameContextRingEnabled"))
			{
				error = "commandRecording.frameContextRingEnabled is obsolete; use framesInFlight";
				return false;
			}
			commandRecording.get_to(settings.commandRecordingSettings);
			if (!VansGraphics::VansCommandRecordingConfig::ValidFramesInFlight(
				settings.commandRecordingSettings.framesInFlight))
			{
				error = "commandRecording.framesInFlight must be 1 or 2";
				return false;
			}
		}

		if (!root.contains("atmosphereQuality") || !root["atmosphereQuality"].is_object() ||
			!root.contains("nearMediaQuality") || !root["nearMediaQuality"].is_object() ||
			!root.contains("cloudShadowQuality") || !root["cloudShadowQuality"].is_object())
		{
			error = "Render settings require atmosphereQuality, nearMediaQuality, and cloudShadowQuality objects";
			return false;
		}
		auto& atmosphereSettings = settings.atmosphereQualitySettings;
		root.at("atmosphereQuality").get_to(atmosphereSettings);
		if (atmosphereSettings.transmittanceWidth == 0 || atmosphereSettings.transmittanceHeight == 0 ||
			atmosphereSettings.multiScatteringWidth == 0 || atmosphereSettings.multiScatteringHeight == 0 ||
			atmosphereSettings.skyViewWidth == 0 || atmosphereSettings.skyViewHeight == 0 ||
			atmosphereSettings.farAerialTileSize == 0 || atmosphereSettings.farAerialSlices == 0 ||
			!std::isfinite(atmosphereSettings.farAerialMaxDistanceMeters) ||
			atmosphereSettings.farAerialMaxDistanceMeters <= 0.0f ||
			atmosphereSettings.transmittanceSamples == 0 || atmosphereSettings.multiScatteringSamples == 0 ||
			atmosphereSettings.skyViewSamples == 0 || atmosphereSettings.farAerialSamplesPerSlice == 0)
		{
			error = "atmosphereQuality dimensions, distances, and sample counts must be positive";
			return false;
		}

		settings.startupResources = root.value("startupResources", VansGraphics::VansRenderStartupResources{});
		settings.startupResources.features.capture = settings.transparencySettings.enabled;
#ifdef FOREST_SHIPPING
		settings.startupResources.debugPreviews = settings.upscalerSettings.fsrDebugView = false;
#endif
		if (!settings.startupResources.Valid())
		{
			error = "startupResources requires power-of-two shadow sizes (256..8192), textureMipBias 0..8, upload staging 32..1024 MiB and a streaming budget of 0 or 8..65536 MiB";
			return false;
		}
		auto& nearMediaSettings = settings.nearMediaQualitySettings;
		root.at("nearMediaQuality").get_to(nearMediaSettings);
		if (nearMediaSettings.tileSize == 0 || nearMediaSettings.slices == 0 ||
			!std::isfinite(nearMediaSettings.nearDistanceMeters) || nearMediaSettings.nearDistanceMeters < 0.0f ||
			!std::isfinite(nearMediaSettings.farDistanceMeters) ||
			nearMediaSettings.farDistanceMeters <= nearMediaSettings.nearDistanceMeters ||
			!std::isfinite(nearMediaSettings.sliceDistributionPower) || nearMediaSettings.sliceDistributionPower <= 0.0f ||
			!std::isfinite(nearMediaSettings.historyWeight) || nearMediaSettings.historyWeight < 0.0f ||
			nearMediaSettings.historyWeight >= 1.0f ||
			nearMediaSettings.lightTransmittanceSamples == 0 ||
			nearMediaSettings.lightTransmittanceSamples > 32 ||
			!std::isfinite(nearMediaSettings.lightTransmittanceMaxDistanceMeters) ||
			nearMediaSettings.lightTransmittanceMaxDistanceMeters <= 0.0f)
		{
			error = "nearMediaQuality contains invalid dimensions, distance mapping, history weight, or light transmittance quality";
			return false;
		}

		auto& cloudShadowSettings = settings.cloudShadowQualitySettings;
		root.at("cloudShadowQuality").get_to(cloudShadowSettings);
		if (cloudShadowSettings.clipmapCount == 0 || cloudShadowSettings.resolution == 0 ||
			!std::isfinite(cloudShadowSettings.nearCoverageMeters) || cloudShadowSettings.nearCoverageMeters <= 0.0f ||
			!std::isfinite(cloudShadowSettings.farCoverageMeters) ||
			cloudShadowSettings.farCoverageMeters <= cloudShadowSettings.nearCoverageMeters ||
			cloudShadowSettings.rayMarchSamples == 0 ||
			!std::isfinite(cloudShadowSettings.clipmapCrossFadeFraction) ||
			cloudShadowSettings.clipmapCrossFadeFraction < 0.0f ||
			cloudShadowSettings.clipmapCrossFadeFraction > 0.5f)
		{
			error = "cloudShadowQuality contains invalid clipmap dimensions or coverage";
			return false;
		}

		if (root.contains("mainCameraHiZCulling") && root["mainCameraHiZCulling"].is_object())
		{
			root.at("mainCameraHiZCulling").get_to(settings.mainCameraHiZCullSettings);
			settings.mainCameraHiZCullSettings.Normalize();
		}

		if (!root.contains("cameraLensLimits") || !root["cameraLensLimits"].is_object())
		{
			error = "Missing required object: cameraLensLimits";
			return false;
		}
		root.at("cameraLensLimits").get_to(settings.cameraLensLimits);
		if (!VansValidateCameraLensLimits(settings.cameraLensLimits, error))
		{
			error = "cameraLensLimits: " + error;
			return false;
		}
	}
	catch (const nlohmann::json::exception& exception)
	{
		error = std::string("Render settings JSON parse error: ") + exception.what();
		return false;
	}
	return true;
}

nlohmann::json VansProjectSettingsJsonCodec::EncodeRenderSettings(
	const VansProjectRenderSettingsData& settings)
{
	nlohmann::json root;
	root["schemaVersion"] = 2;
	root["transparency"] = {{"enabled", settings.transparencySettings.enabled},
		{"captureBudgetMiB", settings.transparencySettings.captureBudgetMiB}};
	root["projectRenderPasses"] = nlohmann::json::array();
	root["textureStreaming"] = TextureStreamingModeName(settings.textureStreaming);
	for (const auto& guid : settings.projectRenderPasses)
		root["projectRenderPasses"].push_back({ { "guid", guid.ToString() } });
	root["upscaler"] = {
		{ "backend", VansGraphics::ToString(settings.upscalerSettings.backend) },
		{ "quality", VansGraphics::ToString(settings.upscalerSettings.quality) },
		{ "fsrSharpness", settings.upscalerSettings.fsrSharpness },
		{ "fsrDebugView", settings.upscalerSettings.fsrDebugView }
	};
	root["commandRecording"] = settings.commandRecordingSettings;
	root["outputResolution"] = settings.renderOutputSettings;
	root["atmosphereQuality"] = settings.atmosphereQualitySettings;
	root["nearMediaQuality"] = settings.nearMediaQualitySettings;
	root["startupResources"] = settings.startupResources;
	root["cloudShadowQuality"] = settings.cloudShadowQualitySettings;
	root["mainCameraHiZCulling"] = settings.mainCameraHiZCullSettings;
	root["cameraLensLimits"] = settings.cameraLensLimits;
	return root;
}

bool VansProjectSettingsJsonCodec::DecodePhysicsSettings(
	const nlohmann::json& root,
	VansProjectPhysicsSettingsData& settings,
	std::string& error)
{
	error.clear();
	try
	{
		if (!root.is_object() || root.size() != 2u || !root.contains("simulation")
			|| !root.at("simulation").is_object() || root.at("simulation").size() != 4u
			|| !root.at("simulation").contains("fixedTimeStep")
			|| !root.at("simulation").at("fixedTimeStep").is_number()
			|| !root.at("simulation").contains("maximumSubsteps")
			|| !root.at("simulation").at("maximumSubsteps").is_number_integer()
			|| !root.at("simulation").contains("clothFixedTimeStep")
			|| !root.at("simulation").at("clothFixedTimeStep").is_number()
			|| !root.at("simulation").contains("clothMaximumSteps")
			|| !root.at("simulation").at("clothMaximumSteps").is_number_integer()
			|| !root.contains("queryProfiles") || !root.at("queryProfiles").is_object())
		{
			error = "Physics settings require simulation { fixedTimeStep, maximumSubsteps, clothFixedTimeStep, clothMaximumSteps } and queryProfiles";
			return false;
		}
		const auto& simulation = root.at("simulation");
		for (const auto& item : simulation.items())
			if (item.key() != "fixedTimeStep" && item.key() != "maximumSubsteps" &&
				item.key() != "clothFixedTimeStep" && item.key() != "clothMaximumSteps")
			{
				error = "Physics simulation settings contain unknown field '" + item.key() + "'";
				return false;
			}
		settings.timing.fixedTimeStep = simulation.at("fixedTimeStep").get<float>();
		const std::int64_t maximumSubsteps = simulation.at("maximumSubsteps").get<std::int64_t>();
		if (maximumSubsteps <= 0 || maximumSubsteps >
			static_cast<std::int64_t>(VansEngine::VansPhysicsTiming::kMaximumSupportedSubsteps))
		{
			error = "Physics maximumSubsteps must be in [1, "
				+ std::to_string(VansEngine::VansPhysicsTiming::kMaximumSupportedSubsteps) + "]";
			return false;
		}
		settings.timing.maximumSubsteps = static_cast<std::uint32_t>(maximumSubsteps);
		settings.timing.clothFixedTimeStep = simulation.at("clothFixedTimeStep").get<float>();
		const std::int64_t clothMaximumSteps = simulation.at("clothMaximumSteps").get<std::int64_t>();
		if (clothMaximumSteps <= 0 || clothMaximumSteps > static_cast<std::int64_t>(
			VansEngine::VansPhysicsTiming::kMaximumSupportedClothSteps))
		{
			error = "Physics clothMaximumSteps must be in [1, " + std::to_string(
				VansEngine::VansPhysicsTiming::kMaximumSupportedClothSteps) + "]";
			return false;
		}
		settings.timing.clothMaximumSteps = static_cast<std::uint32_t>(clothMaximumSteps);
		if (!settings.timing.IsValid())
		{
			error = "Physics fixedTimeStep and clothFixedTimeStep must be finite and positive";
			return false;
		}
		settings.queryProfiles.clear();
		for (const auto& profile : root.at("queryProfiles").items())
		{
			if (profile.key().empty() || !profile.value().is_object()
				|| profile.value().size() != 1 || !profile.value().contains("collisionLayers")
				|| !profile.value().at("collisionLayers").is_array())
			{
				error = "Physics query profile '" + profile.key()
					+ "' requires only a collisionLayers array";
				return false;
			}
			std::vector<std::string> layers;
			std::unordered_set<std::string> uniqueLayers;
			for (const nlohmann::json& layer : profile.value().at("collisionLayers"))
			{
				if (!layer.is_string() || layer.get<std::string>().empty()
					|| !uniqueLayers.insert(layer.get<std::string>()).second)
				{
					error = "Physics query profile '" + profile.key()
						+ "' contains an invalid or duplicate collision layer";
					return false;
				}
				layers.push_back(layer.get<std::string>());
			}
			if (layers.empty())
			{
				error = "Physics query profile '" + profile.key() + "' cannot be empty";
				return false;
			}
			settings.queryProfiles.emplace(profile.key(), std::move(layers));
		}
	}
	catch (const nlohmann::json::exception& exception)
	{
		error = std::string("Physics settings JSON parse error: ") + exception.what();
		return false;
	}
	return true;
}

nlohmann::json VansProjectSettingsJsonCodec::EncodePhysicsSettings(
	const VansProjectPhysicsSettingsData& settings)
{
	nlohmann::json root;
	root["simulation"] = {
		{ "fixedTimeStep", settings.timing.fixedTimeStep },
		{ "maximumSubsteps", settings.timing.maximumSubsteps },
		{ "clothFixedTimeStep", settings.timing.clothFixedTimeStep },
		{ "clothMaximumSteps", settings.timing.clothMaximumSteps }
	};
	root["queryProfiles"] = nlohmann::json::object();
	for (const auto& [name, layers] : settings.queryProfiles)
		root["queryProfiles"][name] = { { "collisionLayers", layers } };
	return root;
}

}
