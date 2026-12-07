#include "VansAssetDocumentTypeRegistry.h"
#include "../SceneCore/Prefab/VansPrefabAsset.h"

#include "VansEditorPropertyDescriptorRegistry.h"

#include "../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../GameplayActionSchema/VansGameplayAssetStorage.h"
#include "../GameplayActionSchema/VansGameplayAssetCompiler.h"
#include "../GameplayActionCore/VansGAFExtensionRegistry.h"
#include "../GameplayActionSchema/VansGAFProjectConfiguration.h"
#include "../ProjectSystem/VansProjectManager.h"
#include "../TimelineCore/VansTimelineSerialization.h"
#include "../TimelineCore/VansTimelineValidator.h"
#include "../TimelineCore/VansTimelineTrackExtensionRegistry.h"
#include "../Timeline/VansEngineTimelineRegistry.h"
#include "../TerrainCore/Serialization/VansTerrainAssetCodec.h"
#include "../EngineAPILayer/Public/AnimationAuthoringDocumentAnalysis.h"
#include "../AICore/Serialization/VansAIBehaviorJsonCodec.h"
#include "../AssetCore/VansMaterialAuthoringAsset.h"
#include "../AssetCore/VansShaderAuthoringAsset.h"
#include "../AssetCore/VansRenderPassAsset.h"
#include "../AssetCore/Serialization/VansSkinProfileJsonCodec.h"
#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AudioCore/VansAudioBusSnapshotAsset.h"
#include "../AudioCore/VansAudioDuckingRulesAsset.h"
#include "../AudioCore/VansAudioReverbPresetAsset.h"
#include "../ParticleCore/Serialization/VansParticleAssetJsonCodec.h"
#include "../PhysicsCore/Serialization/VansRagdollProfileJsonCodec.h"
#include "../PostProcessCore/Serialization/VansPostProcessProfileJsonCodec.h"
#include "../SceneCore/Serialization/VansVegetationConfigCodec.h"
#include "../PcgCore/Serialization/VansPlantTypeAssetCodec.h"
#include "../PcgCore/Serialization/VansPcgMaskAssetCodec.h"
#include "../PcgCore/Serialization/VansPcgSplineAssetCodec.h"
#include "../RuntimeUI/Serialization/VansUIComponentConfigReader.h"
#include "../RuntimeUI/Serialization/VansUIDocumentValidator.h"
#include "../RuntimeUI/Serialization/VansUILocalizationReader.h"
#include "../RuntimeUI/Serialization/VansUIScreenConfigReader.h"
#include "../RuntimeUI/Serialization/VansUIThemeTokensReader.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <optional>

namespace Vans
{
namespace
{
template<typename Asset, auto ReadAsset>
std::vector<VansAssetDocumentDiagnostic> ValidateSingleErrorAsset(
	const std::filesystem::path&, const VansSerializedValue& root)
{
	std::vector<VansAssetDocumentDiagnostic> result;
	Asset asset;
	std::string error;
	if (!ReadAsset(root, asset, error))
		result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
	return result;
}

std::vector<VansAssetDocumentDiagnostic> ValidateAnimationAuthoringAsset(
	const std::filesystem::path& path, const VansSerializedValue& root)
{
	std::vector<VansAssetDocumentDiagnostic> result;
	const auto analysis = EditorAPI::AnalyzeAnimationAuthoringDocument(
		path.string(), EncodeSerializedValueJson<nlohmann::ordered_json>(root).dump());
	if (!analysis)
		result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, analysis.message });
	return result;
}

std::vector<VansAssetDocumentDiagnostic> ToDocumentErrors(
	const std::vector<std::string>& messages)
{
	std::vector<VansAssetDocumentDiagnostic> result;
	result.reserve(messages.size());
	for (const std::string& message : messages)
		result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, message });
	return result;
}

void ValidateUIAssetReference(const std::string& guidText, VansAssetType expectedType,
	std::string path, bool validateProject, std::vector<VansAssetDocumentDiagnostic>& diagnostics)
{
	VansAssetGuid guid;
	std::string error;
	if (!VansAssetGuid::TryParse(guidText, guid))
		error = "Expected a valid asset GUID.";
	else if (validateProject)
	{
		const auto record = VansProjectManager::Get().FindAssetRecord(guid);
		if (!record)
			error = "Referenced asset is missing from the project index.";
		else if (record->type != expectedType)
			error = "Referenced asset has the wrong type.";
	}
	if (!error.empty())
		diagnostics.push_back({VansAssetDocumentDiagnosticSeverity::Error, std::move(path), std::move(error)});
}
}

VansAssetDocumentTypeRegistry::VansAssetDocumentTypeRegistry()
{
	VansAssetDocumentTypeDescriptor timeline;
	timeline.validateBeforeSave = [](const std::filesystem::path&, const VansSerializedValue& root)
	{
		std::vector<VansAssetDocumentDiagnostic> result;
		VansTimelineAsset asset;
		std::string error;
		if (!VansTimelineSerialization::DecodeSerialized(root, asset, error))
		{
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
			return result;
		}
		VansTimelineValidationContext context;
		context.requireRuntimeCapabilities = false;
		const VansEngineTimelineCatalog catalog = VansGetEngineTimelineCatalog();
		if (!catalog)
		{
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {},
				std::string(catalog.error) });
			return result;
		}
		context.extensions = catalog.trackExtensions;
		for (const VansTimelineDiagnostic& diagnostic : VansTimelineValidator::Validate(asset, context))
		{
			VansAssetDocumentDiagnosticSeverity severity = VansAssetDocumentDiagnosticSeverity::Info;
			if (diagnostic.severity == VansTimelineDiagnosticSeverity::Warning)
				severity = VansAssetDocumentDiagnosticSeverity::Warning;
			else if (diagnostic.severity == VansTimelineDiagnosticSeverity::Error)
				severity = VansAssetDocumentDiagnosticSeverity::Error;
			result.push_back({ severity, diagnostic.propertyPath, diagnostic.message });
		}
		return result;
	};
	std::string ignored;
	Register(VansAssetType::Timeline, std::move(timeline), ignored);
    VansAssetDocumentTypeDescriptor prefab;
    prefab.validateBeforeSave = [](const std::filesystem::path&, const VansSerializedValue& root)
    {
        VansPrefabAsset asset; std::string error;
        if (VansPrefabCodec::Decode(root, asset, error)) return std::vector<VansAssetDocumentDiagnostic>{};
        return ToDocumentErrors({error});
    };
    Register(VansAssetType::Prefab, std::move(prefab), ignored);
    VansAssetDocumentTypeDescriptor renderPass;
    renderPass.validateBeforeSave = [](const std::filesystem::path&, const VansSerializedValue& root)
    {
        VansRenderPassAsset asset; std::string error;
        if (ReadRenderPassAsset(root, asset, error)) return std::vector<VansAssetDocumentDiagnostic>{};
        return ToDocumentErrors({error});
    };
    renderPass.collectDependencies = [](const std::filesystem::path&, const VansSerializedValue& root)
    {
        VansRenderPassAsset asset; std::string error; std::vector<std::string> result;
        if (ReadRenderPassAsset(root, asset, error)) for (const auto& guid : CollectRenderPassAssetDependencies(asset)) result.push_back(guid.ToString());
        return result;
    };
    Register(VansAssetType::RenderPass, std::move(renderPass), ignored);

	VansAssetDocumentTypeDescriptor animationRig;
	animationRig.validateBeforeSave = ValidateAnimationAuthoringAsset;
	animationRig.collectDependencies = [](
		const std::filesystem::path& path, const VansSerializedValue& root)
	{
		const auto analysis = EditorAPI::AnalyzeAnimationAuthoringDocument(
			path.string(), EncodeSerializedValueJson<nlohmann::ordered_json>(root).dump());
		return analysis ? analysis.dependencies : std::vector<std::string>{};
	};
	Register(VansAssetType::AnimationRig, std::move(animationRig), ignored);

	VansAssetDocumentTypeDescriptor retargetProfile;
	retargetProfile.validateBeforeSave = ValidateAnimationAuthoringAsset;
	Register(VansAssetType::RetargetProfile, std::move(retargetProfile), ignored);

	VansAssetDocumentTypeDescriptor aiBehavior;
	aiBehavior.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		std::vector<VansAssetDocumentDiagnostic> result;
		VansAIBehaviorAsset asset;
		std::string error;
		if (!VansAIBehaviorJsonCodec::Decode(
			EncodeSerializedValueJson<nlohmann::json>(root), asset, error))
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
		return result;
	};
	Register(VansAssetType::AIBehavior, std::move(aiBehavior), ignored);

	VansAssetDocumentTypeDescriptor ragdollProfile;
	ragdollProfile.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		std::vector<VansAssetDocumentDiagnostic> result;
		VansEngine::RagdollProfile asset;
		std::string error;
		if (!VansEngine::VansRagdollProfileJsonCodec::Decode(
			EncodeSerializedValueJson<nlohmann::json>(root), asset, error))
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
		return result;
	};
	Register(VansAssetType::RagdollProfile, std::move(ragdollProfile), ignored);

	VansAssetDocumentTypeDescriptor material;
	material.validateBeforeSave =
		ValidateSingleErrorAsset<VansMaterialAuthoringAsset, ReadMaterialAuthoringAsset>;
	Register(VansAssetType::Material, std::move(material), ignored);

	VansAssetDocumentTypeDescriptor shader;
	shader.validateBeforeSave =
		ValidateSingleErrorAsset<VansShaderAuthoringAsset, ReadShaderAuthoringAsset>;
	Register(VansAssetType::Shader, std::move(shader), ignored);

	VansAssetDocumentTypeDescriptor animator;
	animator.validateBeforeSave = ValidateAnimationAuthoringAsset;
	Register(VansAssetType::AnimatorController, std::move(animator), ignored);

	VansAssetDocumentTypeDescriptor boneMask;
	boneMask.validateBeforeSave = ValidateAnimationAuthoringAsset;
	Register(VansAssetType::BoneMask, std::move(boneMask), ignored);

	VansAssetDocumentTypeDescriptor skin;
	skin.validateBeforeSave = [](
		const std::filesystem::path& path, const VansSerializedValue& root)
	{
		std::vector<VansAssetDocumentDiagnostic> result;
		VansSkinProfile asset;
		std::string error;
		if (!VansSkinProfileJsonCodec::Decode(
			EncodeSerializedValueJson<nlohmann::json>(root), path, asset, error))
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
		return result;
	};
	Register(VansAssetType::SkinProfile, std::move(skin), ignored);

	VansAssetDocumentTypeDescriptor postProcess;
	postProcess.validateBeforeSave = [](
		const std::filesystem::path& path, const VansSerializedValue& root)
	{
		std::vector<VansAssetDocumentDiagnostic> result;
		VansGraphics::VansPostProcessProfile asset;
		std::string error;
		if (!VansGraphics::VansPostProcessProfileJsonCodec::Decode(
			root, path, asset, error))
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
		return result;
	};
	Register(VansAssetType::PostProcessProfile, std::move(postProcess), ignored);

	VansAssetDocumentTypeDescriptor particle;
	particle.validateBeforeSave = [](
		const std::filesystem::path& path, const VansSerializedValue& root)
	{
		std::vector<VansAssetDocumentDiagnostic> result;
		VansGraphics::VansParticleAsset asset;
		std::string error;
		if (!VansGraphics::VansParticleAssetJsonCodec::Decode(
			root, path, asset, error))
			result.push_back({ VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) });
		return result;
	};
	Register(VansAssetType::Particle, std::move(particle), ignored);

	VansAssetDocumentTypeDescriptor audioReverb;
	audioReverb.validateBeforeSave =
		ValidateSingleErrorAsset<VansAudioReverbPresetAsset, ReadAudioReverbPresetAsset>;
	Register(VansAssetType::AudioReverbPreset, std::move(audioReverb), ignored);

	VansAssetDocumentTypeDescriptor audioSnapshot;
	audioSnapshot.validateBeforeSave =
		ValidateSingleErrorAsset<VansAudioBusSnapshotAsset, ReadAudioBusSnapshotAsset>;
	Register(VansAssetType::AudioBusSnapshot, std::move(audioSnapshot), ignored);

	VansAssetDocumentTypeDescriptor audioDucking;
	audioDucking.validateBeforeSave =
		ValidateSingleErrorAsset<VansAudioDuckingRulesAsset, ReadAudioDuckingRulesAsset>;
	Register(VansAssetType::AudioDuckingRules, std::move(audioDucking), ignored);

	VansAssetDocumentTypeDescriptor uiScreen;
	uiScreen.validateBeforeSave = [](
		const std::filesystem::path& path, const VansSerializedValue& root)
	{
		VansRuntime::VansUIScreenConfig config;
		std::vector<std::string> diagnostics;
		if (!VansRuntime::VansUIScreenConfigReader::Read(root, config, diagnostics) ||
			!VansRuntime::VansUIDocumentValidator::ValidateScreenConfig(config, diagnostics))
			return ToDocumentErrors(diagnostics);

		std::vector<VansAssetDocumentDiagnostic> result;
		const bool validateProject = !path.empty() && VansProjectManager::Get().IsProjectLoaded();
		ValidateUIAssetReference(config.xamlAssetGuid, VansAssetType::UIXaml, "/xaml/guid", validateProject, result);
		const auto validateList = [&](const std::vector<std::string>& refs, VansAssetType type, const char* field)
		{
			for (std::size_t i = 0; i < refs.size(); ++i)
				ValidateUIAssetReference(refs[i], type, std::string(field) + "/" +
					std::to_string(i) + "/guid", validateProject, result);
		};
		validateList(config.themeAssetGuids, VansAssetType::UIXaml, "/themes");
		validateList(config.tokenAssetGuids, VansAssetType::UIThemeTokens, "/tokens");
		validateList(config.localizationAssetGuids, VansAssetType::UILocalization, "/localization");
		return result;
	};
	uiScreen.collectDependencies = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansRuntime::VansUIScreenConfig config;
		std::vector<std::string> diagnostics;
		if (!VansRuntime::VansUIScreenConfigReader::Read(root, config, diagnostics))
			return std::vector<std::string>{};
		std::vector<std::string> dependencies;
		const auto append = [&dependencies](const std::string& dependency)
		{
			if (!dependency.empty() &&
				std::find(dependencies.begin(), dependencies.end(), dependency) ==
				dependencies.end())
				dependencies.push_back(dependency);
		};
		append(config.xamlAssetGuid);
		for (const std::string& dependency : config.themeAssetGuids) append(dependency);
		for (const std::string& dependency : config.tokenAssetGuids) append(dependency);
		for (const std::string& dependency : config.localizationAssetGuids) append(dependency);
		for (const std::string& dependency : config.dependencies) append(dependency);
		return dependencies;
	};
	Register(VansAssetType::UIScreen, std::move(uiScreen), ignored);

	VansAssetDocumentTypeDescriptor uiComponent;
	uiComponent.validateBeforeSave = [](
		const std::filesystem::path& path, const VansSerializedValue& root)
	{
		VansRuntime::VansUIComponentConfig config;
		std::vector<std::string> diagnostics;
		if (!VansRuntime::VansUIComponentConfigReader::Read(root, config, diagnostics) ||
			!VansRuntime::VansUIDocumentValidator::ValidateComponentConfig(config, diagnostics))
			return ToDocumentErrors(diagnostics);

		std::vector<VansAssetDocumentDiagnostic> result;
		ValidateUIAssetReference(config.xamlAssetGuid, VansAssetType::UIXaml, "/xaml/guid",
			!path.empty() && VansProjectManager::Get().IsProjectLoaded(), result);
		return result;
	};
	uiComponent.collectDependencies = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansRuntime::VansUIComponentConfig config;
		std::vector<std::string> diagnostics;
		if (!VansRuntime::VansUIComponentConfigReader::Read(root, config, diagnostics) ||
			config.xamlAssetGuid.empty())
			return std::vector<std::string>{};
		return std::vector<std::string>{ config.xamlAssetGuid };
	};
	Register(VansAssetType::UIComponent, std::move(uiComponent), ignored);

	VansAssetDocumentTypeDescriptor uiThemeTokens;
	uiThemeTokens.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansRuntime::VansUIThemeTokensConfig config;
		std::vector<std::string> diagnostics;
		VansRuntime::VansUIThemeTokensReader::Read(root, config, diagnostics);
		return ToDocumentErrors(diagnostics);
	};
	Register(VansAssetType::UIThemeTokens, std::move(uiThemeTokens), ignored);

	VansAssetDocumentTypeDescriptor uiLocalization;
	uiLocalization.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansRuntime::VansUILocalizationConfig config;
		std::vector<std::string> diagnostics;
		VansRuntime::VansUILocalizationReader::Read(root, config, diagnostics);
		return ToDocumentErrors(diagnostics);
	};
	Register(VansAssetType::UILocalization, std::move(uiLocalization), ignored);

	VansAssetDocumentTypeDescriptor plant;
	plant.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansPlantTypeAsset asset;
		std::string error;
		if (VansPlantTypeAssetCodec::Decode(root, asset, error))
			return std::vector<VansAssetDocumentDiagnostic>{};
		return std::vector<VansAssetDocumentDiagnostic>{ {
			VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) } };
	};
	plant.collectDependencies = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansPlantTypeAsset asset;
		std::string error;
		if (!VansPlantTypeAssetCodec::Decode(root, asset, error)) return std::vector<std::string>{};
		std::vector<std::string> result;
		for (const auto guid : asset.Dependencies()) result.push_back(guid.ToString());
		return result;
	};
	Register(VansAssetType::PlantType, std::move(plant), ignored);

	VansAssetDocumentTypeDescriptor spline;
	spline.validateBeforeSave = [](const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansPcgSplineAsset asset;
		std::string error;
		if (VansPcgSplineAssetCodec::Decode(root, asset, error)) return std::vector<VansAssetDocumentDiagnostic>{};
		return std::vector<VansAssetDocumentDiagnostic>{{VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error)}};
	};
	spline.collectDependencies = [](const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansPcgSplineAsset asset;
		std::string error;
		std::vector<std::string> result;
		if (VansPcgSplineAssetCodec::Decode(root, asset, error))
			for (const auto guid : asset.Dependencies()) result.push_back(guid.ToString());
		return result;
	};
	Register(VansAssetType::PcgSpline, std::move(spline), ignored);

	VansAssetDocumentTypeDescriptor pcgMask;
	pcgMask.validateBeforeSave = [](const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansPcgMaskAsset asset;
		std::string error;
		if (VansPcgMaskAssetCodec::DecodeDefinition(root, asset, error)) return std::vector<VansAssetDocumentDiagnostic>{};
		return std::vector<VansAssetDocumentDiagnostic>{ { VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) } };
	};
	pcgMask.collectDependencies = [](const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansPcgMaskAsset asset;
		std::string error;
		if (!VansPcgMaskAssetCodec::DecodeDefinition(root, asset, error)) return std::vector<std::string>{};
		return std::vector<std::string>{ asset.pixelAsset.ToString() };
	};
	Register(VansAssetType::PcgMask, std::move(pcgMask), ignored);

	VansAssetDocumentTypeDescriptor vegetation;
	vegetation.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansVegetationConfigAsset asset;
		std::string error;
		if (VansVegetationConfigCodec::Decode(root, asset, error))
			return std::vector<VansAssetDocumentDiagnostic>{};
		return std::vector<VansAssetDocumentDiagnostic>{ {
			VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) } };
	};
	vegetation.collectDependencies = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansVegetationConfigAsset asset;
		std::string error;
		if (!VansVegetationConfigCodec::Decode(root, asset, error))
			return std::vector<std::string>{};
		std::vector<std::string> dependencies;
		for (const auto guid : asset.config.Dependencies()) dependencies.push_back(guid.ToString());
		return dependencies;
	};
	Register(VansAssetType::VegetationConfig, std::move(vegetation), ignored);

	VansAssetDocumentTypeDescriptor terrain;
	terrain.validateBeforeSave = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansTerrainAsset asset;
		std::string error;
		if (VansTerrainAssetCodec::DecodeDefinition(root, asset, error))
			return std::vector<VansAssetDocumentDiagnostic>{};
		return std::vector<VansAssetDocumentDiagnostic>{ {
			VansAssetDocumentDiagnosticSeverity::Error, {}, std::move(error) } };
	};
	terrain.collectDependencies = [](
		const std::filesystem::path&, const VansSerializedValue& root)
	{
		VansTerrainAsset asset;
		std::string error;
		if (!VansTerrainAssetCodec::DecodeDefinition(root, asset, error))
			return std::vector<std::string>{};
		std::vector<std::string> dependencies;
		for (const VansAssetGuid guid : asset.Dependencies())
			dependencies.push_back(guid.ToString());
		return dependencies;
	};
	Register(VansAssetType::Terrain, std::move(terrain), ignored);

	const VansGameplayAssetSchemaRegistry& gameplaySchemas = VansGameplayAssetSchemaRegistry::BuiltIns();
	const VansAssetType gameplayAssetTypes[] = {
		VansAssetType::ActionDefinition,
		VansAssetType::ActionSet,
		VansAssetType::GameplayEffect,
		VansAssetType::GameplayCue,
		VansAssetType::AttributeSet,
		VansAssetType::TargetingPolicy,
		VansAssetType::GameplayTagTree,
		VansAssetType::PayloadSchema,
		VansAssetType::ActionGraph,
		VansAssetType::CameraRigProfile,
		VansAssetType::CameraShakeProfile,
		VansAssetType::DamageProfile,
		VansAssetType::GAFEditorLayout
	};
	for (const VansAssetType assetType : gameplayAssetTypes)
	{
		VansAssetDocumentTypeDescriptor descriptor;
		descriptor.validateBeforeSave = [assetType, &gameplaySchemas](
			const std::filesystem::path&, const VansSerializedValue& root)
		{
			std::vector<VansAssetDocumentDiagnostic> result;
			VansGameplayDiagnostics diagnostics = gameplaySchemas.Validate(assetType, root);
			VansGAFProjectConfiguration configuration;
			bool hasConfiguration = false;
			auto& projectManager = VansProjectManager::Get();
			if (projectManager.IsProjectLoaded())
			{
				if (const VansGAFProjectConfiguration* active =
					projectManager.GetGAFProjectConfiguration())
				{
					configuration = *active;
					hasConfiguration = true;
				}
			}
			VansGAFTypeRegistry extensionTypes;
			VansGAFSchemaRegistry extensionSchemas;
			std::string error;
			if (!VansGameplayAssetStorage::BuildExtensionRegistries(
				hasConfiguration ? &configuration : nullptr, extensionTypes, extensionSchemas, error))
				return std::vector<VansAssetDocumentDiagnostic>{ { VansAssetDocumentDiagnosticSeverity::Error,
					{}, "GAF extension registry construction failed: " + error } };
			VansGameplayAssetStorage::AppendExtensionDiagnostics(
				assetType, root, extensionSchemas, diagnostics);
			VansGameplayAssetCompiler::AppendAuthoringDiagnostics(assetType, root, diagnostics);
			if (hasConfiguration)
			{
				VansGameplayAssetStorage::AppendProjectDiagnostics(assetType, root, configuration, diagnostics);
				configuration.ApplyValidationPolicy(diagnostics);
			}
			for (const VansGameplayDiagnostic& diagnostic : diagnostics)
			{
				VansAssetDocumentDiagnosticSeverity severity = VansAssetDocumentDiagnosticSeverity::Info;
				if (diagnostic.severity == VansGameplayDiagnosticSeverity::Warning)
					severity = VansAssetDocumentDiagnosticSeverity::Warning;
				else if ((hasConfiguration && configuration.IsBlockingDiagnostic(
					diagnostic, VansGAFValidationStage::Save)) ||
					diagnostic.severity == VansGameplayDiagnosticSeverity::Error ||
					diagnostic.severity == VansGameplayDiagnosticSeverity::Fatal)
					severity = VansAssetDocumentDiagnosticSeverity::Error;
				result.push_back({ severity, diagnostic.fieldPath,
					diagnostic.code + ": " + diagnostic.message });
			}
			return result;
		};
		descriptor.collectDependencies = [assetType, &gameplaySchemas](
			const std::filesystem::path&, const VansSerializedValue& root)
		{
			return gameplaySchemas.CollectDependencies(assetType, root);
		};
		Register(assetType, std::move(descriptor), ignored);
	}
}

VansAssetDocumentTypeRegistry& VansAssetDocumentTypeRegistry::Get()
{
	static VansAssetDocumentTypeRegistry registry;
	return registry;
}

bool VansAssetDocumentTypeRegistry::Register(
	VansAssetType type,
	VansAssetDocumentTypeDescriptor descriptor,
	std::string& error)
{
	error.clear();
	if (type == VansAssetType::Unknown || !descriptor.validateBeforeSave)
	{
		error = "Asset document type registration requires a concrete type and save validator";
		return false;
	}
	if (!m_Descriptors.emplace(type, std::move(descriptor)).second)
	{
		error = "Asset document type is already registered";
		return false;
	}
	return true;
}

const VansAssetDocumentTypeDescriptor* VansAssetDocumentTypeRegistry::Find(VansAssetType type) const
{
	const auto found = m_Descriptors.find(type);
	return found == m_Descriptors.end() ? nullptr : &found->second;
}

std::vector<VansAssetDocumentDiagnostic> VansAssetDocumentTypeRegistry::ValidateBeforeSave(
	VansAssetType type,
	const std::filesystem::path& path,
	const VansSerializedValue& root) const
{
	const VansAssetDocumentTypeDescriptor* descriptor = Find(type);
	return descriptor && descriptor->validateBeforeSave
		? descriptor->validateBeforeSave(path, root)
		: std::vector<VansAssetDocumentDiagnostic>{};
}
}
