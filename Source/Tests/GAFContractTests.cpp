#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/NavigationCore/VansNavigationQueryContext.h"
#include "../EngineCore/NavigationCore/Storage/VansNavigationSettingsStorage.h"
#include "GAFContractTests.h"
#include "FixtureWorkspace.h"
#include "NavigationAIContractTests.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <fstream>
#include <limits>
#include "../EngineCore/SceneRuntime/Transform/VansTransformGraph.h"
#include "../EngineCore/AnimationCore/Runtime/VansSkeletonAnchorRegistry.h"
#include "../EngineCore/SceneCore/VansScenePhysicsComponentReader.h"
#include "../EngineCore/SceneCore/VansSceneRuntimeProjection.h"
#include "../EngineCore/SceneCore/VansSceneAuthoringEntityProjection.h"
#include "../EngineCore/SceneCore/VansSceneContentBuildPlan.h"

#include "../EngineCore/GameplayActionCore/VansActionDefinition.h"
#include "../EngineCore/GameplayActionCore/VansActionHost.h"
#include "../EngineCore/GameplayActionCore/VansActionRoutingService.h"
#include "../EngineCore/GameplayActionCore/VansActionScheduler.h"
#include "../EngineCore/GameplayActionCore/VansGameplayRuntime.h"
#include "../EngineCore/GameplayActionCore/VansGameplayModuleContributor.h"
#include "../EngineCore/GameplayActionCore/VansActionResourceLedger.h"
#include "../EngineCore/GameplayActionCore/VansActionServices.h"
#include "../EngineCore/GameplayActionDebug/VansGameplayActionDebug.h"
#include "../EngineCore/GameplayActionAdapters/VansActionServiceAdapter.h"
#include "../EngineCore/GameplayActionAdapters/VansGameplayPrimitivesContributor.h"
#include "../EngineCore/GameplayActionAdapters/VansSceneGameplayContributors.h"
#include "../EngineCore/TimelineRuntime/VansTimelineRuntimeSystem.h"
#include "../EngineCore/Timeline/VansEngineTimelineRegistry.h"
#include "../EngineCore/GameplayActionAdapters/Audio/VansAudioActionCapability.h"
#include "../EngineCore/GameplayActionAdapters/Decal/VansDecalActionService.h"
#include "../EngineCore/GameplayActionAdapters/Audio/VansAudioActionService.h"
#include "../EngineCore/AudioCore/VansAudioManager.h"
#include "../EngineCore/AudioCore/VansAudioSystem.h"
#include "../EngineCore/SceneCore/VansSceneResourcePlan.h"
#include "../EngineCore/GameplayActionAdapters/Camera/VansCameraActionService.h"
#include "../EngineCore/GameplayActionAdapters/Camera/VansCameraGameplayAssetCompiler.h"
#include "../EngineCore/GameplayActionAdapters/Character/VansCharacterActionServices.h"
#include "../EngineCore/GameplayActionAdapters/Character/VansAnimationEventActionService.h"
#include "../EngineCore/GameplayActionAdapters/Projectile/VansProjectileActionService.h"
#include "../EngineCore/GameplayActionAdapters/Combat/VansCombatActionService.h"
#include "../EngineCore/GameplayActionAdapters/Combat/VansDamageProfile.h"
#include "../EngineCore/GameplayActionAdapters/Physics/VansPhysicsQueryActionCapability.h"
#include "../EngineCore/GameplayActionAdapters/Projectile/VansProjectileActionCapability.h"
#include "../EngineCore/GameplayActionAdapters/UI/VansUIActionCapability.h"
#include "../EngineCore/GameplayActionAdapters/VFX/VansVFXActionCapability.h"
#include "../EngineCore/GameplayActionAdapters/VFX/VansVFXActionService.h"
#include "../EngineCore/GameplayActionExecution/VansActionTask.h"
#include "../EngineCore/GameplayActionExecution/VansActionExecutionGraph.h"
#include "../EngineCore/GameplayActionTimeline/VansGameplayActionTimelineIntegration.h"
#include "../EngineCore/GameplayAttributes/VansGameplayAttributes.h"
#include "../EngineCore/GameplayCues/VansGameplayCues.h"
#include "../EngineCore/GameplayEffects/VansGameplayEffects.h"
#include "../EngineCore/GameplayActionSchema/VansGAFProjectConfiguration.h"
#include "../EngineCore/GameplayActionSchema/VansGameplayAssetCompiler.h"
#include "../EngineCore/GameplayActionSchema/VansGameplayAssetLibrary.h"
#include "../EngineCore/GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../EngineCore/GameplayActionSchema/VansGameplayAssetStorage.h"
#include "../EngineCore/GameplayActionSchema/VansGameplayActionHostAuthoring.h"
#include "../EngineCore/GameplayTags/VansGameplayTags.h"
#include "../EngineCore/GameplayTargeting/VansGameplayTargeting.h"
#include "../EngineCore/PackagingCore/VansGameplayAssetPackageCooker.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include "../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../EngineCore/AssetCore/Storage/VansJsonFileStorage.h"
#include "../EngineCore/AssetCore/VansSkeletalMeshImportSettings.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/AICore/VansAIBehaviorAsset.h"
#include "../EngineCore/EditorCore/VansEditorAssetIconCatalog.h"
#include "../EngineCore/AnimationCore/VansAnimationClip.h"
#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimationSampler.h"
#include "../EngineCore/AnimationCore/VansAnimatorIO.h"
#include "../EngineCore/AnimationCore/VansAnimatorRuntimeCompiler.h"
#include "../EngineCore/AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../EngineCore/AnimationCore/Storage/VansBoneMaskStorage.h"
#include "../EngineCore/AnimationCore/VansPoseMath.h"
#include "../EngineCore/AnimationCore/Retargeting/VansRetargetProcessor.h"
#include "../EngineCore/AnimationCore/Storage/VansRetargetProfileStorage.h"
#include "../EngineCore/AnimationCore/VansSkinnedMeshLoader.h"
#include "../EngineCore/AnimationCore/MotionMatching/VansMotionMatching.h"
#include "../EngineCore/EditorCore/VansAssetDocumentTypeRegistry.h"
#include "../EngineCore/AuthoringCore/GameplayAction/VansGameplayAssetEditorModel.h"
#include "../EngineCore/EngineAPILayer/Private/GameplayActionAuthoringBridge.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include "../EngineCore/RenderCore/VansAnimationPreviewRenderer.h"
#include "../EngineCore/RenderCore/GeometryCore/VansSceneSurfaceQuery.h"
#include "../EngineCore/NavigationCore/VansNavigationMap.h"
#include "../EngineCore/NavigationCore/Storage/VansNavigationMeshStorage.h"
#include "../EngineCore/ProjectSystem/Storage/VansProjectDocumentStorage.h"
#include "../EngineCore/ProjectSystem/Storage/VansProjectSettingsStorage.h"
#include "../EngineCore/PhysicsCore/VansCharacterControllerNode.h"
#include "../EngineCore/PhysicsCore/VansPhysics.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNativeAccess.h"
#include "../EngineCore/PhysicsCore/VansPhysicsQuery.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNode.h"
#include "../EngineCore/PhysicsCore/VansCollisionLayerManager.h"
#include "../EngineCore/PhysicsCore/Storage/VansCollisionLayerStorage.h"
#include "../EngineCore/SceneCore/VansSceneAnimationComponentReader.h"
#include "../EngineCore/SceneCore/VansAssetObjectBootstrapper.h"
#include "../EngineCore/SceneRuntime/VansRuntimeComponentTypes.h"
#include "../EngineCore/SceneRuntime/VansRuntimeWorld.h"
#include "../EngineCore/ScriptCore/VansLuaGameplayActionBridge.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformStore.h"
#include "../EngineCore/TimelineCore/VansTimelineCompiler.h"
#include "../EngineCore/TimelineCore/VansTimelineSerialization.h"
#include "../EngineCore/TimelineCore/VansTimelineTrackExtensionRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineApplierRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineClockRegistry.h"
#include "../EngineCore/TimelineRuntime/VansTimelineSessionService.h"
#include "../EngineCore/EditorCore/Timeline/VansTimelineTrackDescriptorRegistry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <chrono>
#include <thread>

extern "C"
{
#include <lauxlib.h>
#include <lualib.h>
}

namespace
{
bool ExpectGAF(bool value, const char* message)
{
	if (!value) std::cerr << "[GAF] " << message << '\n';
	return value;
}

bool SaveContractGafConfiguration(const std::filesystem::path& projectRoot,
	const std::filesystem::path& engineRoot, const Vans::VansGAFProjectConfiguration& configuration,
	std::string& error)
{
	std::array<Vans::VansFileReadSnapshot, 4> snapshots;
	Vans::VansGAFProjectConfiguration current;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(projectRoot, engineRoot, current, error, &snapshots))
		return false;

	Vans::VansProjectDocumentSaveRequest request;
	request.m_ProjectRootPath = projectRoot.string();
	request.m_DirtyMask = Vans::ProjectDocumentMask(Vans::VansProjectDocumentDomain::GAFConfiguration);
	request.m_Documents.m_GAFConfiguration = configuration;
	request.m_Documents.m_HasGAFConfiguration = true;
	const auto names = Vans::VansGAFProjectConfiguration::DocumentFileNames();
	for (std::size_t index = 0; index < names.size(); ++index)
		Vans::VansProjectDocumentStorage::RecordRead(request.m_ExpectedFingerprints,
			projectRoot / "ProjectSettings" / names[index], Vans::VansProjectDocumentDomain::GAFConfiguration,
			snapshots[index], true);
	Vans::VansProjectDocumentSaveResult result;
	return Vans::VansProjectDocumentStorage::Save(request, result, error);
}

Vans::VansEngineTimelineCatalog TimelineCatalog()
{
	const Vans::VansEngineTimelineCatalog catalog = Vans::VansGetEngineTimelineCatalog();
	if (!catalog) std::cerr << "[GAF] " << catalog.error << '\n';
	return catalog;
}

const Vans::VansCompiledActionRecord* FindCompiledActionRecord(
	const std::vector<Vans::VansCompiledActionRecord>& records,
	std::string_view type)
{
	const auto found = std::find_if(records.begin(), records.end(), [&](const auto& record)
	{
		return record.type == type;
	});
	return found == records.end() ? nullptr : &*found;
}

std::string CompiledActionReference(
	const Vans::VansCompiledActionRecord* record,
	const char* field)
{
	if (!record) return {};
	const Vans::VansSerializedValue* value = Vans::FindObjectField(record->inputs, field);
	if (!value) return {};
	if (value->kind == Vans::VansSerializedValue::Kind::String) return value->stringValue;
	if (value->kind != Vans::VansSerializedValue::Kind::Object) return {};
	for (const char* key : { "stableId", "id", "guid", "path", "assetGuid", "assetPath" })
	{
		const std::string reference = Vans::ReadSerializedStringField(*value, key);
		if (!reference.empty()) return reference;
	}
	return {};
}

void SetGrantExtension(
	Vans::VansActionGrantDesc& grant,
	std::string type,
	Vans::VansSerializedValue inputs)
{
	const auto found = std::find_if(grant.extensions.begin(), grant.extensions.end(),
		[&](const auto& extension) { return extension.type == type; });
	if (found == grant.extensions.end())
		grant.extensions.push_back({ std::move(type), std::move(inputs) });
	else
		found->inputs = std::move(inputs);
}

void AddHostTagInitializer(
	Vans::VansGameplayActionHostSetup& setup,
	std::string tag,
	std::uint32_t count = 1)
{
	setup.initializers.push_back({ "Gameplay.Tags.Initialize",
		Vans::VansSerializedValue::Object({
			{ "tag", Vans::VansSerializedValue::String(std::move(tag)) },
			{ "count", Vans::VansSerializedValue::Int(count) }
		}) });
}

void AddHostAttributeInitializer(
	Vans::VansGameplayActionHostSetup& setup,
	std::string attribute,
	double value)
{
	setup.initializers.push_back({ "Gameplay.Attributes.Initialize",
		Vans::VansSerializedValue::Object({
			{ "attribute", Vans::VansSerializedValue::String(std::move(attribute)) },
			{ "value", Vans::VansSerializedValue::Float(value) }
		}) });
}

bool BootstrapGameplayMemory(
	const std::vector<Vans::VansAssetRecord>& records,
	Vans::VansAssetObjectRepository& repository,
	std::string& error)
{
	const Vans::VansAssetObjectBootstrapResult result =
		Vans::VansAssetObjectBootstrapper::Publish(records, repository);
	if (result) return true;
	error = result.errors.empty()
		? "GAF memory bootstrap failed" : result.errors.front();
	return false;
}

const std::vector<Vans::VansActionServiceCapability>& TestActionCapabilities()
{
	static const std::vector<Vans::VansActionServiceCapability> capabilities{
		Vans::VansAnimationActionCapability(),
		Vans::VansAudioActionCapability(),
		Vans::VansVFXActionCapability(),
		Vans::VansCombatActionCapability(),
		Vans::VansPhysicsQueryActionCapability(),
		Vans::VansProjectileActionCapability(),
		Vans::VansCameraActionCapability(),
		Vans::VansNavigationActionCapability(),
		Vans::VansUIActionCapability()
	};
	return capabilities;
}

const Vans::VansActionServiceCapability* FindTestActionCapability(
	Vans::VansActionServiceId service)
{
	const auto& capabilities = TestActionCapabilities();
	const auto found = std::find_if(capabilities.begin(), capabilities.end(),
		[service](const auto& capability) { return capability.service == service; });
	return found == capabilities.end() ? nullptr : &*found;
}

std::vector<std::shared_ptr<Vans::VansFakeActionService>> CreateTestFakeActionServices()
{
	std::vector<std::shared_ptr<Vans::VansFakeActionService>> services;
	for (const auto& capability : TestActionCapabilities())
		services.push_back(std::make_shared<Vans::VansFakeActionService>(capability));
	return services;
}

std::shared_ptr<const Vans::IVansGameplayModuleContributor> MakeTestRuntimeContributor(
	std::string moduleName,
	std::vector<std::shared_ptr<Vans::IVansActionService>> services = {},
	Vans::VansGameplayModuleAssetCompilerContribution assetCompilerContribution = {},
	Vans::VansGameplayModuleAssetSchemaContribution assetSchemaContribution = {})
{
	return Vans::VansMakeGAFModuleContributor(
		Vans::VansMakeGAFModuleDescriptor(std::move(moduleName), "GAF Contract Module",
			{ "Core" }, {}, Vans::VansGAFModuleSource::Project),
		{}, {},
		[services = std::move(services)](
			Vans::VansGAFRuntimeRegistry& contribution,
			std::string& error)
		{
			for (const auto& service : services)
				if (!contribution.RegisterService(service, error)) return false;
			return true;
		}, std::move(assetCompilerContribution), std::move(assetSchemaContribution));
}

std::shared_ptr<const Vans::IVansGameplayModuleContributor> MakeProjectSchemaContributor(
	Vans::VansGAFProjectConfiguration configuration)
{
	return Vans::VansMakeGAFModuleContributor(
		Vans::VansMakeGAFModuleDescriptor("Project.Script", "Project Script GAF",
			{ "Core" }, {}, Vans::VansGAFModuleSource::Project),
		[configuration](Vans::VansGAFTypeRegistry& registry, std::string& error)
		{
			return configuration.RegisterConfiguredTypes(registry, error);
		},
		[configuration](Vans::VansGAFSchemaRegistry& registry, std::string& error)
		{
			return configuration.RegisterConfiguredSchemas(registry, error);
		},
		{});
}

class PassiveTimelineTestDriver final : public Vans::IVansActionSidecarDriver
{
public:
	bool Start(Vans::VansActionExecutionContext&, std::string&) override { return true; }
	bool TickFrame(Vans::VansActionExecutionContext&, std::string&) override { return true; }
	bool OnEvent(Vans::VansActionExecutionContext&,
		const Vans::VansActionEvent&, std::string&) override { return true; }
	void OnCancel(Vans::VansActionExecutionContext&,
		Vans::VansActionCancelReason) override {}
	void Finish(Vans::VansActionExecutionContext&, Vans::VansActionEndReason) override {}
	std::string_view StableName() const override { return "Timeline.Driver.Session.Test"; }
};

std::shared_ptr<const Vans::IVansGameplayModuleContributor> MakeTestTimelineContributor()
{
	return Vans::VansMakeGAFModuleContributor(
		Vans::VansMakeGAFModuleDescriptor("Timeline", "Timeline GAF Test Driver", { "Core" }),
		Vans::VansRegisterTimelineGAFTypes,
		Vans::VansRegisterTimelineGAFSchemas,
		[](Vans::VansGAFRuntimeRegistry& registry, std::string& error)
		{
			return registry.RegisterSidecarDriver("Timeline.Driver.Session",
				[](const Vans::VansCompiledActionRecord&)
				{ return std::make_unique<PassiveTimelineTestDriver>(); }, error);
		});
}

template<typename TService>
std::shared_ptr<const Vans::IVansGameplayModuleContributor> MakeTestRuntimeContributor(
	std::string moduleName,
	const std::vector<std::shared_ptr<TService>>& services)
{
	std::vector<std::shared_ptr<Vans::IVansActionService>> actionServices;
	actionServices.reserve(services.size());
	for (const auto& service : services) actionServices.push_back(service);
	return MakeTestRuntimeContributor(
		std::move(moduleName), std::move(actionServices));
}

bool LoadContractSkeletonFromModel(
	const std::filesystem::path& modelPath,
	VansGraphics::Skeleton& skeleton,
	std::string& error)
{
	Vans::VansAssetMeta meta;
	if (!Vans::VansAssetMetaStorage::Load(
		Vans::VansAssetMeta::MetaPathFor(modelPath), meta, error))
	{
		error = "Skeleton model metadata is required: " + error;
		return false;
	}
	return VansGraphics::VansSkinnedMeshLoader::LoadSkeletonFromModelAsset(
		modelPath.string(), Vans::ReadSkeletalMeshImportSettings(meta), skeleton, error);
}

std::shared_ptr<const VansGraphics::VansAnimationRigAsset> LoadRigForContract(
	const std::filesystem::path& path, std::string& error)
{
	auto rig = std::make_shared<VansGraphics::VansAnimationRigAsset>();
	if (!VansGraphics::VansAnimationRigStorage::Load(path, *rig, error))
		return {};
	return rig;
}

bool LoadAnimationClipAssetForContract(
	const std::filesystem::path& path,
	std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& outAsset,
	std::string& error)
{
	auto asset = std::make_shared<VansGraphics::VansAnimationClipAsset>();
	if (!VansGraphics::VansAnimationClipIO::Load(
		path.string(), asset->clip, asset->skeleton))
	{
		error = "Animation Clip cannot be loaded: " + path.string();
		return false;
	}
	outAsset = std::move(asset);
	return true;
}

VansGraphics::VansAnimatorMaskResolver ProjectMaskResolverForContract(const std::filesystem::path& project)
{
	return [project](const VansGraphics::VansAnimationLayerDefinition& layer,
		std::shared_ptr<const VansGraphics::VansBoneMaskAsset>& result, std::string& error)
	{
		auto mask = std::make_shared<VansGraphics::VansBoneMaskAsset>();
		if (!VansGraphics::VansBoneMaskStorage::Load(project / layer.maskPathHint, *mask, error)) return false;
		result = std::move(mask);
		return true;
	};
}

class ProbeCueAdapter final : public Vans::IVansGameplayCueAdapter
{
public:
	explicit ProbeCueAdapter(std::string stableName)
		: m_Name(std::move(stableName))
		, m_Id(Vans::VansMakeStableId<Vans::VansCueIdTag>(m_Name)) {}
	Vans::VansCueId CueId() const override { return m_Id; }
	std::string_view StableName() const override { return m_Name; }
	Vans::VansGameplayCueScope DefaultScope() const override
	{
		return Vans::VansGameplayCueScope::Target;
	}
	bool Execute(const Vans::VansGameplayCueKey&, Vans::VansGameplayCueScope,
		const Vans::VansGameplayCueParameters&, std::string& error) override
	{
		++executeCount;
		if (failExecute)
		{
			error = "probe Cue execution failed";
			return false;
		}
		return true;
	}
	Vans::VansGenerationHandle Add(const Vans::VansGameplayCueKey&, Vans::VansGameplayCueScope,
		const Vans::VansGameplayCueParameters& parameters, std::string&) override
	{
		++addCount;
		lastIntensity = parameters.intensity;
		return { nextResource++, 1 };
	}
	bool Update(Vans::VansGenerationHandle resource,
		const Vans::VansGameplayCueParameters& parameters, std::string&) override
	{
		if (!resource) return false;
		++updateCount;
		lastIntensity = parameters.intensity;
		return true;
	}
	bool Remove(Vans::VansGenerationHandle resource, std::string&) override
	{
		if (!resource) return false;
		++removeCount;
		return true;
	}

	std::string m_Name;
	Vans::VansCueId m_Id;
	std::uint32_t nextResource = 0;
	int executeCount = 0;
	int addCount = 0;
	int updateCount = 0;
	int removeCount = 0;
	double lastIntensity = 0.0;
	bool failExecute = false;
};

class ProbeAcquireTargets final : public Vans::IVansTargetingStepHandler
{
public:
	Vans::VansActionGraphNodeTypeId TypeId() const override
	{
		return Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Targeting.TestAcquire");
	}
	std::string_view StableName() const override { return "Targeting.TestAcquire"; }
	bool BeginsPipeline() const override { return true; }
	bool Execute(const Vans::VansTargetingStep&, const Vans::VansActionContext&,
		std::vector<Vans::VansTargetDataValue>& values, std::string&) const override
	{
		values.push_back(Vans::VansEntityHandle{ 1, 1 });
		values.push_back(Vans::VansEntityHandle{ 2, 1 });
		values.push_back(Vans::VansEntityHandle{ 3, 1 });
		return true;
	}
};

class ProbeLimitTargets final : public Vans::IVansTargetingStepHandler
{
public:
	Vans::VansActionGraphNodeTypeId TypeId() const override
	{
		return Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Targeting.TestLimit");
	}
	std::string_view StableName() const override { return "Targeting.TestLimit"; }
	bool Execute(const Vans::VansTargetingStep&, const Vans::VansActionContext&,
		std::vector<Vans::VansTargetDataValue>& values, std::string&) const override
	{
		if (values.size() > 1) values.resize(1);
		return true;
	}
};

class ProbeActionService final : public Vans::IVansActionService
{
public:
	ProbeActionService()
	{
		capability.service = Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Probe");
		capability.stableName = "Service.Probe";
		Vans::VansActionCommandSchema command;
		command.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Probe.Run");
		command.stableName = "Probe.Run";
		command.resourcePolicy = Vans::VansActionCommandResourcePolicy::Create;
		capability.commandSchemas.push_back(std::move(command));
	}
	const Vans::VansActionServiceCapability& Capability() const override { return capability; }
	Vans::VansActionCommandResult Execute(const Vans::VansActionCommand& command) override
	{
		++executeCount;
		lastCommand = command.stableName;
		return { Vans::VansActionError::None, { 4, 1 },
			Vans::VansSerializedValue::Object({}), {} };
	}
	bool Release(Vans::VansGenerationHandle resource, std::string&) override
	{
		if (!resource) return false;
		++releaseCount;
		return true;
	}

	Vans::VansActionServiceCapability capability;
	int executeCount = 0;
	int releaseCount = 0;
	std::string lastCommand;
};

struct ProbeExecutorState
{
	int tickCount = 0;
	int eventCount = 0;
	int finishCount = 0;
};

struct ProbeSidecarState
{
	int startCount = 0;
	int frameTickCount = 0;
	int eventCount = 0;
	int cancelCount = 0;
	int finishCount = 0;
	Vans::VansActionCancelReason lastCancel = Vans::VansActionCancelReason::User;
};

class ProbeSidecarDriver final : public Vans::IVansActionSidecarDriver
{
public:
	explicit ProbeSidecarDriver(std::shared_ptr<ProbeSidecarState> state)
		: m_State(std::move(state)) {}
	bool Start(Vans::VansActionExecutionContext&, std::string&) override
	{
		++m_State->startCount;
		return true;
	}
	bool TickFrame(Vans::VansActionExecutionContext&, std::string&) override
	{
		++m_State->frameTickCount;
		return true;
	}
	bool OnEvent(Vans::VansActionExecutionContext&,
		const Vans::VansActionEvent&, std::string&) override
	{
		++m_State->eventCount;
		return true;
	}
	void OnCancel(Vans::VansActionExecutionContext&,
		Vans::VansActionCancelReason reason) override
	{
		++m_State->cancelCount;
		m_State->lastCancel = reason;
	}
	void Finish(Vans::VansActionExecutionContext&, Vans::VansActionEndReason) override
	{
		++m_State->finishCount;
	}
	std::string_view StableName() const override { return "Test.Sidecar"; }
private:
	std::shared_ptr<ProbeSidecarState> m_State;
};

class ProbeRunningExecutor final : public Vans::IVansActionExecutor
{
public:
	explicit ProbeRunningExecutor(std::shared_ptr<ProbeExecutorState> state)
		: m_State(std::move(state)) {}
	Vans::VansActionExecutorResult Start(Vans::VansActionExecutionContext&) override
	{
		return { Vans::VansActionExecutorStatus::Waiting };
	}
	Vans::VansActionExecutorResult Tick(Vans::VansActionExecutionContext&) override
	{
		return { ++m_State->tickCount >= 2 ? Vans::VansActionExecutorStatus::Succeeded :
			Vans::VansActionExecutorStatus::Running };
	}
	bool RequestCancel(Vans::VansActionExecutionContext&, Vans::VansActionCancelReason) override
	{
		return true;
	}
	void OnEvent(Vans::VansActionExecutionContext&, const Vans::VansActionEvent&) override
	{
		++m_State->eventCount;
	}
	void Finish(Vans::VansActionExecutionContext&, Vans::VansActionEndReason) override
	{
		++m_State->finishCount;
	}
private:
	std::shared_ptr<ProbeExecutorState> m_State;
};

class ProbeFailExecutor final : public Vans::IVansActionExecutor
{
public:
	Vans::VansActionExecutorResult Start(Vans::VansActionExecutionContext&) override
	{
		return { Vans::VansActionExecutorStatus::Failed,
			Vans::VansActionError::Execution, "requested failure" };
	}
	Vans::VansActionExecutorResult Tick(Vans::VansActionExecutionContext&) override
	{
		return { Vans::VansActionExecutorStatus::Failed,
			Vans::VansActionError::Execution, "requested failure" };
	}
	bool RequestCancel(Vans::VansActionExecutionContext&, Vans::VansActionCancelReason) override
	{
		return true;
	}
	void OnEvent(Vans::VansActionExecutionContext&, const Vans::VansActionEvent&) override {}
	void Finish(Vans::VansActionExecutionContext&, Vans::VansActionEndReason) override {}
};

class ProbeGraphImmediateNode final : public Vans::IVansActionGraphNodeHandler
{
public:
	Vans::VansActionGraphNodeTypeId TypeId() const override
	{
		return Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Graph.Probe.Immediate");
	}
	std::string_view StableName() const override { return "Graph.Probe.Immediate"; }
	Vans::VansActionGraphNodeResult Start(Vans::VansActionExecutionContext&,
		const Vans::VansCompiledActionGraphNode&, Vans::VansSerializedValue&) const override
	{
		return { Vans::VansActionGraphNodeStatus::Succeeded, "Success" };
	}
	Vans::VansActionGraphNodeResult Tick(Vans::VansActionExecutionContext&,
		const Vans::VansCompiledActionGraphNode&, Vans::VansSerializedValue&) const override
	{
		return { Vans::VansActionGraphNodeStatus::Succeeded, "Success" };
	}
	void Cancel(Vans::VansActionExecutionContext&, const Vans::VansCompiledActionGraphNode&,
		Vans::VansSerializedValue&) const override {}
};

class ProbeGraphWaitNode final : public Vans::IVansActionGraphNodeHandler
{
public:
	Vans::VansActionGraphNodeTypeId TypeId() const override
	{
		return Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Graph.Probe.Wait");
	}
	std::string_view StableName() const override { return "Graph.Probe.Wait"; }
	Vans::VansActionGraphNodeResult Start(Vans::VansActionExecutionContext&,
		const Vans::VansCompiledActionGraphNode&, Vans::VansSerializedValue& state) const override
	{
		state = Vans::VansSerializedValue::Int(0);
		return { Vans::VansActionGraphNodeStatus::Waiting };
	}
	Vans::VansActionGraphNodeResult Tick(Vans::VansActionExecutionContext&,
		const Vans::VansCompiledActionGraphNode&, Vans::VansSerializedValue& state) const override
	{
		++state.intValue;
		return { Vans::VansActionGraphNodeStatus::Succeeded, "Success" };
	}
	void Cancel(Vans::VansActionExecutionContext&, const Vans::VansCompiledActionGraphNode&,
		Vans::VansSerializedValue&) const override {}
};
}

bool TestGAFGameplayTagsContract()
{
	Vans::VansGameplayTagDictionary recoverableDictionary;
	std::string error;
	if (!recoverableDictionary.Register("State.Combat", "战斗状态", false, {}, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(!recoverableDictionary.Seal(error) &&
		recoverableDictionary.Version() == 0 && !recoverableDictionary.IsSealed(),
		"Gameplay Tag Seal published state after validation failed")) return false;
	if (!recoverableDictionary.Register("State", "运行时状态", false, {}, error) ||
		!recoverableDictionary.Seal(error)) return ExpectGAF(false, error.c_str());

	Vans::VansGameplayTagDictionary dictionary;
	if (!dictionary.Register("State", "运行时状态", false, {}, error))
		return ExpectGAF(false, error.c_str());
	const std::optional<Vans::VansGameplayTagId> stateBeforeRegistration =
		dictionary.FindId("State");
	const std::vector<Vans::VansGameplayTagDefinition> snapshotBeforeRegistration =
		dictionary.Snapshot();
	if (!dictionary.Register("State.Combat", "战斗状态", false, {}, error) ||
		!dictionary.Register("State.Combat.Aiming", "瞄准状态", false, {}, error) ||
		!dictionary.Register("State.Combat.LegacyAim", "旧瞄准状态", true,
			"State.Combat.Aiming", error) || !dictionary.Seal(error))
	{
		return ExpectGAF(false, error.c_str());
	}
	const std::optional<Vans::VansGameplayTagId> state = dictionary.FindId("State");
	const std::optional<Vans::VansGameplayTagId> aiming =
		dictionary.FindId("State.Combat.Aiming");
	if (!ExpectGAF(stateBeforeRegistration && state && aiming &&
		*stateBeforeRegistration == *state && snapshotBeforeRegistration.size() == 1 &&
		snapshotBeforeRegistration.front().name == "State" &&
		dictionary.Snapshot().size() == 4 &&
		dictionary.FindName(*state) == std::optional<std::string>{ "State" } &&
		!dictionary.FindName(Vans::VansGameplayTagId{}) &&
		dictionary.IsDescendantOrEqual(*aiming, *state),
		"层级 Tag 关系错误")) return false;
	Vans::VansGameplayTagContainer container(&dictionary);
	if (!container.Add(*aiming, 11) || !container.Add(*aiming, 12, 2)) return false;
	if (!ExpectGAF(container.CountExact(*aiming) == 3 && container.Has(*state),
		"Tag 来源计数错误")) return false;
	Vans::VansGameplayTagQuery query;
	query.all.push_back(*state);
	query.none.push_back(*dictionary.FindId("State.Combat.LegacyAim"));
	if (!ExpectGAF(container.Matches(query), "TagQuery 匹配错误")) return false;
	if (!ExpectGAF(container.RemoveSource(11) == 1 && container.CountExact(*aiming) == 2,
		"按来源移除 Tag 错误")) return false;
	container.Clear();
	if (!ExpectGAF(!container.Has(*aiming),
		"Tag container clear did not release source counts")) return false;
	Vans::VansGameplayTagContainer capacityContainer(&dictionary);
	const std::uint32_t maximumCount = (std::numeric_limits<std::uint32_t>::max)();
	if (!capacityContainer.Add(*aiming, 21, maximumCount) ||
		!ExpectGAF(!capacityContainer.Add(*aiming, 21),
			"Tag container accepted a same-source count overflow") ||
		!ExpectGAF(!capacityContainer.Add(*aiming, 22),
			"Tag container accepted an aggregate count overflow") ||
		!ExpectGAF(capacityContainer.CountExact(*aiming) == maximumCount &&
			capacityContainer.Snapshot() ==
				std::vector<std::pair<Vans::VansGameplayTagId, std::uint32_t>>{
					{ *aiming, maximumCount } },
			"Rejected Tag count overflow changed the exact count or snapshot") ||
		!ExpectGAF(capacityContainer.RemoveSource(22) == 0,
			"Rejected Tag count overflow leaked a source entry")) return false;
	return ExpectGAF(capacityContainer.RemoveSource(21) == 1 &&
		capacityContainer.CountExact(*aiming) == 0,
		"Tag source cleanup did not release a maximum count");
}

bool TestGAFAttributesContract()
{
	Vans::VansAttributeRegistry registry;
	Vans::VansAttributeDefinition health;
	health.name = "Character.Health";
	health.defaultValue = 100.0;
	health.minimum = 0.0;
	health.maximum = 200.0;
	health.hasMinimum = true;
	health.hasMaximum = true;
	std::string error;
	Vans::VansAttributeRegistry invalidRegistry;
	Vans::VansAttributeDefinition invalidHealth = health;
	invalidHealth.defaultValue = 201.0;
	if (!ExpectGAF(!invalidRegistry.Register(invalidHealth, error),
		"Attribute registry accepted a default outside its declared range")) return false;
	error.clear();
	if (!registry.Register(health, error) || !registry.Seal(error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansAttributeId healthId = registry.Definitions().front().id;
	Vans::VansAttributeService attributes(&registry);
	if (!attributes.InitializeDefaults(error)) return ExpectGAF(false, error.c_str());
	const Vans::VansAttributeBaseResult clampedBase = attributes.ApplyBase(
		healthId, Vans::VansAttributeBaseOperation::Set, 250.0);
	if (!clampedBase ||
		!ExpectGAF(clampedBase.clamped &&
			std::abs(attributes.Base(healthId) - 200.0) < 0.0001,
			"Attribute base mutation did not clamp to its declared range") ||
		!ExpectGAF(!attributes.ApplyBase(healthId, Vans::VansAttributeBaseOperation::Set,
			201.0, Vans::VansAttributeBoundsPolicy::Reject) &&
			std::abs(attributes.Base(healthId) - 200.0) < 0.0001,
			"Attribute reject policy changed an out-of-range base") ||
		!attributes.ApplyBase(healthId, Vans::VansAttributeBaseOperation::Set, 150.0))
		return false;
	Vans::VansAttributeModifierDesc additive;
	additive.attribute = healthId;
	additive.magnitude = 10.0;
	additive.source = 1;
	const auto additiveHandle = attributes.AddModifier(additive);
	Vans::VansAttributeModifierDesc multiplier;
	multiplier.attribute = healthId;
	multiplier.operation = Vans::VansAttributeModifierOperation::Multiplicative;
	multiplier.magnitude = 2.0;
	multiplier.source = 2;
	const auto multiplierHandle = attributes.AddModifier(multiplier);
	if (!ExpectGAF(additiveHandle && multiplierHandle &&
		std::abs(attributes.Current(healthId) - 200.0) < 0.0001,
		"Attribute 聚合顺序或 Clamp 错误")) return false;
	Vans::VansAttributeModifierDesc overrideValue;
	overrideValue.attribute = healthId;
	overrideValue.operation = Vans::VansAttributeModifierOperation::Override;
	overrideValue.magnitude = 50.0;
	overrideValue.priority = 100;
	overrideValue.source = 3;
	const auto overrideHandle = attributes.AddModifier(overrideValue);
	if (!ExpectGAF(std::abs(attributes.Current(healthId) - 50.0) < 0.0001,
		"Attribute Override 阶段错误")) return false;
	Vans::VansAttributeModifierDesc laterOverride = overrideValue;
	laterOverride.magnitude = 60.0;
	const auto laterOverrideHandle = attributes.AddModifier(laterOverride);
	overrideValue.magnitude = 70.0;
	if (!ExpectGAF(laterOverrideHandle &&
		attributes.UpdateModifier(overrideHandle, overrideValue) &&
		std::abs(attributes.Current(healthId) - 60.0) < 0.0001,
		"Attribute modifier ties did not preserve deterministic insertion order") ||
		!attributes.RemoveModifier(laterOverrideHandle) ||
		!ExpectGAF(std::abs(attributes.Current(healthId) - 70.0) < 0.0001,
			"Attribute modifier tie removal did not reveal the previous Override")) return false;
	if (!attributes.RemoveModifier(overrideHandle) || attributes.RemoveModifier(overrideHandle))
		return ExpectGAF(false, "Attribute modifier generation handle 未阻止重复释放");
	if (!attributes.RemoveModifier(multiplierHandle)) return false;
	if (!ExpectGAF(std::abs(attributes.Current(healthId) - 160.0) < 0.0001,
		"Attribute modifier 移除后未重算")) return false;
	const auto snapshot = attributes.CaptureBases();
	if (!attributes.ApplyBase(healthId, Vans::VansAttributeBaseOperation::Set, 20.0))
		return false;
	auto invalidSnapshot = snapshot;
	invalidSnapshot.front().value = 201.0;
	if (!ExpectGAF(!attributes.RestoreBases(invalidSnapshot) &&
		std::abs(attributes.Base(healthId) - 20.0) < 0.0001,
		"Attribute snapshot accepted an out-of-range base or partially restored state") ||
		!attributes.RestoreBases(snapshot)) return false;
	return ExpectGAF(std::abs(attributes.Current(healthId) - 160.0) < 0.0001 &&
		attributes.RemoveModifier(additiveHandle), "Attribute snapshot 恢复错误");
}

bool TestGAFCuesAndEffectsContract()
{
	Vans::VansGameplayTagDictionary tagDictionary;
	std::string error;
	if (!tagDictionary.Register("Effect", {}, false, {}, error) ||
		!tagDictionary.Register("Effect.Active", {}, false, {}, error) ||
		!tagDictionary.Seal(error)) return ExpectGAF(false, error.c_str());
	Vans::VansGameplayTagContainer tags(&tagDictionary);

	Vans::VansAttributeRegistry attributeRegistry;
	Vans::VansAttributeDefinition health;
	health.name = "Character.Health";
	health.defaultValue = 100.0;
	health.minimum = 0.0;
	health.hasMinimum = true;
	Vans::VansAttributeDefinition power;
	power.name = "Character.Power";
	power.defaultValue = 4.0;
	if (!attributeRegistry.Register(health, error) ||
		!attributeRegistry.Register(power, error) || !attributeRegistry.Seal(error)) return false;
	Vans::VansAttributeService attributes(&attributeRegistry);
	if (!attributes.InitializeDefaults(error)) return false;
	const Vans::VansAttributeId healthId = attributeRegistry.Definitions().front().id;
	const Vans::VansAttributeId powerId = attributeRegistry.Definitions()[1].id;

	using BaseOp = Vans::VansEffectModifierOperation;
	struct BaseCase
	{
		BaseOp operation;
		double magnitude, instant, stacked;
		bool ordered = false, invalid = false;
	};
	const BaseCase baseCases[] = {
		{BaseOp::Add, 3.0, 106.0, 115.0},
		{BaseOp::Multiply, 3.0, 600.0, 5400.0},
		{BaseOp::Set, 3.0, 6.0, 9.0},
		{BaseOp::Add, -200.0, 0.0, 0.0},
		{BaseOp::Multiply, -200.0, 0.0, 24000000.0},
		{BaseOp::Set, -200.0, 0.0, 0.0},
		{BaseOp::Set, 0.0, 144.0, 2160.0, true},
		{static_cast<BaseOp>(255), 3.0, 100.0, 100.0, false, true}
	};
	for (bool periodic : {false, true})
		for (const auto& fixture : baseCases)
		{
			Vans::VansAttributeService baseAttributes(&attributeRegistry);
			if (!baseAttributes.InitializeDefaults(error)) return false;
			Vans::VansGameplayEffectService baseEffects(&baseAttributes, &tags, nullptr);
			auto baseDefinition = std::make_shared<Vans::VansEffectDefinition>();
			baseDefinition->name = "Effect.BaseOperationContract";
			baseDefinition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(baseDefinition->name);
			baseDefinition->modifiers.push_back({powerId,
				Vans::VansEffectModifierApplication::Base, BaseOp::Add, 1.0});
			if (fixture.ordered)
				baseDefinition->modifiers.insert(baseDefinition->modifiers.end(), {
					{healthId, Vans::VansEffectModifierApplication::Base, BaseOp::Set, 10.0},
					{healthId, Vans::VansEffectModifierApplication::Base, BaseOp::Add, 2.0},
					{healthId, Vans::VansEffectModifierApplication::Base, BaseOp::Multiply, 3.0}});
			else
				baseDefinition->modifiers.push_back({healthId,
					Vans::VansEffectModifierApplication::Base, fixture.operation, fixture.magnitude});
			if (periodic)
			{
				baseDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
				baseDefinition->durationSeconds = 1.0;
				baseDefinition->periodSeconds = 0.25;
				baseDefinition->stackingPolicy = Vans::VansEffectStackingPolicy::AggregateByTarget;
				baseDefinition->maximumStacks = 2;
			}
			Vans::VansEffectSpec baseSpec;
			baseSpec.definition = baseDefinition;
			baseSpec.source = 1;
			baseSpec.level = 2.0;
			const auto applied = baseEffects.Apply(baseSpec);
			bool succeeded = bool(applied);
			auto failure = applied.error;
			std::string message = applied.message;
			if (periodic)
			{
				baseSpec.level = 3.0;
				if (!ExpectGAF(applied && baseEffects.Apply(baseSpec) &&
					baseAttributes.Base(healthId) == 100.0 && baseAttributes.Base(powerId) == 4.0,
					"Periodic base operation ran before its pulse")) return false;
				const auto tick = baseEffects.Tick(0.25);
				succeeded = bool(tick); failure = tick.error; message = tick.message;
			}
			if (!ExpectGAF(succeeded != fixture.invalid &&
				baseAttributes.Base(healthId) == (periodic ? fixture.stacked : fixture.instant) &&
				baseAttributes.Base(powerId) == (fixture.invalid ? 4.0 : periodic ? 9.0 : 6.0),
				"Effect base operation, level, stack aggregation, ordering, clamp or rollback changed")) return false;
			if (fixture.invalid && !ExpectGAF(failure == Vans::VansActionError::Execution &&
				message == (periodic ? "Effect stack modifier references an unavailable Attribute" :
					"Effect modifier references an unavailable Attribute") && baseEffects.ActiveCount() == 0,
				"Invalid base operation changed its diagnostic or leaked an active Effect")) return false;
			baseEffects.Clear();
		}
	std::cout << "EFFECT_BASE_OPERATION_PASS cases=16\n";

	auto adapter = std::make_shared<ProbeCueAdapter>("Cue.Effect.Active");
	Vans::VansGameplayCueRegistry cueRegistry;
	if (!cueRegistry.Register(adapter, error) || !cueRegistry.Seal(false, error)) return false;
	Vans::VansGameplayCueService boundedCues(&cueRegistry, 2);
	Vans::VansGameplayCueParameters cueParameters;
	const Vans::VansGameplayCueKey cueKey{ 8, adapter->CueId(), 21, 1 };
	const Vans::VansGameplayCueKey otherProducer{ 8, adapter->CueId(), 22, 1 };
	const Vans::VansGameplayCueKey nextKey{ 8, adapter->CueId(), 21, 2 };
	if (!ExpectGAF(
		boundedCues.Execute(cueKey, Vans::VansGameplayCueScope::Target,
			cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Executed &&
		boundedCues.Execute(otherProducer, Vans::VansGameplayCueScope::Target,
			cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Executed &&
		boundedCues.Execute(cueKey, Vans::VansGameplayCueScope::Target,
			cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Suppressed &&
		boundedCues.Execute(nextKey, Vans::VansGameplayCueScope::Target,
			cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Executed &&
		boundedCues.Execute(cueKey, Vans::VansGameplayCueScope::Target,
			cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Executed &&
		adapter->executeCount == 4,
		"Gameplay Cue identity or bounded execution history is incorrect")) return false;
	const Vans::VansGameplayCueKey failedKey{ 8, adapter->CueId(), 21, 3 };
	adapter->failExecute = true;
	if (!ExpectGAF(boundedCues.Execute(failedKey, Vans::VansGameplayCueScope::Target,
		cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Failed,
		"Failed Gameplay Cue execution was reported as successful")) return false;
	adapter->failExecute = false;
	if (!ExpectGAF(boundedCues.Execute(failedKey, Vans::VansGameplayCueScope::Target,
		cueParameters, error) == Vans::VansGameplayCueExecuteStatus::Executed,
		"Failed Gameplay Cue execution polluted the deduplication history")) return false;
	adapter->executeCount = 0;
	Vans::VansGameplayCueService cues(&cueRegistry);
	Vans::VansTargetDataStore targetData;
	Vans::VansGameplayEffectService effects(&attributes, &tags, &cues, &targetData);
	auto invalidPolicyDefinition = std::make_shared<Vans::VansEffectDefinition>();
	invalidPolicyDefinition->id =
		Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.InvalidPolicy");
	invalidPolicyDefinition->name = "Effect.InvalidPolicy";
	invalidPolicyDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Infinite;
	invalidPolicyDefinition->durationSeconds = 1.0;
	invalidPolicyDefinition->executePeriodicOnApply = true;
	invalidPolicyDefinition->overflowPolicy = Vans::VansEffectOverflowPolicy::ReplaceOldest;
	invalidPolicyDefinition->maximumStacks = 2;
	invalidPolicyDefinition->refreshDurationOnStack = true;
	invalidPolicyDefinition->resetPeriodOnStack = true;
	invalidPolicyDefinition->grantedTags.push_back(*tagDictionary.FindId("Effect.Active"));
	invalidPolicyDefinition->persistentCues.push_back(adapter->CueId());
	invalidPolicyDefinition->periodicCues.push_back(adapter->CueId());
	invalidPolicyDefinition->removeCues.push_back(adapter->CueId());
	const Vans::VansEffectPolicyValidation policyIssues =
		Vans::VansValidateEffectPolicy(*invalidPolicyDefinition);
	const auto hasPolicyIssue = [&policyIssues](Vans::VansEffectPolicyField field)
	{
		return std::any_of(policyIssues.begin(), policyIssues.end(),
			[field](const Vans::VansEffectPolicyIssue& issue) { return issue.field == field; });
	};
	Vans::VansEffectSpec invalidPolicySpec;
	invalidPolicySpec.definition = invalidPolicyDefinition;
	invalidPolicySpec.source = 76;
	const std::size_t activeBeforeInvalidPolicy = effects.ActiveCount();
	const Vans::VansEffectApplicationResult invalidPolicy = effects.Apply(invalidPolicySpec);
	if (!ExpectGAF(hasPolicyIssue(Vans::VansEffectPolicyField::DurationSeconds) &&
		hasPolicyIssue(Vans::VansEffectPolicyField::ExecutePeriodicOnApply) &&
		hasPolicyIssue(Vans::VansEffectPolicyField::OverflowPolicy) &&
		hasPolicyIssue(Vans::VansEffectPolicyField::MaximumStacks) &&
		hasPolicyIssue(Vans::VansEffectPolicyField::RefreshDuration) &&
		hasPolicyIssue(Vans::VansEffectPolicyField::ResetPeriod) &&
		hasPolicyIssue(Vans::VansEffectPolicyField::PeriodicCues) &&
		!invalidPolicy && invalidPolicy.error == Vans::VansActionError::InvalidDefinition &&
		effects.ActiveCount() == activeBeforeInvalidPolicy,
		"Effect policy matrix accepted fields that have no runtime semantics")) return false;
	auto definition = std::make_shared<Vans::VansEffectDefinition>();
	definition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.PeriodicDamage");
	definition->name = "Effect.PeriodicDamage";
	definition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	definition->durationSeconds = 1.0;
	definition->periodSeconds = 0.25;
	definition->stackingPolicy = Vans::VansEffectStackingPolicy::AggregateBySource;
	definition->maximumStacks = 2;
	definition->grantedTags.push_back(*tagDictionary.FindId("Effect.Active"));
	definition->modifiers.push_back({ healthId,
		Vans::VansEffectModifierApplication::Base,
		Vans::VansEffectModifierOperation::Add, -10.0, 0 });
	definition->persistentCues.push_back(adapter->CueId());
	definition->periodicCues.push_back(adapter->CueId());
	Vans::VansEffectSpec spec;
	spec.definition = definition;
	spec.source = 77;
	spec.context.correlationId = 9;
	const auto first = effects.Apply(spec);
	const auto second = effects.Apply(spec);
	if (!ExpectGAF(first && first.active && second && second.stacked && second.active == first.active &&
		effects.ActiveCount() == 1 && std::abs(attributes.Current(healthId) - 100.0) < 0.0001 &&
		tags.CountExact(*tagDictionary.FindId("Effect.Active")) == 2 &&
		adapter->addCount == 1 && adapter->updateCount == 1 && adapter->lastIntensity == 2.0,
		"Periodic Effect incorrectly installed a persistent Attribute modifier")) return false;
	const auto overflow = effects.Apply(spec);
	if (!ExpectGAF(!overflow && overflow.error == Vans::VansActionError::Rejected,
		"Effect overflow policy 未阻止超限堆叠")) return false;
	effects.Tick(0.25);
	if (!ExpectGAF(std::abs(attributes.Base(healthId) - 80.0) < 0.0001 && adapter->executeCount == 1,
		"Periodic Effect 未按堆叠数执行")) return false;
	effects.Tick(0.8);
	if (!ExpectGAF(effects.ActiveCount() == 0 && std::abs(attributes.Current(healthId) - 20.0) < 0.0001 &&
		!tags.Has(*tagDictionary.FindId("Effect.Active")) && cues.ActiveCount() == 0 &&
		adapter->executeCount == 4 && adapter->removeCount == 1,
		"Periodic Effect did not catch up every pulse through its exact expiration boundary")) return false;
	if (!ExpectGAF(!effects.Remove(first.active, error), "过期 Effect handle 仍然可用")) return false;
	auto replaceDefinition = std::make_shared<Vans::VansEffectDefinition>();
	replaceDefinition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.ReplaceOldest");
	replaceDefinition->name = "Effect.ReplaceOldest";
	replaceDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	replaceDefinition->durationSeconds = 10.0;
	replaceDefinition->stackingPolicy = Vans::VansEffectStackingPolicy::AggregateByTarget;
	replaceDefinition->overflowPolicy = Vans::VansEffectOverflowPolicy::ReplaceOldest;
	replaceDefinition->maximumStacks = 2;
	replaceDefinition->modifiers.push_back({ healthId,
		Vans::VansEffectModifierApplication::Persistent,
		Vans::VansEffectModifierOperation::Add, 10.0, 0 });
	Vans::VansEffectSpec replaceSpec;
	replaceSpec.definition = replaceDefinition;
	replaceSpec.source = 1;
	replaceSpec.level = 1.0;
	const auto replacement = effects.Apply(replaceSpec);
	replaceSpec.source = 2;
	replaceSpec.level = 2.0;
	const auto stackedReplacement = effects.Apply(replaceSpec);
	replaceSpec.source = 3;
	replaceSpec.level = 3.0;
	const auto overflowReplacement = effects.Apply(replaceSpec);
	if (!ExpectGAF(replacement && stackedReplacement && overflowReplacement &&
		replacement.active == stackedReplacement.active &&
		replacement.active == overflowReplacement.active &&
		std::abs(attributes.Current(healthId) - 70.0) < 0.0001 &&
		effects.Snapshot().front().stacks == 2 && effects.Snapshot().front().source == 3,
		"ReplaceOldest did not preserve per-source and per-level stack contributions")) return false;
	if (!effects.Remove(replacement.active, error)) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(std::abs(attributes.Current(healthId) - 20.0) < 0.0001,
		"Stacked Effect cleanup did not restore the aggregated Attribute state")) return false;
	auto budgetDefinition = std::make_shared<Vans::VansEffectDefinition>();
	budgetDefinition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.BudgetProbe");
	budgetDefinition->name = "Effect.BudgetProbe";
	budgetDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	budgetDefinition->durationSeconds = 10.0;
	Vans::VansEffectSpec budgetSpec;
	budgetSpec.definition = budgetDefinition;
	budgetSpec.source = 91;
	Vans::VansGAFPerformanceBudget effectBudget;
	effectBudget.maximumEffectsPerHost = 1;
	Vans::VansGameplayEffectService budgetEffects(
		&attributes, &tags, &cues, nullptr, effectBudget);
	const Vans::VansEffectApplicationResult budgetFirst = budgetEffects.Apply(budgetSpec);
	const Vans::VansEffectApplicationResult budgetBlocked = budgetEffects.Apply(budgetSpec);
	if (!ExpectGAF(budgetFirst && !budgetBlocked &&
		budgetBlocked.error == Vans::VansActionError::Budget,
		"Active Effect budget did not reject a distinct duration Effect")) return false;
	if (!budgetEffects.Remove(budgetFirst.active, error)) return false;
	if (!ExpectGAF(static_cast<bool>(budgetEffects.Apply(budgetSpec)),
		"Active Effect budget capacity was not restored after removal")) return false;

	Vans::VansGAFPerformanceBudget periodicBudget;
	periodicBudget.minimumEffectPeriodSeconds = 0.001;
	periodicBudget.maximumEffectPulsesPerTick = 2;
	Vans::VansGameplayEffectService periodicEffects(
		&attributes, &tags, &cues, nullptr, periodicBudget);
	auto tooFastDefinition = std::make_shared<Vans::VansEffectDefinition>();
	tooFastDefinition->id =
		Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.TooFast");
	tooFastDefinition->name = "Effect.TooFast";
	tooFastDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	tooFastDefinition->durationSeconds = 1.0;
	tooFastDefinition->periodSeconds = 0.0005;
	Vans::VansEffectSpec tooFastSpec;
	tooFastSpec.definition = tooFastDefinition;
	tooFastSpec.source = 92;
	const Vans::VansEffectApplicationResult tooFast = periodicEffects.Apply(tooFastSpec);
	if (!ExpectGAF(!tooFast && tooFast.error == Vans::VansActionError::InvalidDefinition &&
		periodicEffects.ActiveCount() == 0,
		"Effect service accepted a period below the project minimum")) return false;
	Vans::VansEffectRegistry periodicRegistry;
	if (!periodicRegistry.Register(tooFastDefinition, error) ||
		!ExpectGAF(!periodicRegistry.ValidatePerformanceBudget(periodicBudget, error),
			"Effect registry did not reject an asset below the project minimum period"))
		return false;

	auto pulseDefinition = std::make_shared<Vans::VansEffectDefinition>();
	pulseDefinition->id =
		Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.PulseBudget");
	pulseDefinition->name = "Effect.PulseBudget";
	pulseDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	pulseDefinition->durationSeconds = 1.0;
	pulseDefinition->periodSeconds = 0.01;
	pulseDefinition->modifiers.push_back({ healthId,
		Vans::VansEffectModifierApplication::Base,
		Vans::VansEffectModifierOperation::Add, -1.0, 0 });
	Vans::VansEffectSpec pulseSpec;
	pulseSpec.definition = pulseDefinition;
	pulseSpec.source = 93;
	const double pulseBase = attributes.Base(healthId);
	const Vans::VansEffectApplicationResult pulse = periodicEffects.Apply(pulseSpec);
	const Vans::VansEffectTickResult pulseTick = periodicEffects.Tick(0.05);
	if (!ExpectGAF(pulse && !pulseTick &&
		pulseTick.error == Vans::VansActionError::Budget &&
		pulseTick.effect == pulse.active && pulseTick.executedPulses == 2 &&
		pulseTick.removedEffects == 1 && periodicEffects.ActiveCount() == 0 &&
		std::abs(attributes.Base(healthId) - (pulseBase - 2.0)) < 0.0001,
		"Effect Tick did not report and remove a pulse budget overflow")) return false;
	if (!attributes.ApplyBase(healthId,
		Vans::VansAttributeBaseOperation::Set, pulseBase)) return false;

	const auto makeInstantEffect = [](const char* name, Vans::VansEffectModifier modifier)
	{
		auto value = std::make_shared<Vans::VansEffectDefinition>();
		value->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(name);
		value->name = name;
		value->modifiers.push_back(std::move(modifier));
		return value;
	};
	Vans::VansEffectModifier callerModifier;
	callerModifier.attribute = healthId;
	callerModifier.magnitudeSource = Vans::VansEffectMagnitudeSource::SetByCaller;
	callerModifier.setByCallerField =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Damage");
	callerModifier.coefficient = 2.0;
	Vans::VansEffectSpec callerSpec;
	callerSpec.definition = makeInstantEffect("Effect.SetByCaller", callerModifier);
	callerSpec.source = 101;
	if (!ExpectGAF(!effects.Apply(callerSpec),
		"SetByCaller Effect accepted a missing caller value")) return false;
	callerSpec.setByCaller.emplace(callerModifier.setByCallerField, 3.0);
	if (!ExpectGAF(effects.Apply(callerSpec) &&
		std::abs(attributes.Base(healthId) - 26.0) < 0.0001,
		"SetByCaller Effect did not resolve and scale its caller value")) return false;

	Vans::VansEffectModifier contextModifier;
	contextModifier.attribute = healthId;
	contextModifier.magnitudeSource = Vans::VansEffectMagnitudeSource::ContextPayload;
	contextModifier.contextPayloadPath = "/bonus";
	Vans::VansEffectSpec contextSpec;
	contextSpec.definition = makeInstantEffect("Effect.ContextPayload", contextModifier);
	contextSpec.source = 102;
	contextSpec.context.SetSerialized(Vans::VansActionContextSlots::Payload,
		Vans::VansSerializedValue::Object({
		{ "bonus", Vans::VansSerializedValue::Float(4.0) }
	}));
	if (!ExpectGAF(effects.Apply(contextSpec) &&
		std::abs(attributes.Base(healthId) - 30.0) < 0.0001,
		"Context payload Effect did not resolve its numeric JSON pointer")) return false;

	Vans::VansTargetData targetValues;
	targetValues.values.push_back(Vans::VansEntityHandle{ 1, 1 });
	targetValues.values.push_back(Vans::VansTargetLocation{ { 1.0, 2.0, 3.0 } });
	const Vans::VansTargetDataHandle targetHandle = targetData.Store(std::move(targetValues));
	Vans::VansEffectModifier targetModifier;
	targetModifier.attribute = healthId;
	targetModifier.magnitudeSource = Vans::VansEffectMagnitudeSource::TargetData;
	targetModifier.targetDataMetric = Vans::VansEffectTargetDataMetric::Count;
	Vans::VansEffectSpec targetSpec;
	targetSpec.definition = makeInstantEffect("Effect.TargetCount", targetModifier);
	targetSpec.source = 103;
	targetSpec.targetData = targetHandle;
	if (!ExpectGAF(effects.Apply(targetSpec) &&
		std::abs(attributes.Base(healthId) - 32.0) < 0.0001,
		"TargetData Effect did not resolve the requested metric")) return false;

	Vans::VansEffectModifier randomModifier;
	randomModifier.attribute = healthId;
	randomModifier.application = Vans::VansEffectModifierApplication::Persistent;
	randomModifier.magnitudeSource = Vans::VansEffectMagnitudeSource::RandomRange;
	randomModifier.randomMinimum = 1.0;
	randomModifier.randomMaximum = 2.0;
	auto randomDefinition = std::make_shared<Vans::VansEffectDefinition>();
	randomDefinition->id =
		Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.RandomRange");
	randomDefinition->name = "Effect.RandomRange";
	randomDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Infinite;
	randomDefinition->stackingPolicy = Vans::VansEffectStackingPolicy::AggregateByTarget;
	randomDefinition->maximumStacks = 3;
	randomDefinition->modifiers.push_back(randomModifier);
	Vans::VansEffectSpec randomSpec;
	randomSpec.definition = randomDefinition;
	randomSpec.source = 104;
	randomSpec.context.correlationId = 90210;
	randomSpec.context.randomSeed = 0x12345678ull;
	Vans::VansEffectRegistry randomRegistry;
	if (!randomRegistry.Register(randomDefinition, error) || !randomRegistry.Seal(error))
		return false;
	Vans::VansAttributeService randomLiveAttributes(&attributeRegistry);
	Vans::VansAttributeService randomRestoredAttributes(&attributeRegistry);
	if (!randomLiveAttributes.InitializeDefaults(error) ||
		!randomRestoredAttributes.InitializeDefaults(error)) return false;
	Vans::VansGameplayEffectService randomLive(
		&randomLiveAttributes, &tags, nullptr);
	Vans::VansGameplayEffectService randomRestored(
		&randomRestoredAttributes, &tags, nullptr);
	if (!randomLive.ValidateApplications({ randomSpec, randomSpec }))
		return ExpectGAF(false, "RandomRange Effect batch preflight failed");
	const double randomBase = randomLiveAttributes.Base(healthId);
	if (!randomLive.Apply(randomSpec)) return false;
	const double firstRandomValue = randomLiveAttributes.Current(healthId) - randomBase;
	if (!randomLive.Apply(randomSpec)) return false;
	const double secondRandomValue = randomLiveAttributes.Current(healthId) -
		randomBase - firstRandomValue;
	Vans::VansPersistentEffectServiceState randomState;
	if (!randomLive.CapturePersistentState(randomState, error)) return false;
	const double twoStackValue = randomLiveAttributes.Current(healthId);
	if (!randomLive.Apply(randomSpec)) return false;
	const double threeStackValue = randomLiveAttributes.Current(healthId);
	if (!randomRestored.RestorePersistentState(randomState, randomRegistry, error))
		return ExpectGAF(false, error.c_str());
	if (!randomRestored.Apply(randomSpec)) return false;
	if (!ExpectGAF(firstRandomValue >= 1.0 && firstRandomValue <= 2.0 &&
		secondRandomValue >= 1.0 && secondRandomValue <= 2.0 &&
		std::abs(firstRandomValue - secondRandomValue) > 0.0000001 &&
		randomState.nextApplicationSequence == 3 &&
		randomState.activeEffects.size() == 1 &&
		randomState.activeEffects.front().stacks.size() == 2 &&
		std::abs(twoStackValue - (randomBase + firstRandomValue + secondRandomValue)) < 0.0000001 &&
		std::abs(randomRestoredAttributes.Current(healthId) - threeStackValue) < 0.0000001,
		"RandomRange Effect did not preserve independent deterministic application snapshots"))
		return false;

	auto capturedDefinition = std::make_shared<Vans::VansEffectDefinition>();
	capturedDefinition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.SnapshotCapture");
	capturedDefinition->name = "Effect.SnapshotCapture";
	capturedDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Infinite;
	Vans::VansEffectModifier capturedModifier;
	capturedModifier.attribute = healthId;
	capturedModifier.application = Vans::VansEffectModifierApplication::Persistent;
	capturedModifier.magnitudeSource = Vans::VansEffectMagnitudeSource::CapturedAttribute;
	capturedModifier.capturedAttribute = powerId;
	capturedModifier.capturePolicy = Vans::VansEffectCapturePolicy::Snapshot;
	capturedDefinition->modifiers.push_back(capturedModifier);
	Vans::VansEffectSpec capturedSpec;
	capturedSpec.definition = capturedDefinition;
	capturedSpec.source = 105;
	const double captureBase = attributes.Base(healthId);
	const auto captured = effects.Apply(capturedSpec);
	if (!ExpectGAF(captured && std::abs(attributes.Current(healthId) - captureBase - 4.0) < 0.0001,
		"Snapshot Effect did not freeze the captured Attribute")) return false;
	attributes.ApplyBase(powerId, Vans::VansAttributeBaseOperation::Set, 7.0);
	if (!ExpectGAF(std::abs(attributes.Current(healthId) - captureBase - 4.0) < 0.0001,
		"Snapshot Effect changed after its captured Attribute changed")) return false;
	if (!effects.Remove(captured.active, error)) return false;

	auto dynamicDefinition = std::make_shared<Vans::VansEffectDefinition>(*capturedDefinition);
	dynamicDefinition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.DynamicCapture");
	dynamicDefinition->name = "Effect.DynamicCapture";
	dynamicDefinition->modifiers.front().capturePolicy = Vans::VansEffectCapturePolicy::Dynamic;
	Vans::VansEffectSpec dynamicSpec;
	dynamicSpec.definition = dynamicDefinition;
	dynamicSpec.source = 106;
	const auto dynamic = effects.Apply(dynamicSpec);
	if (!ExpectGAF(dynamic && std::abs(attributes.Current(healthId) - captureBase - 7.0) < 0.0001,
		"Dynamic Effect did not use the current captured Attribute")) return false;
	attributes.ApplyBase(powerId, Vans::VansAttributeBaseOperation::Set, 9.0);
	effects.Tick(0.01);
	if (!ExpectGAF(std::abs(attributes.Current(healthId) - captureBase - 9.0) < 0.0001,
		"Dynamic Effect did not refresh after its captured Attribute changed")) return false;
	if (!effects.Remove(dynamic.active, error) || !targetData.Release(targetHandle)) return false;

	auto mixedDefinition = std::make_shared<Vans::VansEffectDefinition>();
	mixedDefinition->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>("Effect.MixedApplication");
	mixedDefinition->name = "Effect.MixedApplication";
	mixedDefinition->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	mixedDefinition->durationSeconds = 1.0;
	mixedDefinition->periodSeconds = 0.25;
	mixedDefinition->modifiers.push_back({ healthId,
		Vans::VansEffectModifierApplication::Persistent,
		Vans::VansEffectModifierOperation::Add, 5.0, 10 });
	mixedDefinition->modifiers.push_back({ healthId,
		Vans::VansEffectModifierApplication::Base,
		Vans::VansEffectModifierOperation::Add, -2.0, 0 });
	Vans::VansEffectSpec mixedSpec;
	mixedSpec.definition = mixedDefinition;
	mixedSpec.source = 107;
	const double mixedBase = attributes.Base(healthId);
	const Vans::VansEffectApplicationResult mixed = effects.Apply(mixedSpec);
	if (!ExpectGAF(mixed &&
		std::abs(attributes.Base(healthId) - mixedBase) < 0.0001 &&
		std::abs(attributes.Current(healthId) - (mixedBase + 5.0)) < 0.0001,
		"Effect period changed the explicit persistent modifier application")) return false;
	if (!ExpectGAF(effects.Tick(0.25) &&
		std::abs(attributes.Base(healthId) - (mixedBase - 2.0)) < 0.0001 &&
		std::abs(attributes.Current(healthId) - (mixedBase + 3.0)) < 0.0001,
		"Effect periodic base modifier did not preserve the persistent layer")) return false;
	if (!effects.Remove(mixed.active, error) ||
		!ExpectGAF(std::abs(attributes.Current(healthId) - (mixedBase - 2.0)) < 0.0001,
			"Effect removal did not release only the persistent modifier")) return false;
	Vans::VansEffectModifier invalidPriorityModifier;
	invalidPriorityModifier.attribute = healthId;
	invalidPriorityModifier.priority = 1;
	Vans::VansEffectSpec invalidPrioritySpec;
	invalidPrioritySpec.definition = makeInstantEffect(
		"Effect.InvalidBasePriority", invalidPriorityModifier);
	invalidPrioritySpec.source = 108;
	if (!ExpectGAF(!effects.Apply(invalidPrioritySpec),
		"Base Effect modifier accepted an ignored priority")) return false;

	const auto* audioCapability = FindTestActionCapability(
		Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Audio"));
	if (!ExpectGAF(audioCapability != nullptr, "Standard Audio Action Service capability is missing"))
		return false;
	auto audio = std::make_shared<Vans::VansFakeActionService>(*audioCapability);
	Vans::VansActionServiceRegistry services;
	if (!services.Register(audio, error) || !services.Seal(error)) return ExpectGAF(false, error.c_str());
	Vans::VansGameplayCueBinding binding;
	binding.service = Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Audio");
	binding.asset = "Audio/ChargeLoop.wav";
	binding.invoke.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Audio.Loop");
	binding.invoke.fields = {
		{ "sound", Vans::VansGameplayCueSource::Asset },
		{ "volume", Vans::VansGameplayCueSource::Intensity }
	};
	binding.update.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Audio.Update");
	binding.update.fields = { { "volume", Vans::VansGameplayCueSource::Intensity } };
	binding.release.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Audio.Stop");
	const auto serviceCueId = Vans::VansMakeStableId<Vans::VansCueIdTag>("Cue.Audio.Charge");
	auto serviceCue = std::make_shared<Vans::VansActionServiceGameplayCueAdapter>(
		serviceCueId, "Cue.Audio.Charge", Vans::VansGameplayCueScope::Owner,
		binding, &services);
	if (!serviceCue->Validate(error)) return ExpectGAF(false, error.c_str());
	Vans::VansGameplayCueRegistry serviceCueRegistry;
	if (!serviceCueRegistry.Register(serviceCue, error) || !serviceCueRegistry.Seal(false, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayCueService serviceCues(&serviceCueRegistry);
	Vans::VansGameplayCueParameters serviceParameters;
	serviceParameters.context.SetEntity(Vans::VansActionContextSlots::Owner, { 8, 1 });
	serviceParameters.context.correlationId = 4;
	serviceParameters.intensity = 0.75;
	const Vans::VansGameplayCueKey serviceKey{ 2, serviceCueId, 11, 1 };
	const auto serviceCueHandle = serviceCues.Add(serviceKey,
		std::nullopt, serviceParameters, error);
	if (!ExpectGAF(serviceCueHandle && audio->ActiveResourceCount() == 1 &&
		serviceCue->DefaultScope() == Vans::VansGameplayCueScope::Owner,
		"Service-backed Gameplay Cue did not create its declared resource or scope")) return false;
	serviceParameters.intensity = 0.25;
	if (!serviceCues.Update(serviceCueHandle, serviceParameters, error) ||
		!serviceCues.Remove(serviceCueHandle, error)) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(audio->ActiveResourceCount() == 0 && serviceCues.ActiveCount() == 0,
		"Service-backed Gameplay Cue leaked its persistent resource")) return false;

	auto camera = std::make_shared<Vans::VansFakeActionService>(
		Vans::VansCameraActionCapability());
	Vans::VansActionServiceRegistry cameraServices;
	if (!cameraServices.Register(camera, error) || !cameraServices.Seal(error)) return false;
	Vans::VansGameplayCueBinding spatialBinding;
	spatialBinding.service = Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Camera");
	spatialBinding.invoke.command =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Camera.Impulse");
	spatialBinding.invoke.fields = {
		{ "translation", Vans::VansGameplayCueSource::Position }
	};
	const auto spatialCueId = Vans::VansMakeStableId<Vans::VansCueIdTag>("Cue.Camera.Spatial");
	auto spatialCue = std::make_shared<Vans::VansActionServiceGameplayCueAdapter>(
		spatialCueId, "Cue.Camera.Spatial", Vans::VansGameplayCueScope::Target,
		spatialBinding, &cameraServices);
	if (!spatialCue->Validate(error)) return ExpectGAF(false, error.c_str());
	Vans::VansGameplayCueRegistry spatialRegistry;
	if (!spatialRegistry.Register(spatialCue, error) || !spatialRegistry.Seal(false, error))
		return false;
	Vans::VansGameplayCueService spatialCues(&spatialRegistry);
	Vans::VansGameplayCueParameters spatialParameters;
	const Vans::VansGameplayCueKey spatialKey{ 7, spatialCueId, 41, 1 };
	if (!ExpectGAF(spatialCues.Execute(spatialKey, std::nullopt, spatialParameters, error) ==
			Vans::VansGameplayCueExecuteStatus::Failed && camera->ExecutedCommandCount() == 0,
		"Gameplay Cue treated missing spatial data as a zero vector")) return false;
	Vans::VansTargetHitResult hit;
	hit.entity = { 12, 1 };
	hit.hitEntity = { 13, 1 };
	hit.position = { 4.0, 5.0, 6.0 };
	hit.normal = { 0.0, 1.0, 0.0 };
	hit.surface = Vans::VansMakeStableId<Vans::VansGameplayTagIdTag>("Surface.Stone");
	Vans::VansTargetData cueTargets;
	cueTargets.values.push_back(Vans::VansTargetRay{
		{ 1.0, 2.0, 3.0 }, { 0.0, 0.0, 1.0 }, 8.0 });
	cueTargets.values.push_back(hit);
	Vans::VansApplyGameplayCueTargetData(spatialParameters, cueTargets);
	const Vans::VansGameplayCueKey populatedKey{ 7, spatialCueId, 41, 2 };
	return ExpectGAF(spatialParameters.target == hit.hitEntity && spatialParameters.position &&
		*spatialParameters.position == hit.position && spatialParameters.origin &&
		*spatialParameters.origin == std::array<double, 3>{ 1.0, 2.0, 3.0 } &&
		spatialParameters.direction && spatialParameters.normal &&
		spatialParameters.surface == hit.surface &&
		spatialCues.Execute(populatedKey, std::nullopt, spatialParameters, error) ==
			Vans::VansGameplayCueExecuteStatus::Executed && camera->ExecutedCommandCount() == 1,
		"Gameplay Cue did not bind TargetData spatial values explicitly");
}

bool TestGAFTargetingContract()
{
	static_assert(std::variant_size_v<Vans::VansTargetDataValue> == 4,
		"TargetData public value set must match the four runtime-owned kinds");
	Vans::VansTargetingHandlerRegistry handlers;
	std::string error;
	auto acquire = std::make_shared<ProbeAcquireTargets>();
	auto limit = std::make_shared<ProbeLimitTargets>();
	if (!handlers.Register(acquire, error) || !handlers.Register(limit, error) || !handlers.Seal(error))
		return ExpectGAF(false, error.c_str());
	const std::vector<Vans::VansTargetingStepDescriptor> handlerSnapshot = handlers.Snapshot();
	if (!ExpectGAF(handlerSnapshot.size() == 2 && handlers.Find(acquire->StableName()) == acquire &&
		handlers.Find(limit->StableName()) == limit,
		"Targeting handler registry did not publish a stable descriptor snapshot")) return false;
	Vans::VansTargetingHandlerRegistry builtInHandlers;
	if (!Vans::VansBuildBuiltInTargetingHandlerRegistry(builtInHandlers, error))
		return ExpectGAF(false, error.c_str());
	const std::vector<Vans::VansTargetingStepDescriptor> builtInSnapshot =
		builtInHandlers.Snapshot();
	const auto limitDescriptor = std::find_if(builtInSnapshot.begin(), builtInSnapshot.end(),
		[](const Vans::VansTargetingStepDescriptor& descriptor)
		{ return descriptor.stableName == "Targeting.Limit.Count"; });
	if (!ExpectGAF(builtInSnapshot.size() == 5 &&
		limitDescriptor != builtInSnapshot.end() && limitDescriptor->inputFields.size() == 1 &&
		limitDescriptor->inputFields.front().name == "count" &&
		limitDescriptor->inputFields.front().valueType == "Core.Value.Int",
		"Built-in Targeting handler descriptors are incomplete")) return false;
	Vans::VansGAFTypeRegistry targetingTypes;
	Vans::VansGAFSchemaRegistry targetingSchemas;
	if (!Vans::VansRegisterDefaultEngineGAFTypes(targetingTypes, error) ||
		!targetingTypes.Seal(error)) return ExpectGAF(false, error.c_str());
	targetingSchemas.BindTypes(targetingTypes);
	if (!Vans::VansRegisterDefaultEngineGAFSchemas(targetingSchemas, error) ||
		!targetingSchemas.Seal(error)) return ExpectGAF(false, error.c_str());
	const Vans::VansGAFInputSchemaDescriptor* limitSchema =
		targetingSchemas.Resolve("Targeting.Limit.Count");
	if (!ExpectGAF(limitSchema && limitSchema->fields.size() == 1 &&
		limitSchema->fields.front().name == "count" &&
		limitSchema->fields.front().valueType == "Core.Value.Int",
		"Targeting GAF input Schema did not come from the handler registry")) return false;
	Vans::VansTargetingPolicy policy;
	policy.id = Vans::VansMakeStableId<Vans::VansTargetingPolicyIdTag>("Targeting.FirstEntity");
	policy.name = "Targeting.FirstEntity";
	policy.steps.push_back({ acquire->TypeId(), Vans::VansSerializedValue::Object({}) });
	policy.steps.push_back({ limit->TypeId(), Vans::VansSerializedValue::Object({}) });
	const auto result = Vans::VansTargetingPipeline::Execute(policy, {}, handlers);
	if (!ExpectGAF(result && result.data.values.size() == 1 && result.trace.size() == 2 &&
		result.trace[0].outputCount == 3 && result.trace[1].outputCount == 1,
		"Targeting pipeline 或 trace 错误")) return false;
	Vans::VansTargetData supplied;
	supplied.values.push_back(Vans::VansEntityHandle{ 44, 1 });
	const auto retained = Vans::VansTargetingPipeline::Execute(
		policy, {}, handlers, std::move(supplied));
	const auto* retainedEntity = retained && !retained.data.values.empty()
		? std::get_if<Vans::VansEntityHandle>(&retained.data.values.front()) : nullptr;
	if (!ExpectGAF(retained && retainedEntity && retainedEntity->index == 44 &&
		retained.trace.front().message == "supplied TargetData retained",
		"Targeting pipeline replaced caller-supplied TargetData")) return false;
	Vans::VansTargetHitResult debugHit;
	debugHit.entity = { 9, 2 };
	debugHit.distance = 7.5;
	const std::vector<std::pair<Vans::VansTargetDataValue, std::string>> debugValues = {
		{ Vans::VansEntityHandle{ 4, 3 }, "Entity 4:3" },
		{ Vans::VansTargetLocation{ { 1.0, 2.0, 3.0 } }, "Location 1, 2, 3" },
		{ Vans::VansTargetRay{ { 1.0, 2.0, 3.0 }, { 0.0, 0.0, 1.0 }, 250.0 },
			"Ray origin 1, 2, 3 direction 0, 0, 1 length 250" },
		{ debugHit, "Hit Entity 9:2 distance 7.5" }
	};
	for (const auto& [value, expected] : debugValues)
		if (!ExpectGAF(Vans::VansFormatTargetDataValue(value) == expected,
			"TargetData debug formatting diverged from its closed value set")) return false;
	Vans::VansTargetDataStore store;
	const auto handle = store.Store(result.data);
	if (!ExpectGAF(handle && store.Resolve(handle) && store.Resolve(handle)->values.size() == 1,
		"TargetData store 未保存结果")) return false;
	Vans::VansTargetData preserved;
	preserved.values.push_back(Vans::VansEntityHandle{ 77, 1 });
	const Vans::VansSerializedValue removedKind = Vans::VansSerializedValue::Object({
		{ "values", Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Object({
				{ "kind", Vans::VansSerializedValue::String("Area") } }) }) }
	});
	error.clear();
	const bool acceptedRemovedKind = Vans::VansDecodeTargetData(removedKind, preserved, error);
	const auto* preservedEntity = preserved.values.size() == 1
		? std::get_if<Vans::VansEntityHandle>(&preserved.values.front()) : nullptr;
	if (!ExpectGAF(!acceptedRemovedKind && error == "TargetData item kind is unsupported" &&
		preservedEntity && preservedEntity->index == 77,
		"TargetData accepted a removed kind or overwrote the last valid value")) return false;
	return ExpectGAF(store.Release(handle) && !store.Resolve(handle) && !store.Release(handle),
		"TargetData generation handle 未阻止陈旧访问");
}

bool TestGAFDefinitionAndServiceContract()
{
	Vans::VansActionDefinitionRegistry definitions;
	auto first = std::make_shared<Vans::VansCompiledActionDefinition>();
	first->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test");
	first->name = "Action.Test";
	first->contentHash = 11;
	first->executor = Vans::VansMakeStableId<Vans::VansActionExecutorIdTag>("Executor.Test");
	std::string error;
	if (!definitions.Register(first, error)) return ExpectGAF(false, error.c_str());
	auto second = std::make_shared<Vans::VansCompiledActionDefinition>(*first);
	second->contentHash = 22;
	if (!definitions.Replace(second, error)) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(definitions.Resolve(first->id) == second,
		"Action Definition safe-point replacement failed")) return false;
	auto invalid = std::make_shared<Vans::VansCompiledActionDefinition>();
	if (!ExpectGAF(!definitions.Register(invalid, error),
		"无效 Action Definition 被注册")) return false;

	auto service = std::make_shared<ProbeActionService>();
	Vans::VansActionServiceRegistry services;
	if (!services.Register(service, error) || !services.Seal(error) ||
		!services.ValidateRequired({ service->capability.service }, error)) return false;
	Vans::VansActionCommand command;
	command.service = service->capability.service;
	command.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Probe.Run");
	command.stableName = "Probe.Run";
	const auto result = services.Execute(command);
	if (!ExpectGAF(result && result.resource && service->executeCount == 1 &&
		service->lastCommand == "Probe.Run", "Action Service 命令路由错误")) return false;
	if (!ExpectGAF(service->Release(result.resource, error) && service->releaseCount == 1,
		"Action Service 资源释放错误")) return false;

	const auto& capabilities = TestActionCapabilities();
	std::size_t commandCount = 0;
	const bool everyCapabilityHasCommands = std::all_of(
		capabilities.begin(), capabilities.end(), [](const auto& capability)
		{ return !capability.commandSchemas.empty(); });
	for (const auto& capability : capabilities) commandCount += capability.commandSchemas.size();
	if (!ExpectGAF(capabilities.size() == 9 && everyCapabilityHasCommands &&
		commandCount >= capabilities.size(),
		"GAF 九类标准 Service 或命令目录不完整")) return false;
	auto fakeServices = CreateTestFakeActionServices();
	Vans::VansActionServiceRegistry standardRegistry;
	for (const auto& fake : fakeServices)
		if (!standardRegistry.Register(fake, error)) return ExpectGAF(false, error.c_str());
	if (!standardRegistry.Seal(error) ||
		!Vans::VansRunActionServiceConformance(standardRegistry, fakeServices, error))
		return ExpectGAF(false, error.c_str());

	const auto cameraServiceId =
		Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Camera");
	const auto cameraShotId =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Camera.Shot");
	const Vans::VansActionCommandSchema* cameraShot =
		standardRegistry.ResolveCommandSchema(cameraServiceId, cameraShotId);
	if (!ExpectGAF(cameraShot && cameraShot->resourcePolicy ==
		Vans::VansActionCommandResourcePolicy::Create,
		"GAF 标准 Service 命令 Schema 无法解析")) return false;
	Vans::VansActionCommand invalidCommand;
	invalidCommand.service = cameraServiceId;
	invalidCommand.command = cameraShotId;
	invalidCommand.stableName = "Camera.Shot";
	invalidCommand.payload = Vans::VansSerializedValue::Object({});
	if (!ExpectGAF(standardRegistry.Execute(invalidCommand).error ==
		Vans::VansActionError::InvalidDefinition,
		"GAF Service 未拒绝缺少必填字段的命令")) return false;
	invalidCommand.payload = Vans::VansBuildActionCommandSamplePayload(*cameraShot);
	Vans::SetSerializedObjectField(invalidCommand.payload, "typo",
		Vans::VansSerializedValue::Bool(true));
	if (!ExpectGAF(standardRegistry.Execute(invalidCommand).error ==
		Vans::VansActionError::InvalidDefinition,
		"GAF Service 未拒绝未知负载字段")) return false;
	const auto combatServiceId =
		Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Combat");
	const auto resolveHitId =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Combat.ResolveHit");
	const Vans::VansActionCommandSchema* resolveHit =
		standardRegistry.ResolveCommandSchema(combatServiceId, resolveHitId);
	if (!ExpectGAF(resolveHit != nullptr, "GAF Combat Service 命令 Schema 无法解析")) return false;

	error.clear();
	Vans::VansAssetObjectRepository emptyAssetObjects;
	Vans::VansGameplayRuntime coreOnlyRuntime;
	Vans::VansGameplayRuntimeDependencies coreOnlyDependencies;
	auto contributedExecutor = std::make_shared<bool>(false);
	auto contributedExecutorState = std::make_shared<ProbeExecutorState>();
	coreOnlyDependencies.contributors.push_back(Vans::VansMakeGAFModuleContributor(
		Vans::VansMakeGAFModuleDescriptor("Test.Executor", "Test Executor", { "Core" }),
		{}, {},
		[contributedExecutor, contributedExecutorState](
			Vans::VansGAFRuntimeRegistry& registry, std::string& contributionError)
		{
			return registry.RegisterExecutors(
				[contributedExecutor, contributedExecutorState](
					Vans::VansActionExecutorRegistry& executors, std::string& executorError)
				{
					const std::string name = "Action.Executor.TestContributor";
					const bool registered = executors.Register(name,
						[contributedExecutorState](const Vans::VansCompiledActionDefinition&)
						{ return std::make_unique<ProbeRunningExecutor>(contributedExecutorState); },
						executorError);
					*contributedExecutor = registered;
					return registered;
				}, contributionError);
		}));
	if (!ExpectGAF(coreOnlyRuntime.Initialize({}, emptyAssetObjects,
		Vans::VansGAFSettings{}, coreOnlyDependencies, error) && *contributedExecutor,
		error.empty() ? "GAF Core could not initialize without Gameplay.Primitives"
			: error.c_str())) return false;
	if (!ExpectGAF(coreOnlyRuntime.CreateHost({ 1, 1 }, {}, error) != nullptr,
		error.empty() ? "GAF Core could not create a Host with a sealed empty Cue registry"
			: error.c_str())) return false;
	coreOnlyRuntime.Shutdown();
	return true;
}

bool TestGAFResourceLedgerAndTaskContract()
{
	Vans::VansActionResourceLedger ledger;
	std::vector<int> order;
	std::string error;
	Vans::VansActionResourceEntry first;
	first.type = "Probe";
	first.debugName = "first";
	first.release = [&] { order.push_back(10); return true; };
	const auto firstHandle = ledger.Register(std::move(first), error);
	Vans::VansActionResourceEntry second;
	second.type = "Probe";
	second.debugName = "second";
	second.dependsOn = firstHandle;
	second.release = [&] { order.push_back(20); return true; };
	const auto secondHandle = ledger.Register(std::move(second), error);
	if (!firstHandle || !secondHandle) return ExpectGAF(false, error.c_str());
	std::vector<std::string> errors;
	if (!ledger.ReleaseAll(errors)) return false;
	const std::vector<int> expected{ 20, 10 };
	if (!ExpectGAF(order == expected && ledger.ActiveCount() == 0 && ledger.IsReleased(),
		"ResourceLedger lifecycle release order is invalid")) return false;
	if (!ExpectGAF(!ledger.Register({}, error), "已释放 ResourceLedger 仍接受资源")) return false;

	Vans::VansActionResourceLedger actionResources;
	Vans::VansActionResourceLedger hostResources;
	int transferredReleaseCount = 0;
	Vans::VansActionResourceEntry transferred;
	transferred.type = "Probe.Transferred";
	transferred.debugName = "transferred";
	transferred.release = [&] { ++transferredReleaseCount; return true; };
	const Vans::VansActionResourceHandle actionResource =
		actionResources.Register(std::move(transferred), error);
	Vans::VansActionResourceHandle hostResource;
	if (!actionResource || !actionResources.Transfer(
		actionResource, hostResources, hostResource, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(actionResources.ActiveCount() == 0 &&
		hostResources.ActiveCount() == 1 && transferredReleaseCount == 0,
		"ResourceLedger transfer released or duplicated the resource")) return false;
	errors.clear();
	if (!actionResources.ReleaseAll(errors) || transferredReleaseCount != 0)
		return ExpectGAF(false, "Action ResourceLedger released a transferred Host resource");
	if (!hostResources.ReleaseAll(errors) || transferredReleaseCount != 1)
		return ExpectGAF(false, "Host ResourceLedger did not release a transferred resource exactly once");

	Vans::VansActionTaskSet tasks;
	int cancelCount = 0;
	int terminalCount = 0;
	Vans::VansActionTaskDesc task;
	task.type = Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Task.Timer");
	task.debugName = "timeout probe";
	task.timeoutSeconds = 0.5;
	task.cancel = [&] { ++cancelCount; };
	task.terminal = [&](Vans::VansActionTaskState state)
	{
		if (state == Vans::VansActionTaskState::TimedOut) ++terminalCount;
	};
	const auto taskHandle = tasks.Create(std::move(task), error);
	tasks.Tick(0.5);
	if (!ExpectGAF(taskHandle && tasks.ActiveCount() == 0 && cancelCount == 1 && terminalCount == 1,
		"Action Task timeout 未单次终结")) return false;
	if (!ExpectGAF(tasks.State(taskHandle) == Vans::VansActionTaskState::TimedOut,
		"Action Task terminal state was lost after releasing active budget")) return false;
	Vans::VansActionTaskState consumedState{};
	if (!tasks.Consume(taskHandle, consumedState, error) ||
		!ExpectGAF(consumedState == Vans::VansActionTaskState::TimedOut,
			"Action Task terminal result could not be consumed")) return false;
	error.clear();
	if (!ExpectGAF(!tasks.Consume(taskHandle, consumedState, error),
		"Action Task terminal result was consumable more than once")) return false;
	if (!ExpectGAF(!tasks.Complete(taskHandle, error), "终结后的 Action Task 仍可完成")) return false;
	Vans::VansActionTaskSet budgetTasks(1);
	Vans::VansActionTaskDesc budgetTask;
	budgetTask.type = Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Task.BudgetProbe");
	budgetTask.debugName = "budget probe";
	const Vans::VansActionTaskHandle budgetFirst = budgetTasks.Create(budgetTask, error);
	error.clear();
	const Vans::VansActionTaskHandle budgetBlocked = budgetTasks.Create(budgetTask, error);
	if (!ExpectGAF(budgetFirst && !budgetBlocked && error == "Action Task budget exceeded",
		"Action Task budget did not reject excess tasks with a stable diagnostic")) return false;
	if (!budgetTasks.Complete(budgetFirst, error)) return false;
	return ExpectGAF(static_cast<bool>(budgetTasks.Create(std::move(budgetTask), error)),
		"Action Task budget capacity was not restored after completion");
}

bool TestGAFExecutionGraphContract()
{
	Vans::VansActionGraphNodeRegistry handlers;
	auto immediate = std::make_shared<ProbeGraphImmediateNode>();
	auto wait = std::make_shared<ProbeGraphWaitNode>();
	std::string error;
	if (!handlers.Register(immediate, error) || !handlers.Register(wait, error) || !handlers.Seal(error))
		return ExpectGAF(false, error.c_str());
	auto graph = std::make_shared<Vans::VansCompiledActionGraph>();
	graph->name = "Graph.Probe";
	graph->contentHash = 123;
	graph->entryNode = 0;
	graph->nodes.push_back({ "node-a", immediate->TypeId(),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	graph->nodes.push_back({ "node-b", wait->TypeId(),
		Vans::VansActionGraphNodeKind::Latent, Vans::VansSerializedValue::Object({}) });
	graph->edges.push_back({ 0, "Success", 1, 0 });
	Vans::VansActionGraphRuntime runtime;
	const auto diagnostics = runtime.Initialize(graph, &handlers);
	for (const auto& diagnostic : diagnostics)
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	Vans::VansActionExecutionContext context;
	const auto started = runtime.Start(context);
	if (!ExpectGAF(started.status == Vans::VansActionExecutorStatus::Waiting && runtime.IsRunning() &&
		runtime.NodeState(0) == Vans::VansActionGraphNodeStatus::Succeeded &&
		runtime.NodeState(1) == Vans::VansActionGraphNodeStatus::Waiting,
		"ExecutionGraph 未在 latent node 等待")) return false;
	const auto completed = runtime.Tick(context);
	if (!ExpectGAF(completed.status == Vans::VansActionExecutorStatus::Succeeded && !runtime.IsRunning() &&
		runtime.NodeState(1) == Vans::VansActionGraphNodeStatus::Succeeded,
		"ExecutionGraph 未从 latent node 完成")) return false;
	Vans::VansActionGraphRuntime budgetRuntime;
	for (const auto& diagnostic : budgetRuntime.Initialize(graph, &handlers, 1))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	const Vans::VansActionExecutorResult budgetResult = budgetRuntime.Start(context);
	if (!ExpectGAF(budgetResult.status == Vans::VansActionExecutorStatus::Failed &&
		budgetResult.error == Vans::VansActionError::Budget && !budgetRuntime.IsRunning(),
		"ExecutionGraph transition budget did not terminate runaway same-tick work")) return false;

	Vans::VansActionGraphNodeRegistry builtIns;
	if (!Vans::VansRegisterBuiltInActionGraphNodes(builtIns, error) || !builtIns.Seal(error))
		return ExpectGAF(false, error.c_str());
	const std::vector<std::string> builtInNames{
		"Action.Graph.Sequence", "Action.Graph.Parallel", "Action.Graph.Race",
		"Action.Graph.Branch", "Action.Graph.Switch", "Action.Graph.Loop",
		"Action.Graph.Repeat", "Action.Graph.Channel", "Action.Graph.Gate",
		"Action.Graph.Wait", "Action.Graph.Timeout", "Core.Graph.Invoke",
		"Core.Graph.ReadBinding", "Core.Graph.WaitSignal", "Core.Graph.AwaitTask",
		"Core.Graph.ReleaseResource", "Core.Graph.TransferResource", "Core.Graph.EmitSignal",
		"Action.Graph.Complete", "Action.Graph.Fail", "Action.Graph.SubAction",
		"Action.Graph.Transition", "Action.Graph.Try"
	};
	for (const std::string& name : builtInNames)
	{
		const auto handler = builtIns.Resolve(
			Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>(name));
		if (!ExpectGAF(handler && handler->StableName() == name,
			"Built-in Action Graph node registry is incomplete")) return false;
	}
	const auto literalBinding = [](const char* type, Vans::VansSerializedValue value)
	{
		return Vans::VansSerializedValue::Object({
			{ "source", Vans::VansSerializedValue::String("Literal") },
			{ "type", Vans::VansSerializedValue::String(type) },
			{ "value", std::move(value) }
		});
	};
	const auto variableBinding = [](const char* type, const char* name)
	{
		return Vans::VansSerializedValue::Object({
			{ "source", Vans::VansSerializedValue::String("Variable") },
			{ "type", Vans::VansSerializedValue::String(type) },
			{ "name", Vans::VansSerializedValue::String(name) }
		});
	};
	const auto outputBinding = [](const char* type, const char* name)
	{
		return Vans::VansSerializedValue::Object({
			{ "target", Vans::VansSerializedValue::String("Variable") },
			{ "type", Vans::VansSerializedValue::String(type) },
			{ "name", Vans::VansSerializedValue::String(name) }
		});
	};
	const auto handleValue = [](Vans::VansGenerationHandle handle)
	{
		return Vans::VansSerializedValue::Object({
			{ "index", Vans::VansSerializedValue::Int(handle.index) },
			{ "generation", Vans::VansSerializedValue::Int(handle.generation) }
		});
	};

	Vans::VansActionVariableStore primitiveVariables;
	if (!primitiveVariables.Initialize({
		{ Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("binding.value"),
			"binding.value", Vans::VansSerializedValue::Int(0) },
		{ Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("signal.payload"),
			"signal.payload", Vans::VansSerializedValue::Object({}) },
		{ Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("resource.host"),
			"resource.host", Vans::VansSerializedValue::Object({}) }
	}, error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionContext primitiveActionContext;
	primitiveActionContext.SetEntity(Vans::VansActionContextSlots::Owner, { 31, 1 });
	primitiveActionContext.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, { 32, 1 });
	Vans::VansActionExecutionContext primitiveContext;
	primitiveContext.context = &primitiveActionContext;
	primitiveContext.variables = &primitiveVariables;
	Vans::VansSerializedValue nodeState = Vans::VansSerializedValue::Object({});

	Vans::VansCompiledActionGraphNode readBindingNode{
		"read-binding",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.ReadBinding"),
		Vans::VansActionGraphNodeKind::Pure,
		Vans::VansSerializedValue::Object({
			{ "input", literalBinding("Int", Vans::VansSerializedValue::Int(42)) },
			{ "output", outputBinding("Int", "binding.value") }
		})
	};
	const auto readBindingHandler = builtIns.Resolve(readBindingNode.type);
	if (!readBindingHandler || readBindingHandler->Start(
		primitiveContext, readBindingNode, nodeState).status !=
		Vans::VansActionGraphNodeStatus::Succeeded)
		return ExpectGAF(false, "ReadBinding node did not resolve and write typed bindings");
	const Vans::VansSerializedValue* bindingValue = primitiveVariables.Get(
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("binding.value"));
	if (!ExpectGAF(bindingValue && bindingValue->kind == Vans::VansSerializedValue::Kind::Int &&
		bindingValue->intValue == 42, "ReadBinding node lost the typed value")) return false;

	Vans::VansCompiledActionGraphNode waitSignalNode{
		"wait-signal",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.WaitSignal"),
		Vans::VansActionGraphNodeKind::Latent,
		Vans::VansSerializedValue::Object({
			{ "signal", Vans::VansSerializedValue::String("Signal.Test.ExactAction") },
			{ "timeoutSeconds", Vans::VansSerializedValue::Float(1.0) },
			{ "payloadOutput", outputBinding("Object", "signal.payload") }
		})
	};
	const auto waitSignalHandler = builtIns.Resolve(waitSignalNode.type);
	nodeState = Vans::VansSerializedValue::Object({});
	if (!waitSignalHandler || waitSignalHandler->Start(
		primitiveContext, waitSignalNode, nodeState).status !=
		Vans::VansActionGraphNodeStatus::Waiting)
		return ExpectGAF(false, "WaitSignal node did not enter its latent state");
	std::vector<Vans::VansActionEvent> signalEvents{
		{ Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Signal.Test.ExactAction"),
			"Signal.Test.ExactAction", { 31, 1 }, { 32, 1 },
			Vans::VansSerializedValue::Object({
				{ "marker", Vans::VansSerializedValue::String("Hit") }
			}) }
	};
	primitiveContext.events = &signalEvents;
	if (waitSignalHandler->Tick(primitiveContext, waitSignalNode, nodeState).status !=
		Vans::VansActionGraphNodeStatus::Succeeded)
		return ExpectGAF(false, "WaitSignal node did not consume the exact Action signal");
	const Vans::VansSerializedValue* signalPayload = primitiveVariables.Get(
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("signal.payload"));
	if (!ExpectGAF(signalPayload && Vans::ReadSerializedStringField(
		*signalPayload, "marker") == "Hit", "WaitSignal node did not preserve its payload")) return false;
	primitiveContext.events = nullptr;

	Vans::VansActionTaskSet graphTasks;
	Vans::VansActionTaskDesc graphTask;
	graphTask.type = Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Task.GraphProbe");
	graphTask.debugName = "graph task";
	const Vans::VansActionTaskHandle graphTaskHandle = graphTasks.Create(std::move(graphTask), error);
	Vans::VansCompiledActionGraphNode awaitTaskNode{
		"await-task",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.AwaitTask"),
		Vans::VansActionGraphNodeKind::Latent,
		Vans::VansSerializedValue::Object({
			{ "task", literalBinding("Resource", handleValue(graphTaskHandle.value)) }
		})
	};
	primitiveContext.tasks = &graphTasks;
	const auto awaitTaskHandler = builtIns.Resolve(awaitTaskNode.type);
	nodeState = Vans::VansSerializedValue::Object({});
	if (!graphTaskHandle || !awaitTaskHandler || awaitTaskHandler->Start(
		primitiveContext, awaitTaskNode, nodeState).status != Vans::VansActionGraphNodeStatus::Waiting ||
		!graphTasks.Complete(graphTaskHandle, error) || awaitTaskHandler->Tick(
		primitiveContext, awaitTaskNode, nodeState).status != Vans::VansActionGraphNodeStatus::Succeeded)
		return ExpectGAF(false, "AwaitTask node did not observe and consume task completion");

	Vans::VansActionResourceLedger graphActionResources;
	Vans::VansActionResourceLedger graphHostResources;
	int graphResourceReleaseCount = 0;
	Vans::VansActionResourceEntry graphResource;
	graphResource.type = "Probe.GraphResource";
	graphResource.debugName = "graph resource";
	graphResource.release = [&] { ++graphResourceReleaseCount; return true; };
	const Vans::VansActionResourceHandle graphResourceHandle =
		graphActionResources.Register(std::move(graphResource), error);
	Vans::VansCompiledActionGraphNode transferResourceNode{
		"transfer-resource",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.TransferResource"),
		Vans::VansActionGraphNodeKind::Command,
		Vans::VansSerializedValue::Object({
			{ "resource", literalBinding("Resource", handleValue(graphResourceHandle.value)) },
			{ "destination", Vans::VansSerializedValue::String("Host") },
			{ "output", outputBinding("Resource", "resource.host") }
		})
	};
	primitiveContext.resources = &graphActionResources;
	primitiveContext.hostResources = &graphHostResources;
	const auto transferResourceHandler = builtIns.Resolve(transferResourceNode.type);
	nodeState = Vans::VansSerializedValue::Object({});
	if (!graphResourceHandle || !transferResourceHandler || transferResourceHandler->Start(
		primitiveContext, transferResourceNode, nodeState).status !=
		Vans::VansActionGraphNodeStatus::Succeeded || graphActionResources.ActiveCount() != 0 ||
		graphHostResources.ActiveCount() != 1 || graphResourceReleaseCount != 0)
		return ExpectGAF(false, "TransferResource node did not move ownership to the Host ledger");
	Vans::VansCompiledActionGraphNode releaseResourceNode{
		"release-resource",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.ReleaseResource"),
		Vans::VansActionGraphNodeKind::Command,
		Vans::VansSerializedValue::Object({
			{ "resource", variableBinding("Resource", "resource.host") }
		})
	};
	primitiveContext.resources = &graphHostResources;
	const auto releaseResourceHandler = builtIns.Resolve(releaseResourceNode.type);
	if (!releaseResourceHandler || releaseResourceHandler->Start(
		primitiveContext, releaseResourceNode, nodeState).status !=
		Vans::VansActionGraphNodeStatus::Succeeded || graphHostResources.ActiveCount() != 0 ||
		graphResourceReleaseCount != 1)
		return ExpectGAF(false, "ReleaseResource node did not release Host-owned state exactly once");

	Vans::VansActionEvent emittedSignal;
	int emittedSignalCount = 0;
	primitiveContext.emitSignal = [&](Vans::VansActionEvent event, std::string&)
	{
		emittedSignal = std::move(event);
		++emittedSignalCount;
		return true;
	};
	Vans::VansCompiledActionGraphNode emitSignalNode{
		"emit-signal",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.EmitSignal"),
		Vans::VansActionGraphNodeKind::Command,
		Vans::VansSerializedValue::Object({
			{ "signal", Vans::VansSerializedValue::String("Signal.Test.ExactAction") },
			{ "payload", literalBinding("Object", Vans::VansSerializedValue::Object({
				{ "marker", Vans::VansSerializedValue::String("Notify") }
			})) }
		})
	};
	const auto emitSignalHandler = builtIns.Resolve(emitSignalNode.type);
	if (!emitSignalHandler || emitSignalHandler->Start(
		primitiveContext, emitSignalNode, nodeState).status !=
		Vans::VansActionGraphNodeStatus::Succeeded || emittedSignalCount != 1 ||
		emittedSignal.stableName != "Signal.Test.ExactAction" ||
		emittedSignal.source.index != 31 || emittedSignal.target.index != 32 ||
		Vans::ReadSerializedStringField(emittedSignal.payload, "marker") != "Notify")
		return ExpectGAF(false, "EmitSignal node did not route the exact Action signal and payload");

	const auto builtInType = [](const char* name)
	{
		return Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>(name);
	};
	auto repeatGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	repeatGraph->name = "Graph.Repeat";
	repeatGraph->contentHash = 201;
	repeatGraph->entryNode = 0;
	repeatGraph->nodes.push_back({ "repeat", builtInType("Action.Graph.Repeat"),
		Vans::VansActionGraphNodeKind::Flow,
		Vans::VansSerializedValue::Object({ { "count", Vans::VansSerializedValue::Int(2) } }) });
	repeatGraph->nodes.push_back({ "body", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	repeatGraph->nodes.push_back({ "end", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	repeatGraph->edges.push_back({ 0, "Body", 1, 0 });
	repeatGraph->edges.push_back({ 1, "Success", 0, 0 });
	repeatGraph->edges.push_back({ 0, "Success", 2, 1 });
	Vans::VansActionGraphRuntime repeatRuntime;
	for (const auto& diagnostic : repeatRuntime.Initialize(repeatGraph, &builtIns, 32))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	const Vans::VansActionExecutorResult repeated = repeatRuntime.Start(context);
	if (!ExpectGAF(repeated.status == Vans::VansActionExecutorStatus::Succeeded &&
		repeatRuntime.NodeState(2) == Vans::VansActionGraphNodeStatus::Succeeded,
		"Repeat node did not preserve its iteration state across graph re-entry")) return false;

	auto parallelGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	parallelGraph->name = "Graph.Parallel";
	parallelGraph->contentHash = 202;
	parallelGraph->entryNode = 0;
	parallelGraph->nodes.push_back({ "parallel", builtInType("Action.Graph.Parallel"),
		Vans::VansActionGraphNodeKind::Flow,
		Vans::VansSerializedValue::Object({ { "branches", Vans::VansSerializedValue::Int(2) } }) });
	parallelGraph->nodes.push_back({ "left", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	parallelGraph->nodes.push_back({ "right", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	parallelGraph->nodes.push_back({ "joined", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	parallelGraph->edges.push_back({ 0, "Branch", 1, 0 });
	parallelGraph->edges.push_back({ 0, "Branch", 2, 1 });
	parallelGraph->edges.push_back({ 1, "Success", 0, 0 });
	parallelGraph->edges.push_back({ 2, "Success", 0, 0 });
	parallelGraph->edges.push_back({ 0, "Success", 3, 0 });
	Vans::VansActionGraphRuntime parallelRuntime;
	for (const auto& diagnostic : parallelRuntime.Initialize(parallelGraph, &builtIns, 32))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	const Vans::VansActionExecutorResult parallel = parallelRuntime.Start(context);
	if (!ExpectGAF(parallel.status == Vans::VansActionExecutorStatus::Succeeded &&
		parallelRuntime.NodeState(1) == Vans::VansActionGraphNodeStatus::Succeeded &&
		parallelRuntime.NodeState(2) == Vans::VansActionGraphNodeStatus::Succeeded &&
		parallelRuntime.NodeState(3) == Vans::VansActionGraphNodeStatus::Succeeded,
		"Parallel node did not wait for every configured branch")) return false;

	auto raceGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	raceGraph->name = "Graph.Race";
	raceGraph->contentHash = 203;
	raceGraph->entryNode = 0;
	raceGraph->nodes.push_back({ "race", builtInType("Action.Graph.Race"),
		Vans::VansActionGraphNodeKind::Flow,
		Vans::VansSerializedValue::Object({ { "cancelNodes", Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::String("wait") }) } }) });
	raceGraph->nodes.push_back({ "wait", builtInType("Action.Graph.Wait"),
		Vans::VansActionGraphNodeKind::Latent,
		Vans::VansSerializedValue::Object({ { "seconds", Vans::VansSerializedValue::Float(10.0) } }) });
	raceGraph->nodes.push_back({ "winner", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	raceGraph->nodes.push_back({ "end", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	raceGraph->edges.push_back({ 0, "Branch", 1, 0 });
	raceGraph->edges.push_back({ 0, "Branch", 2, 1 });
	raceGraph->edges.push_back({ 1, "Success", 0, 0 });
	raceGraph->edges.push_back({ 2, "Success", 0, 0 });
	raceGraph->edges.push_back({ 0, "Success", 3, 0 });
	Vans::VansActionGraphRuntime raceRuntime;
	for (const auto& diagnostic : raceRuntime.Initialize(raceGraph, &builtIns, 32))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	const Vans::VansActionExecutorResult raced = raceRuntime.Start(context);
	if (!ExpectGAF(raced.status == Vans::VansActionExecutorStatus::Succeeded &&
		raceRuntime.NodeState(1) == Vans::VansActionGraphNodeStatus::Cancelled &&
		raceRuntime.NodeState(3) == Vans::VansActionGraphNodeStatus::Succeeded,
		"Race node did not cancel configured losing latent branches")) return false;

	auto loopGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	loopGraph->name = "Graph.LoopBudget";
	loopGraph->contentHash = 204;
	loopGraph->entryNode = 0;
	loopGraph->nodes.push_back({ "loop", builtInType("Action.Graph.Loop"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({
			{ "condition", Vans::VansSerializedValue::Bool(true) },
			{ "maximumIterations", Vans::VansSerializedValue::Int(2) } }) });
	loopGraph->nodes.push_back({ "body", builtInType("Action.Graph.Complete"),
		Vans::VansActionGraphNodeKind::Flow, Vans::VansSerializedValue::Object({}) });
	loopGraph->edges.push_back({ 0, "Body", 1, 0 });
	loopGraph->edges.push_back({ 1, "Success", 0, 0 });
	Vans::VansActionGraphRuntime loopRuntime;
	for (const auto& diagnostic : loopRuntime.Initialize(loopGraph, &builtIns, 32))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	const Vans::VansActionExecutorResult looped = loopRuntime.Start(context);
	if (!ExpectGAF(looped.status == Vans::VansActionExecutorStatus::Failed &&
		looped.error == Vans::VansActionError::Budget,
		"Loop node did not preserve its specific bounded-loop failure")) return false;

	auto timeoutGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	timeoutGraph->name = "Graph.Timeout";
	timeoutGraph->contentHash = 205;
	timeoutGraph->entryNode = 0;
	timeoutGraph->nodes.push_back({ "timeout", builtInType("Action.Graph.Timeout"),
		Vans::VansActionGraphNodeKind::Latent, Vans::VansSerializedValue::Object({
			{ "seconds", Vans::VansSerializedValue::Float(0.1) },
			{ "fail", Vans::VansSerializedValue::Bool(true) } }) });
	Vans::VansActionGraphRuntime timeoutRuntime;
	for (const auto& diagnostic : timeoutRuntime.Initialize(timeoutGraph, &builtIns, 32))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error) return false;
	context.deltaSeconds = 0.0;
	if (timeoutRuntime.Start(context).status != Vans::VansActionExecutorStatus::Waiting) return false;
	context.deltaSeconds = 0.1;
	const Vans::VansActionExecutorResult timedOut = timeoutRuntime.Tick(context);
	if (!ExpectGAF(timedOut.status == Vans::VansActionExecutorStatus::Failed &&
		timedOut.error == Vans::VansActionError::Timeout,
		"Timeout node did not expose a stable timeout error")) return false;

	Vans::VansGameplayAssetLibrary emptyCameraAssets;
	Vans::VansCameraRuntime cameraRuntime;
	Vans::VansCameraViewSnapshot baseCamera;
	if (!cameraRuntime.SetBaseView(Vans::VansCameraRuntime::MainView(), baseCamera, error))
		return ExpectGAF(false, error.c_str());
	auto cameraService = Vans::VansCameraActionService::Create(
		cameraRuntime, emptyCameraAssets, error);
	Vans::VansActionServiceRegistry cameraServices;
	if (!cameraService || !cameraServices.Register(cameraService, error) ||
		!cameraServices.Seal(error)) return ExpectGAF(false, error.c_str());
	const Vans::VansActionFieldId lockVariable =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("camera.lock");
	const Vans::VansActionFieldId eventVariable =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("camera.event");
	Vans::VansActionVariableStore cameraVariables;
	if (!cameraVariables.Initialize({
		{ lockVariable, "camera.lock", Vans::VansSerializedValue::Object({}) },
		{ eventVariable, "camera.event", Vans::VansSerializedValue::Object({}) }
	}, error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionContext actionContext;
	Vans::VansActionResourceLedger cameraResources;
	Vans::VansActionExecutionContext cameraContext;
	cameraContext.context = &actionContext;
	cameraContext.variables = &cameraVariables;
	cameraContext.resources = &cameraResources;
	cameraContext.services = &cameraServices;
	const auto position = [](double x, double y, double z)
	{
		return Vans::VansSerializedValue::Object({
			{ "x", Vans::VansSerializedValue::Float(x) },
			{ "y", Vans::VansSerializedValue::Float(y) },
			{ "z", Vans::VansSerializedValue::Float(z) }
		});
	};
	auto lockGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	lockGraph->name = "Graph.CameraLock";
	lockGraph->contentHash = 301;
	lockGraph->entryNode = 0;
	lockGraph->nodes.push_back({ "lock",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.Invoke"),
		Vans::VansActionGraphNodeKind::Command, Vans::VansSerializedValue::Object({
			{ "capability", Vans::VansSerializedValue::String("Service.Camera") },
			{ "operation", Vans::VansSerializedValue::String("Camera.LockOn") },
			{ "inputs", Vans::VansSerializedValue::Object({
				{ "target", literalBinding("Object", position(1.0, 0.0, 0.0)) }
			}) },
			{ "outputs", Vans::VansSerializedValue::Object({
				{ "resource", outputBinding("Resource", "camera.lock") }
			}) }
		}) });
	lockGraph->nodes.push_back({ "update",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.Invoke"),
		Vans::VansActionGraphNodeKind::Command, Vans::VansSerializedValue::Object({
			{ "capability", Vans::VansSerializedValue::String("Service.Camera") },
			{ "operation", Vans::VansSerializedValue::String("Camera.UpdateLockOn") },
			{ "inputs", Vans::VansSerializedValue::Object({
				{ "resource", variableBinding("Resource", "camera.lock") },
				{ "target", literalBinding("Object", position(0.0, 0.0, 1.0)) }
			}) },
			{ "outputs", Vans::VansSerializedValue::Object({}) }
		}) });
	lockGraph->edges.push_back({ 0, "Success", 1, 0 });
	Vans::VansActionGraphRuntime lockRuntime;
	for (const auto& diagnostic : lockRuntime.Initialize(lockGraph, &builtIns, 16))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error)
			return ExpectGAF(false, diagnostic.message.c_str());
	const Vans::VansActionExecutorResult locked = lockRuntime.Start(cameraContext);
	if (!ExpectGAF(locked.status == Vans::VansActionExecutorStatus::Succeeded &&
		cameraResources.ActiveCount() == 1 && cameraRuntime.ContributionCount() == 1 &&
		std::abs(cameraRuntime.ResolveView(Vans::VansCameraRuntime::MainView())
			.snapshot.pose.rotationDegrees.y - 90.0f) < 0.001f,
		"Camera Graph did not create and update a tracked LockOn contribution")) return false;

	auto releaseGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	releaseGraph->name = "Graph.CameraRelease";
	releaseGraph->contentHash = 302;
	releaseGraph->entryNode = 0;
	releaseGraph->nodes.push_back({ "release",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.Invoke"),
		Vans::VansActionGraphNodeKind::Command, Vans::VansSerializedValue::Object({
			{ "capability", Vans::VansSerializedValue::String("Service.Camera") },
			{ "operation", Vans::VansSerializedValue::String("Camera.Release") },
			{ "inputs", Vans::VansSerializedValue::Object({
				{ "resource", variableBinding("Resource", "camera.lock") }
			}) },
			{ "outputs", Vans::VansSerializedValue::Object({}) }
		}) });
	Vans::VansActionGraphRuntime releaseRuntime;
	for (const auto& diagnostic : releaseRuntime.Initialize(releaseGraph, &builtIns, 8))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error)
			return ExpectGAF(false, diagnostic.message.c_str());
	if (!ExpectGAF(releaseRuntime.Start(cameraContext).status ==
			Vans::VansActionExecutorStatus::Succeeded &&
		cameraResources.ActiveCount() == 0 && cameraRuntime.ContributionCount() == 0,
		"Camera Graph explicit Release did not reconcile the Action resource ledger")) return false;

	auto eventGraph = std::make_shared<Vans::VansCompiledActionGraph>();
	eventGraph->name = "Graph.CameraEvent";
	eventGraph->contentHash = 303;
	eventGraph->entryNode = 0;
	eventGraph->nodes.push_back({ "wait-event",
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Core.Graph.WaitSignal"),
		Vans::VansActionGraphNodeKind::Latent, Vans::VansSerializedValue::Object({
			{ "signal", Vans::VansSerializedValue::String("Camera.BlendComplete") },
			{ "timeoutSeconds", Vans::VansSerializedValue::Float(0.0) },
			{ "payloadOutput", outputBinding("Object", "camera.event") }
		}) });
	Vans::VansActionGraphRuntime eventRuntime;
	for (const auto& diagnostic : eventRuntime.Initialize(eventGraph, &builtIns, 8))
		if (diagnostic.severity == Vans::VansGameplayDiagnosticSeverity::Error)
			return ExpectGAF(false, diagnostic.message.c_str());
	if (eventRuntime.Start(cameraContext).status != Vans::VansActionExecutorStatus::Waiting)
		return ExpectGAF(false, "Camera WaitEvent node did not enter the waiting state");
	std::vector<Vans::VansActionEvent> cameraEvents{
		{ Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Camera.BlendComplete"),
			"Camera.BlendComplete", {}, {}, Vans::VansSerializedValue::Object({
				{ "view", Vans::VansSerializedValue::String("Main") }
			}) }
	};
	cameraContext.events = &cameraEvents;
	const Vans::VansActionExecutorResult eventCompleted = eventRuntime.Tick(cameraContext);
	return ExpectGAF(eventCompleted.status == Vans::VansActionExecutorStatus::Succeeded &&
		cameraVariables.Get(eventVariable) != nullptr,
		"Camera WaitEvent node did not resume and store its event payload");
}

bool TestGAFActionHostLifecycleContract()
{
	class ProbeExternalCostProvider final : public Vans::IVansActionExternalCostProvider
	{
	public:
		bool CanCommit(const Vans::VansActionExternalCostRequest& request,
			std::string& message) const override
		{
			if (request.operation != "Project.Inventory.Consume" ||
				request.resource != "Inventory.Test.Ammo" || request.amount <= 0.0)
			{
				message = "unsupported external cost";
				return false;
			}
			if (balance + 1e-9 < request.amount)
			{
				message = "insufficient inventory";
				return false;
			}
			return true;
		}
		bool Commit(const Vans::VansActionExternalCostRequest& request,
			std::string& message) override
		{
			if (!CanCommit(request, message)) return false;
			balance -= request.amount;
			return true;
		}

		double balance = 5.0;
	};
	ProbeExternalCostProvider externalCosts;
	std::string error;
	Vans::VansGameplayTagDictionary tags;
	if (!tags.Register("Action", {}, false, {}, error) ||
		!tags.Register("Action.Running", {}, false, {}, error) ||
		!tags.Register("Cooldown", {}, false, {}, error) ||
		!tags.Register("Cooldown.Test", {}, false, {}, error) ||
		!tags.Register("Cooldown.Shared", {}, false, {}, error) || !tags.Seal(error)) return false;
	Vans::VansAttributeRegistry attributes;
	Vans::VansAttributeDefinition energy;
	energy.name = "Character.Energy";
	energy.defaultValue = 100.0;
	energy.minimum = 0.0;
	energy.hasMinimum = true;
	if (!attributes.Register(energy, error) || !attributes.Seal(error)) return false;
	const auto energyId = attributes.Definitions().front().id;
	Vans::VansEffectRegistry effects;
	auto setByCallerEffect = std::make_shared<Vans::VansEffectDefinition>();
	setByCallerEffect->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(
		"Effect.Test.SetByCaller");
	setByCallerEffect->name = "Effect.Test.SetByCaller";
	setByCallerEffect->durationPolicy = Vans::VansEffectDurationPolicy::Instant;
	Vans::VansEffectModifier setByCallerModifier;
	setByCallerModifier.attribute = energyId;
	setByCallerModifier.magnitudeSource = Vans::VansEffectMagnitudeSource::SetByCaller;
	setByCallerModifier.setByCallerField =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Effect.Amount");
	setByCallerEffect->modifiers.push_back(setByCallerModifier);
	auto removeOnEndEffect = std::make_shared<Vans::VansEffectDefinition>();
	removeOnEndEffect->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(
		"Effect.Test.RemoveOnEnd");
	removeOnEndEffect->name = "Effect.Test.RemoveOnEnd";
	removeOnEndEffect->durationPolicy = Vans::VansEffectDurationPolicy::Infinite;
	removeOnEndEffect->grantedTags.push_back(*tags.FindId("Action.Running"));
	auto failingCue = std::make_shared<ProbeCueAdapter>("Cue.Test.CommitFailure");
	failingCue->failExecute = true;
	auto failingEffect = std::make_shared<Vans::VansEffectDefinition>();
	failingEffect->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(
		"Effect.Test.CommitFailure");
	failingEffect->name = "Effect.Test.CommitFailure";
	failingEffect->durationPolicy = Vans::VansEffectDurationPolicy::Instant;
	failingEffect->requirements.all.push_back(*tags.FindId("Action.Running"));
	failingEffect->executeCues.push_back(failingCue->CueId());
	auto persistenceCue = std::make_shared<ProbeCueAdapter>("Cue.Test.Persistence");
	auto persistentModifierEffect = std::make_shared<Vans::VansEffectDefinition>();
	persistentModifierEffect->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(
		"Effect.Test.PersistentModifier");
	persistentModifierEffect->name = "Effect.Test.PersistentModifier";
	persistentModifierEffect->durationPolicy = Vans::VansEffectDurationPolicy::Infinite;
	persistentModifierEffect->modifiers.push_back({ energyId,
		Vans::VansEffectModifierApplication::Persistent,
		Vans::VansEffectModifierOperation::Add, 5.0, 0 });
	persistentModifierEffect->persistentCues.push_back(persistenceCue->CueId());
	auto persistentPeriodicEffect = std::make_shared<Vans::VansEffectDefinition>();
	persistentPeriodicEffect->id = Vans::VansMakeStableId<Vans::VansEffectIdTag>(
		"Effect.Test.PersistentPeriodic");
	persistentPeriodicEffect->name = "Effect.Test.PersistentPeriodic";
	persistentPeriodicEffect->durationPolicy = Vans::VansEffectDurationPolicy::Duration;
	persistentPeriodicEffect->durationSeconds = 5.0;
	persistentPeriodicEffect->periodSeconds = 1.0;
	persistentPeriodicEffect->executePeriodicOnApply = true;
	Vans::VansEffectModifier persistentSetByCaller;
	persistentSetByCaller.attribute = energyId;
	persistentSetByCaller.magnitudeSource = Vans::VansEffectMagnitudeSource::SetByCaller;
	persistentSetByCaller.setByCallerField =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Effect.Persistent.Amount");
	persistentPeriodicEffect->modifiers.push_back(persistentSetByCaller);
	Vans::VansEffectModifier persistentTargetData;
	persistentTargetData.attribute = energyId;
	persistentTargetData.magnitudeSource = Vans::VansEffectMagnitudeSource::TargetData;
	persistentTargetData.targetDataMetric = Vans::VansEffectTargetDataMetric::Count;
	persistentTargetData.coefficient = -0.5;
	persistentPeriodicEffect->modifiers.push_back(persistentTargetData);
	Vans::VansEffectModifier persistentPayload;
	persistentPayload.attribute = energyId;
	persistentPayload.magnitudeSource = Vans::VansEffectMagnitudeSource::ContextPayload;
	persistentPayload.contextPayloadPath = "/bonus";
	persistentPeriodicEffect->modifiers.push_back(persistentPayload);
	Vans::VansEffectModifier persistentCapture;
	persistentCapture.attribute = energyId;
	persistentCapture.magnitudeSource = Vans::VansEffectMagnitudeSource::CapturedAttribute;
	persistentCapture.capturedAttribute = energyId;
	persistentCapture.capturePolicy = Vans::VansEffectCapturePolicy::Snapshot;
	persistentCapture.coefficient = 0.0;
	persistentCapture.postAdd = -0.5;
	persistentPeriodicEffect->modifiers.push_back(persistentCapture);
	persistentPeriodicEffect->executeCues.push_back(persistenceCue->CueId());
	persistentPeriodicEffect->periodicCues.push_back(persistenceCue->CueId());
	if (!effects.Register(setByCallerEffect, error) ||
		!effects.Register(removeOnEndEffect, error) ||
		!effects.Register(failingEffect, error) ||
		!effects.Register(persistentModifierEffect, error) ||
		!effects.Register(persistentPeriodicEffect, error) || !effects.Seal(error)) return false;
	Vans::VansGameplayCueRegistry cueRegistry;
	if (!cueRegistry.Register(failingCue, error) ||
		!cueRegistry.Register(persistenceCue, error) ||
		!cueRegistry.Seal(false, error)) return false;
	Vans::VansActionScheduler scheduler;
	Vans::VansActionServiceRegistry services;
	if (!services.Register(std::make_shared<Vans::VansActionRoutingService>(scheduler), error) ||
		!services.Seal(error)) return false;
	Vans::VansActionExecutorRegistry executors;
	auto executorState = std::make_shared<ProbeExecutorState>();
	const auto executorId = Vans::VansMakeStableId<Vans::VansActionExecutorIdTag>("Executor.ProbeRunning");
	const auto failExecutorId = Vans::VansMakeStableId<Vans::VansActionExecutorIdTag>("Executor.ProbeFail");
	if (!executors.Register("Executor.ProbeRunning",
		[executorState](const Vans::VansCompiledActionDefinition&)
		{ return std::make_unique<ProbeRunningExecutor>(executorState); }, error) ||
		!executors.Register("Executor.ProbeFail",
			[](const Vans::VansCompiledActionDefinition&)
			{ return std::make_unique<ProbeFailExecutor>(); }, error) ||
		!executors.Seal(error)) return false;
	Vans::VansActionDriverRegistry drivers;
	auto sidecarState = std::make_shared<ProbeSidecarState>();
	if (!drivers.RegisterExecutorOwned("Test.Executor", error) ||
		!drivers.RegisterSidecar("Test.Sidecar",
			[sidecarState](const Vans::VansCompiledActionRecord&)
			{ return std::make_unique<ProbeSidecarDriver>(sidecarState); }, error) ||
		!drivers.Seal(error))
		return false;
	Vans::VansActionDefinitionRegistry definitions;
	auto action = std::make_shared<Vans::VansCompiledActionDefinition>();
	action->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.Host");
	action->name = "Action.Test.Host";
	action->contentHash = 901;
	action->executor = executorId;
	action->concurrencyGroup = Vans::VansMakeStableId<Vans::VansActionConcurrencyGroupIdTag>("Group.Test");
	action->concurrencyPolicy = Vans::VansActionConcurrencyPolicy::RejectNew;
	action->program.commit.operations.push_back({ "Gameplay.Attributes.Consume",
		Vans::VansSerializedValue::Object({
			{ "attribute", Vans::VansSerializedValue::String("Character.Energy") },
			{ "amount", Vans::VansSerializedValue::Float(30.0) }
		}) });
	action->program.commit.operations.push_back({ "Core.ExternalCost.Commit",
		Vans::VansSerializedValue::Object({
			{ "operation", Vans::VansSerializedValue::String("Project.Inventory.Consume") },
			{ "resource", Vans::VansSerializedValue::String("Inventory.Test.Ammo") },
			{ "amount", Vans::VansSerializedValue::Float(2.0) }
		}) });
	action->program.commit.operations.push_back({ "Gameplay.Cooldown.Apply",
		Vans::VansSerializedValue::Object({
			{ "duration", Vans::VansSerializedValue::Float(0.5) },
			{ "tag", Vans::VansSerializedValue::String("Cooldown.Test") }
		}) });
	action->program.commit.operations.push_back({ "Gameplay.Cooldown.Apply",
		Vans::VansSerializedValue::Object({
			{ "duration", Vans::VansSerializedValue::Float(1.0) },
			{ "tag", Vans::VansSerializedValue::String("Cooldown.Shared") }
		}) });
	action->program.commit.operations.push_back({ "Gameplay.Tags.Grant",
		Vans::VansSerializedValue::Object({
			{ "tags", Vans::VansSerializedValue::Array({
				Vans::VansSerializedValue::String("Action.Running") }) }
		}) });
	auto persistentDefinition = std::make_shared<Vans::VansCompiledActionDefinition>(*action);
	persistentDefinition->id =
		Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.Persistent");
	persistentDefinition->name = "Action.Test.Persistent";
	persistentDefinition->contentHash = 908;
	persistentDefinition->program.commit.operations.erase(
		persistentDefinition->program.commit.operations.begin() + 1);
	auto queuedAction = std::make_shared<Vans::VansCompiledActionDefinition>(*action);
	queuedAction->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.Queued");
	queuedAction->name = "Action.Test.Queued";
	queuedAction->contentHash = 902;
	queuedAction->concurrencyGroup =
		Vans::VansMakeStableId<Vans::VansActionConcurrencyGroupIdTag>("Group.Queue");
	queuedAction->concurrencyPolicy = Vans::VansActionConcurrencyPolicy::QueueNew;
	queuedAction->concurrencyLimit = 1;
	queuedAction->concurrencyQueueTimeoutSeconds = 1.0;
	queuedAction->program.commit.operations.clear();
	auto timeoutAction = std::make_shared<Vans::VansCompiledActionDefinition>(*queuedAction);
	timeoutAction->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.QueueTimeout");
	timeoutAction->name = "Action.Test.QueueTimeout";
	timeoutAction->contentHash = 903;
	timeoutAction->concurrencyQueueTimeoutSeconds = 0.05;
	auto transitionTarget = std::make_shared<Vans::VansCompiledActionDefinition>(*queuedAction);
	transitionTarget->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.TransitionTarget");
	transitionTarget->name = "Action.Test.TransitionTarget";
	transitionTarget->contentHash = 904;
	transitionTarget->concurrencyGroup = {};
	transitionTarget->concurrencyPolicy = Vans::VansActionConcurrencyPolicy::Allow;
	auto sidecarAction = std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	sidecarAction->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.Sidecar");
	sidecarAction->name = "Action.Test.Sidecar";
	sidecarAction->contentHash = 912;
	sidecarAction->program.execute.drivers.push_back({
		"Test.Sidecar", Vans::VansSerializedValue::Object({}) });
	auto transitionSource = std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	transitionSource->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.TransitionSource");
	transitionSource->name = "Action.Test.TransitionSource";
	transitionSource->contentHash = 905;
	transitionSource->program.transitions.push_back({ "Core.Transition.Combo",
		Vans::VansSerializedValue::Object({
			{ "name", Vans::VansSerializedValue::String("BufferedCombo") },
			{ "input", Vans::VansSerializedValue::String("Combo") },
			{ "target", Vans::VansSerializedValue::String(transitionTarget->name) },
			{ "openTime", Vans::VansSerializedValue::Float(0.3) },
			{ "closeTime", Vans::VansSerializedValue::Float(1.0) },
			{ "priority", Vans::VansSerializedValue::Int(10) },
			{ "cancelSource", Vans::VansSerializedValue::Bool(true) },
			{ "contextPatch", Vans::VansSerializedValue::Object({
				{ "comboStage", Vans::VansSerializedValue::Int(2) }
			}) }
		}) });
	transitionSource->program.policies.push_back({ "Core.Policy.InputBuffer",
		Vans::VansSerializedValue::Object({
			{ "enabled", Vans::VansSerializedValue::Bool(true) },
			{ "duration", Vans::VansSerializedValue::Float(0.5) },
			{ "maximumEntries", Vans::VansSerializedValue::Int(1) }
		}) });
	auto failureSource = std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	failureSource->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.FailureSource");
	failureSource->name = "Action.Test.FailureSource";
	failureSource->contentHash = 906;
	failureSource->executor = failExecutorId;
	failureSource->program.policies.push_back({ "Core.Policy.Failure",
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String(transitionTarget->name) },
			{ "errors", Vans::VansSerializedValue::Array({
				Vans::VansSerializedValue::String("Execution") }) }
		}) });
	auto targetingAction = std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	targetingAction->id = Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.Targeting");
	targetingAction->name = "Action.Test.Targeting";
	targetingAction->contentHash = 907;
	targetingAction->program.activate.operations.push_back({ "Gameplay.Targeting.Resolve",
		Vans::VansSerializedValue::Object({
			{ "asset", Vans::VansSerializedValue::String("Targeting.Test.Primary") }
		}) });
	auto setByCallerAction = std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	setByCallerAction->id =
		Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.SetByCaller");
	setByCallerAction->name = "Action.Test.SetByCaller";
	setByCallerAction->contentHash = 909;
	setByCallerAction->program.commit.operations.push_back({ "Gameplay.Effects.Apply",
		Vans::VansSerializedValue::Object({
			{ "asset", Vans::VansSerializedValue::String(setByCallerEffect->name) },
			{ "setByCaller", Vans::VansSerializedValue::Object({
				{ "Effect.Amount", Vans::VansSerializedValue::Float(12.5) }
			}) }
		}) });
	auto preflightAction = std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	preflightAction->id =
		Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.EffectPreflight");
	preflightAction->name = "Action.Test.EffectPreflight";
	preflightAction->contentHash = 910;
	preflightAction->program.commit.operations.push_back({ "Gameplay.Attributes.Consume",
		Vans::VansSerializedValue::Object({
			{ "attribute", Vans::VansSerializedValue::String("Character.Energy") },
			{ "amount", Vans::VansSerializedValue::Float(10.0) }
		}) });
	preflightAction->program.commit.operations.push_back({ "Gameplay.Cooldown.Apply",
		Vans::VansSerializedValue::Object({
			{ "duration", Vans::VansSerializedValue::Float(1.0) },
			{ "tag", Vans::VansSerializedValue::String("Cooldown.Test") }
		}) });
	preflightAction->program.commit.operations.push_back({ "Gameplay.Effects.Apply",
		Vans::VansSerializedValue::Object({
			{ "asset", Vans::VansSerializedValue::String(setByCallerEffect->name) }
		}) });
	auto commitFailureAction =
		std::make_shared<Vans::VansCompiledActionDefinition>(*transitionTarget);
	commitFailureAction->id =
		Vans::VansMakeStableId<Vans::VansActionIdTag>("Action.Test.CommitFailure");
	commitFailureAction->name = "Action.Test.CommitFailure";
	commitFailureAction->contentHash = 911;
	commitFailureAction->program.commit.operations.push_back({ "Gameplay.Attributes.Consume",
		Vans::VansSerializedValue::Object({
			{ "attribute", Vans::VansSerializedValue::String("Character.Energy") },
			{ "amount", Vans::VansSerializedValue::Float(10.0) }
		}) });
	commitFailureAction->program.commit.operations.push_back({ "Gameplay.Cooldown.Apply",
		Vans::VansSerializedValue::Object({
			{ "duration", Vans::VansSerializedValue::Float(1.0) },
			{ "tag", Vans::VansSerializedValue::String("Cooldown.Test") }
		}) });
	commitFailureAction->program.commit.operations.push_back({ "Gameplay.Effects.Apply",
		Vans::VansSerializedValue::Object({
			{ "asset", Vans::VansSerializedValue::String(removeOnEndEffect->name) },
			{ "removeOnEnd", Vans::VansSerializedValue::Bool(true) }
		}) });
	commitFailureAction->program.commit.operations.push_back({ "Gameplay.Effects.Apply",
		Vans::VansSerializedValue::Object({
			{ "asset", Vans::VansSerializedValue::String(failingEffect->name) }
		}) });
	if (!definitions.Register(action, error) ||
		!definitions.Register(queuedAction, error) ||
		!definitions.Register(timeoutAction, error) ||
		!definitions.Register(transitionTarget, error) ||
		!definitions.Register(sidecarAction, error) ||
		!definitions.Register(transitionSource, error) ||
		!definitions.Register(failureSource, error) ||
		!definitions.Register(targetingAction, error) ||
		!definitions.Register(setByCallerAction, error) ||
		!definitions.Register(preflightAction, error) ||
		!definitions.Register(commitFailureAction, error) ||
		!definitions.Register(persistentDefinition, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansTargetingPolicyRegistry targetingPolicies;
	Vans::VansTargetingPolicy targetingPolicy;
	targetingPolicy.id =
		Vans::VansMakeStableId<Vans::VansTargetingPolicyIdTag>("Targeting.Test.Primary");
	targetingPolicy.name = "Targeting.Test.Primary";
	targetingPolicy.steps.push_back({
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Targeting.Acquire.PrimaryTarget"),
		Vans::VansSerializedValue::Object({}) });
	targetingPolicy.steps.push_back({
		Vans::VansMakeStableId<Vans::VansActionGraphNodeTypeIdTag>("Targeting.Lock.Entity"),
		Vans::VansSerializedValue::Object({}) });
	if (!targetingPolicies.Register(std::move(targetingPolicy), error) ||
		!targetingPolicies.Seal(error)) return ExpectGAF(false, error.c_str());
	Vans::VansTargetingHandlerRegistry targetingHandlers;
	if (!Vans::VansRegisterBuiltInTargetingHandlers(targetingHandlers, error) ||
		!targetingHandlers.Seal(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionHostDependencies dependencies;
	dependencies.definitions = &definitions;
	dependencies.executors = &executors;
	dependencies.drivers = &drivers;
	dependencies.tagDictionary = &tags;
	dependencies.attributeRegistry = &attributes;
	dependencies.effectRegistry = &effects;
	dependencies.cueRegistry = &cueRegistry;
	dependencies.targetingPolicies = &targetingPolicies;
	dependencies.targetingHandlers = &targetingHandlers;
	dependencies.services = &services;
	dependencies.externalCosts = &externalCosts;
	Vans::VansActionHost host({ 7, 1 }, dependencies);
	if (!host.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc targetingGrant;
	targetingGrant.action = targetingAction->id;
	targetingGrant.source = 43;
	const Vans::VansActionSpecHandle targetingSpec = host.Grant(targetingGrant, error);
	Vans::VansActionActivationRequest targetingRequest;
	targetingRequest.spec = targetingSpec;
	targetingRequest.context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, { 71, 1 });
	const Vans::VansActionResult targetingDryRun = host.CanActivate(
		targetingRequest.spec, targetingRequest.context);
	const Vans::VansActionResult targeted = host.Activate(targetingRequest);
	const auto targetedSnapshot = targeted ? host.Query(targeted.action) : std::nullopt;
	const Vans::VansTargetDataHandle activeTargetData = targetedSnapshot
		? targetedSnapshot->context.TargetData(Vans::VansActionContextSlots::TargetData)
		: Vans::VansTargetDataHandle{};
	const Vans::VansTargetData* activeTargets = host.ResolveTargetData(activeTargetData);
	const auto* activeTarget = activeTargets && !activeTargets->values.empty()
		? std::get_if<Vans::VansEntityHandle>(&activeTargets->values.front()) : nullptr;
	if (!ExpectGAF(targetingSpec && targetingDryRun && targeted && activeTarget &&
		activeTarget->index == 71,
		"Action Host did not execute TargetingPolicy or retain TargetData")) return false;
	if (!host.Cancel(targeted.action, Vans::VansActionCancelReason::System, error) ||
		!ExpectGAF(host.ResolveTargetData(activeTargetData) == nullptr,
			"Action Host leaked TargetData after the Action ended") ||
		!host.Revoke(targetingSpec, Vans::VansActionRevokePolicy::CancelRunning, error)) return false;
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
	executorState->tickCount = 0;
	executorState->eventCount = 0;
	executorState->finishCount = 0;
	Vans::VansActionGrantDesc grant;
	grant.action = action->id;
	grant.source = 44;
	SetGrantExtension(grant, "Gameplay.Charges", Vans::VansSerializedValue::Object({
		{ "count", Vans::VansSerializedValue::Int(2) }
	}));
	const auto spec = host.Grant(grant, error);
	if (!spec) return ExpectGAF(false, error.c_str());
	int startedEvents = 0;
	int endedEvents = 0;
	int queuedEvents = 0;
	auto startedConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansActionStartedEvent>(
		[&](const auto&) { ++startedEvents; }, Vans::VansEventLane::GameLogic);
	auto endedConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansActionEndedEvent>(
		[&](const auto&) { ++endedEvents; }, Vans::VansEventLane::GameLogic);
	auto queuedConnection = Vans::VansEventBus::Get().Subscribe<Vans::VansActionQueuedEvent>(
		[&](const auto&) { ++queuedEvents; }, Vans::VansEventLane::GameLogic);
	Vans::VansActionActivationRequest request;
	request.spec = spec;
	request.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 7, 1 });
	request.context.correlationId = 2;
	const auto first = host.Activate(request);
	if (!ExpectGAF(first && first.action && host.Query(first.action)->state == Vans::VansActionInstanceState::Waiting &&
		std::abs(host.Attributes().Current(energyId) - 70.0) < 0.0001 &&
		std::abs(externalCosts.balance - 3.0) < 0.0001 &&
		host.Tags().Has(*tags.FindId("Action.Running")) &&
		host.Tags().Has(*tags.FindId("Cooldown.Test")) &&
		host.Tags().Has(*tags.FindId("Cooldown.Shared")) && host.IsCooldownActive(action->id),
		"Action Host 未完成激活 Commit")) return false;
	const auto blocked = host.Activate(request);
	if (!ExpectGAF(!blocked && blocked.error == Vans::VansActionError::Rejected,
		"Action Host 未执行 Cooldown 门禁")) return false;
	if (!host.Cancel(first.action, Vans::VansActionCancelReason::User, error)) return false;
	if (!ExpectGAF(host.Query(first.action)->state == Vans::VansActionInstanceState::Ended &&
		std::abs(host.Attributes().Current(energyId) - 70.0) < 0.0001 &&
		std::abs(externalCosts.balance - 3.0) < 0.0001 &&
		!host.Tags().Has(*tags.FindId("Action.Running")),
		"Action cancellation did not preserve committed costs or release lifecycle resources")) return false;
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
	if (!ExpectGAF(startedEvents == 1 && endedEvents == 1,
		"Action lifecycle 事实事件未按 lane 发布")) return false;
	host.Tick(0.5);
	if (!ExpectGAF(host.IsCooldownActive(action->id) &&
		!host.Tags().Has(*tags.FindId("Cooldown.Test")) &&
		host.Tags().Has(*tags.FindId("Cooldown.Shared")),
		"Action Host did not expire independent cooldown entries deterministically")) return false;
	host.Tick(0.5);
	if (!ExpectGAF(!host.IsCooldownActive(action->id) && host.Query(first.action).has_value(),
		"Action cooldown collection or history snapshot is invalid")) return false;
	executorState->tickCount = 0;
	const auto second = host.Activate(request);
	if (!second)
	{
		std::cerr << "[GAF] second Host activation failed: " << second.message << '\n';
		return false;
	}
	host.Tick(0.1);
	host.Tick(0.1);
	if (!ExpectGAF(host.Query(second.action)->state == Vans::VansActionInstanceState::Ended &&
		host.Query(second.action)->endReason == Vans::VansActionEndReason::Completed &&
		std::abs(host.Attributes().Current(energyId) - 40.0) < 0.0001 &&
		std::abs(externalCosts.balance - 1.0) < 0.0001 &&
		executorState->finishCount == 2, "Action Executor 完成路径或 Finish 次数错误")) return false;
	host.Tick(1.0);
	std::shared_ptr<Vans::VansActionHost> hostView(&host, [](Vans::VansActionHost*) {});
	const auto schedulerHandle = scheduler.Register(hostView, error);
	if (!schedulerHandle) return ExpectGAF(false, error.c_str());
	executorState->tickCount = 0;
	Vans::VansActionGrantDesc lateGrant;
	lateGrant.action = transitionTarget->id;
	lateGrant.source = 47;
	const Vans::VansActionSpecHandle lateSpec = host.Grant(lateGrant, error);
	Vans::VansActionActivationRequest lateRequest = request;
	lateRequest.spec = lateSpec;
	const auto lateAction = host.Activate(lateRequest);
	Vans::VansActionEvent event;
	event.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Action.Event.Probe");
	event.stableName = "Action.Event.Probe";
	if (!lateAction || !host.EnqueueEvent(lateAction.action, std::move(event), error))
		return ExpectGAF(false, lateAction ? error.c_str() : lateAction.message.c_str());
	if (!ExpectGAF(scheduler.RunLateContinuation() && !scheduler.RunLateContinuation() &&
		executorState->eventCount == 1 && executorState->tickCount == 1,
		"ActionScheduler 未限制 SameFrame late continuation 为一次")) return false;
	if (!host.Cancel(lateAction.action, Vans::VansActionCancelReason::System, error)) return false;
	executorState->tickCount = 0;
	executorState->eventCount = 0;
	Vans::VansActionGrantDesc sidecarGrant;
	sidecarGrant.action = sidecarAction->id;
	sidecarGrant.source = 48;
	const Vans::VansActionSpecHandle sidecarSpec = host.Grant(sidecarGrant, error);
	Vans::VansActionActivationRequest sidecarRequest = request;
	sidecarRequest.spec = sidecarSpec;
	const Vans::VansActionResult sidecarFirst = host.Activate(sidecarRequest);
	Vans::VansActionEvent sidecarEvent;
	sidecarEvent.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Action.Event.Sidecar");
	sidecarEvent.stableName = "Action.Event.Sidecar";
	if (!sidecarFirst || !host.EnqueueEvent(sidecarFirst.action, std::move(sidecarEvent), error) ||
		!host.RunLateContinuation() ||
		!ExpectGAF(sidecarState->startCount == 1 && sidecarState->eventCount == 1 &&
			sidecarState->frameTickCount == 0 && executorState->eventCount == 1,
			"Action Sidecar did not observe late event exactly once without a second frame Tick") ||
		!host.Cancel(sidecarFirst.action, Vans::VansActionCancelReason::System, error) ||
		!ExpectGAF(sidecarState->cancelCount == 1 &&
			sidecarState->lastCancel == Vans::VansActionCancelReason::System &&
			sidecarState->finishCount == 1,
			"Action Sidecar lost the precise cancellation reason or Finish lifecycle")) return false;
	executorState->tickCount = 0;
	const Vans::VansActionResult sidecarSecond = host.Activate(sidecarRequest);
	if (!sidecarSecond) return ExpectGAF(false, sidecarSecond.message.c_str());
	host.Tick(0.1);
	if (!ExpectGAF(sidecarState->startCount == 2 && sidecarState->frameTickCount == 1,
		"Action Sidecar frame Tick did not run exactly once") ||
		!host.Cancel(sidecarSecond.action, Vans::VansActionCancelReason::System, error) ||
		!host.Revoke(sidecarSpec, Vans::VansActionRevokePolicy::KeepRunning, error) ||
		!scheduler.Unregister(schedulerHandle) ||
		!host.Revoke(lateSpec, Vans::VansActionRevokePolicy::KeepRunning, error)) return false;
	if (!host.Revoke(spec, Vans::VansActionRevokePolicy::KeepRunning, error)) return false;
	Vans::VansActionGrantDesc queuedGrant;
	queuedGrant.action = queuedAction->id;
	queuedGrant.source = 45;
	const Vans::VansActionSpecHandle queuedSpec = host.Grant(queuedGrant, error);
	queuedGrant.action = timeoutAction->id;
	queuedGrant.source = 46;
	const Vans::VansActionSpecHandle timeoutSpec = host.Grant(queuedGrant, error);
	if (!queuedSpec || !timeoutSpec) return ExpectGAF(false, error.c_str());
	executorState->tickCount = 0;
	Vans::VansActionActivationRequest queuedRequest;
	queuedRequest.spec = queuedSpec;
	queuedRequest.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 7, 1 });
	const Vans::VansActionResult queueOwner = host.Activate(queuedRequest);
	const Vans::VansActionResult queued = host.Activate(queuedRequest);
	if (!ExpectGAF(queueOwner && queued &&
		queued.disposition == Vans::VansActionActivationDisposition::Queued &&
		host.Query(queued.action)->state == Vans::VansActionInstanceState::Queued,
		"QueueNew did not return a queryable queued ActionHandle")) return false;
	host.Tick(0.1);
	host.Tick(0.1);
	if (!ExpectGAF(host.Query(queueOwner.action)->state == Vans::VansActionInstanceState::Ended &&
		host.Query(queued.action)->state == Vans::VansActionInstanceState::Waiting,
		"Queued Action did not preserve its Handle while acquiring the released slot")) return false;
	host.Tick(0.1);
	if (!ExpectGAF(host.Query(queued.action)->state == Vans::VansActionInstanceState::Ended,
		"Dequeued Action did not complete through the regular Executor lifecycle")) return false;
	executorState->tickCount = 0;
	const Vans::VansActionResult timeoutOwner = host.Activate(queuedRequest);
	Vans::VansActionActivationRequest timeoutRequest = queuedRequest;
	timeoutRequest.spec = timeoutSpec;
	const Vans::VansActionResult timedQueue = host.Activate(timeoutRequest);
	host.Tick(0.1);
	const auto timedSnapshot = host.Query(timedQueue.action);
	if (!ExpectGAF(timeoutOwner && timedQueue &&
		timedQueue.disposition == Vans::VansActionActivationDisposition::Queued &&
		timedSnapshot && timedSnapshot->state == Vans::VansActionInstanceState::Ended &&
		timedSnapshot->endReason == Vans::VansActionEndReason::TimedOut &&
		timedSnapshot->error == Vans::VansActionError::Timeout,
		"Concurrency queue timeout was not machine-queryable")) return false;
	if (!host.Cancel(timeoutOwner.action, Vans::VansActionCancelReason::System, error)) return false;
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
	if (!ExpectGAF(queuedEvents == 2, "Action queued facts were not published exactly once")) return false;
	if (!host.Revoke(queuedSpec, Vans::VansActionRevokePolicy::CancelRunning, error) ||
		!host.Revoke(timeoutSpec, Vans::VansActionRevokePolicy::CancelRunning, error)) return false;
	Vans::VansActionSetDefinition set;
	set.id = Vans::VansMakeStableId<Vans::VansActionSetIdTag>("ActionSet.Test");
	set.name = "ActionSet.Test";
	SetGrantExtension(grant, "Gameplay.Charges", Vans::VansSerializedValue::Object({
		{ "count", Vans::VansSerializedValue::Int(1) }
	}));
	set.grants.push_back(grant);
	const auto setHandle = host.ApplyActionSet(set, error);
	if (!ExpectGAF(setHandle && host.GrantedActions().size() == 1,
		"ActionSet 未批量授予 Action")) return false;
	if (!ExpectGAF(host.RevokeActionSet(setHandle, error) && host.GrantedActions().empty(),
		"ActionSet 未成组撤销 Action")) return false;
	Vans::VansActionHost transitionHost({ 9, 1 }, dependencies);
	if (!transitionHost.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc transitionGrant;
	transitionGrant.source = 90;
	transitionGrant.action = transitionSource->id;
	const Vans::VansActionSpecHandle transitionSourceSpec =
		transitionHost.Grant(transitionGrant, error);
	transitionGrant.source = 91;
	transitionGrant.action = transitionTarget->id;
	const Vans::VansActionSpecHandle transitionTargetSpec =
		transitionHost.Grant(transitionGrant, error);
	transitionGrant.source = 92;
	transitionGrant.action = failureSource->id;
	const Vans::VansActionSpecHandle failureSourceSpec =
		transitionHost.Grant(transitionGrant, error);
	if (!transitionSourceSpec || !transitionTargetSpec || !failureSourceSpec)
		return ExpectGAF(false, error.c_str());
	std::shared_ptr<Vans::VansActionHost> transitionHostView(
		&transitionHost, [](Vans::VansActionHost*) {});
	const Vans::VansActionSchedulerHandle transitionSchedulerHandle =
		scheduler.Register(transitionHostView, error);
	if (!transitionSchedulerHandle) return ExpectGAF(false, error.c_str());
	executorState->tickCount = 0;
	Vans::VansActionActivationRequest routedActivation;
	routedActivation.spec = transitionSourceSpec;
	routedActivation.context.SetEntity(Vans::VansActionContextSlots::Owner, { 9, 1 });
	routedActivation.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 9, 1 });
	const Vans::VansActionResult routedSource = transitionHost.Activate(routedActivation);
	Vans::VansActionCommand routeCommand;
	routeCommand.service = Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Action");
	routeCommand.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Transition");
	routeCommand.stableName = "Transition";
	routeCommand.action = routedSource.action;
	routeCommand.context = routedActivation.context;
	routeCommand.payload = Vans::VansSerializedValue::Object({
		{ "action", Vans::VansSerializedValue::String("Action.Test.TransitionTarget") }
	});
	const Vans::VansActionCommandResult routed = services.Execute(routeCommand);
	transitionHost.Tick(0.0);
	const auto routedActions = transitionHost.ActiveActions();
	const auto routedTarget = std::find_if(routedActions.begin(), routedActions.end(),
		[&](const auto& snapshot) { return snapshot.action == transitionTarget->id; });
	if (!ExpectGAF(routed && routedSource &&
		transitionHost.Query(routedSource.action)->endReason == Vans::VansActionEndReason::Interrupted &&
		routedTarget != routedActions.end(),
		"Service.Action did not route a Graph transition through the Host lifecycle")) return false;
	if (!transitionHost.Cancel(
		routedTarget->handle, Vans::VansActionCancelReason::System, error)) return false;
	executorState->tickCount = 0;
	Vans::VansActionActivationRequest transitionActivation;
	transitionActivation.spec = transitionSourceSpec;
	transitionActivation.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 9, 1 });
	transitionActivation.context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, { 99, 1 });
	const Vans::VansActionResult transitionOwner = transitionHost.Activate(transitionActivation);
	Vans::VansActionContext inputContext;
	inputContext.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, { 100, 1 });
	const Vans::VansActionResult buffered = transitionHost.ActivateInput("Combo", inputContext);
	if (!ExpectGAF(transitionOwner && buffered &&
		buffered.disposition == Vans::VansActionActivationDisposition::Queued &&
		buffered.action == transitionOwner.action,
		"Action transition input did not enter the configured buffer")) return false;
	transitionHost.Tick(0.3);
	const auto transitionedSource = transitionHost.Query(transitionOwner.action);
	const auto transitionedActions = transitionHost.ActiveActions();
	const auto transitionedTarget = std::find_if(transitionedActions.begin(), transitionedActions.end(),
		[&](const auto& snapshot) { return snapshot.action == transitionTarget->id; });
	if (!ExpectGAF(transitionedSource &&
		transitionedSource->state == Vans::VansActionInstanceState::Ended &&
		transitionedSource->endReason == Vans::VansActionEndReason::Interrupted &&
		transitionedTarget != transitionedActions.end(),
		"Buffered Action transition did not activate its target and interrupt its source")) return false;
	if (!transitionHost.Cancel(
		transitionedTarget->handle, Vans::VansActionCancelReason::System, error)) return false;
	executorState->tickCount = 0;
	Vans::VansActionActivationRequest failureActivation;
	failureActivation.spec = failureSourceSpec;
	failureActivation.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 9, 1 });
	const Vans::VansActionResult failedSource = transitionHost.Activate(failureActivation);
	if (!ExpectGAF(failedSource && transitionHost.Query(failedSource.action)->state ==
		Vans::VansActionInstanceState::Ended,
		"Failure fallback source did not reach a terminal state")) return false;
	transitionHost.Tick(0.0);
	const auto fallbackActions = transitionHost.ActiveActions();
	const auto fallbackTarget = std::find_if(fallbackActions.begin(), fallbackActions.end(),
		[&](const auto& snapshot) { return snapshot.action == transitionTarget->id; });
	if (!ExpectGAF(fallbackTarget != fallbackActions.end(),
		"Action failure fallback was lost before deferred source recycling")) return false;
	if (!transitionHost.Cancel(
		fallbackTarget->handle, Vans::VansActionCancelReason::System, error)) return false;
	if (!scheduler.Unregister(transitionSchedulerHandle)) return false;
	Vans::VansActionHostDependencies limitedDependencies = dependencies;
	limitedDependencies.performance.maximumActiveActionsPerHost = 1;
	limitedDependencies.performance.maximumPayloadBytes = 32;
	Vans::VansActionHost limitedHost({ 8, 1 }, limitedDependencies);
	if (!limitedHost.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc limitedGrant;
	limitedGrant.action = queuedAction->id;
	limitedGrant.source = 88;
	const Vans::VansActionSpecHandle limitedSpec = limitedHost.Grant(limitedGrant, error);
	Vans::VansActionActivationRequest limitedRequest;
	limitedRequest.spec = limitedSpec;
	limitedRequest.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 8, 1 });
	Vans::VansActionActivationRequest oversizedPayloadRequest = limitedRequest;
	oversizedPayloadRequest.context.SetSerialized(Vans::VansActionContextSlots::Payload,
		Vans::VansSerializedValue::Object({
		{ "oversized", Vans::VansSerializedValue::String(std::string(64, 'x')) }
	}));
	if (!ExpectGAF(limitedHost.CanActivate(oversizedPayloadRequest.spec,
		oversizedPayloadRequest.context).error == Vans::VansActionError::Budget,
		"Action Host accepted a Context payload above the project budget")) return false;
	const Vans::VansActionResult limitedFirst = limitedHost.Activate(limitedRequest);
	Vans::VansActionEvent oversizedEvent;
	oversizedEvent.stableName = "Event.Test.PayloadBudget";
	oversizedEvent.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>(oversizedEvent.stableName);
	oversizedEvent.payload = Vans::VansSerializedValue::Object({
		{ "data", Vans::VansSerializedValue::String(std::string(64, 'x')) } });
	if (!ExpectGAF(limitedFirst && !limitedHost.EnqueueEvent(limitedFirst.action, oversizedEvent, error) &&
		limitedHost.Query(limitedFirst.action)->recentEvents.empty(),
		"Oversized Action event was published before its payload budget check")) return false;
	const Vans::VansActionResult limitedBlocked = limitedHost.Activate(limitedRequest);
	if (!ExpectGAF(limitedFirst && !limitedBlocked &&
		limitedBlocked.error == Vans::VansActionError::Budget,
		"Action Host budget did not reject an excess active Action")) return false;
	if (!limitedHost.Cancel(limitedFirst.action, Vans::VansActionCancelReason::System, error)) return false;
	const Vans::VansActionResult limitedAfterRelease = limitedHost.Activate(limitedRequest);
	if (!limitedAfterRelease) return ExpectGAF(false,
		"Action Host budget capacity was not restored after an Action ended");
	if (!limitedHost.Cancel(
		limitedAfterRelease.action, Vans::VansActionCancelReason::System, error)) return false;
	Vans::VansActionHost persistenceSource({ 10, 1 }, dependencies);
	if (!persistenceSource.Initialize(error) ||
		!persistenceSource.Attributes().ApplyBase(energyId,
			Vans::VansAttributeBaseOperation::Set, 77.0)) return false;
	Vans::VansActionGrantDesc persistentGrant;
	persistentGrant.action = persistentDefinition->id;
	persistentGrant.source = 1001;
	SetGrantExtension(persistentGrant, "Core.Grant.Lifetime",
		Vans::VansSerializedValue::Object({
			{ "policy", Vans::VansSerializedValue::String("Persistent") }
		}));
	const auto persistentSpec = persistenceSource.Grant(persistentGrant, error);
	Vans::VansActionActivationRequest persistentActivation;
	persistentActivation.spec = persistentSpec;
	persistentActivation.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 10, 1 });
	const auto persistentAction = persistenceSource.Activate(persistentActivation);
	if (!persistentAction || !persistenceSource.Cancel(
		persistentAction.action, Vans::VansActionCancelReason::User, error)) return false;
	if (!ExpectGAF(std::abs(persistenceSource.Attributes().Base(energyId) - 47.0) < 0.0001,
		"Action Host persistent committed Attribute cost was not applied")) return false;
	Vans::VansEffectSpec persistentModifierSpec;
	persistentModifierSpec.definition = persistentModifierEffect;
	persistentModifierSpec.source = 2001;
	persistentModifierSpec.context.correlationId = 7001;
	persistentModifierSpec.context.SetEntity(
		Vans::VansActionContextSlots::Owner, { 10, 1 });
	if (!persistenceSource.Effects().Apply(persistentModifierSpec)) return false;
	Vans::VansTargetData persistentTargets;
	persistentTargets.values.push_back(Vans::VansEntityHandle{ 21, 1 });
	persistentTargets.values.push_back(Vans::VansEntityHandle{ 22, 1 });
	const Vans::VansTargetDataHandle persistentTargetsHandle =
		persistenceSource.StoreTargetData(std::move(persistentTargets));
	Vans::VansEffectSpec persistentPeriodicSpec;
	persistentPeriodicSpec.definition = persistentPeriodicEffect;
	persistentPeriodicSpec.source = 2002;
	persistentPeriodicSpec.context.correlationId = 7002;
	persistentPeriodicSpec.context.randomSeed = 17;
	persistentPeriodicSpec.context.SetTargetData(
		Vans::VansActionContextSlots::TargetData, persistentTargetsHandle);
	persistentPeriodicSpec.context.SetSerialized(Vans::VansActionContextSlots::Payload,
		Vans::VansSerializedValue::Object({
			{ "bonus", Vans::VansSerializedValue::Float(-0.25) }
		}));
	persistentPeriodicSpec.targetData = persistentTargetsHandle;
	persistentPeriodicSpec.setByCaller.emplace(
		persistentSetByCaller.setByCallerField, -1.0);
	const Vans::VansEffectApplicationResult persistentPeriodic =
		persistenceSource.Effects().Apply(persistentPeriodicSpec);
	if (!persistentPeriodic ||
		!persistenceSource.Effects().Tick(0.25) ||
		!ExpectGAF(std::abs(persistenceSource.Attributes().Base(energyId) - 44.25) < 0.0001 &&
			std::abs(persistenceSource.Attributes().Current(energyId) - 49.25) < 0.0001 &&
			persistenceCue->executeCount == 1 && persistenceCue->addCount == 1,
			"Persistent Effect source state was not established")) return false;
	Vans::VansActionHostPersistentState persistentState;
	if (!persistenceSource.CapturePersistentState(persistentState, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansActionHost persistenceTarget({ 11, 1 }, dependencies);
	if (!persistenceTarget.Initialize(error) ||
		!persistenceTarget.RestorePersistentState(persistentState, error))
		return ExpectGAF(false, error.c_str());
	const auto restoredGrants = persistenceTarget.GrantedActions();
	const auto persistentLifetime = restoredGrants.empty() ? nullptr : FindCompiledActionRecord(
		restoredGrants.front().extensions, "Core.Grant.Lifetime");
	if (!ExpectGAF(restoredGrants.size() == 1 && persistentLifetime &&
		Vans::ReadSerializedStringField(persistentLifetime->inputs, "policy") == "Persistent",
		"Action Host persistent Grant did not round-trip")) return false;
	if (!ExpectGAF(std::abs(persistenceTarget.Attributes().Base(energyId) - 44.25) < 0.0001,
		"Action Host persistent committed Attribute cost did not round-trip")) return false;
	if (!ExpectGAF(persistenceTarget.IsCooldownActive(persistentDefinition->id),
		"Action Host persistent cooldown did not round-trip")) return false;
	const auto restoredEffects = persistenceTarget.Effects().Snapshot();
	const auto restoredPeriodic = std::find_if(restoredEffects.begin(), restoredEffects.end(),
		[&](const Vans::VansActiveEffectSnapshot& effect)
		{ return effect.effect == persistentPeriodicEffect->id; });
	if (!ExpectGAF(persistentState.effectService.activeEffects.size() == 2 &&
		restoredEffects.size() == 2 &&
		std::abs(persistenceTarget.Attributes().Current(energyId) - 49.25) < 0.0001 &&
		restoredPeriodic != restoredEffects.end() &&
		std::abs(restoredPeriodic->remainingSeconds - 4.75) < 0.0001 &&
		std::abs(restoredPeriodic->periodRemainingSeconds - 0.75) < 0.0001 &&
		persistenceCue->executeCount == 1 && persistenceCue->addCount == 2,
		"Active Effects did not restore without replaying one-shot behavior")) return false;
	persistenceTarget.Tick(0.75);
	if (!ExpectGAF(std::abs(persistenceTarget.Attributes().Base(energyId) - 41.5) < 0.0001 &&
		std::abs(persistenceTarget.Attributes().Current(energyId) - 46.5) < 0.0001 &&
		persistenceCue->executeCount == 2,
		"Restored periodic Effect did not continue from its saved period")) return false;
	Vans::VansActionHost effectHost({ 12, 1 }, dependencies);
	if (!effectHost.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc effectGrant;
	effectGrant.action = setByCallerAction->id;
	effectGrant.source = 1201;
	const Vans::VansActionSpecHandle effectSpec = effectHost.Grant(effectGrant, error);
	Vans::VansActionActivationRequest effectActivation;
	effectActivation.spec = effectSpec;
	effectActivation.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 12, 1 });
	const Vans::VansActionResult effectAction = effectHost.Activate(effectActivation);
	if (!ExpectGAF(effectAction &&
		std::abs(effectHost.Attributes().Current(energyId) - 112.5) < 0.0001,
		"Action Effect setByCaller values did not reach the production EffectSpec")) return false;
	if (!effectHost.Cancel(effectAction.action, Vans::VansActionCancelReason::System, error))
		return false;
	Vans::VansActionHost preflightHost({ 13, 1 }, dependencies);
	if (!preflightHost.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc preflightGrant;
	preflightGrant.action = preflightAction->id;
	preflightGrant.source = 1301;
	const Vans::VansActionSpecHandle preflightSpec = preflightHost.Grant(preflightGrant, error);
	Vans::VansActionActivationRequest preflightActivation;
	preflightActivation.spec = preflightSpec;
	preflightActivation.context.SetEntity(Vans::VansActionContextSlots::Instigator, { 13, 1 });
	const Vans::VansActionResult preflightResult = preflightHost.Activate(preflightActivation);
	if (!ExpectGAF(!preflightResult &&
		std::abs(preflightHost.Attributes().Current(energyId) - 100.0) < 0.0001 &&
		!preflightHost.IsCooldownActive(preflightAction->id) &&
		!preflightHost.Tags().Has(*tags.FindId("Cooldown.Test")) &&
		preflightHost.Effects().ActiveCount() == 0,
		"Action Effect validation did not run before commit side effects")) return false;
	Vans::VansActionHost commitFailureHost({ 14, 1 }, dependencies);
	if (!commitFailureHost.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc commitFailureGrant;
	commitFailureGrant.action = commitFailureAction->id;
	commitFailureGrant.source = 1401;
	const Vans::VansActionSpecHandle commitFailureSpec =
		commitFailureHost.Grant(commitFailureGrant, error);
	Vans::VansActionActivationRequest commitFailureActivation;
	commitFailureActivation.spec = commitFailureSpec;
	commitFailureActivation.context.SetEntity(
		Vans::VansActionContextSlots::Instigator, { 14, 1 });
	const Vans::VansActionResult commitFailureResult =
		commitFailureHost.Activate(commitFailureActivation);
	if (!ExpectGAF(!commitFailureResult &&
		std::abs(commitFailureHost.Attributes().Current(energyId) - 90.0) < 0.0001 &&
		!commitFailureHost.IsCooldownActive(commitFailureAction->id) &&
		!commitFailureHost.Tags().Has(*tags.FindId("Cooldown.Test")) &&
		!commitFailureHost.Tags().Has(*tags.FindId("Action.Running")) &&
		commitFailureHost.Effects().ActiveCount() == 0 && failingCue->executeCount == 1,
		"Action commit failure did not roll back cooldown or release remove-on-end Effects"))
		return false;

	Vans::VansActionHostDependencies quietDependencies = dependencies;
	quietDependencies.diagnostics.enabled = false;
	externalCosts.balance = 100.0;
	Vans::VansActionHost quietHost({ 15, 1 }, quietDependencies);
	if (!quietHost.Initialize(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionGrantDesc quietGrant;
	quietGrant.action = action->id;
	quietGrant.source = 1501;
	const Vans::VansActionSpecHandle quietSpec = quietHost.Grant(quietGrant, error);
	Vans::VansActionActivationRequest quietActivation;
	quietActivation.spec = quietSpec;
	quietActivation.context.SetEntity(
		Vans::VansActionContextSlots::Instigator, { 15, 1 });
	const Vans::VansActionResult quietAction = quietHost.Activate(quietActivation);
	const auto quietActiveSnapshot = quietAction ? quietHost.Query(quietAction.action) : std::nullopt;
	if (!ExpectGAF(quietAction && quietActiveSnapshot && quietActiveSnapshot->trace.empty(),
		"Disabled GAF diagnostics still captured Action trace")) return false;
	Vans::VansActionEvent quietEvent;
	quietEvent.stableName = "Action.Event.DiagnosticsDisabled";
	quietEvent.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>(quietEvent.stableName);
	if (!quietHost.EnqueueEvent(quietAction.action, std::move(quietEvent), error))
		return ExpectGAF(false, error.c_str());
	const auto quietEventSnapshot = quietHost.Query(quietAction.action);
	if (!ExpectGAF(quietEventSnapshot && quietEventSnapshot->recentEvents.empty(),
		"Disabled GAF diagnostics still captured recent events")) return false;
	if (!quietHost.Cancel(quietAction.action, Vans::VansActionCancelReason::System, error))
		return false;
	quietHost.Tick(0.0);
	if (!ExpectGAF(!quietHost.Query(quietAction.action).has_value(),
		"Disabled GAF diagnostics retained a completed Action snapshot")) return false;
	return true;
}

bool TestGAFPackagingContract()
{
	const char* failureStage = "load engine GAF configuration";
	bool completed = false;
	struct FailureStageReporter
	{
		const char*& stage;
		bool& completed;
		~FailureStageReporter()
		{
			if (!completed)
				std::cerr << "[GAF] Packaging contract failed during: " << stage << '\n';
		}
	} failureStageReporter{ failureStage, completed };
	const std::filesystem::path sourceRoot =
		std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
	Vans::VansGAFProjectConfiguration configuration;
	std::string error;
	if (!Vans::VansGAFProjectConfiguration::Load(
		sourceRoot / "EngineAssets/GAF/ProjectSettings", configuration, error))
		return ExpectGAF(false, error.c_str());
	failureStage = "initialize editable project configuration";
	// 内置配置必须能被真实场景的模块发现入口消费，而不仅仅能解析和打包。
	Vans::VansRuntimeWorld startupWorld;
	Vans::VansGameplayRuntime startupGameplay;
	Vans::VansCameraRuntime startupCamera;
	Vans::VansTimelineRuntimeSystem startupTimeline(*TimelineCatalog().clocks);
	const Vans::VansSceneGameplayContributorContext startupContext{
		startupWorld, startupGameplay, startupCamera, startupTimeline, {}, {} };
	Vans::VansGameplayRuntimeDependencies startupDependencies;
	if (!Vans::VansDiscoverSceneGameplayContributors(
		configuration, startupContext, startupDependencies, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayRuntimeDependencies simulationDependencies;
	std::vector<std::shared_ptr<Vans::VansFakeActionService>> simulationServices;
	if (!Vans::VansDiscoverSimulationGameplayContributors(
		configuration, startupTimeline, simulationDependencies, simulationServices, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(simulationDependencies.projectConfiguration == &configuration &&
			simulationServices.size() == 4 &&
			std::none_of(simulationDependencies.contributors.begin(),
				simulationDependencies.contributors.end(),
				[](const auto& contributor)
				{
					return contributor && contributor->Descriptor().moduleId == "Simulation";
				}),
		"GAF Simulator did not reuse the configured production module catalog")) return false;

	const std::filesystem::path projectRoot =
		std::filesystem::temp_directory_path() / "ForestGAFPackagingContract";
	std::error_code cleanupError;
	std::filesystem::remove_all(projectRoot, cleanupError);
	struct Cleanup
	{
		std::filesystem::path path;
		~Cleanup()
		{
			std::error_code errorCode;
			std::filesystem::remove_all(path, errorCode);
		}
	} cleanup{ projectRoot };
	const std::filesystem::path assetsRoot = projectRoot / "Assets";
	std::filesystem::create_directories(assetsRoot);
	if (!Vans::VansGAFProjectConfiguration::EnsureProjectFiles(
		projectRoot / "ProjectSettings",
		sourceRoot / "EngineAssets/GAF/ProjectSettings", error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGAFProjectConfiguration projectConfiguration;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(
		projectRoot, sourceRoot, projectConfiguration, error))
	{
		return ExpectGAF(false, error.c_str());
	}
	if (!ExpectGAF(projectConfiguration.templates.size() == configuration.templates.size() &&
			std::filesystem::is_regular_file(projectRoot / "ProjectSettings/GAFSettings.json") &&
			std::filesystem::is_regular_file(projectRoot / "ProjectSettings/GAFSchemaRegistry.json") &&
			std::filesystem::is_regular_file(projectRoot / "ProjectSettings/GAFValidationRules.json") &&
			std::filesystem::is_regular_file(projectRoot / "ProjectSettings/GAFTemplates.json"),
			"GAF project settings were not initialized as a complete editable set")) return false;
	failureStage = "round-trip project configuration";
	projectConfiguration.settings.performance.maximumActiveActionsPerHost = 65;
	projectConfiguration.settings.performance.minimumEffectPeriodSeconds = 0.125;
	projectConfiguration.settings.performance.maximumEffectPulsesPerTick = 7;
	if (!SaveContractGafConfiguration(
		projectRoot, sourceRoot, projectConfiguration, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGAFProjectConfiguration savedConfiguration;
	if (!Vans::VansGAFProjectConfiguration::Load(
		projectRoot / "ProjectSettings", savedConfiguration, error) ||
		!ExpectGAF(savedConfiguration.settings.performance.maximumActiveActionsPerHost == 65 &&
			savedConfiguration.settings.performance.minimumEffectPeriodSeconds == 0.125 &&
			savedConfiguration.settings.performance.maximumEffectPulsesPerTick == 7 &&
			savedConfiguration.templates.size() == projectConfiguration.templates.size() &&
			savedConfiguration.allowlist.nodeTypes == projectConfiguration.allowlist.nodeTypes,
			"GAF project configuration did not round-trip all four files")) return false;
	Vans::VansGAFProjectConfiguration invalidConfiguration = savedConfiguration;
	invalidConfiguration.settings.performance.maximumActiveActionsPerHost = 0;
	std::string invalidConfigurationError;
	if (!ExpectGAF(!SaveContractGafConfiguration(
		projectRoot, sourceRoot, invalidConfiguration, invalidConfigurationError) &&
		!invalidConfigurationError.empty(),
		"GAF project configuration accepted a zero runtime budget")) return false;
	invalidConfiguration = savedConfiguration;
	invalidConfiguration.settings.performance.minimumEffectPeriodSeconds = 0.0;
	invalidConfigurationError.clear();
	if (!ExpectGAF(!SaveContractGafConfiguration(
		projectRoot, sourceRoot, invalidConfiguration, invalidConfigurationError) &&
		!invalidConfigurationError.empty(),
		"GAF project configuration accepted a zero Effect period minimum")) return false;
	invalidConfiguration = savedConfiguration;
	invalidConfiguration.settings.performance.maximumEffectPulsesPerTick = 0;
	invalidConfigurationError.clear();
	if (!ExpectGAF(!SaveContractGafConfiguration(
		projectRoot, sourceRoot, invalidConfiguration, invalidConfigurationError) &&
		!invalidConfigurationError.empty(),
		"GAF project configuration accepted a zero Effect pulse budget")) return false;
	failureStage = "index and author gameplay assets";
	const std::filesystem::path gameplayArtifactRoot = projectRoot / "CustomArtifactRoot";
	Vans::VansAssetDatabase database(assetsRoot, gameplayArtifactRoot);
	const std::filesystem::path graphPath = assetsRoot / "RootActionGraph.vactiongraph";
	Vans::VansSerializedValue graph = configuration.templates.at("ActionGraph");
	if (!Vans::SetSerializedPointer(graph, "/nodes/0/type",
		Vans::VansSerializedValue::String("Action.Graph.Wait"), &error) ||
		!Vans::SetSerializedPointer(graph, "/nodes/0/properties",
			Vans::VansSerializedValue::Object({
				{ "seconds", Vans::VansSerializedValue::Float(10.0) }
			}), &error)) return ExpectGAF(false, error.c_str());
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(
		graphPath, graph, error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansAssetScanResult graphScan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	const auto graphRecord = database.Find(graphPath);
	if (!ExpectGAF(graphScan && graphRecord.has_value(),
		"GAF package contract could not register the Action Graph")) return false;

	const std::filesystem::path effectPath = assetsRoot / "ReferencedEffect.veffect";
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(
		effectPath, configuration.templates.at("GameplayEffect"), error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansAssetScanResult effectScan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	const auto effectRecord = database.Find(effectPath);
	if (!ExpectGAF(effectScan && effectRecord.has_value(),
		"GAF package contract could not register referenced effect")) return false;

	Vans::VansSerializedValue action = configuration.templates.at("ActionDefinition");
	if (!Vans::SetSerializedPointer(action, "/actionId",
		Vans::VansSerializedValue::String("Gameplay.Contract.Root"), &error) ||
		!Vans::SetSerializedPointer(action, "/variables",
			Vans::VansSerializedValue::Array({
				Vans::VansSerializedValue::Object({
					{ "name", Vans::VansSerializedValue::String("TimelineValue") },
					{ "type", Vans::VansSerializedValue::String("Core.Value.Float") },
					{ "default", Vans::VansSerializedValue::Float(0.25) }
				})
			}), &error) ||
		!Vans::SetSerializedPointer(action, "/phases/execute/drivers/0/type",
			Vans::VansSerializedValue::String("Core.Driver.Graph"), &error) ||
		!Vans::SetSerializedPointer(action, "/phases/execute/drivers/0/inputs",
			Vans::VansSerializedValue::Object({
				{ "graph", Vans::VansSerializedValue::Object({
					{ "assetGuid", Vans::VansSerializedValue::String(graphRecord->guid.ToString()) }
				}) }
			}), &error)) return ExpectGAF(false, error.c_str());
	if (!Vans::SetSerializedPointer(action, "/phases/commit/operations",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Object({
				{ "type", Vans::VansSerializedValue::String("Gameplay.Effects.Apply") },
				{ "inputs", Vans::VansSerializedValue::Object({
					{ "asset", Vans::VansSerializedValue::Object({
						{ "assetGuid", Vans::VansSerializedValue::String(effectRecord->guid.ToString()) }
					}) },
					{ "removeOnEnd", Vans::VansSerializedValue::Bool(false) }
				}) }
			})
		}), &error)) return ExpectGAF(false, error.c_str());
	const std::filesystem::path actionPath = assetsRoot / "RootAction.vaction";
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(actionPath, action, error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansAssetScanResult actionScan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	const auto actionRecord = database.Find(actionPath);
	if (!ExpectGAF(actionScan && actionRecord.has_value(),
		"GAF package contract could not register root action")) return false;
	failureStage = "cook recursive gameplay asset closure";

	const Vans::VansGameplayPackageCookResult packaged =
		Vans::VansGameplayAssetPackageCooker::CookClosure(
			database, nullptr, { actionRecord->guid.ToString() });
	if (!ExpectGAF(packaged && packaged.assets.size() == 3 &&
		packaged.requiredAssetGuids.size() == 3,
		"GAF package cooker did not produce the recursive dependency closure")) return false;
	for (const Vans::VansGameplayPackagedAssetRecord& record : packaged.assets)
	{
		Vans::VansGameplayCookedAsset cooked;
		if (!ExpectGAF(record.artifactPath.parent_path().parent_path() ==
				gameplayArtifactRoot / "GAF" &&
			std::filesystem::is_regular_file(record.artifactPath) &&
			Vans::VansGameplayAssetStorage::LoadCooked(record.artifactPath, cooked, error) &&
			cooked.contentHash == record.contentHash,
			"GAF packaged artifact could not be verified")) return false;
	}
	Vans::VansAssetObjectRepository sourceAssetObjects;
	if (!BootstrapGameplayMemory(database.All(), sourceAssetObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansIOAudit::Reset();
	Vans::VansGameplayAssetLibrary sourceLibrary;
	if (!sourceLibrary.Load(database.All(), sourceAssetObjects, error) ||
		!ExpectGAF(sourceLibrary.AssetCount() == 3 &&
			sourceLibrary.ResolveAction(actionRecord->guid.ToString()) != nullptr &&
			sourceLibrary.ResolveAction(actionRecord->guid.ToString())->executionGraph != nullptr,
			"GAF source asset library did not compile the indexed Action")) return false;
	failureStage = "initialize gameplay runtime and host";
	Vans::VansGAFSettings runtimeSettings = projectConfiguration.settings;
	runtimeSettings.performance.maximumActiveActionsPerHost = 2;
	runtimeSettings.performance.maximumTasksPerAction = 3;
	runtimeSettings.performance.maximumGraphTransitionsPerTick = 4;
	runtimeSettings.performance.maximumEffectsPerHost = 5;
	runtimeSettings.performance.maximumCueHistoryPerHost = 6;
	runtimeSettings.performance.minimumEffectPeriodSeconds = 0.125;
	runtimeSettings.performance.maximumEffectPulsesPerTick = 7;
	Vans::VansGameplayRuntime gameplayRuntime;
	Vans::VansGameplayRuntimeDependencies runtimeDependencies;
	runtimeDependencies.contributors.push_back(
		Vans::VansMakeGameplayPrimitivesGAFContributor());
	const auto runtimeFakeServices = CreateTestFakeActionServices();
	runtimeDependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Test.SourceRuntime", runtimeFakeServices));
	if (!gameplayRuntime.Initialize(database.All(), sourceAssetObjects,
		runtimeSettings, runtimeDependencies, error))
		return ExpectGAF(false, error.c_str());
	const auto sourceRuntimeIO = Vans::VansIOAudit::Snapshot();
	if (!ExpectGAF(std::none_of(sourceRuntimeIO.begin(), sourceRuntimeIO.end(),
		[](const Vans::VansIOEvent& event)
		{
			return event.operation == Vans::VansIOOperation::Read ||
				event.operation == Vans::VansIOOperation::ReadRange;
		}), "GAF source library/runtime read asset data from disk after memory bootstrap"))
		return false;
	if (!ExpectGAF(gameplayRuntime.Settings().performance.maximumActiveActionsPerHost == 2 &&
		gameplayRuntime.Settings().performance.maximumTasksPerAction == 3 &&
		gameplayRuntime.Settings().performance.maximumGraphTransitionsPerTick == 4 &&
		gameplayRuntime.Settings().performance.maximumEffectsPerHost == 5 &&
		gameplayRuntime.Settings().performance.maximumCueHistoryPerHost == 6 &&
		gameplayRuntime.Settings().performance.minimumEffectPeriodSeconds == 0.125 &&
		gameplayRuntime.Settings().performance.maximumEffectPulsesPerTick == 7 &&
		gameplayRuntime.Services().Resolve(
			Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Action")) &&
		gameplayRuntime.Services().Resolve(
			Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Camera")),
		"Gameplay Runtime did not retain the project GAF performance settings")) return false;
	Vans::VansRuntimeWorld world;
	world.Commands().CreateEntity({ "gaf-runtime-owner", "GAF Runtime Owner", {}, true });
	world.CommitCommands(Vans::VansRuntimeCommandCommitPoint::SceneAssembly);
	const Vans::VansEntityHandle owner = world.Entities().FindByGuid("gaf-runtime-owner");
	Vans::VansGameplayActionHostSetup hostSetup;
	hostSetup.grants.push_back({ actionRecord->guid.ToString() });
	std::shared_ptr<Vans::VansActionHost> runtimeHost =
		gameplayRuntime.CreateHost(owner, hostSetup, error);
	if (!ExpectGAF(runtimeHost && runtimeHost->GrantedActions().size() == 1,
		"GAF Runtime did not create a Host with its configured direct grant")) return false;
	world.Commands().AddActionHostComponent(
		owner, "gaf-runtime-host", runtimeHost, hostSetup.enabled);
	world.CommitCommands(Vans::VansRuntimeCommandCommitPoint::SceneAssembly);
	const Vans::VansComponentHandle hostComponent = world.FindComponentByGuid(
		"gaf-runtime-host", Vans::VansRuntimeComponentType_ActionHost);
	if (!ExpectGAF(hostComponent.IsValid() && runtimeHost->IsEnabled(),
		"RuntimeWorld did not retain the configured ActionHost component")) return false;
	Vans::VansActionActivationRequest activation;
	activation.spec = runtimeHost->GrantedActions().front().handle;
	activation.context.SetEntity(Vans::VansActionContextSlots::Owner, owner);
	activation.context.SetEntity(Vans::VansActionContextSlots::Instigator, owner);
	activation.context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, owner);
	const Vans::VansActionResult activationResult = runtimeHost->Activate(activation);
	if (!ExpectGAF(activationResult && runtimeHost->Query(activationResult.action).has_value(),
		"Scene ActionHost could not activate its configured Action")) return false;
	const Vans::VansActionResult isolatedAction = runtimeHost->Activate(activation);
	if (!ExpectGAF(isolatedAction && isolatedAction.action != activationResult.action,
		"GAF Timeline isolation test could not create two concurrent instances")) return false;
	failureStage = "compile and execute gameplay Timeline";

	const std::array<const char*, 6> gafTimelineTracks{
		"Action.Event", "Action.Window", "Action.Cue", "Action.Parameter",
		"Action.SubAction", "Action.Marker"
	};
	const auto& timelineExtensions = *TimelineCatalog().trackExtensions;
	const auto timelineDescriptors =
		Vans::VansTimelineTrackDescriptorRegistry::Build(timelineExtensions);
	for (const char* stableName : gafTimelineTracks)
	{
		const auto descriptor = std::find_if(timelineDescriptors.begin(), timelineDescriptors.end(),
			[stableName](const auto& item) { return item.stableName == stableName; });
		if (!ExpectGAF(timelineExtensions.Resolve(stableName) != nullptr &&
			descriptor != timelineDescriptors.end(),
			"GAF Timeline track is missing from runtime or editor registries")) return false;
	}

	Vans::VansTimelineAsset timelineAsset;
	timelineAsset.durationTicks = 12;
	timelineAsset.playbackRange = { 0, 12 };
	timelineAsset.workRange = timelineAsset.playbackRange;
	Vans::VansTimelineBinding timelineBinding;
	timelineBinding.id = "gaf-owner";
	timelineBinding.stableId = Vans::VansMakeStableId<Vans::VansTimelineBindingTag>(timelineBinding.id);
	timelineBinding.displayName = "GAF Owner";
	timelineBinding.kind = Vans::VansTimelineBindingKind::RuntimeObject;
	timelineAsset.bindings.push_back(timelineBinding);
	const auto addTimelineTrack = [&](const std::string& type,
		Vans::VansTimelineTick start, Vans::VansTimelineTick duration,
		Vans::VansSerializedValue fields, std::vector<Vans::VansTimelineChannel> channels = {})
	{
		Vans::VansTimelineTrack track;
		track.id = "gaf-track-" + type;
		track.type = Vans::VansTimelineTrackTypeRef::FromName(type);
		track.bindingId = timelineBinding.id;
		track.extensionData = std::move(fields);
		Vans::VansTimelineSection section;
		section.id = "gaf-section-" + type;
		section.startTick = start;
		section.durationTicks = duration;
		section.sourceOutTick = duration;
		section.channels = std::move(channels);
		track.sections.push_back(std::move(section));
		timelineAsset.tracks.push_back(std::move(track));
	};
	const auto emptyPayload = []
	{
		return Vans::VansSerializedValue::Object({});
	};
	addTimelineTrack("Action.Parameter", 0, 10,
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String("Gameplay.Contract.Root") },
			{ "variable", Vans::VansSerializedValue::String("TimelineValue") },
			{ "valueType", Vans::VansSerializedValue::String("Float") },
			{ "actionScope", Vans::VansSerializedValue::String("HostQuery") }
		}), { Vans::VansTimelineChannel{
			"gaf-parameter-channel", "value", Vans::VansTimelineValueType::Float,
			Vans::VansTimelineExtrapolation::None, Vans::VansTimelineExtrapolation::None,
			{ { "gaf-parameter-key", 0, 0.75f,
				Vans::VansTimelineInterpolation::Constant } } } });
	addTimelineTrack("Action.Window", 1, 1,
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String("Gameplay.Contract.Root") },
			{ "window", Vans::VansSerializedValue::String("Attack") },
			{ "payload", emptyPayload() },
			{ "actionScope", Vans::VansSerializedValue::String("HostQuery") }
		}));
	addTimelineTrack("Action.Event", 2, 1,
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String("Gameplay.Contract.Root") },
			{ "event", Vans::VansSerializedValue::String("Timeline.Contract.Event") },
			{ "payload", emptyPayload() },
			{ "actionScope", Vans::VansSerializedValue::String("HostQuery") }
		}));
	addTimelineTrack("Action.Marker", 2, 1,
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String("Gameplay.Contract.Root") },
			{ "marker", Vans::VansSerializedValue::String("Contract") },
			{ "payload", emptyPayload() },
			{ "actionScope", Vans::VansSerializedValue::String("HostQuery") }
		}));
	addTimelineTrack("Action.SubAction", 2, 1,
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String("Gameplay.Contract.Missing") },
			{ "payload", emptyPayload() },
			{ "failurePolicy", Vans::VansSerializedValue::String("Ignore") }
		}));
	addTimelineTrack("Action.Cue", 8, 1,
		Vans::VansSerializedValue::Object({
			{ "action", Vans::VansSerializedValue::String("Gameplay.Contract.Root") },
			{ "cue", Vans::VansSerializedValue::String("Cue.Contract") },
			{ "mode", Vans::VansSerializedValue::String("Execute") },
			{ "scope", Vans::VansSerializedValue::String("Owner") },
			{ "payload", emptyPayload() },
			{ "intensity", Vans::VansSerializedValue::Float(1.0) },
			{ "actionScope", Vans::VansSerializedValue::String("HostQuery") }
		}));

	Vans::VansTimelineCompileOptions timelineOptions;
	timelineOptions.extensions = &timelineExtensions;
	const auto compiledTimeline = Vans::VansTimelineCompiler::Compile(timelineAsset, timelineOptions);
	if (!compiledTimeline)
	{
		for (const auto& diagnostic : compiledTimeline.diagnostics)
			std::cerr << "[GAF Timeline] " << diagnostic.code << ": " << diagnostic.message << '\n';
		return ExpectGAF(false,
			"GAF Timeline tracks did not compile through the shared Timeline compiler");
	}
	Vans::VansTimelineApplierRegistry timelineAppliers;
	if (!Vans::VansRegisterGameplayActionTimelineIntegration(
		gameplayRuntime, timelineAppliers, error)) return ExpectGAF(false, error.c_str());
	for (const char* stableName : gafTimelineTracks)
	{
		const auto output = Vans::VansMakeStableId<Vans::VansTimelineOutputTypeTag>(
			std::string(stableName) + ".Output");
		if (!ExpectGAF(timelineAppliers.SlotOf(output) != Vans::VansInvalidTimelineApplierSlot,
			"GAF Timeline output applier is not registered")) return false;
	}
	if (!timelineAppliers.Seal(false, error)) return ExpectGAF(false, error.c_str());
	Vans::VansTimelineSessionService timelineSessions(
		*TimelineCatalog().clocks, timelineAppliers);
	const auto runTimelineSession = [&](Vans::VansTimelineSessionKind kind)
	{
		Vans::VansTimelineSessionDesc desc;
		desc.kind = kind;
		desc.timeline = compiledTimeline.timeline;
		desc.owner = owner;
		if (kind == Vans::VansTimelineSessionKind::Action)
			desc.scope = Vans::VansMakeExactActionTimelineScope(activationResult.action);
		desc.clockType = std::string(Vans::TimelineClockNames::Manual);
		desc.runtimeBindings.push_back({ timelineBinding.stableId,
			Vans::VansMakeStableId<Vans::VansRuntimeObjectTypeTag>("Gameplay.ActionHostOwner"),
			Vans::VansGenerationHandle{ owner.index, owner.generation }, 1 });
		const auto created = timelineSessions.Create(desc);
		if (!created || !timelineSessions.Play(created.handle))
			return Vans::VansTimelineSessionHandle{};
		timelineSessions.Advance(created.handle, 4.0 / 60000.0);
		timelineSessions.Evaluate(
			created.handle, Vans::VansTimelineEvaluationPhase::PostScript);
		return created.handle;
	};
	const Vans::VansTimelineSessionHandle actionTimeline =
		runTimelineSession(Vans::VansTimelineSessionKind::Action);
	Vans::VansSerializedValue timelineValue;
	const Vans::VansActionFieldId timelineVariable =
		Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("TimelineValue");
	Vans::VansSerializedValue isolatedTimelineValue;
	if (!ExpectGAF(actionTimeline &&
		runtimeHost->ReadVariable(activationResult.action, timelineVariable, timelineValue, error) &&
		runtimeHost->ReadVariable(isolatedAction.action, timelineVariable, isolatedTimelineValue, error) &&
		timelineValue.kind == Vans::VansSerializedValue::Kind::Float &&
		std::abs(timelineValue.floatValue - 0.75) < 0.0001 &&
		isolatedTimelineValue.kind == Vans::VansSerializedValue::Kind::Float &&
		std::abs(isolatedTimelineValue.floatValue - 0.25) < 0.0001,
		"ExactAction Timeline scope modified the wrong concurrent Action")) return false;
	const auto actionTimelineState = timelineSessions.Query(actionTimeline);
	if (!ExpectGAF(actionTimelineState &&
		actionTimelineState->state != Vans::VansTimelinePlayerState::Error,
		"Action Timeline event/window/marker/sub-action outputs failed")) return false;
	if (!timelineSessions.Release(actionTimeline) ||
		!runtimeHost->ReadVariable(activationResult.action, timelineVariable, timelineValue, error) ||
		!ExpectGAF(timelineValue.kind == Vans::VansSerializedValue::Kind::Float &&
			std::abs(timelineValue.floatValue - 0.25) < 0.0001,
			"Action Timeline parameter did not restore on session release")) return false;
	const Vans::VansTimelineSessionHandle hostQueryTimeline =
		runTimelineSession(Vans::VansTimelineSessionKind::Component);
	if (!ExpectGAF(hostQueryTimeline &&
		runtimeHost->ReadVariable(activationResult.action, timelineVariable, timelineValue, error) &&
		runtimeHost->ReadVariable(isolatedAction.action, timelineVariable, isolatedTimelineValue, error) &&
		std::abs(timelineValue.floatValue - 0.75) < 0.0001 &&
		std::abs(isolatedTimelineValue.floatValue - 0.75) < 0.0001,
		"Explicit HostQuery Timeline scope did not preserve broadcast behavior")) return false;
	if (!timelineSessions.Release(hostQueryTimeline))
		return ExpectGAF(false, "HostQuery Timeline session could not be released");
	const Vans::VansTimelineSessionHandle previewTimeline =
		runTimelineSession(Vans::VansTimelineSessionKind::Preview);
	if (!ExpectGAF(previewTimeline &&
		runtimeHost->ReadVariable(activationResult.action, timelineVariable, timelineValue, error) &&
		std::abs(timelineValue.floatValue - 0.25) < 0.0001,
		"GAF Timeline appliers executed destructive gameplay behavior in Preview")) return false;
	if (!timelineSessions.Release(previewTimeline))
		return ExpectGAF(false, "GAF preview Timeline session could not be released");
	world.SetComponentEnabled(hostComponent, false);
	gameplayRuntime.SynchronizeHostEnablement(world);
	if (!ExpectGAF(!runtimeHost->IsEnabled(),
		"ActionHost did not follow RuntimeWorld component disablement")) return false;
	world.SetComponentEnabled(hostComponent, true);
	world.SetEntityActive(owner, false);
	gameplayRuntime.SynchronizeHostEnablement(world);
	if (!ExpectGAF(!runtimeHost->IsEnabled(),
		"ActionHost ignored owner hierarchy disablement")) return false;
	world.SetEntityActive(owner, true);
	gameplayRuntime.SynchronizeHostEnablement(world);
	gameplayRuntime.TickEarly(0.016);
	gameplayRuntime.RunLateContinuation();
	if (!ExpectGAF(runtimeHost->IsEnabled(),
		"ActionHost did not recover after owner hierarchy reactivation")) return false;
	failureStage = "load cooked gameplay asset library";
	std::vector<Vans::VansAssetRecord> packagedRecords;
	for (const Vans::VansGameplayPackagedAssetRecord& packagedAsset : packaged.assets)
	{
		Vans::VansAssetGuid guid;
		if (!Vans::VansAssetGuid::TryParse(packagedAsset.guid, guid))
			return ExpectGAF(false, "GAF package cooker emitted an invalid asset guid");
		Vans::VansAssetRecord record;
		record.guid = guid;
		record.type = packagedAsset.assetType;
		record.state = Vans::VansAssetState::CpuReady;
		record.sourcePath = packagedAsset.sourcePath;
		record.artifactPath = packagedAsset.artifactPath;
		record.artifactFormat = Vans::VansAssetArtifactFormat::Cooked;
		packagedRecords.push_back(std::move(record));
	}
	Vans::VansAssetObjectRepository cookedAssetObjects;
	if (!BootstrapGameplayMemory(packagedRecords, cookedAssetObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansIOAudit::Reset();
	Vans::VansGameplayAssetLibrary cookedLibrary;
	if (!cookedLibrary.Load(packagedRecords, cookedAssetObjects, error) ||
		!ExpectGAF(cookedLibrary.AssetCount() == sourceLibrary.AssetCount() &&
			cookedLibrary.ResolveAction(actionRecord->guid.ToString()) != nullptr,
			"GAF cooked asset library does not match source-mode resolution")) return false;
	const auto cookedRuntimeIO = Vans::VansIOAudit::Snapshot();
	if (!ExpectGAF(std::none_of(cookedRuntimeIO.begin(), cookedRuntimeIO.end(),
		[](const Vans::VansIOEvent& event)
		{
			return event.operation == Vans::VansIOOperation::Read ||
				event.operation == Vans::VansIOOperation::ReadRange;
		}), "GAF cooked library read packaged data from disk after memory bootstrap"))
		return false;
	gameplayRuntime.Shutdown();
	world.Clear();
	failureStage = "reject editor-only assets during cooking";

	const std::filesystem::path layoutPath = assetsRoot / "EditorOnly.gafeditorlayout";
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(layoutPath,
		configuration.templates.at("GAFEditorLayout"), error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansAssetScanResult layoutScan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	const auto layoutRecord = database.Find(layoutPath);
	if (!ExpectGAF(layoutScan && layoutRecord.has_value(),
		"GAF package contract could not register editor layout")) return false;
	const Vans::VansGameplayPackageCookResult editorOnly =
		Vans::VansGameplayAssetPackageCooker::CookClosure(
			database, nullptr, { layoutRecord->guid.ToString() });
	if (!ExpectGAF(!editorOnly && !editorOnly.errors.empty() && editorOnly.assets.empty(),
		"GAF package cooker accepted an editor-only asset")) return false;

	failureStage = "reject unresolved captured Attribute";
	const std::filesystem::path attributePath = assetsRoot / "CaptureAttributes.vattributeset";
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(attributePath,
		configuration.templates.at("AttributeSet"), error))
		return ExpectGAF(false, error.c_str());
	Vans::VansSerializedValue invalidCaptureEffect =
		configuration.templates.at("GameplayEffect");
	if (!Vans::SetSerializedPointer(invalidCaptureEffect, "/effectId",
		Vans::VansSerializedValue::String("Effect.InvalidCapture"), &error) ||
		!Vans::SetSerializedPointer(invalidCaptureEffect, "/extensions",
			Vans::VansSerializedValue::Array({
				Vans::VansSerializedValue::Object({
					{ "type", Vans::VansSerializedValue::String(
						"Gameplay.Effect.AttributeModifier") },
					{ "inputs", Vans::VansSerializedValue::Object({
						{ "attribute", Vans::VansSerializedValue::String(
							"Attribute.NewValue") },
						{ "application", Vans::VansSerializedValue::String("Base") },
						{ "operation", Vans::VansSerializedValue::String("Add") },
						{ "magnitudeSource", Vans::VansSerializedValue::String(
							"CapturedAttribute") },
						{ "capturedAttribute", Vans::VansSerializedValue::String(
							"Attribute.Missing") }
					}) }
				})
			}), &error)) return ExpectGAF(false, error.c_str());
	const std::filesystem::path invalidCapturePath = assetsRoot / "InvalidCapture.veffect";
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(
		invalidCapturePath, invalidCaptureEffect, error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansAssetScanResult invalidCaptureScan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	if (!ExpectGAF(invalidCaptureScan && database.Find(attributePath).has_value() &&
		database.Find(invalidCapturePath).has_value(),
		"GAF captured Attribute contract assets were not indexed")) return false;
	Vans::VansAssetObjectRepository invalidCaptureObjects;
	if (!BootstrapGameplayMemory(database.All(), invalidCaptureObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayAssetLibrary invalidCaptureLibrary;
	std::string invalidCaptureError;
	const bool rejectedInvalidCapture = !invalidCaptureLibrary.Load(
		database.All(), invalidCaptureObjects, invalidCaptureError) &&
		invalidCaptureError.find("captures an unknown Attribute") != std::string::npos;
	if (!rejectedInvalidCapture)
		std::cerr << "[GAF] unresolved capture diagnostic: " << invalidCaptureError << '\n';
	if (!ExpectGAF(rejectedInvalidCapture,
		"GAF asset library accepted an unresolved captured Attribute")) return false;

	completed = true;
	return true;
}

bool TestGAFDebugAndReplayContract()
{
	using namespace Vans;
	const VansEntityHandle owner{ 17, 3 };
	const VansActionHandle actionHandle{ { 5, 2 } };
	const VansActionId actionId = VansMakeStableId<VansActionIdTag>("Gameplay.Debug.Contract");
	const VansAttributeId health = VansMakeStableId<VansAttributeIdTag>("Attribute.Health");
	VansActionInstanceSnapshot previousAction;
	previousAction.handle = actionHandle;
	previousAction.action = actionId;
	previousAction.sourceSpec = { { 2, 1 } };
	previousAction.state = VansActionInstanceState::Running;
	previousAction.context.SetEntity(VansActionContextSlots::Owner, owner);
	previousAction.context.randomSeed = 7;
	previousAction.context.SetSerialized(VansActionContextSlots::Payload,
		VansSerializedValue::Object({
		{ "mode", VansSerializedValue::String("debug") }
	}));
	previousAction.hasTargetData = true;
	previousAction.targetData.values.push_back(VansTargetLocation{ { 4.0, 5.0, 6.0 } });
	previousAction.targetData.values.push_back(
		VansTargetRay{ { 1.0, 2.0, 3.0 }, { 0.0, 0.0, 1.0 }, 250.0 });
	previousAction.variables.push_back({ VansMakeStableId<VansActionFieldIdTag>("Damage"),
		VansSerializedValue::Float(25.0) });
	previousAction.tasks.push_back({ { { 1, 1 } },
		VansMakeStableId<VansActionGraphNodeTypeIdTag>("Action.Graph.Wait"),
		"WaitForMarker", VansActionTaskState::Waiting, 0.1, 1.0 });
	previousAction.taskCount = previousAction.tasks.size();
	previousAction.resources.push_back({ { { 3, 1 } }, "Cue", "ChargeLoop", {} });
	previousAction.resourceCount = previousAction.resources.size();
	previousAction.executor.executor = "ExecutionGraph";
	previousAction.executor.activeNodes = { "Acquire" };

	VansActionHostDebugSnapshot previousHost;
	previousHost.owner = owner;
	previousHost.enabled = true;
	previousHost.tags.push_back({ VansMakeStableId<VansGameplayTagIdTag>("State.Ready"), 1 });
	previousHost.attributes.push_back({ health, 100.0, 100.0 });
	previousHost.effects.push_back({ { { 4, 1 } },
		VansMakeStableId<VansEffectIdTag>("Effect.Debug"), 9, 2.0, 0.5, 2, 1 });
	VansGrantedActionSpecSnapshot grant;
	grant.handle = previousAction.sourceSpec;
	grant.action = actionId;
	grant.extensions = {
		{ "Core.Level", VansSerializedValue::Object({
			{ "value", VansSerializedValue::Float(2.0) } }) },
		{ "Gameplay.Input.Binding", VansSerializedValue::Object({
			{ "binding", VansSerializedValue::String("Primary") } }) },
		{ "Gameplay.Tags.Dynamic", VansSerializedValue::Object({
			{ "tags", VansSerializedValue::Array({
				VansSerializedValue::String("Grant.Debug") }) } }) },
		{ "Gameplay.Charges", VansSerializedValue::Object({
			{ "count", VansSerializedValue::Int(3) } }) },
		{ "Core.Grant.Lifetime", VansSerializedValue::Object({
			{ "policy", VansSerializedValue::String("Persistent") } }) }
	};
	grant.source = 91;
	previousHost.grants.push_back(grant);
	previousHost.actions.push_back(previousAction);
	VansGameplayDebugSnapshot previous;
	previous.frame = 10;
	previous.timeSeconds = 1.0;
	previous.contentManifestHash = 0x1234;
	previous.hosts.push_back(previousHost);

	VansGameplayDebugSnapshot current = previous;
	current.frame = 11;
	current.timeSeconds = 1.016;
	auto& currentHost = current.hosts.front();
	currentHost.attributes.front().currentValue = 75.0;
	auto& currentAction = currentHost.actions.front();
	currentAction.state = VansActionInstanceState::Waiting;
	currentAction.error = VansActionError::Execution;
	currentAction.correlationId = 8;
	currentAction.executor.activeNodes = { "ResolveHit" };
	currentAction.recentEvents.push_back({ 1,
		VansMakeStableId<VansActionFieldIdTag>("Gameplay.Hit"), "Gameplay.Hit" });
	currentAction.recentEvents.push_back({ 2,
		VansMakeStableId<VansActionFieldIdTag>("Action.Window.Melee.Open"),
		"Action.Window.Melee.Open" });

	VansGameplayActionBreakpointSet breakpoints;
	auto add = [&](VansActionBreakpoint breakpoint) { breakpoints.Add(std::move(breakpoint)); };
	VansActionBreakpoint state;
	state.kind = VansActionBreakpointKind::State;
	state.state = VansActionInstanceState::Waiting;
	add(state);
	VansActionBreakpoint node;
	node.kind = VansActionBreakpointKind::Node;
	node.node = "ResolveHit";
	add(node);
	VansActionBreakpoint event;
	event.kind = VansActionBreakpointKind::Event;
	event.event = "Gameplay.Hit";
	add(event);
	VansActionBreakpoint window;
	window.kind = VansActionBreakpointKind::Window;
	window.window = "Melee";
	add(window);
	VansActionBreakpoint errorBreakpoint;
	errorBreakpoint.kind = VansActionBreakpointKind::Error;
	errorBreakpoint.error = VansActionError::Execution;
	add(errorBreakpoint);
	VansActionBreakpoint attribute;
	attribute.kind = VansActionBreakpointKind::Attribute;
	attribute.attribute = health;
	attribute.comparison = VansActionBreakpointComparison::Less;
	attribute.value = 90.0;
	add(attribute);
	const auto hits = breakpoints.Evaluate(previous, current);
	if (!ExpectGAF(hits.size() == 6,
		"GAF debugger did not edge-trigger state/node/event/window/error/attribute breakpoints"))
		return false;
	if (!ExpectGAF(breakpoints.Evaluate(current, current).empty(),
		"GAF debugger repeated edge-triggered breakpoints without a state change")) return false;

	VansGameplayTraceRecorder recorder;
	std::string errorText;
	if (!recorder.Begin(current.contentManifestHash, 4, 1024 * 1024, errorText) ||
		!recorder.Record(previous, errorText) || !recorder.Record(current, errorText))
		return ExpectGAF(false, errorText.c_str());
	VansGameplayTraceArchive archive = recorder.End();
	const std::filesystem::path tracePath =
		std::filesystem::temp_directory_path() / "ForestGAFDebugContract.gaftrace";
	std::filesystem::remove(tracePath);
	if (!VansGameplayTraceRecorder::Save(tracePath, archive, errorText))
		return ExpectGAF(false, errorText.c_str());
	VansGameplayTraceArchive loaded;
	if (!VansGameplayTraceRecorder::Load(tracePath, loaded, errorText))
		return ExpectGAF(false, errorText.c_str());
	std::filesystem::remove(tracePath);
	if (!ExpectGAF(loaded.frames.size() == 2 && loaded.frames.back().hosts.size() == 1 &&
		loaded.frames.back().hosts.front().tags.size() == 1 &&
		loaded.frames.back().hosts.front().attributes.front().currentValue == 75.0 &&
		loaded.frames.back().hosts.front().effects.size() == 1 &&
		loaded.frames.back().hosts.front().grants.size() == 1 &&
		loaded.frames.back().hosts.front().actions.front().tasks.size() == 1 &&
		loaded.frames.back().hosts.front().actions.front().resources.size() == 1 &&
		loaded.frames.back().hosts.front().actions.front().recentEvents.size() == 2 &&
		loaded.frames.back().hosts.front().actions.front().hasTargetData &&
		loaded.frames.back().hosts.front().actions.front().targetData.values.size() == 2,
		"GAF trace round-trip discarded debugger runtime state")) return false;
	const auto& loadedTargets =
		loaded.frames.back().hosts.front().actions.front().targetData.values;
	if (!ExpectGAF(std::holds_alternative<VansTargetLocation>(loadedTargets[0]) &&
		std::get<VansTargetLocation>(loadedTargets[0]).value[2] == 6.0 &&
		std::holds_alternative<VansTargetRay>(loadedTargets[1]) &&
		std::get<VansTargetRay>(loadedTargets[1]).length == 250.0,
		"GAF trace did not preserve TargetData values")) return false;
	VansGameplayReplaySession replay;
	if (!replay.Load(std::move(loaded), errorText) || !replay.Step(1) ||
		!replay.Current() || replay.Current()->frame != 11 || !replay.Step(-1) ||
		replay.Current()->frame != 10)
		return ExpectGAF(false, "GAF replay session seek/step contract failed");
	return true;
}

bool TestGAFAssetSchemaAndCookContract()
{
	struct AssetCase
	{
		const char* extension;
		Vans::VansAssetType type;
		const char* importer;
	};
	const AssetCase cases[] = {
		{ ".vaction", Vans::VansAssetType::ActionDefinition, "GameplayActionImporter" },
		{ ".vactionset", Vans::VansAssetType::ActionSet, "GameplayActionSetImporter" },
		{ ".veffect", Vans::VansAssetType::GameplayEffect, "GameplayEffectImporter" },
		{ ".vcue", Vans::VansAssetType::GameplayCue, "GameplayCueImporter" },
		{ ".vattributeset", Vans::VansAssetType::AttributeSet, "GameplayAttributeSetImporter" },
		{ ".vtargeting", Vans::VansAssetType::TargetingPolicy, "GameplayTargetingImporter" },
		{ ".vtagtree", Vans::VansAssetType::GameplayTagTree, "GameplayTagTreeImporter" },
		{ ".vpayloadschema", Vans::VansAssetType::PayloadSchema, "GameplayPayloadSchemaImporter" },
		{ ".vactiongraph", Vans::VansAssetType::ActionGraph, "GameplayActionGraphImporter" },
		{ ".vcamerarig", Vans::VansAssetType::CameraRigProfile, "CameraRigProfileImporter" },
		{ ".vcamerashake", Vans::VansAssetType::CameraShakeProfile, "CameraShakeProfileImporter" },
		{ ".gafeditorlayout", Vans::VansAssetType::GAFEditorLayout, "GAFEditorLayoutImporter" }
	};
	const Vans::VansGameplayAssetSchemaRegistry& schemas =
		Vans::VansGameplayAssetSchemaRegistry::BuiltIns();
	if (!ExpectGAF(schemas.IsSealed(), "内置 GAF Schema Registry 未封存")) return false;
	std::string compilerError;
	Vans::VansGameplayAssetCompilerRegistry coreCompilers;
	if (!Vans::VansRegisterCoreGameplayAssetCompilers(coreCompilers, compilerError))
		return ExpectGAF(false, compilerError.c_str());
	if (!ExpectGAF(!Vans::VansRegisterCoreGameplayAssetCompilers(
		coreCompilers, compilerError),
		"GAF asset Compiler registry accepted duplicate asset types")) return false;
	if (!coreCompilers.Seal(compilerError)) return ExpectGAF(false, compilerError.c_str());
	const Vans::VansGameplayCookResult cameraCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::CameraRigProfile,
		schemas.CreateDefault(Vans::VansAssetType::CameraRigProfile));
	if (!ExpectGAF(cameraCook &&
		!Vans::VansGameplayAssetCompiler::Compile(cameraCook.asset, coreCompilers),
		"GAF asset compilation did not reject a missing Camera contributor")) return false;
	for (const AssetCase& assetCase : cases)
	{
		const std::filesystem::path path(std::string("asset") + assetCase.extension);
		const Vans::VansAssetTypeDescriptor* assetType =
			Vans::VansAssetDatabase::Describe(assetCase.type);
		const Vans::VansGameplayAssetSchemaDescriptor* schema =
			schemas.Resolve(assetCase.type);
		if (!ExpectGAF(Vans::VansAssetDatabase::Classify(path) == assetCase.type,
			"GAF 扩展名分类错误")) return false;
		if (!ExpectGAF(assetType && assetType->canonicalExtension == assetCase.extension &&
			assetType->importer == assetCase.importer && schema &&
			schema->extension == assetType->canonicalExtension &&
			Vans::VansAssetDatabase::ImporterFor(assetCase.type) == assetCase.importer,
			"GAF asset type catalog, Schema or importer mapping diverged")) return false;
		if (!ExpectGAF(
			Vans::VansAssetDocumentTypeRegistry::Get().Find(assetCase.type) != nullptr,
			"GAF editor document type is not registered")) return false;
	}
	const Vans::VansGameplayAssetSchemaDescriptor* targetingSchema =
		schemas.Resolve(Vans::VansAssetType::TargetingPolicy);
	const Vans::VansGameplayPropertySchema* targetingSteps = nullptr;
	const Vans::VansGameplayPropertySchema* targetingType = nullptr;
	if (targetingSchema)
		for (const Vans::VansGameplayPropertySchema& field : targetingSchema->fields)
			if (field.path == "/steps") targetingSteps = &field;
	if (targetingSteps)
		for (const Vans::VansGameplayPropertySchema& field : targetingSteps->children)
			if (field.path == "type") targetingType = &field;
	if (!ExpectGAF(targetingType &&
		targetingType->kind == Vans::VansGameplayPropertyKind::Enum &&
		targetingType->enumValues == std::vector<std::string>({
			"Targeting.Acquire.Owner", "Targeting.Acquire.PrimaryTarget",
			"Targeting.Filter.ValidEntity", "Targeting.Limit.Count", "Targeting.Lock.Entity" }),
		"Targeting asset Schema is not generated from the built-in handler registry")) return false;

	const std::filesystem::path sourceRoot =
		std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
	Vans::VansGAFProjectConfiguration configuration;
	std::string error;
	if (!Vans::VansGAFProjectConfiguration::Load(
		sourceRoot / "EngineAssets/GAF/ProjectSettings", configuration, error))
		return ExpectGAF(false, error.c_str());
	const auto actionTemplate = configuration.templates.find("ActionDefinition");
	if (!ExpectGAF(actionTemplate != configuration.templates.end() &&
		configuration.templates.size() == 12 &&
		configuration.allowlist.nodeTypes.count("Action.Graph.Complete") == 1 &&
		configuration.allowlist.modules.count("Core") == 1 &&
		configuration.allowlist.capabilities.count("Targeting.Filter.TagQuery") == 0 &&
		configuration.settings.diagnostics.enabled &&
		configuration.settings.diagnostics.maximumActionTraceEntries == 4096 &&
		configuration.settings.diagnostics.maximumRecentEventsPerAction == 64 &&
		configuration.settings.diagnostics.maximumCompletedActionSnapshots == 256 &&
		configuration.settings.performance.maximumGraphTransitionsPerTick == 1024 &&
		configuration.settings.performance.maximumCueHistoryPerHost == 4096 &&
		std::abs(configuration.settings.performance.minimumEffectPeriodSeconds -
			(1.0 / 240.0)) < 0.0000001 &&
		configuration.settings.performance.maximumEffectPulsesPerTick == 256,
		"GAF 项目配置没有完整加载")) return false;
	Vans::VansGameplayDiagnostics policyDiagnostics = {
		{ Vans::VansGameplayDiagnosticSeverity::Error, "GAF-FIELD-DEPRECATED",
			"deprecated contract field" },
		{ Vans::VansGameplayDiagnosticSeverity::Warning, "GAF-ACTION-TRANSITION",
			"transition contract warning" }
	};
	configuration.ApplyValidationPolicy(policyDiagnostics);
	Vans::VansGAFProjectConfiguration strictCookConfiguration = configuration;
	strictCookConfiguration.settings.treatCookWarningsAsErrors = true;
	if (!ExpectGAF(
		policyDiagnostics.front().severity == Vans::VansGameplayDiagnosticSeverity::Warning &&
		!configuration.HasBlockingDiagnostics(
			policyDiagnostics, Vans::VansGAFValidationStage::Save) &&
		configuration.HasBlockingDiagnostics(
			policyDiagnostics, Vans::VansGAFValidationStage::CI) &&
		strictCookConfiguration.HasBlockingDiagnostics(
			policyDiagnostics, Vans::VansGAFValidationStage::Cook),
		"GAF validation severity and stage blocking policy is not enforced")) return false;
	const std::filesystem::path templateProject =
		std::filesystem::temp_directory_path() / "ForestGAFTemplateDirectoryContract";
	std::error_code templateCleanupError;
	std::filesystem::remove_all(templateProject, templateCleanupError);
	struct TemplateCleanup
	{
		std::filesystem::path path;
		~TemplateCleanup()
		{
			std::error_code cleanupError;
			std::filesystem::remove_all(path, cleanupError);
		}
	} templateCleanup{ templateProject };
	if (!Vans::VansGAFProjectConfiguration::EnsureProjectFiles(
		templateProject / "ProjectSettings",
		sourceRoot / "EngineAssets/GAF/ProjectSettings", error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGAFProjectConfiguration externalTemplateConfiguration = configuration;
	externalTemplateConfiguration.settings.templateDirectory = "GAFTemplates";
	if (!SaveContractGafConfiguration(
		templateProject, sourceRoot, externalTemplateConfiguration, error))
		return ExpectGAF(false, error.c_str());
	std::filesystem::create_directories(templateProject / "GAFTemplates");
	Vans::VansSerializedValue externalActionTemplate = actionTemplate->second;
	if (!Vans::SetSerializedPointer(externalActionTemplate, "/metadata/displayName",
		Vans::VansSerializedValue::String("External Action Template"), &error) ||
		!Vans::VansGameplayAssetStorage::SaveSourceAtomic(
			templateProject / "GAFTemplates/Action.vaction",
			externalActionTemplate, error, &externalTemplateConfiguration))
		return ExpectGAF(false, error.c_str());
	Vans::VansGAFProjectConfiguration loadedExternalTemplates;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(templateProject, sourceRoot,
		loadedExternalTemplates, error)) return ExpectGAF(false, error.c_str());
	const Vans::VansSerializedValue* externalMetadata = Vans::FindSerializedPointer(
		loadedExternalTemplates.templates.at("ActionDefinition"), "/metadata");
	if (!ExpectGAF(externalMetadata && Vans::ReadSerializedStringField(
		*externalMetadata, "displayName") ==
		"External Action Template",
		"GAF templateDirectory did not override the project Action template")) return false;

	const std::filesystem::path cameraDirectory =
		std::filesystem::temp_directory_path() / "ForestGAFCameraContract";
	std::error_code cameraCleanupError;
	std::filesystem::remove_all(cameraDirectory, cameraCleanupError);
	std::filesystem::create_directories(cameraDirectory);
	struct CameraCleanup
	{
		std::filesystem::path path;
		~CameraCleanup()
		{
			std::error_code cleanupError;
			std::filesystem::remove_all(path, cleanupError);
		}
	} cameraCleanup{ cameraDirectory };
	const std::filesystem::path rigPath = cameraDirectory / "ContractRig.vcamerarig";
	const std::filesystem::path shakePath = cameraDirectory / "ContractShake.vcamerashake";
	Vans::VansSerializedValue rigSource = configuration.templates.at("CameraRigProfile");
	Vans::VansSerializedValue shakeSource = configuration.templates.at("CameraShakeProfile");
	Vans::SetSerializedPointer(rigSource, "/cameraRigId",
		Vans::VansSerializedValue::String("Camera.Rig.ContractAsset"), &error);
	Vans::SetSerializedPointer(shakeSource, "/cameraShakeId",
		Vans::VansSerializedValue::String("Camera.Shake.ContractAsset"), &error);
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(rigPath, rigSource, error) ||
		!Vans::VansGameplayAssetStorage::SaveSourceAtomic(shakePath, shakeSource, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansAssetDatabase cameraDatabase(
		cameraDirectory, cameraDirectory / "Library/Artifacts");
	if (!cameraDatabase.Scan(Vans::VansAssetOperationPolicy::Authoring()))
		return ExpectGAF(false, "Camera GAF contract asset scan failed");
	const auto rigRecord = cameraDatabase.Find(rigPath);
	const auto shakeRecord = cameraDatabase.Find(shakePath);
	Vans::VansAssetObjectRepository cameraAssetObjects;
	if (!BootstrapGameplayMemory(cameraDatabase.All(), cameraAssetObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayAssetLibrary cameraAssets;
	Vans::VansGAFTypeRegistry cameraTypes;
	Vans::VansGAFSchemaRegistry cameraSchemas;
	Vans::VansGameplayAssetCompilerRegistry cameraCompilers;
	if (!Vans::VansRegisterCoreGAFTypes(cameraTypes, error) ||
		!Vans::VansRegisterGameplayPrimitiveGAFTypes(cameraTypes, error) ||
		!Vans::VansRegisterTimelineGAFTypes(cameraTypes, error) ||
		!cameraTypes.Seal(error)) return ExpectGAF(false, error.c_str());
	cameraSchemas.BindTypes(cameraTypes);
	if (!Vans::VansRegisterCoreGAFSchemas(cameraSchemas, error) ||
		!Vans::VansRegisterGameplayPrimitiveGAFSchemas(cameraSchemas, error) ||
		!Vans::VansRegisterTimelineGAFSchemas(cameraSchemas, error) ||
		!cameraSchemas.Seal(error) ||
		!Vans::VansRegisterDefaultGameplayAssetCompilers(cameraCompilers, error) ||
		!cameraCompilers.Seal(error)) return ExpectGAF(false, error.c_str());
	if (!rigRecord || !shakeRecord ||
		!cameraAssets.Load(cameraDatabase.All(), cameraAssetObjects, {},
			cameraSchemas, cameraCompilers, error) ||
		!ExpectGAF(cameraAssets.ExtensionAssets(
				Vans::VansCameraRigGameplayAssetType).size() == 1 &&
			cameraAssets.ExtensionAssets(
				Vans::VansCameraShakeGameplayAssetType).size() == 1 &&
			cameraAssets.ResolveExtensionAssetAs<Vans::VansCameraRigDefinition>(
				rigRecord->guid.ToString(), Vans::VansCameraRigGameplayAssetType) &&
			cameraAssets.ResolveExtensionAssetAs<Vans::VansCameraShakeDefinition>(
				shakeRecord->guid.ToString(), Vans::VansCameraShakeGameplayAssetType),
			"Camera profiles did not reach the typed GAF asset library")) return false;
	Vans::VansCameraRuntime cameraRuntime;
	Vans::VansCameraViewSnapshot cameraBase;
	cameraBase.lens.fieldOfView = 45.0f;
	if (!cameraRuntime.SetBaseView(Vans::VansCameraRuntime::MainView(), cameraBase, error)) return false;
	auto cameraService = Vans::VansCameraActionService::Create(
		cameraRuntime, cameraAssets, error);
	Vans::VansActionServiceRegistry cameraServices;
	if (!cameraService || !cameraServices.Register(cameraService, error) ||
		!cameraServices.Seal(error)) return ExpectGAF(false, error.c_str());
	Vans::VansActionCommand cameraCommand;
	cameraCommand.service = cameraService->Capability().service;
	cameraCommand.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Camera.Shot");
	cameraCommand.stableName = "Camera.Shot";
	cameraCommand.payload = Vans::VansSerializedValue::Object({
		{ "rig", Vans::VansSerializedValue::String(rigRecord->guid.ToString()) }
	});
	const Vans::VansActionCommandResult shotResult = cameraServices.Execute(cameraCommand);
	if (!ExpectGAF(shotResult && shotResult.resource &&
		std::abs(cameraRuntime.ResolveView(Vans::VansCameraRuntime::MainView()).snapshot.lens.fieldOfView -
			60.0f) < 0.001f,
		"Camera GAF Shot did not resolve a cooked Rig profile")) return false;
	cameraCommand.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Camera.Shake");
	cameraCommand.stableName = "Camera.Shake";
	cameraCommand.payload = Vans::VansSerializedValue::Object({
		{ "shake", Vans::VansSerializedValue::String(shakeRecord->guid.ToString()) },
		{ "scale", Vans::VansSerializedValue::Float(1.0) }
	});
	const Vans::VansActionCommandResult shakeResult = cameraServices.Execute(cameraCommand);
	cameraRuntime.Advance(0.05);
	const Vans::VansResolvedCameraView shaken =
		cameraRuntime.ResolveView(Vans::VansCameraRuntime::MainView());
	if (!ExpectGAF(shakeResult && shakeResult.resource &&
		(glm::length(shaken.snapshot.pose.position) > 0.00001f ||
			glm::length(shaken.snapshot.pose.rotationDegrees) > 0.00001f),
		"Camera GAF Shake profile did not produce a deterministic sampled contribution")) return false;
	const std::size_t beforeImpulse = cameraRuntime.ContributionCount();
	cameraCommand.command = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>("Camera.Impulse");
	cameraCommand.stableName = "Camera.Impulse";
	cameraCommand.payload = Vans::VansSerializedValue::Object({
		{ "translation", Vans::VansSerializedValue::Object({
			{ "x", Vans::VansSerializedValue::Float(0.0) },
			{ "y", Vans::VansSerializedValue::Float(0.0) },
			{ "z", Vans::VansSerializedValue::Float(1.0) } }) }
	});
	if (!cameraServices.Execute(cameraCommand) ||
		cameraRuntime.ContributionCount() != beforeImpulse + 1) return false;
	cameraRuntime.ResolveAndConsumeView(Vans::VansCameraRuntime::MainView());
	if (!ExpectGAF(cameraRuntime.ContributionCount() == beforeImpulse,
		"Camera GAF Impulse was not consumed after one resolve")) return false;
	if (!cameraService->Release(shotResult.resource, error) ||
		!cameraService->Release(shakeResult.resource, error) ||
		cameraService->Release(shakeResult.resource, error))
		return ExpectGAF(false, "Camera GAF resource release or stale-handle rejection failed");

	Vans::VansSerializedValue action = actionTemplate->second;
	if (!Vans::SetSerializedPointer(action, "/phases/commit/operations",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Object({
				{ "type", Vans::VansSerializedValue::String("Gameplay.Cooldown.Apply") },
				{ "inputs", Vans::VansSerializedValue::Object({
					{ "duration", Vans::VansSerializedValue::Float(0.5) },
					{ "tag", Vans::VansSerializedValue::String("Cooldown.Primary") }
				}) }
			}),
			Vans::VansSerializedValue::Object({
				{ "type", Vans::VansSerializedValue::String("Gameplay.Cooldown.Apply") },
				{ "inputs", Vans::VansSerializedValue::Object({
					{ "duration", Vans::VansSerializedValue::Float(1.0) },
					{ "tag", Vans::VansSerializedValue::String("Cooldown.Shared") }
				}) }
			})
		}), &error)) return ExpectGAF(false, error.c_str());
	const auto diagnostics = Vans::VansAssetDocumentTypeRegistry::Get().ValidateBeforeSave(
		Vans::VansAssetType::ActionDefinition, "probe.vaction", action);
	for (const auto& diagnostic : diagnostics)
		if (diagnostic.severity == Vans::VansAssetDocumentDiagnosticSeverity::Error)
			return ExpectGAF(false, diagnostic.message.c_str());
	const Vans::VansGameplayCookResult first = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionDefinition, action);
	if (!ExpectGAF(first && first.asset.contentHash != 0,
		"GAF current ActionDefinition did not Cook")) return false;
	Vans::VansSerializedValue unknownAction = action;
	Vans::SetSerializedObjectField(unknownAction, "unknownFutureField",
		Vans::VansSerializedValue::String("must-be-rejected"));
	if (!ExpectGAF(!Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionDefinition, unknownAction),
		"GAF current ActionDefinition accepted an unregistered root field")) return false;
	Vans::VansSerializedValue reordered = action;
	std::reverse(reordered.objectFields.begin(), reordered.objectFields.end());
	const Vans::VansGameplayCookResult second = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionDefinition, reordered);
	if (!ExpectGAF(second && second.asset.contentHash == first.asset.contentHash,
		"GAF Cook ContentHash 不具备确定性")) return false;
	const Vans::VansGameplayCookResult configuredCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionDefinition, action,
		Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &configuration);
	Vans::VansGAFProjectConfiguration changedCookPolicy = configuration;
	changedCookPolicy.allowlist.capabilities.insert("Targeting.Custom.Contract");
	const Vans::VansGameplayCookResult changedPolicyCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionDefinition, action,
		Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &changedCookPolicy);
	Vans::VansGAFProjectConfiguration blockedGraphPolicy = configuration;
	blockedGraphPolicy.allowlist.nodeTypes.erase("Action.Graph.Complete");
	const Vans::VansGameplayCookResult blockedGraphCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionGraph, configuration.templates.at("ActionGraph"),
		Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &blockedGraphPolicy);
	Vans::VansSerializedValue cameraGraph = configuration.templates.at("ActionGraph");
	if (!Vans::SetSerializedPointer(cameraGraph, "/nodes/0/type",
		Vans::VansSerializedValue::String("Core.Graph.Invoke"), &error) ||
		!Vans::SetSerializedPointer(cameraGraph, "/nodes/0/properties/capability",
			Vans::VansSerializedValue::String("Camera.Action"), &error)) return false;
	Vans::VansGAFProjectConfiguration blockedCameraCapability = configuration;
	blockedCameraCapability.allowlist.capabilities.erase("Camera.Action");
	const Vans::VansGameplayCookResult blockedCameraCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionGraph, cameraGraph,
		Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &blockedCameraCapability);
	Vans::VansSerializedValue timelineAction = action;
	if (!Vans::SetSerializedPointer(timelineAction, "/dependencies/capabilities",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::String("Timeline.Action") }), &error)) return false;
	Vans::VansGAFProjectConfiguration blockedTimelineCapability = configuration;
	blockedTimelineCapability.allowlist.capabilities.erase("Timeline.Action");
	const Vans::VansGameplayCookResult blockedTimelineCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionDefinition, timelineAction,
		Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &blockedTimelineCapability);
	if (!ExpectGAF(configuredCook && changedPolicyCook &&
		configuredCook.asset.contentHash != changedPolicyCook.asset.contentHash &&
		!blockedGraphCook && std::any_of(blockedGraphCook.diagnostics.begin(),
			blockedGraphCook.diagnostics.end(), [](const auto& diagnostic)
			{ return diagnostic.code == "GAF-PROJECT-NODE-ALLOWLIST"; }) &&
		!blockedCameraCook && std::any_of(blockedCameraCook.diagnostics.begin(),
			blockedCameraCook.diagnostics.end(), [](const auto& diagnostic)
			{ return diagnostic.code == "GAF-PROJECT-CAPABILITY-ALLOWLIST"; }) &&
		!blockedTimelineCook && std::any_of(blockedTimelineCook.diagnostics.begin(),
			blockedTimelineCook.diagnostics.end(), [](const auto& diagnostic)
			{ return diagnostic.code == "GAF-PROJECT-CAPABILITY-ALLOWLIST"; }),
		"GAF Cook did not fingerprint or enforce project policy")) return false;

	const std::filesystem::path tempDirectory =
		std::filesystem::temp_directory_path() / "ForestGAFAssetContract";
	std::filesystem::create_directories(tempDirectory);
	const std::filesystem::path cookedPath = tempDirectory / "probe.gafcooked";
	if (!Vans::VansGameplayAssetStorage::SaveCookedAtomic(cookedPath, first.asset, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayCookedAsset loaded;
	if (!Vans::VansGameplayAssetStorage::LoadCooked(cookedPath, loaded, error))
		return ExpectGAF(false, error.c_str());
	const std::filesystem::path configuredCookedPath =
		tempDirectory / "configured-probe.gafcooked";
	Vans::VansGameplayCookedAsset configuredLoaded;
	if (!Vans::VansGameplayAssetStorage::SaveCookedAtomic(
		configuredCookedPath, configuredCook.asset, error) ||
		!Vans::VansGameplayAssetStorage::LoadCooked(
			configuredCookedPath, configuredLoaded, error) ||
		!ExpectGAF(configuredLoaded.contentHash == configuredCook.asset.contentHash &&
			configuredLoaded.cookPolicyFingerprint == configuredCook.asset.cookPolicyFingerprint,
			"Configured GAF cooked asset did not preserve its policy fingerprint"))
		return false;
	std::string cookedBytes;
	if (!Vans::VansFileStorage::ReadAllBytes(cookedPath, cookedBytes, error) ||
		!ExpectGAF(cookedBytes.size() > 28 && cookedBytes.front() != '{',
			"GAF cooked output is not a binary container")) return false;
	const std::filesystem::path corruptedPath = tempDirectory / "corrupted.gafcooked";
	cookedBytes.back() ^= 0x01;
	if (!Vans::VansFileStorage::WriteAtomicBytes(corruptedPath, cookedBytes, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayCookedAsset corrupted;
	std::string corruptionError;
	if (!ExpectGAF(!Vans::VansGameplayAssetStorage::LoadCooked(
		corruptedPath, corrupted, corruptionError) && !corruptionError.empty(),
		"GAF cooked corruption was not rejected")) return false;
	std::filesystem::remove(corruptedPath);
	std::filesystem::remove(configuredCookedPath);
	std::filesystem::remove(cookedPath);
	std::filesystem::remove(tempDirectory);
	if (!ExpectGAF(loaded.assetType == Vans::VansAssetType::ActionDefinition &&
		loaded.contentHash == first.asset.contentHash,
		"GAF Cooked 资产往返错误")) return false;

	for (const AssetCase& assetCase : cases)
	{
		if (assetCase.type == Vans::VansAssetType::GAFEditorLayout) continue;
		const auto* schema = schemas.Resolve(assetCase.type);
		const auto source = schema ? configuration.templates.find(schema->assetKind) : configuration.templates.end();
		if (!ExpectGAF(schema && source != configuration.templates.end(),
			"GAF 运行时资产缺少新建模板")) return false;
		const Vans::VansGameplayCookResult cooked =
			Vans::VansGameplayAssetStorage::Cook(assetCase.type, source->second);
		if (!ExpectGAF(static_cast<bool>(cooked), "GAF 模板无法 Cook")) return false;
		Vans::VansGameplayAssetCompilerRegistry compilers;
		if (!Vans::VansRegisterDefaultGameplayAssetCompilers(compilers, error) ||
			!compilers.Seal(error)) return ExpectGAF(false, error.c_str());
		const Vans::VansGameplayCompileResult compiled =
			Vans::VansGameplayAssetCompiler::Compile(cooked.asset, compilers);
		if (!ExpectGAF(static_cast<bool>(compiled) && compiled.asset.assetType == assetCase.type &&
			compiled.asset.contentHash == cooked.asset.contentHash,
			"GAF 模板无法编译为强类型运行时资产")) return false;
	}
	// 对照领域 Schema 和注册输入目录，核对配置文档的全部声明字段都到达 Editor DTO。
	{
		using namespace Vans;
		using namespace Vans::EditorAPI;
		const auto findField = [](const auto& self, const auto& fields, const std::string& path)
			-> const GAFEditorFieldSnapshot*
		{
			for (const auto& field : fields)
			{
				if (field.path == path) return &field;
				if (const auto* child = self(self, field.children, path)) return child;
			}
			return nullptr;
		};
		for (auto type : { VansAssetType::AttributeSet, VansAssetType::CameraRigProfile,
			VansAssetType::CameraShakeProfile, VansAssetType::DamageProfile, VansAssetType::GameplayCue,
			VansAssetType::GameplayEffect, VansAssetType::GameplayTagTree, VansAssetType::PayloadSchema,
			VansAssetType::TargetingPolicy })
		{
			const auto* schema = schemas.Resolve(type);
			if (!ExpectGAF(schema != nullptr, "M7 configuration schema is missing")) return false;
			const auto path = templateProject / ("FieldCoverage" + schema->extension);
			const auto sample = configuration.templates.find(schema->assetKind);
			auto source = sample == configuration.templates.end() ? schemas.CreateDefault(type) : sample->second;
			if (type == VansAssetType::DamageProfile)
				SetSerializedObjectField(source, "damageId", VansSerializedValue::String("Damage.FieldCoverage"));
			if (type == VansAssetType::GameplayEffect)
				SetSerializedPointer(source, "/duration/policy", VansSerializedValue::String("Infinite"), &error);
			if (!VansGameplayAssetStorage::SaveSourceAtomic(path, source, error)) return ExpectGAF(false, error.c_str());
			auto document = GameplayActionAuthoringBridge::Open(path.string());
			if (!ExpectGAF(document.success && document.cookable, document.message.c_str())) return false;
			const auto baseline = document.canonicalJson;
			nlohmann::json rows = nlohmann::json::array();
			nlohmann::json variants = nlohmann::json::array();
			const auto verify = [&](const auto& self, const VansGameplayPropertySchema& declared,
				const std::string& fieldPath) -> bool
			{
				const auto* projected = findField(findField, document.fields, fieldPath);
				if (!projected)
				{
					std::cerr << "M7 missing field " << schema->assetKind << ' ' << fieldPath << '\n';
					return false;
				}
				if (!ExpectGAF(projected->required == declared.required &&
					projected->readOnly == declared.readOnly && projected->enumValues == declared.enumValues,
					"M7 Editor field lost its declared constraints")) return false;
				rows.push_back({{"path", fieldPath}, {"kind", static_cast<unsigned>(projected->kind)},
					{"required", projected->required}, {"readOnly", projected->readOnly},
					{"choices", projected->enumValues}});
				std::string childPrefix = fieldPath;
				if (declared.kind == VansGameplayPropertyKind::Array && declared.hasArrayElement)
				{
					if (!projected->arraySize)
					{
						GAFEditorArrayEditRequest request;
						request.sourcePath = path.string(); request.fieldPath = fieldPath;
						request.value = projected->arrayElementDefault;
						const auto added = GameplayActionAuthoringBridge::EditArray(request);
						if (!ExpectGAF(added.success, added.message.c_str())) return false;
						document = added.document;
					}
					childPrefix += "/0";
				}
				for (const auto& child : declared.children)
					if (!self(self, child, childPrefix + "/" + child.path)) return false;
				const auto operation = std::find_if(declared.children.begin(), declared.children.end(),
					[](const auto& child) { return child.path == "type" && !child.enumValues.empty(); });
				const bool typedInputs = std::any_of(declared.children.begin(), declared.children.end(),
					[](const auto& child) { return child.path == "inputs"; });
				if (declared.kind == VansGameplayPropertyKind::Array && typedInputs && operation != declared.children.end())
					for (const auto& variant : operation->enumValues)
					{
						GAFEditorFieldEditRequest request;
						request.sourcePath = path.string(); request.fieldPath = childPrefix + "/type";
						request.value.kind = GAFEditorValueKind::String; request.value.stringValue = variant;
						const auto* current = findField(findField, document.fields, request.fieldPath);
						if (!current || current->value.stringValue != variant)
						{
							const auto changed = GameplayActionAuthoringBridge::SetField(request);
							if (!ExpectGAF(changed.success, changed.message.c_str())) return false;
							document = changed.document;
						}
						const auto* registered = cameraSchemas.Resolve(variant);
						const auto* inputs = findField(findField, document.fields, childPrefix + "/inputs");
						if (!ExpectGAF(registered && inputs && inputs->registeredInputs,
							"M7 operation did not project its registered inputs")) return false;
						nlohmann::json inputPaths = nlohmann::json::array();
						for (const auto& input : registered->fields)
						{
							const auto inputPath = childPrefix + "/inputs/" + input.name;
							const auto* row = findField(findField, document.fields, inputPath);
							if (!ExpectGAF(row && row->required == input.required,
								"M7 operation omitted a registered input")) return false;
							inputPaths.push_back(inputPath);
						}
						variants.push_back({{"type", variant}, {"inputs", inputPaths}});
					}
				return true;
			};
			for (const auto& field : schema->fields)
				if (!verify(verify, field, field.path)) return false;
			const auto restored = GameplayActionAuthoringBridge::Revert(path.string());
			if (!ExpectGAF(restored.success && !restored.document.dirty && restored.document.cookable &&
				restored.document.canonicalJson == baseline,
				"M7 configuration coverage changed its saved source")) return false;
			std::cout << "EDITOR_M7_GAF_FIELDS " << nlohmann::json{{"asset", schema->assetKind},
				{"fields", rows}, {"variants", variants}, {"revert", true}}.dump() << '\n';
		}
		std::cout << "EDITOR_M7_GAF_FIELDS_PASS assets=9 declared_fields=complete registered_variants=complete\n";
	}
	const auto hasDiagnostic = [](const Vans::VansGameplayDiagnostics& diagnostics,
		std::string_view code, std::string_view fieldPath)
	{
		return std::any_of(diagnostics.begin(), diagnostics.end(),
			[code, fieldPath](const Vans::VansGameplayDiagnostic& diagnostic)
			{
				return diagnostic.code == code && diagnostic.fieldPath == fieldPath;
			});
	};
	const auto compilerRejectsValue = [&](const Vans::VansGameplayCookedAsset& baseline,
		const char* fieldPath, Vans::VansSerializedValue value, const char* diagnosticCode)
	{
		Vans::VansGameplayCookedAsset invalid = baseline;
		std::string mutationError;
		if (!Vans::SetSerializedPointer(invalid.runtimeDocument, fieldPath,
			std::move(value), &mutationError))
			return ExpectGAF(false, mutationError.c_str());
		const Vans::VansGameplayCompileResult compiled =
			Vans::VansGameplayAssetCompiler::Compile(invalid);
		return ExpectGAF(!compiled && hasDiagnostic(
			compiled.diagnostics, diagnosticCode, fieldPath),
			"GAF compiler accepted an invalid field value");
	};
	const Vans::VansGameplayCookResult actionEnumBaseline =
		Vans::VansGameplayAssetStorage::Cook(Vans::VansAssetType::ActionDefinition,
			configuration.templates.at("ActionDefinition"));
	const Vans::VansGameplayCookResult effectEnumBaseline =
		Vans::VansGameplayAssetStorage::Cook(Vans::VansAssetType::GameplayEffect,
			configuration.templates.at("GameplayEffect"));
	const Vans::VansGameplayCookResult cueEnumBaseline =
		Vans::VansGameplayAssetStorage::Cook(Vans::VansAssetType::GameplayCue,
			configuration.templates.at("GameplayCue"));
	const Vans::VansGameplayCookResult payloadEnumBaseline =
		Vans::VansGameplayAssetStorage::Cook(Vans::VansAssetType::PayloadSchema,
			configuration.templates.at("PayloadSchema"));
	Vans::VansSerializedValue targetingHandlerSource =
		configuration.templates.at("TargetingPolicy");
	if (!Vans::SetSerializedPointer(targetingHandlerSource, "/steps",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Object({
				{ "type", Vans::VansSerializedValue::String("Targeting.Acquire.Owner") },
				{ "inputs", Vans::VansSerializedValue::Object({}) }
			})
		}), &error)) return ExpectGAF(false, error.c_str());
	const Vans::VansGameplayCookResult targetingHandlerBaseline =
		Vans::VansGameplayAssetStorage::Cook(Vans::VansAssetType::TargetingPolicy,
			targetingHandlerSource);
	// The Editor must derive the same typed input and diagnostics as source validation and Cook.
	{
		using namespace Vans::EditorAPI;
		using Value = Vans::VansSerializedValue;
		const auto path = templateProject / "TypedInputs.vtargeting";
		auto source = targetingHandlerSource;
		auto* steps = Vans::FindObjectField(source, "steps");
		steps->arrayItems.push_back(Value::Object({
			{ "type", Value::String("Targeting.Limit.Count") },
			{ "inputs", Value::Object({}) }
		}));
		if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(path, source, error))
			return ExpectGAF(false, error.c_str());

		const std::string countPath = "/steps/1/inputs/count";
		const auto find = [&](const auto& self, const auto& fields, const std::string& fieldPath)
			-> const GAFEditorFieldSnapshot*
		{
			for (const auto& field : fields)
			{
				if (field.path == fieldPath) return &field;
				if (const auto* child = self(self, field.children, fieldPath)) return child;
			}
			return nullptr;
		};
		const auto opened = GameplayActionAuthoringBridge::Open(path.string());
		const auto* count = find(find, opened.fields, countPath);
		if (!ExpectGAF(opened.success && opened.cookable && count && !count->exists &&
			count->kind == GAFEditorPropertyKind::Int && count->value.intValue == 1,
			"GAF Editor did not project the operation's registered integer default")) return false;
		const auto edit = [&](const std::string& fieldPath, GAFEditorValueKind kind,
			const std::string& stringValue, std::int64_t intValue = 0)
		{
			GAFEditorFieldEditRequest request;
			request.sourcePath = path.string();
			request.fieldPath = fieldPath;
			request.value.kind = kind;
			request.value.stringValue = stringValue;
			request.value.intValue = intValue;
			return GameplayActionAuthoringBridge::SetField(request);
		};
		const auto invalid = edit(countPath, GAFEditorValueKind::String, "wrong type");
		count = find(find, invalid.document.fields, countPath);
		auto broken = source;
		if (!Vans::SetSerializedPointer(broken, countPath, Value::String("wrong type"), &error))
			return ExpectGAF(false, error.c_str());
		const auto saveDiagnostics = Vans::VansAssetDocumentTypeRegistry::Get().ValidateBeforeSave(
			Vans::VansAssetType::TargetingPolicy, path, broken);
		if (!ExpectGAF(invalid.success && !invalid.document.cookable && count &&
			!count->diagnostics.empty() && count->diagnostics.front().code == "GAF-INPUT-TYPE" &&
			std::any_of(saveDiagnostics.begin(), saveDiagnostics.end(), [&countPath](const auto& d)
			{
				return d.propertyPath == countPath && d.severity == Vans::VansAssetDocumentDiagnosticSeverity::Error;
			}), "Typed input diagnostics diverged between the Editor, Cook and save gate")) return false;

		const auto fixed = edit(countPath, GAFEditorValueKind::Int, {}, 4);
		const auto switched = edit("/steps/1/type", GAFEditorValueKind::String, "Targeting.Filter.ValidEntity");
		const auto undone = GameplayActionAuthoringBridge::Undo(path.string());
		count = find(find, undone.document.fields, countPath);
		const auto reset = GameplayActionAuthoringBridge::ResetField(path.string(), countPath);
		const auto* resetCount = find(find, reset.document.fields, countPath);
		if (!ExpectGAF(fixed.success && fixed.document.cookable && switched.success && switched.document.cookable &&
			!find(find, switched.document.fields, countPath) && undone.success && count && count->exists &&
			count->value.intValue == 4 && reset.success && resetCount && !resetCount->exists &&
			resetCount->value.intValue == 1,
			"Targeting type transition, undo or inherited input reset lost the authored value")) return false;
		std::cout << "EDITOR_GAF_TYPED_INPUT_PASS registered_default=1 inline_diagnostic=1 save_gate=1 type_undo=1 reset_inherits=1\n";
	}
	// Cover the authoring shapes that share runtime compilation with the save gate.
	{
		using namespace Vans;
		using namespace Vans::EditorAPI;
		using Value = VansSerializedValue;
		const auto findField = [](const auto& self, const auto& fields, const std::string& path)
			-> const GAFEditorFieldSnapshot*
		{
			for (const auto& field : fields)
			{
				if (field.path == path) return &field;
				if (const auto* child = self(self, field.children, path)) return child;
			}
			return nullptr;
		};
		const auto setText = [](const auto& file, const char* path, const char* text)
		{
			GAFEditorFieldEditRequest request;
			request.sourcePath = file.string();
			request.fieldPath = path;
			request.value.kind = GAFEditorValueKind::String;
			request.value.stringValue = text;
			return GameplayActionAuthoringBridge::SetField(request);
		};
		const auto blocked = [](VansAssetType type, const auto& file, const Value& source, const char* code)
		{
			const auto diagnostics = VansAssetDocumentTypeRegistry::Get().ValidateBeforeSave(type, file, source);
			return std::any_of(diagnostics.begin(), diagnostics.end(), [code](const auto& issue)
			{
				return issue.severity == VansAssetDocumentDiagnosticSeverity::Error &&
					issue.message.find(code) != std::string::npos;
			});
		};

		const auto cuePath = templateProject / "CueAuthoring.vcue";
		auto cue = configuration.templates.at("GameplayCue");
		SetSerializedObjectField(cue, "bindings", Value::Array({ Value::Object({
			{ "type", Value::String("Gameplay.Cue.Invoke") },
			{ "inputs", Value::Object({
				{ "capability", Value::String("Cue.Audio") },
				{ "invoke", Value::Object({ { "command", Value::String("Audio.Play") } }) }
			}) }
		}) }));
		if (!VansGameplayAssetStorage::SaveSourceAtomic(cuePath, cue, error)) return ExpectGAF(false, error.c_str());
		auto cueDocument = GameplayActionAuthoringBridge::Open(cuePath.string());
		const auto* command = findField(findField, cueDocument.fields, "/bindings/0/inputs/update/command");
		if (!ExpectGAF(cueDocument.cookable && command && !command->exists &&
			command->kind == GAFEditorPropertyKind::String, "Cue command projection omitted optional Update")) return false;
		const auto setMap = [&cuePath](const char* path, const char* json)
		{
			GAFEditorFieldEditRequest request;
			request.sourcePath = cuePath.string();
			request.fieldPath = path;
			request.value.kind = GAFEditorValueKind::Object;
			request.value.canonicalJson = json;
			return GameplayActionAuthoringBridge::SetField(request);
		};
		const auto values = setMap("/bindings/0/inputs/invoke/values",
			R"({"low/pass~mix":false,"gain":0.75,"metadata":{"label":"Step"}})");
		const auto bindings = setMap("/bindings/0/inputs/invoke/bindings", R"({"volume":"Intensity"})");
		const auto* boundRow = findField(findField, bindings.document.fields, "/bindings/0/inputs/invoke/bindings/volume");
		const auto* constantRow = findField(findField, bindings.document.fields, "/bindings/0/inputs/invoke/values/low~1pass~0mix");
		const auto* gainRow = findField(findField, values.document.fields, "/bindings/0/inputs/invoke/values/gain");
		if (!ExpectGAF(values.success && values.document.cookable && bindings.success && bindings.document.cookable &&
			boundRow && boundRow->kind == GAFEditorPropertyKind::Enum && boundRow->value.stringValue == "Intensity" &&
			std::find(boundRow->enumValues.begin(), boundRow->enumValues.end(), "Payload") != boundRow->enumValues.end() &&
			constantRow && constantRow->kind == GAFEditorPropertyKind::Bool &&
			gainRow && gainRow->kind == GAFEditorPropertyKind::Float,
			"Cue maps did not project typed fields and runtime source choices")) return false;
		const auto conflicting = setMap("/bindings/0/inputs/invoke/bindings", R"({"gain":"Intensity"})");
		const auto undoConflict = GameplayActionAuthoringBridge::Undo(cuePath.string());
		if (!ExpectGAF(conflicting.success && !conflicting.document.cookable &&
			undoConflict.success && undoConflict.document.cookable,
			"Cue save validation accepted both a constant and a source for one command field")) return false;
		const auto invalidSource = setText(cuePath, "/bindings/0/inputs/invoke/bindings/volume", "InvalidSource");
		const auto undoSource = GameplayActionAuthoringBridge::Undo(cuePath.string());
		const auto removeBinding = setMap("/bindings/0/inputs/invoke/bindings", "{}");
		const auto undoRemoval = GameplayActionAuthoringBridge::Undo(cuePath.string());
		if (!ExpectGAF(invalidSource.success && !invalidSource.document.cookable &&
			undoSource.success && undoSource.document.cookable &&
			removeBinding.success && removeBinding.document.cookable &&
			undoRemoval.success && undoRemoval.document.canonicalJson == bindings.document.canonicalJson,
			"Cue source validation or undoable map removal failed")) return false;
		const auto cueEdit = setText(cuePath, "/bindings/0/inputs/update/command", "Audio.Update");
		const auto cueReset = GameplayActionAuthoringBridge::ResetField(cuePath.string(), "/bindings/0/inputs/update");
		const auto badCueEdit = setText(cuePath, "/bindings/0/inputs/invoke/command", "");
		if (!SetSerializedPointer(cue, "/bindings/0/inputs/invoke/command", Value::String({}), &error))
			return ExpectGAF(false, error.c_str());
		if (!ExpectGAF(cueEdit.success && cueEdit.document.cookable &&
			cueReset.success && cueReset.document.cookable && badCueEdit.success && !badCueEdit.document.cookable &&
			blocked(VansAssetType::GameplayCue, cuePath, cue, "GAF-CUE-COMMAND"),
			"Cue edit/reset or required-command save validation failed")) return false;

		const auto effectPath = templateProject / "EffectAuthoring.veffect";
		auto effect = configuration.templates.at("GameplayEffect");
		SetSerializedObjectField(effect, "extensions", Value::Array({ Value::Object({
			{ "type", Value::String("Gameplay.Effect.CueBinding") },
			{ "inputs", Value::Object({ { "phase", Value::String("Execute") } }) }
		}) }));
		if (!VansJsonFileStorage::WriteAtomic(effectPath, EncodeSerializedValueJson<VansJsonFileStorage::OrderedJson>(effect), error))
			return ExpectGAF(false, error.c_str());
		GAFEditorArrayEditRequest append;
		append.sourcePath = effectPath.string();
		append.fieldPath = "/extensions/0/inputs/assets";
		append.operation = GAFEditorArrayOperation::Append;
		append.value.kind = GAFEditorValueKind::String;
		append.value.stringValue = "Cue.Authoring";
		const auto added = GameplayActionAuthoringBridge::EditArray(append);
		const auto* ref = findField(findField, added.document.fields, append.fieldPath + "/0");
		if (!ExpectGAF(added.success && added.document.cookable && ref &&
			ref->kind == GAFEditorPropertyKind::AssetReference &&
			ref->allowedAssetTypes == std::vector<AssetType>{ AssetType::GameplayCue },
			"Effect did not materialize the registered Cue reference list")) return false;

		const auto tagsPath = templateProject / "TagAuthoring.vtagtree";
		auto tags = configuration.templates.at("GameplayTagTree");
		SetSerializedObjectField(tags, "tags", Value::Array({ Value::String("Review"), Value::String("Review.Item") }));
		if (!VansGameplayAssetStorage::SaveSourceAtomic(tagsPath, tags, error)) return ExpectGAF(false, error.c_str());
		auto tagDocument = GameplayActionAuthoringBridge::Open(tagsPath.string());
		const auto* name = findField(findField, tagDocument.fields, "/tags/1/name");
		const auto tagEdit = setText(tagsPath, "/tags/1/description", "Promoted legacy tag");
		const auto tagUndo = GameplayActionAuthoringBridge::Undo(tagsPath.string());
		SetSerializedObjectField(tags, "tags", Value::Array({ Value::String("Review"), Value::String("Review") }));
		if (!ExpectGAF(tagDocument.cookable && name && name->value.stringValue == "Review.Item" &&
			tagEdit.success && tagEdit.document.cookable && tagUndo.success &&
			tagUndo.document.canonicalJson == tagDocument.canonicalJson &&
			blocked(VansAssetType::GameplayTagTree, tagsPath, tags, "GAF-TAG-DEFINITION"),
			"Legacy tag projection/promotion or duplicate save validation failed")) return false;

		const auto payloadPath = templateProject / "PayloadAuthoring.vpayloadschema";
		auto payload = configuration.templates.at("PayloadSchema");
		auto* fields = FindObjectField(payload, "fields");
		const auto duplicate = fields->arrayItems.front();
		fields->arrayItems.push_back(duplicate);
		if (!ExpectGAF(blocked(VansAssetType::PayloadSchema, payloadPath, payload, "GAF-PAYLOAD-SCHEMA"),
			"Payload authoring accepted duplicate field IDs")) return false;
		const auto layoutPath = templateProject / "LayoutAuthoring.gafeditorlayout";
		auto layout = configuration.templates.at("GAFEditorLayout");
		SetSerializedObjectField(layout, "panels", Value::Object({
			{"outline", Value::Bool(true)}, {"split", Value::Float(0.25)},
			{"options", Value::Object({{"visible", Value::Bool(true)}})}
		}));
		if (!VansGameplayAssetStorage::SaveSourceAtomic(layoutPath, layout, error))
			return ExpectGAF(false, error.c_str());
		const auto layoutDocument = GameplayActionAuthoringBridge::Open(layoutPath.string());
		const auto* graphRef = findField(findField, layoutDocument.fields, "/assetGuid");
		const auto* panel = findField(findField, layoutDocument.fields, "/panels/outline");
		const auto* graphView = findField(findField, layoutDocument.fields, "/graphView");
		GAFEditorFieldEditRequest visibility;
		visibility.sourcePath = layoutPath.string();
		visibility.fieldPath = "/panels/outline";
		visibility.value.kind = GAFEditorValueKind::Bool;
		visibility.value.boolValue = false;
		const auto layoutEdited = GameplayActionAuthoringBridge::SetField(visibility);
		const auto* editedPanel = findField(findField, layoutEdited.document.fields, visibility.fieldPath);
		const auto* options = findField(findField, layoutEdited.document.fields, "/panels/options");
		const auto layoutUndo = GameplayActionAuthoringBridge::Undo(layoutPath.string());
		if (!ExpectGAF(layoutDocument.success && !layoutDocument.cookable && layoutDocument.diagnostics.empty() &&
			graphRef && graphRef->kind == GAFEditorPropertyKind::AssetReference &&
			graphRef->allowedAssetTypes == std::vector<AssetType>{ AssetType::ActionGraph } &&
			panel && panel->kind == GAFEditorPropertyKind::Bool && panel->value.boolValue &&
			graphView && graphView->kind == GAFEditorPropertyKind::Map &&
			layoutEdited.success && editedPanel && !editedPanel->value.boolValue &&
			options && options->value.canonicalJson == R"({"visible":true})" &&
			layoutUndo.success && layoutUndo.document.canonicalJson == layoutDocument.canonicalJson,
			"GAF editor layout lost typed fields, retained data, or history")) return false;
		std::size_t projectedFields = 0;
		const auto checkAuthoring = [&](VansAssetType type, const Value& document)
		{
			const auto* descriptor = schemas.Resolve(type);
			if (!descriptor) return false;
			const auto path = templateProject / (descriptor->assetKind + descriptor->extension);
			if (!VansGameplayAssetStorage::SaveSourceAtomic(path, document, error)) return false;
			const auto snapshot = GameplayActionAuthoringBridge::Open(path.string());
			if (!snapshot.success || snapshot.assetKind != descriptor->assetKind ||
				VansGraphics::VansEditorAssetIconCatalog::TypeForDisplayName(descriptor->assetKind) != snapshot.assetType)
				return false;
			for (const auto& schemaField : descriptor->fields)
			{
				const auto* projected = findField(findField, snapshot.fields, schemaField.path);
				if (!projected || projected->displayName.empty() || projected->readOnly != schemaField.readOnly)
					return false;
				++projectedFields;
			}
			return true;
		};
		for (const auto& asset : cases)
		{
			const auto* descriptor = schemas.Resolve(asset.type);
			if (!ExpectGAF(descriptor && checkAuthoring(asset.type,
				configuration.templates.at(descriptor->assetKind)), asset.extension)) return false;
		}
		if (!ExpectGAF(checkAuthoring(VansAssetType::DamageProfile,
			schemas.CreateDefault(VansAssetType::DamageProfile)), "DamageProfile authoring surface is incomplete"))
			return false;
		std::cout << "EDITOR_GAF_DOCUMENT_MATRIX_PASS types=" << (sizeof(cases) / sizeof(cases[0]) + 1)
			<< " fields=" << projectedFields << '\n';
		std::cout << "EDITOR_GAF_LAYOUT_PASS typed_fields=1 graph_reference=1 undo=1 editor_only=1\n";
		std::cout << "EDITOR_GAF_PRIMITIVE_FORMS_PASS cue_commands=1 cue_maps=1 cue_save_gate=1 effect_reference_list=1 legacy_tag_undo=1 payload_save_gate=1\n";
	}
	Vans::VansSerializedValue graphEnumSource = configuration.templates.at("ActionGraph");
	if (!Vans::SetSerializedPointer(graphEnumSource, "/nodes/0/kind",
		Vans::VansSerializedValue::String("Flow"), &error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansGameplayCookResult graphEnumBaseline =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::ActionGraph, graphEnumSource);
	if (!ExpectGAF(actionEnumBaseline && effectEnumBaseline && cueEnumBaseline &&
		payloadEnumBaseline && targetingHandlerBaseline && graphEnumBaseline,
		"GAF enum compiler baselines did not Cook")) return false;
	Vans::VansSerializedValue invalidEffectPolicySource =
		configuration.templates.at("GameplayEffect");
	if (!Vans::SetSerializedPointer(invalidEffectPolicySource, "/stacking/maximumStacks",
		Vans::VansSerializedValue::Int(2), &error)) return false;
	const Vans::VansGameplayCookResult invalidEffectPolicyCook =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::GameplayEffect, invalidEffectPolicySource);
	Vans::VansSerializedValue removedEffectTagSource =
		configuration.templates.at("GameplayEffect");
	Vans::SetSerializedObjectField(removedEffectTagSource, "effectTags",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::String("Effect.Removed") }));
	const Vans::VansGameplayCookResult removedEffectTagCook =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::GameplayEffect, removedEffectTagSource);
	if (!ExpectGAF(!invalidEffectPolicyCook && hasDiagnostic(
			invalidEffectPolicyCook.diagnostics, "GAF-EFFECT-FIELD-INAPPLICABLE",
			"/stacking/maximumStacks") &&
		!removedEffectTagCook && hasDiagnostic(removedEffectTagCook.diagnostics,
			"GAF-FIELD-UNKNOWN", "/effectTags"),
		"Gameplay Effect authoring accepted an inapplicable or removed field")) return false;
	const Vans::VansSerializedValue cueBinding = Vans::VansSerializedValue::Object({
		{ "type", Vans::VansSerializedValue::String("Gameplay.Cue.Invoke") },
		{ "inputs", Vans::VansSerializedValue::Object({
			{ "capability", Vans::VansSerializedValue::String("Service.Audio") },
			{ "asset", Vans::VansSerializedValue::String("Audio/Contract.wav") },
			{ "invoke", Vans::VansSerializedValue::Object({
				{ "command", Vans::VansSerializedValue::String("Audio.OneShot") },
				{ "values", Vans::VansSerializedValue::Object({}) },
				{ "bindings", Vans::VansSerializedValue::Object({
					{ "sound", Vans::VansSerializedValue::String("Asset") },
					{ "volume", Vans::VansSerializedValue::String("Intensity") }
				}) }
			}) }
		}) }
	});
	Vans::VansSerializedValue cueBindingSource = configuration.templates.at("GameplayCue");
	if (!Vans::SetSerializedPointer(cueBindingSource, "/bindings",
		Vans::VansSerializedValue::Array({ cueBinding }), &error)) return false;
	const Vans::VansGameplayCookResult cookedCueBinding = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::GameplayCue, cueBindingSource);
	const Vans::VansGameplayCompileResult compiledCueBinding = cookedCueBinding ?
		Vans::VansGameplayAssetCompiler::Compile(cookedCueBinding.asset) :
		Vans::VansGameplayCompileResult{};
	const auto* typedCueBinding = std::get_if<Vans::VansCompiledGameplayCueDefinition>(
		&compiledCueBinding.asset.data);
	if (!ExpectGAF(compiledCueBinding && typedCueBinding && typedCueBinding->binding &&
		typedCueBinding->binding->invoke.fields.size() == 2,
		"Gameplay Cue compiler did not publish the explicit command binding")) return false;
	Vans::VansGameplayCookedAsset duplicateCueBinding = cookedCueBinding.asset;
	auto* duplicateBindings = Vans::FindSerializedPointer(
		duplicateCueBinding.runtimeDocument, "/bindings");
	if (!duplicateBindings || duplicateBindings->kind != Vans::VansSerializedValue::Kind::Array)
		return false;
	duplicateBindings->arrayItems.push_back(cueBinding);
	const Vans::VansGameplayCompileResult duplicateCueResult =
		Vans::VansGameplayAssetCompiler::Compile(duplicateCueBinding);
	if (!ExpectGAF(!duplicateCueResult && hasDiagnostic(duplicateCueResult.diagnostics,
			"GAF-CUE-BINDING-COUNT", "/bindings/1"),
		"Gameplay Cue compiler accepted multiple Service bindings")) return false;
	if (!compilerRejectsValue(actionEnumBaseline.asset, "/policies/0/inputs/mode",
			Vans::VansSerializedValue::String("Invalid"), "GAF-ACTION-CONCURRENCY-MODE") ||
		!compilerRejectsValue(effectEnumBaseline.asset, "/duration/policy",
			Vans::VansSerializedValue::String("Invalid"), "GAF-EFFECT-DURATION-POLICY") ||
		!compilerRejectsValue(effectEnumBaseline.asset, "/stacking/policy",
			Vans::VansSerializedValue::String("Invalid"), "GAF-EFFECT-STACKING-POLICY") ||
		!compilerRejectsValue(effectEnumBaseline.asset, "/stacking/overflow",
			Vans::VansSerializedValue::String("Invalid"), "GAF-EFFECT-OVERFLOW-POLICY") ||
		!compilerRejectsValue(effectEnumBaseline.asset, "/stacking/maximumStacks",
			Vans::VansSerializedValue::Int(0), "GAF-EFFECT-STACK") ||
		!compilerRejectsValue(effectEnumBaseline.asset, "/stacking/maximumStacks",
			Vans::VansSerializedValue::Int(2), "GAF-EFFECT-FIELD-INAPPLICABLE") ||
		!compilerRejectsValue(effectEnumBaseline.asset, "/duration/executePeriodicOnApply",
			Vans::VansSerializedValue::Bool(true), "GAF-EFFECT-FIELD-INAPPLICABLE") ||
		!compilerRejectsValue(cueEnumBaseline.asset, "/scope",
			Vans::VansSerializedValue::String("Invalid"), "GAF-CUE-SCOPE") ||
		!compilerRejectsValue(payloadEnumBaseline.asset, "/fields/0/type",
			Vans::VansSerializedValue::String("Invalid"), "GAF-PAYLOAD-FIELD-TYPE") ||
		!compilerRejectsValue(targetingHandlerBaseline.asset, "/steps/0/type",
			Vans::VansSerializedValue::String("Targeting.Unknown"),
			"GAF-TARGETING-HANDLER") ||
		!compilerRejectsValue(graphEnumBaseline.asset, "/nodes/0/kind",
			Vans::VansSerializedValue::String("Invalid"), "GAF-GRAPH-NODE-KIND"))
		return false;

	Vans::VansSerializedValue modifierEnumSource =
		configuration.templates.at("GameplayEffect");
	if (!Vans::SetSerializedPointer(modifierEnumSource, "/extensions",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Object({
				{ "type", Vans::VansSerializedValue::String(
					"Gameplay.Effect.AttributeModifier") },
				{ "inputs", Vans::VansSerializedValue::Object({
					{ "attribute", Vans::VansSerializedValue::String("Attribute.NewValue") },
					{ "application", Vans::VansSerializedValue::String("Base") },
					{ "operation", Vans::VansSerializedValue::String("Add") },
					{ "magnitudeSource", Vans::VansSerializedValue::String("Fixed") },
					{ "capture", Vans::VansSerializedValue::String("Snapshot") },
					{ "targetMetric", Vans::VansSerializedValue::String("Count") }
				}) }
			})
		}), &error)) return ExpectGAF(false, error.c_str());
	const Vans::VansGameplayCookResult modifierEnumBaseline =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::GameplayEffect, modifierEnumSource);
	if (!ExpectGAF(static_cast<bool>(modifierEnumBaseline),
		"GAF Effect modifier enum baseline did not Cook") ||
		!compilerRejectsValue(modifierEnumBaseline.asset,
			"/extensions/0/inputs/application", Vans::VansSerializedValue::String("Invalid"),
			"GAF-EFFECT-MODIFIER-APPLICATION") ||
		!compilerRejectsValue(modifierEnumBaseline.asset,
			"/extensions/0/inputs/operation", Vans::VansSerializedValue::String("Invalid"),
			"GAF-EFFECT-MODIFIER-OPERATION") ||
		!compilerRejectsValue(modifierEnumBaseline.asset,
			"/extensions/0/inputs/magnitudeSource", Vans::VansSerializedValue::String("Invalid"),
			"GAF-EFFECT-MAGNITUDE-SOURCE") ||
		!compilerRejectsValue(modifierEnumBaseline.asset,
			"/extensions/0/inputs/capture", Vans::VansSerializedValue::String("Invalid"),
			"GAF-EFFECT-CAPTURE-POLICY") ||
		!compilerRejectsValue(modifierEnumBaseline.asset,
			"/extensions/0/inputs/targetMetric", Vans::VansSerializedValue::String("Invalid"),
			"GAF-EFFECT-TARGET-METRIC")) return false;
	Vans::VansSerializedValue invalidModifierEnumSource = modifierEnumSource;
	if (!Vans::SetSerializedPointer(invalidModifierEnumSource,
		"/extensions/0/inputs/magnitudeSource",
		Vans::VansSerializedValue::String("Invalid"), &error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansGameplayCookResult invalidModifierEnumCook =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::GameplayEffect, invalidModifierEnumSource);
	if (!ExpectGAF(!invalidModifierEnumCook && hasDiagnostic(
		invalidModifierEnumCook.diagnostics, "GAF-INPUT-ENUM",
		"/extensions/0/inputs/magnitudeSource"),
		"GAF extension Schema accepted an unregistered enum value")) return false;
	Vans::VansSerializedValue legacyModifierOperation = modifierEnumSource;
	if (!Vans::SetSerializedPointer(legacyModifierOperation,
		"/extensions/0/inputs/operation",
		Vans::VansSerializedValue::String("Additive"), &error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansGameplayCookResult legacyModifierOperationCook =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::GameplayEffect, legacyModifierOperation);
	if (!ExpectGAF(!legacyModifierOperationCook && hasDiagnostic(
		legacyModifierOperationCook.diagnostics, "GAF-INPUT-ENUM",
		"/extensions/0/inputs/operation"),
		"GAF extension Schema accepted the removed Additive operation alias")) return false;

	Vans::VansSerializedValue cuePhaseSource = configuration.templates.at("GameplayEffect");
	if (!Vans::SetSerializedPointer(cuePhaseSource, "/extensions",
		Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Object({
				{ "type", Vans::VansSerializedValue::String("Gameplay.Effect.CueBinding") },
				{ "inputs", Vans::VansSerializedValue::Object({
					{ "phase", Vans::VansSerializedValue::String("Execute") },
					{ "assets", Vans::VansSerializedValue::Array({}) }
				}) }
			})
		}), &error)) return ExpectGAF(false, error.c_str());
	const Vans::VansGameplayCookResult cuePhaseBaseline =
		Vans::VansGameplayAssetStorage::Cook(
			Vans::VansAssetType::GameplayEffect, cuePhaseSource);
	if (!ExpectGAF(static_cast<bool>(cuePhaseBaseline),
		"GAF Effect Cue phase baseline did not Cook") ||
		!compilerRejectsValue(cuePhaseBaseline.asset, "/extensions/0/inputs/phase",
			Vans::VansSerializedValue::String("Invalid"), "GAF-EFFECT-CUE-PHASE"))
		return false;
	const auto compiledAction = Vans::VansGameplayAssetCompiler::Compile(first.asset);
	const auto* actionDefinition = std::get_if<std::shared_ptr<const Vans::VansCompiledActionDefinition>>(
		&compiledAction.asset.data);
	const std::size_t cooldownOperationCount = actionDefinition && *actionDefinition
		? static_cast<std::size_t>(std::count_if(
			(*actionDefinition)->program.commit.operations.begin(),
			(*actionDefinition)->program.commit.operations.end(), [](const auto& operation)
			{ return operation.type == "Gameplay.Cooldown.Apply"; })) : 0;
	if (!ExpectGAF(compiledAction && actionDefinition && *actionDefinition &&
		(*actionDefinition)->id == Vans::VansMakeStableId<Vans::VansActionIdTag>("Gameplay.NewAction") &&
		cooldownOperationCount == 2,
		"ActionDefinition 强类型编译结果错误")) return false;

	const std::filesystem::path editorDirectory =
		std::filesystem::temp_directory_path() / "ForestGAFEditorModelContract";
	const std::filesystem::path editorAsset = editorDirectory / "editor-probe.vaction";
	std::error_code editorCleanupError;
	std::filesystem::remove_all(editorDirectory, editorCleanupError);
	Vans::VansAssetDocumentRegistry::Get().Clear();
	Vans::VansGameplayAssetEditorModel editor;
	if (!editor.CreateFromTemplate(Vans::VansAssetType::ActionDefinition,
		editorAsset, configuration, error)) return ExpectGAF(false, error.c_str());
	const Vans::VansSerializedValue editorBaseline = editor.Snapshot();
	if (!ExpectGAF(editor.IsOpen() && !editor.Fields().empty() &&
		!editor.Document()->sourceDocument.IsDirty(),
		"GAF 编辑器模型未打开共享资产文档")) return false;
	if (!editor.SetValue("/metadata/category", Vans::VansSerializedValue::String("Combat")) ||
		!editor.AppendArrayItem("/metadata/labels", Vans::VansSerializedValue::String("Action.Combat")) ||
		!editor.DuplicateArrayItem("/metadata/labels", 0))
		return ExpectGAF(false, "GAF 编辑器字段或数组命令执行失败");
	if (!ExpectGAF(editor.Document()->sourceDocument.IsDirty() &&
		Vans::FindSerializedPointer(editor.Snapshot(), "/metadata/labels")->arrayItems.size() == 2 &&
		!editor.DiffAgainst(editorBaseline).empty() && editor.PreviewCook(),
		"GAF 编辑器修改、Diff 或 Cook 预览错误")) return false;
	if (!editor.Undo() ||
		!ExpectGAF(Vans::FindSerializedPointer(editor.Snapshot(), "/metadata/labels")->arrayItems.size() == 1,
			"GAF 编辑器 Undo 未恢复数组命令") || !editor.Redo() ||
		!editor.RemoveArrayItem("/metadata/labels", 1) || !editor.ResetField("/metadata/category")) return false;
	const Vans::VansSerializedValue editorSnapshot = editor.Snapshot();
	const Vans::VansSerializedValue* editorMetadata =
		Vans::FindSerializedPointer(editorSnapshot, "/metadata");
	if (!ExpectGAF(editorMetadata &&
		Vans::ReadSerializedStringField(*editorMetadata, "category") == "Gameplay",
		"GAF 编辑器字段默认值重置错误")) return false;
	const auto* actionSchema = schemas.Resolve(Vans::VansAssetType::ActionDefinition);
	const auto operationsSchema = actionSchema ? std::find_if(actionSchema->fields.begin(),
		actionSchema->fields.end(), [](const Vans::VansGameplayPropertySchema& field)
		{
			return field.path == "/phases/commit/operations";
		}) : std::vector<Vans::VansGameplayPropertySchema>::const_iterator{};
	if (!ExpectGAF(actionSchema && operationsSchema != actionSchema->fields.end() &&
		operationsSchema->children.size() == 2 && operationsSchema->hasArrayElement,
		"GAF Action commit phase does not expose typed Operation records")) return false;
	const auto* effectSchema = schemas.Resolve(Vans::VansAssetType::GameplayEffect);
	const auto extensionsSchema = effectSchema ? std::find_if(effectSchema->fields.begin(),
		effectSchema->fields.end(), [](const Vans::VansGameplayPropertySchema& field)
		{
			return field.path == "/extensions";
		}) : std::vector<Vans::VansGameplayPropertySchema>::const_iterator{};
	if (!ExpectGAF(effectSchema && extensionsSchema != effectSchema->fields.end() &&
		extensionsSchema->children.size() == 2 && extensionsSchema->hasArrayElement,
		"GAF Effect schema does not expose typed extension records"))
		return false;
	if (!editor.AppendArrayItem("/phases/commit/operations",
		operationsSchema->arrayElementDefault) ||
		!editor.SetValue("/phases/commit/operations/0/type",
			Vans::VansSerializedValue::String("Gameplay.Attributes.Consume")) ||
		!editor.SetValue("/phases/commit/operations/0/inputs",
			Vans::VansSerializedValue::Object({
				{ "attribute", Vans::VansSerializedValue::String("Resource.Mana") },
				{ "amount", Vans::VansSerializedValue::Float(10.0) }
			})))
		return ExpectGAF(false, "GAF typed Operation authoring failed");
	if (!ExpectGAF(static_cast<bool>(editor.PreviewCook()),
		"GAF typed Operation did not pass current-schema Cook validation")) return false;
	editor.Close();
	Vans::VansAssetDocumentRegistry::Get().Clear();
	Vans::VansGAFProjectConfiguration customRoots = configuration;
	customRoots.settings.defaultTagRoots = { "Ability", "Status" };
	const std::filesystem::path tagTreeAsset = editorDirectory / "tag-roots.vtagtree";
	Vans::VansGameplayAssetEditorModel tagTreeEditor;
	if (!tagTreeEditor.CreateFromTemplate(Vans::VansAssetType::GameplayTagTree,
		tagTreeAsset, customRoots, error)) return ExpectGAF(false, error.c_str());
	const Vans::VansSerializedValue tagTreeSnapshot = tagTreeEditor.Snapshot();
	const Vans::VansSerializedValue* generatedRoots =
		Vans::FindSerializedPointer(tagTreeSnapshot, "/tags");
	if (!ExpectGAF(generatedRoots && generatedRoots->arrayItems.size() == 2 &&
		Vans::ReadSerializedStringField(generatedRoots->arrayItems[0], "name") == "Ability" &&
		Vans::ReadSerializedStringField(generatedRoots->arrayItems[1], "name") == "Status",
		"GAF defaultTagRoots did not drive the GameplayTagTree template")) return false;
	tagTreeEditor.Close();
	Vans::VansAssetDocumentRegistry::Get().Clear();
	const auto graphNodeCatalog =
		Vans::EditorAPI::GameplayActionAuthoringBridge::GetGraphNodeCatalog();
	if (!ExpectGAF(graphNodeCatalog.size() ==
			Vans::VansBuiltInActionGraphNodeDescriptors().size() &&
		std::all_of(graphNodeCatalog.begin(), graphNodeCatalog.end(),
			[](const auto& node) { return node.allowed && !node.pins.empty(); }),
		"GAF Graph editor node catalog is incomplete")) return false;
	const std::filesystem::path graphEditorAsset = editorDirectory / "graph-editor-probe.vactiongraph";
	if (!Vans::VansGameplayAssetStorage::SaveSourceAtomic(
		graphEditorAsset, configuration.templates.at("ActionGraph"), error)) return false;
	auto graphDocument = Vans::EditorAPI::GameplayActionAuthoringBridge::Open(
		graphEditorAsset.string());
	if (!ExpectGAF(graphDocument.success && graphDocument.graph.available &&
		graphDocument.graph.nodes.size() == 1,
		"GAF Graph editor bridge did not expose the graph snapshot")) return false;
	// Exercise the same request path used by the graph inspector for every registered property.
	std::size_t graphPropertyCount = 0;
	for (const auto& type : graphNodeCatalog)
	{
		using namespace Vans::EditorAPI;
		GAFGraphEditRequest request;
		request.sourcePath = graphEditorAsset.string();
		request.nodeGuid = "field-matrix-node";
		request.nodeType = type.type;
		request.operation = GAFGraphEditOperation::AddNode;
		const auto added = GameplayActionAuthoringBridge::EditGraph(request);
		if (!ExpectGAF(added.success, type.type.c_str())) return false;
		request.operation = GAFGraphEditOperation::SetNodeProperty;
		for (const auto& property : type.properties)
		{
			request.propertyName = property.name;
			request.value = property.defaultValue;
			switch (property.kind)
			{
			case GAFEditorPropertyKind::Bool:
				request.value.boolValue = !request.value.boolValue; break;
			case GAFEditorPropertyKind::Array:
				request.value.canonicalJson = R"(["matrix"])"; break;
			case GAFEditorPropertyKind::Int:
				request.value.intValue += !property.hasMaximum || request.value.intValue < property.maximum ? 1 : 0;
				break;
			case GAFEditorPropertyKind::Float:
				request.value.floatValue += !property.hasMaximum || request.value.floatValue + 0.125 <= property.maximum ? 0.125 : 0.0;
				break;
			case GAFEditorPropertyKind::String:
			case GAFEditorPropertyKind::AssetReference:
				request.value.stringValue = "matrix"; break;
			case GAFEditorPropertyKind::Payload:
				request.value.kind = GAFEditorValueKind::Json;
				request.value.canonicalJson = R"({"matrix":true})"; break;
			default: return ExpectGAF(false, "Uncovered graph property kind");
			}
			const auto edited = GameplayActionAuthoringBridge::EditGraph(request);
			const auto issue = type.type + "." + property.name + ": " + edited.message;
			if (!ExpectGAF(edited.success && edited.document.graph.nodes.size() == 2, issue.c_str()))
				return false;
			const auto& projected = edited.document.graph.nodes.back().propertyValues;
			const auto found = std::find_if(projected.begin(), projected.end(), [&](const auto& field) {
				return field.name == request.propertyName;
			});
			if (!ExpectGAF(found != projected.end(), issue.c_str())) return false;
			const auto& expected = request.value;
			const auto& actual = found->value;
			bool matches = false;
			switch (expected.kind)
			{
			case GAFEditorValueKind::Bool: matches = actual.boolValue == expected.boolValue; break;
			case GAFEditorValueKind::Int: matches = actual.intValue == expected.intValue; break;
			case GAFEditorValueKind::Float: matches = actual.floatValue == expected.floatValue; break;
			case GAFEditorValueKind::String: matches = actual.stringValue == expected.stringValue; break;
			default: matches = actual.canonicalJson == expected.canonicalJson; break;
			}
			if (!ExpectGAF(matches && (expected.kind == GAFEditorValueKind::Json ||
				actual.kind == expected.kind), issue.c_str())) return false;
			++graphPropertyCount;
		}
		request.operation = GAFGraphEditOperation::RemoveNode;
		const auto removed = GameplayActionAuthoringBridge::EditGraph(request);
		if (!ExpectGAF(removed.success && removed.document.canonicalJson == graphDocument.canonicalJson,
			"Graph matrix did not return to its original document")) return false;
	}
	std::cout << "EDITOR_GAF_GRAPH_PROPERTY_MATRIX_PASS nodes=" << graphNodeCatalog.size()
		<< " properties=" << graphPropertyCount << '\n';
	Vans::EditorAPI::GAFGraphEditRequest graphEdit;
	graphEdit.sourcePath = graphEditorAsset.string();
	graphEdit.operation = Vans::EditorAPI::GAFGraphEditOperation::AddNode;
	graphEdit.nodeGuid = "wait";
	graphEdit.nodeType = "Action.Graph.Wait";
	graphEdit.x = 220.0;
	graphEdit.y = 40.0;
	auto graphOperation = Vans::EditorAPI::GameplayActionAuthoringBridge::EditGraph(graphEdit);
	if (!ExpectGAF(graphOperation.success && graphOperation.document.graph.nodes.size() == 2,
		"GAF Graph editor could not add a typed node")) return false;
	graphEdit = {};
	graphEdit.sourcePath = graphEditorAsset.string();
	graphEdit.operation = Vans::EditorAPI::GAFGraphEditOperation::SetNodeProperty;
	graphEdit.nodeGuid = "wait";
	graphEdit.propertyName = "seconds";
	graphEdit.value.kind = Vans::EditorAPI::GAFEditorValueKind::Float;
	graphEdit.value.floatValue = 0.25;
	if (!Vans::EditorAPI::GameplayActionAuthoringBridge::EditGraph(graphEdit).success)
		return ExpectGAF(false, "GAF Graph editor could not edit a typed node property");
	graphEdit = {};
	graphEdit.sourcePath = graphEditorAsset.string();
	graphEdit.operation = Vans::EditorAPI::GAFGraphEditOperation::MoveNode;
	graphEdit.nodeGuid = "wait";
	graphEdit.x = 300.0;
	graphEdit.y = 120.0;
	if (!Vans::EditorAPI::GameplayActionAuthoringBridge::EditGraph(graphEdit).success) return false;
	graphEdit = {};
	graphEdit.sourcePath = graphEditorAsset.string();
	graphEdit.operation = Vans::EditorAPI::GAFGraphEditOperation::Connect;
	graphEdit.fromNode = "complete";
	graphEdit.outputPin = "Success";
	graphEdit.toNode = "wait";
	graphOperation = Vans::EditorAPI::GameplayActionAuthoringBridge::EditGraph(graphEdit);
	if (!ExpectGAF(graphOperation.success && graphOperation.document.graph.edges.size() == 1 &&
		std::abs(graphOperation.document.graph.nodes.back().x - 300.0) < 0.0001,
		"GAF Graph editor did not retain node position or create a typed connection")) return false;
	if (!ExpectGAF(!Vans::EditorAPI::GameplayActionAuthoringBridge::EditGraph(graphEdit).success,
		"GAF Graph editor accepted a duplicate connection")) return false;
	graphEdit = {};
	graphEdit.sourcePath = graphEditorAsset.string();
	graphEdit.operation = Vans::EditorAPI::GAFGraphEditOperation::RemoveNode;
	graphEdit.nodeGuid = "wait";
	graphOperation = Vans::EditorAPI::GameplayActionAuthoringBridge::EditGraph(graphEdit);
	if (!ExpectGAF(graphOperation.success && graphOperation.document.graph.nodes.size() == 1 &&
		graphOperation.document.graph.edges.empty(),
		"GAF Graph node removal did not atomically clean connected edges")) return false;
	graphOperation = Vans::EditorAPI::GameplayActionAuthoringBridge::Undo(
		graphEditorAsset.string());
	if (!ExpectGAF(graphOperation.success && graphOperation.document.graph.nodes.size() == 2 &&
		graphOperation.document.graph.edges.size() == 1,
		"GAF Graph atomic edit did not restore through shared Undo")) return false;
	Vans::VansAssetDocumentRegistry::Get().Clear();
	std::filesystem::remove(editorAsset);
	std::filesystem::remove(tagTreeAsset);
	std::filesystem::remove(graphEditorAsset);
	std::filesystem::remove(editorDirectory);
	const Vans::VansGameplayCookResult editorOnly = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::GAFEditorLayout,
		schemas.CreateDefault(Vans::VansAssetType::GAFEditorLayout));
	if (!ExpectGAF(!editorOnly, "编辑器布局被错误写入 runtime Cook")) return false;
	const Vans::VansGameplayCookResult graphCook = Vans::VansGameplayAssetStorage::Cook(
		Vans::VansAssetType::ActionGraph, configuration.templates.at("ActionGraph"));
	const Vans::VansSerializedValue* cookedNodes = graphCook
		? Vans::FindSerializedPointer(graphCook.asset.runtimeDocument, "/nodes") : nullptr;
	if (!ExpectGAF(graphCook && cookedNodes && !cookedNodes->arrayItems.empty() &&
		Vans::FindObjectField(cookedNodes->arrayItems.front(), "editor") == nullptr,
		"Graph 节点编辑器布局进入了 runtime Cook")) return false;
	Vans::VansSerializedValue hostData = Vans::VansGameplayActionHostAuthoring::CreateDefaultData();
	if (!ExpectGAF(Vans::VansGameplayActionHostAuthoring::Validate(hostData).empty(),
		"ActionHost 默认场景配置无效")) return false;
	auto hostGrant = Vans::VansGameplayActionHostAuthoring::CreateDefaultArrayElement("grants");
	if (!ExpectGAF(hostGrant.has_value(), "ActionHost 缺少直接授予默认结构")) return false;
	Vans::FindObjectField(hostData, "grants")->arrayItems.push_back(*hostGrant);
	if (!ExpectGAF(!Vans::VansGameplayActionHostAuthoring::Validate(hostData).empty(),
		"ActionHost 未诊断空 Action 授予")) return false;
	Vans::SetSerializedPointer(hostData, "/grants/0/action",
		Vans::VansSerializedValue::String("Gameplay.Contract.Action"), &error);
	return ExpectGAF(Vans::VansGameplayActionHostAuthoring::Validate(hostData).empty(),
		"ActionHost 合法直接授予配置未通过校验");
}

bool TestGAFSampleLibraryContract()
{
	const std::filesystem::path sourceRoot =
		std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
	const std::filesystem::path sampleRoot = sourceRoot / "Samples/GAF";
	const std::filesystem::path projectRoot =
		std::filesystem::temp_directory_path() / "ForestGAFSampleLibraryContract";
	std::error_code filesystemError;
	std::filesystem::remove_all(projectRoot, filesystemError);
	struct Cleanup
	{
		std::filesystem::path path;
		~Cleanup()
		{
			std::error_code error;
			std::filesystem::remove_all(path, error);
		}
	} cleanup{ projectRoot };
	const std::filesystem::path assetsRoot = projectRoot / "Assets";
	std::filesystem::create_directories(projectRoot, filesystemError);
	std::filesystem::copy(sampleRoot, assetsRoot,
		std::filesystem::copy_options::recursive |
		std::filesystem::copy_options::overwrite_existing, filesystemError);
	if (!ExpectGAF(!filesystemError,
		"GAF sample library could not be copied into the temporary project")) return false;

	Vans::VansAssetDatabase database(assetsRoot, projectRoot / "Library/Artifacts");
	const Vans::VansAssetScanResult scan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	if (!ExpectGAF(static_cast<bool>(scan),
		"GAF sample library Asset Database scan failed")) return false;

	Vans::VansGAFProjectConfiguration configuration;
	std::string error;
	if (!Vans::VansGAFProjectConfiguration::Load(
		sourceRoot / "EngineAssets/GAF/ProjectSettings", configuration, error))
		return ExpectGAF(false, error.c_str());
	const std::vector<std::string> packageRoots = {
		"00000000-0000-4000-8000-000000001001",
		"00000000-0000-4000-8000-000000001002",
		"00000000-0000-4000-8000-000000002005",
		"00000000-0000-4000-8000-000000003006",
		"00000000-0000-4000-8000-000000004007",
		"00000000-0000-4000-8000-000000005301"
	};
	const Vans::VansGameplayPackageCookResult package =
		Vans::VansGameplayAssetPackageCooker::CookClosure(
			database, nullptr, packageRoots, &configuration);
	if (!ExpectGAF(package && package.assets.size() == 37 &&
		package.requiredAssetGuids.size() == 37,
		"GAF sample package closure did not include all 37 linked assets"))
	{
		std::cerr << "[GAF sample package] cooked=" << package.assets.size()
			<< " required=" << package.requiredAssetGuids.size() << '\n';
		for (const std::string& packageError : package.errors)
			std::cerr << "[GAF sample package] " << packageError << '\n';
		return false;
	}
	Vans::VansAssetObjectRepository assetObjects;
	if (!BootstrapGameplayMemory(database.All(), assetObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayRuntime runtime;
	Vans::VansGameplayRuntimeDependencies dependencies;
	dependencies.contributors.push_back(
		Vans::VansMakeGameplayPrimitivesGAFContributor());
	const auto fakeServices = CreateTestFakeActionServices();
	dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Test.SampleRuntime", fakeServices));
	dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Camera", {}, Vans::VansRegisterCameraGameplayAssetCompilers,
		Vans::VansRegisterCameraGameplayAssetSchemas));
	if (!runtime.Initialize(database.All(), assetObjects,
		configuration.settings, dependencies, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(runtime.Assets().AssetCount() == 37 &&
		runtime.Assets().Actions().ActionCount() == 10 &&
		runtime.Assets().Cues().size() == 5 &&
		runtime.Assets().ExtensionAssets(
			Vans::VansCameraRigGameplayAssetType).size() == 2 &&
		runtime.Assets().ExtensionAssets(
			Vans::VansCameraShakeGameplayAssetType).size() == 2,
		"GAF sample library typed asset counts are incomplete")) return false;

	const auto fire = runtime.Assets().ResolveAction("Gameplay.Sample.Shooter.Fire");
	const auto finisher = runtime.Assets().ResolveAction("Gameplay.Sample.Melee.Finisher");
	const auto lightAttack = runtime.Assets().ResolveAction("Gameplay.Sample.Melee.LightAttack");
	const auto* fireTargeting = fire ? FindCompiledActionRecord(
		fire->program.activate.operations, "Gameplay.Targeting.Resolve") : nullptr;
	const auto* fireCue = fire ? FindCompiledActionRecord(
		fire->program.execute.operations, "Gameplay.Cue.Emit") : nullptr;
	const Vans::VansSerializedValue* fireCueAssets = fireCue
		? Vans::FindObjectField(fireCue->inputs, "assets") : nullptr;
	const auto* lightAttackCombo = lightAttack ? FindCompiledActionRecord(
		lightAttack->program.transitions, "Core.Transition.Combo") : nullptr;
	if (!ExpectGAF(fire && finisher && lightAttack &&
		CompiledActionReference(fireTargeting, "asset") ==
			"Targeting.Sample.PrimaryEntity" &&
		fireCueAssets && fireCueAssets->kind == Vans::VansSerializedValue::Kind::Array &&
		fireCueAssets->arrayItems.size() == 1 &&
		fireCueAssets->arrayItems.front().kind == Vans::VansSerializedValue::Kind::String &&
		fireCueAssets->arrayItems.front().stringValue == "Cue.Sample.Shooter.Fire" &&
		CompiledActionReference(lightAttackCombo, "target") == finisher->name,
		"GAF sample GUID references did not link to runtime stable IDs")) return false;

	Vans::VansGameplayActionHostSetup setup;
	setup.actionSets = {
		"00000000-0000-4000-8000-000000002005",
		"00000000-0000-4000-8000-000000003006",
		"00000000-0000-4000-8000-000000004007",
		"00000000-0000-4000-8000-000000005301"
	};
	AddHostTagInitializer(setup, "State.HasKey");
	AddHostAttributeInitializer(setup, "Attribute.Ammo", 10.0);
	AddHostAttributeInitializer(setup, "Attribute.Stamina", 20.0);
	AddHostAttributeInitializer(setup, "Attribute.WeaponHeat", 0.0);
	const Vans::VansEntityHandle owner{ 401, 1 };
	const Vans::VansEntityHandle target{ 402, 1 };
	const auto host = runtime.CreateHost(owner, setup, error);
	if (!host) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(host->GrantedActions().size() == 10 &&
		std::abs(host->Attributes().Current(Vans::VansMakeStableId<Vans::VansAttributeIdTag>(
			"Attribute.Ammo")) - 30.0) < 0.0001 &&
		std::abs(host->Attributes().Current(Vans::VansMakeStableId<Vans::VansAttributeIdTag>(
			"Attribute.Stamina")) - 100.0) < 0.0001,
		"GAF sample ActionSets did not grant actions or apply Attribute overrides")) return false;
	const Vans::VansAttributeId requirementAmmo =
		Vans::VansMakeStableId<Vans::VansAttributeIdTag>("Attribute.Ammo");
	Vans::VansAttributeModifierDesc hiddenAmmoBoost;
	hiddenAmmoBoost.attribute = requirementAmmo;
	hiddenAmmoBoost.magnitude = 100.0;
	hiddenAmmoBoost.source = 7001;
	const Vans::VansAttributeModifierHandle hiddenAmmoBoostHandle =
		host->Attributes().AddModifier(hiddenAmmoBoost);
	Vans::VansActionSetDefinition attributeOverrideSet;
	attributeOverrideSet.id = Vans::VansMakeStableId<Vans::VansActionSetIdTag>(
		"ActionSet.Test.AttributeOverride");
	attributeOverrideSet.name = "ActionSet.Test.AttributeOverride";
	Vans::VansActionGrantDesc duplicateFireGrant;
	duplicateFireGrant.action = fire->id;
	attributeOverrideSet.grants.push_back(std::move(duplicateFireGrant));
	attributeOverrideSet.initializers.push_back({ "Gameplay.Attributes.Initialize",
		Vans::VansSerializedValue::Object({
			{ "attribute", Vans::VansSerializedValue::String("Attribute.Ammo") },
			{ "value", Vans::VansSerializedValue::Float(20.0) },
			{ "releasePolicy", Vans::VansSerializedValue::String("OnRevoke") }
		}) });
	const Vans::VansActionSetHandle attributeOverrideHandle =
		host->ApplyActionSet(attributeOverrideSet, error);
	if (!ExpectGAF(hiddenAmmoBoostHandle && attributeOverrideHandle &&
		std::abs(host->Attributes().Current(requirementAmmo) - 20.0) < 0.0001,
		"ActionSet Attribute initializer did not override an already modified value") ||
		!host->RevokeActionSet(attributeOverrideHandle, error) ||
		!ExpectGAF(std::abs(host->Attributes().Current(requirementAmmo) - 30.0) < 0.0001,
			"ActionSet Attribute initializer did not restore the previous aggregate") ||
		!host->Attributes().RemoveModifier(hiddenAmmoBoostHandle)) return false;

	Vans::VansActionContext context;
	context.SetEntity(Vans::VansActionContextSlots::Owner, owner);
	context.SetEntity(Vans::VansActionContextSlots::Instigator, owner);
	context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, target);
	context.randomSeed = 12345;
	Vans::VansActionContext missingTargetContext = context;
	missingTargetContext.Remove(Vans::VansActionContextSlots::PrimaryTarget);
	if (!ExpectGAF(host->CanActivateAction(fire->id, missingTargetContext).error ==
		Vans::VansActionError::Rejected,
		"GAF TargetData commit requirement accepted a missing target")) return false;
	if (!host->Attributes().ApplyBase(requirementAmmo,
		Vans::VansAttributeBaseOperation::Add, -30.0)) return false;
	if (!ExpectGAF(host->CanActivateAction(fire->id, context).error ==
		Vans::VansActionError::Rejected,
		"GAF Attribute commit requirement accepted an insufficient value")) return false;
	if (!host->Attributes().ApplyBase(requirementAmmo,
		Vans::VansAttributeBaseOperation::Add, 30.0)) return false;
	const auto activate = [&](std::string_view name)
	{
		const auto definition = runtime.Assets().ResolveAction(name);
		if (!definition) return false;
		const Vans::VansActionResult result = host->ActivateAction(definition->id, context);
		if (!result) std::cerr << "[GAF sample action] " << name << ": " << result.message << '\n';
		return static_cast<bool>(result);
	};
	for (const char* action : {
		"Gameplay.Sample.Shooter.Fire",
		"Gameplay.Sample.Melee.LightAttack",
		"Gameplay.Sample.Door.Open",
		"Gameplay.Sample.Camera.FocusShot",
		"Gameplay.Sample.Camera.Recoil",
		"Gameplay.Sample.Camera.HitReaction",
		"Gameplay.Sample.Camera.LockOn",
		"Gameplay.Sample.Camera.LensPulse" })
		if (!activate(action)) return false;
	for (int tick = 0; tick < 10; ++tick) runtime.TickEarly(0.1);
	if (!activate("Gameplay.Sample.Melee.Finisher")) return false;
	for (int tick = 0; tick < 4; ++tick) runtime.TickEarly(0.1);

	std::size_t executedCommands = 0;
	bool leakedResources = false;
	for (const auto& service : fakeServices)
	{
		executedCommands += service->ExecutedCommandCount();
		leakedResources = leakedResources || service->ActiveResourceCount() != 0;
	}
	const Vans::VansAttributeId ammo =
		Vans::VansMakeStableId<Vans::VansAttributeIdTag>("Attribute.Ammo");
	const Vans::VansAttributeId stamina =
		Vans::VansMakeStableId<Vans::VansAttributeIdTag>("Attribute.Stamina");
	const Vans::VansAttributeId heat =
		Vans::VansMakeStableId<Vans::VansAttributeIdTag>("Attribute.WeaponHeat");
	if (!ExpectGAF(host->ActiveActions().empty() && !leakedResources &&
		executedCommands >= 14 &&
		std::abs(host->Attributes().Current(ammo) - 29.0) < 0.0001 &&
		std::abs(host->Attributes().Current(stamina) - 75.0) < 0.0001 &&
		std::abs(host->Attributes().Current(heat) - 5.0) < 0.0001,
		"GAF sample actions did not execute, settle resources, or commit attributes"))
		return false;
	Vans::VansGameplayActionHostSetup revokeSetup;
	AddHostAttributeInitializer(revokeSetup, "Attribute.Ammo", 10.0);
	AddHostAttributeInitializer(revokeSetup, "Attribute.Stamina", 20.0);
	AddHostAttributeInitializer(revokeSetup, "Attribute.WeaponHeat", 0.0);
	const auto revokeHost = runtime.CreateHost({ 403, 1 }, revokeSetup, error);
	const Vans::VansActionSetDefinition* shooterSet =
		runtime.Assets().ResolveActionSet("00000000-0000-4000-8000-000000002005");
	const Vans::VansActionSetHandle shooterSetHandle = revokeHost && shooterSet
		? revokeHost->ApplyActionSet(*shooterSet, error) : Vans::VansActionSetHandle{};
	if (!ExpectGAF(shooterSetHandle &&
		std::abs(revokeHost->Attributes().Current(ammo) - 30.0) < 0.0001 &&
		revokeHost->RevokeActionSet(shooterSetHandle, error) &&
		revokeHost->GrantedActions().empty() &&
		std::abs(revokeHost->Attributes().Current(ammo) - 10.0) < 0.0001,
		"GAF ActionSet Attribute override did not revoke by source")) return false;
	return true;
}

bool TestGAFDemoHallVehicleContract()
{
    namespace fs = std::filesystem;
    fs::path workspace = fs::current_path();
    while (!fs::is_directory(workspace / "DemoHallProject")) {
        if (workspace == workspace.root_path()) return ExpectGAF(false, "Vehicle project is unavailable");
        workspace = workspace.parent_path();
    }
    const auto project = workspace / "DemoHallProject";
    std::string error;
    Vans::VansGAFProjectConfiguration config;
    if (!Vans::VansGAFProjectConfiguration::LoadForProject(project,
        workspace / "ForestEngine/ForestEngine", config, error)) return ExpectGAF(false,error.c_str());
    const auto temporary = fs::temp_directory_path() /
        ("ForestGAFVehicle." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { fs::path path; ~Cleanup(){ std::error_code ec; fs::remove_all(path,ec); } } cleanup{temporary};
    fs::create_directories(temporary / "Assets");
    fs::copy(project / "Assets/GAF/Vehicle",temporary / "Assets/Vehicle",fs::copy_options::recursive);
    for (const char* name : {"DemoHallTags.vtagtree","DemoHallTags.vtagtree.meta"})
        fs::copy_file(project / "Assets/GAF/WindowBreak" / name, temporary / "Assets" / name);
    Vans::VansAssetDatabase db(temporary / "Assets",temporary / "Library");
    if (!ExpectGAF(static_cast<bool>(db.Scan(Vans::VansAssetOperationPolicy::Authoring())),
        "Vehicle assets did not scan")) return false;
    for (const auto& record : db.All()) {
        Vans::VansSerializedValue source;
        if (!Vans::VansGameplayAssetStorage::LoadSource(record.sourcePath,source,error))
            return ExpectGAF(false,error.c_str());
        const auto cooked=Vans::VansGameplayAssetStorage::Cook(record.type,source,
            Vans::VansGameplayAssetSchemaRegistry::BuiltIns(),&config);
        if (!cooked) {
            for (const auto& diagnostic : cooked.diagnostics)
                std::cerr << record.sourcePath.string() << " " << diagnostic.fieldPath
                          << ": " << diagnostic.message << '\n';
            return ExpectGAF(false,cooked.error.c_str());
        }
    }
    Vans::VansAssetObjectRepository objects;
    if (!BootstrapGameplayMemory(db.All(),objects,error)) return ExpectGAF(false,error.c_str());
    Vans::VansGameplayRuntimeDependencies deps;
    deps.contributors.push_back(Vans::VansMakeGameplayPrimitivesGAFContributor());
    deps.contributors.push_back(MakeProjectSchemaContributor(config));
    deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Animation",
        {std::make_shared<Vans::VansFakeActionService>(Vans::VansAnimationActionCapability())}));
    deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.AnimationEvents",
        {std::make_shared<Vans::VansFakeActionService>(Vans::VansAnimationEventActionCapability())}));
    Vans::VansGameplayRuntime runtime;
    if (!runtime.Initialize(db.All(),objects,config.settings,deps,error)) return ExpectGAF(false,error.c_str());
    Vans::VansGameplayActionHostSetup setup;
    setup.actionSets={"62a9c7f6-8529-53bb-825a-976f5088f879"};
    AddHostTagInitializer(setup,"Target.Character.Player");
    const Vans::VansEntityHandle owner{951,1};
    auto host=runtime.CreateHost(owner,setup,error);
    const auto enter=runtime.Assets().ResolveAction("Gameplay.DemoHall.Vehicle.Enter");
    const auto exit=runtime.Assets().ResolveAction("Gameplay.DemoHall.Vehicle.Exit");
    if (!ExpectGAF(host && enter && exit && host->GrantedActions().size()==2,
        "Vehicle actions were not granted")) return false;
    Vans::VansActionContext context;
    context.SetEntity(Vans::VansActionContextSlots::Owner,owner);
    const auto vehicleTag=Vans::VansMakeStableId<Vans::VansGameplayTagIdTag>("State.Action.Vehicle");
    auto signal=[&](Vans::VansActionHandle action,const char* name) {
        Vans::VansActionEvent event;event.stableName=name;
        event.type=Vans::VansMakeStableId<Vans::VansActionFieldIdTag>(name);
        return host->EnqueueEvent(action,std::move(event),error);
    };
    // GAF 的阶段顺序和取消清理独立验证，不能用播放秒数当完成条件。
    for (const auto& definition : {enter,exit}) {
        auto started=host->ActivateAction(definition->id,context);
        if (!ExpectGAF(started && host->Tags().Has(vehicleTag)
            && !host->ActivateAction(enter->id,context) && !host->ActivateAction(exit->id,context),
            "Vehicle concurrency was not enforced")) return false;
        runtime.TickEarly(1.0);
        if (!ExpectGAF(host->ActiveActions().size()==1,"Vehicle completed without clip markers")) return false;
        const char* midpoint=definition==enter ? "Vehicle.Seated" : "Vehicle.FeetGrounded";
        for (const char* name : {"Vehicle.DoorOpen","Vehicle.DoorOpened",midpoint,
             "Vehicle.DoorClose","Vehicle.DoorClosed"}) {
            if (!signal(started.action,name)) return ExpectGAF(false,error.c_str());
            runtime.TickEarly(.01);
            if (!ExpectGAF(host->ActiveActions().size()==1,"Vehicle finished before final marker")) return false;
        }
        if (!signal(started.action,"Vehicle.Finished")) return ExpectGAF(false,error.c_str());
        runtime.TickEarly(.01);
        if (!ExpectGAF(host->ActiveActions().empty() && !host->Tags().Has(vehicleTag),
            "Vehicle completion leaked action state")) return false;
    }
    auto cancelled=host->ActivateAction(enter->id,context);
    if (!ExpectGAF(cancelled && host->Cancel(cancelled.action,Vans::VansActionCancelReason::User,error)
        && host->ActiveActions().empty() && !host->Tags().Has(vehicleTag),
        "Vehicle cancellation leaked ownership")) return false;
    auto timeout=host->ActivateAction(enter->id,context);
    runtime.TickEarly(9.0);
    if (!ExpectGAF(timeout && host->ActiveActions().empty() && !host->Tags().Has(vehicleTag),
        "Vehicle missing-marker timeout did not clean up")) return false;
    VansGraphics::Skeleton reference;
    VansGraphics::VansAnimationClip referenceClip;
    if (!VansGraphics::VansAnimationClipIO::Load(
        (project/"Assets/Animations/Combat/Pistol/Pistol_Idle.vclip").string(),referenceClip,reference))
        return ExpectGAF(false,"Reference skeleton clip is unavailable");
    for (const char* name : {"SUV_Enter_Right","SUV_Exit_Right","SUV_Driving_Idle"}) {
        VansGraphics::VansAnimationClip clip;VansGraphics::Skeleton skeleton;
        if (!VansGraphics::VansAnimationClipIO::Load(
            (project/"Assets/Animations/Vehicle"/(std::string(name)+".vclip")).string(),clip,skeleton)
            || !skeleton.MatchesAnimationLayout(reference,&error))
            return ExpectGAF(false,"Vehicle bake changed the existing character skeleton layout");
        if (std::string(name)=="SUV_Driving_Idle") {
            if (!ExpectGAF(std::abs(clip.duration-5.f)<1e-4f && !clip.rootMotion.enabled,
                    "Supplied five-second Driving source was replaced by a frozen pose or root motion")) return false;
            for (const char* bone : {"pelvis","spine_05","head","hand_l","hand_r","foot_l","foot_r"}) {
                const auto& frames=clip.boneKeyframes[skeleton.FindBoneIndex(bone)];
                if (!ExpectGAF(frames.size()>100 && glm::length(frames.front().position-frames.back().position)<.002f
                    && std::abs(glm::dot(frames.front().rotation,frames.back().rotation))>.99999f,
                    "Driving source cycle is missing samples or has a discontinuous loop")) return false;
            }
            continue;
        }
        VansGraphics::VansAnimationSampleRequest request;
        request.previousTime=0;request.currentTime=clip.duration;request.endTime=clip.duration;
        VansGraphics::VansPosePayload payload;
        VansGraphics::VansAnimationSampler::Sample(clip,skeleton,request,payload);
        if (!ExpectGAF(payload.events.size()==6 && payload.events.back().name=="Vehicle.Finished",
            "Coarse vehicle animation sampling skipped markers")) return false;
        request.previousTime=request.currentTime;
        VansGraphics::VansAnimationSampler::Sample(clip,skeleton,request,payload);
        if (!ExpectGAF(payload.events.empty(),"Paused vehicle clip repeated markers")) return false;
    }
    // 实际动画节点、根运动和通知适配器联合运行，补足伪服务无法验证的播放链。
    VansGraphics::AnimatorAssetData animator;
    if (!VansGraphics::VansAnimatorIO::Load(
        (project/"Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator").string(),animator))
        return ExpectGAF(false,"Vehicle Animator did not load");
    // 保留正式全部 GraphSet 与过渡；独立 Vehicle 图不能验证真实控制交接。
    nlohmann::ordered_json importReport;
    if (!Vans::VansJsonFileStorage::Read(project/"Tools/VehicleImport/ResourceReview/mixamo_import.json",importReport,error))
        return ExpectGAF(false,error.c_str());
    const auto vectorFromJson=[](const auto& value){return glm::vec3(value[0].template get<float>(),value[1].template get<float>(),value[2].template get<float>());};
    const auto& entrySamples=importReport["clips"]["SUV_Enter_Right"]["samples"];
    const auto& exitSamples=importReport["clips"]["SUV_Exit_Right"]["samples"];
    VansGraphics::VansAnimatorRuntimeCompileOptions options;
    options.enableRootMotion=true;
    options.enableTargetPostProcess=true;
    options.queryProfileResolver=[](const std::string&,std::uint32_t& mask,std::string&){mask=0xFFFFFFFFu;return true;};
    options.rigResolver=[&](const std::string&,std::string& issue){
        return LoadRigForContract(project/"Assets/AnimationRigs/UEFN.vanimrig",issue);
    };
    auto controller=VansGraphics::VansAnimatorRuntimeCompiler::Compile(animator,reference,
        [&](const auto& ref,std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,std::string& issue){
            return LoadAnimationClipAssetForContract(project/ref.pathHint,clip,issue);
        },ProjectMaskResolverForContract(project),options,error);
    if (!ExpectGAF(controller!=nullptr,error.c_str())) return false;
    controller->SetFloat("VehicleAuthoredPose",1.0f);
    VansGraphics::VansAnimationNode node("DemoHall Vehicle Contract");
    node.SetSkeleton(reference);
    if (!ExpectGAF(node.SetController(std::move(controller)),"Vehicle controller did not bind")) return false;
    const auto transformId=Vans::VansTransformStore::Allocate();
    struct TransformCleanup {std::uint32_t id;~TransformCleanup(){Vans::VansTransformStore::Release(id);}} transformCleanup{transformId};
    node.SetTransformID(transformId);
    Vans::VansRuntimeWorld world;
    world.RegisterStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation);
    const auto character=world.CreateEntity({"vehicle-test-driver","Vehicle Test Driver",{}});
    world.AddComponent(character,Vans::VansRuntimeComponentType_Animation,
        Vans::VansRuntimeAnimationComponent{&node},"vehicle-test-animation");
    Vans::VansGameplayRuntime realRuntime;
    auto animationService=Vans::VansAnimationActionService::Create(world,error);
    auto eventService=std::make_shared<Vans::VansAnimationEventActionService>(world,realRuntime);
    Vans::VansGameplayRuntimeDependencies realDependencies;
    realDependencies.contributors.push_back(Vans::VansMakeGameplayPrimitivesGAFContributor());
    realDependencies.contributors.push_back(MakeProjectSchemaContributor(config));
    realDependencies.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Animation",{animationService}));
    realDependencies.contributors.push_back(MakeTestRuntimeContributor("Gameplay.AnimationEvents",{eventService}));
    if (!realRuntime.Initialize(db.All(),objects,config.settings,realDependencies,error)) return ExpectGAF(false,error.c_str());
    const auto realHost=realRuntime.CreateHost(character,setup,error);
    if (!ExpectGAF(realHost!=nullptr,error.c_str())) return false;
    Vans::VansActionContext realContext;realContext.SetEntity(Vans::VansActionContextSlots::Owner,character);
    const int pelvisIndex=reference.FindBoneIndex("pelvis");
    VansGraphics::Skeleton survival;
    VansGraphics::VansAnimationRigAsset survivalRig;
    VansGraphics::VansCompiledAnimationRig compiledSurvivalRig;
    VansGraphics::VansRetargetProfileAsset profile;
    if (!LoadContractSkeletonFromModel(project/"Assets/Characters/Survival/Models/survival_character.fbx",survival,error)
        || !VansGraphics::VansAnimationRigStorage::Load(project/"Assets/AnimationRigs/Survival.vanimrig",survivalRig,error)
        || !VansGraphics::VansAnimationRigCompiler::Compile(survivalRig,survival,compiledSurvivalRig,error)
        || !VansGraphics::VansRetargetProfileStorage::Load(project/"Assets/Retarget/RTG_UEFN_To_Survival.vretarget",profile,error))
        return ExpectGAF(false,error.c_str());
    VansGraphics::VansRetargetRuntimeDesc retargetDesc;
    retargetDesc.translationScaleMode=profile.translationScaleMode;
    retargetDesc.translationScale=profile.explicitTranslationScale;
    retargetDesc.rootAlignment=profile.rootAlignment;
    retargetDesc.targetModelSpaceAlignment=profile.targetModelSpaceAlignment;
    retargetDesc.limbChains=profile.limbChains;retargetDesc.controlBones=profile.controlBones;
    VansGraphics::VansRetargetProcessor retarget;
    if (!ExpectGAF(retarget.Build(reference,survival,compiledSurvivalRig,retargetDesc),"Vehicle Survival retarget did not build")) return false;
    for (const int fps : {30,60,144}) {
        node.SwitchGraphSet("graph-set-default");
        node.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,.2f});
        Vans::VansTransform start=Vans::VansTransformStore::Read(transformId);
        start.m_Position=vectorFromJson(entrySamples.front()["root"]);
        start.m_Rotation={-90.0f,entrySamples.front()["yawDegrees"].get<float>(),0.0f};start.m_Scale=glm::vec3(.01f);
        Vans::VansTransformStore::Write(transformId,start);
        node.SwitchGraphSet("graph-set-vehicle");
        if (!ExpectGAF(node.GetActiveGraphSetId()=="graph-set-vehicle","Full Animator could not enter Vehicle GraphSet")) return false;
        node.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
        for (const char* direction : {"Enter","Exit"}) {
            const auto action=realHost->ActivateAction(Vans::VansMakeStableId<Vans::VansActionIdTag>(
                std::string("Gameplay.DemoHall.Vehicle.")+direction),realContext);
            if (!ExpectGAF(static_cast<bool>(action),"Production Vehicle GAF activation was rejected")) return false;
            for (int frame=0;frame<fps*6 && !realHost->ActiveActions().empty();++frame) {
                node.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,1.0f/fps});
                eventService->PublishEvaluatedEvents();
                realRuntime.TickEarly(1.0f/fps);
            }
            if (!ExpectGAF(realHost->ActiveActions().empty() && !realHost->Tags().Has(vehicleTag),
                "Production Vehicle clip markers did not complete GAF")) return false;
            const auto final=Vans::VansTransformStore::Read(transformId);
            const bool entering=std::string(direction)=="Enter";
            const auto& endSample=entering?entrySamples.back():exitSamples.back();
            const glm::vec3 expected=vectorFromJson(endSample["root"]);
            const float rootError=glm::length(final.m_Position-expected);
            std::cout<<"Vehicle production fps="<<fps<<" phase="<<direction<<" root="
                <<final.m_Position.x<<","<<final.m_Position.y<<","<<final.m_Position.z
                <<" yaw="<<final.m_Rotation.y<<" rootError="<<rootError<<'\n';
            if (!ExpectGAF(rootError<.025f && std::abs(final.m_Rotation.y-endSample["yawDegrees"].get<float>())<1.0f,
                "Vehicle animation root trajectory did not reach its authored anchor")) return false;
            if (entering) {
                const auto pose=node.GetFinalPoseView();
                const glm::vec3 hip=glm::vec3(final.GetModelMatrix()*(*pose.modelTransforms)[pelvisIndex][3]);
                std::cout<<"Vehicle pelvis="<<hip.x<<","<<hip.y<<","<<hip.z<<'\n';
                const glm::vec3 seat=vectorFromJson(endSample["pelvis"]);
                if (!ExpectGAF(glm::length(hip-seat)<.025f,
                    "Vehicle seated pelvis missed its seat anchor")) return false;
                std::vector<glm::mat4> targetModels;
                if (!retarget.Process(*pose.modelTransforms,reference,survival,targetModels))
                    return ExpectGAF(false,"Vehicle seated Survival retarget failed");
                const auto targetHip=glm::vec3(final.GetModelMatrix()*targetModels[survival.FindBoneIndex("pelvis")][3]);
                const auto seatError=glm::length(targetHip-seat);
                std::cout<<"Vehicle Survival pelvis error="<<seatError<<'\n';
                if (!ExpectGAF(seatError<.15f,"Survival seat registration exceeds the bounded correction")) return false;
                node.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
                const auto seatedRoot=Vans::VansTransformStore::Read(transformId);
                for (int idleFrame=0;idleFrame<fps*10;++idleFrame)
                    node.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,1.0f/fps});
                const auto idlePose=node.GetFinalPoseView();
                const auto idleRoot=Vans::VansTransformStore::Read(transformId);
                const glm::vec3 idleHip=glm::vec3(idleRoot.GetModelMatrix()*(*idlePose.modelTransforms)[pelvisIndex][3]);
                if (!ExpectGAF(node.GetActiveGraphSetId()=="graph-set-vehicle" && node.GetCurrentStateName()=="SUV_Driving_Idle"
                    && glm::length(idleRoot.m_Position-seatedRoot.m_Position)<.001f && glm::length(idleHip-seat)<.025f,
                    "Driving pose or root returned to standing during ten seconds after entry")) return false;
            }
        }
    }
    auto coarse=realHost->ActivateAction(Vans::VansMakeStableId<Vans::VansActionIdTag>("Gameplay.DemoHall.Vehicle.Enter"),realContext);
    if (!ExpectGAF(static_cast<bool>(coarse),"Coarse Vehicle action did not activate")) return false;
    node.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,5.45f});
    eventService->PublishEvaluatedEvents();realRuntime.TickEarly(5.45f);
    if (!ExpectGAF(realHost->ActiveActions().empty(),"A coarse production frame lost ordered vehicle markers")) return false;
    // 用 Scene 相同的 Source/External Target 所有权验证正式 Survival 角色。
    auto sourceOptions=options;
    sourceOptions.enableTargetPostProcess=false;
    auto sourceController=VansGraphics::VansAnimatorRuntimeCompiler::Compile(animator,reference,
        [&](const auto& ref,std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,std::string& issue){
            return LoadAnimationClipAssetForContract(project/ref.pathHint,clip,issue);
        },ProjectMaskResolverForContract(project),sourceOptions,error);
    auto targetOptions=options;
    targetOptions.mode=VansGraphics::VansAnimatorRuntimeCompileMode::ExternalPoseTarget;
    targetOptions.rigResolver=[&](const std::string&,std::string& issue){
        return LoadRigForContract(project/"Assets/AnimationRigs/Survival.vanimrig",issue);
    };
    auto targetController=VansGraphics::VansAnimatorRuntimeCompiler::Compile(animator,survival,{},{},targetOptions,error);
    VansGraphics::VansAnimationNode survivalNode("DemoHall Survival Vehicle Contract");
    survivalNode.SetSkeleton(survival);
    if (!ExpectGAF(sourceController && targetController && survivalNode.SetController(std::move(targetController))
        && survivalNode.ConfigureRetargetSource(reference,std::move(sourceController),retargetDesc,error),error.c_str())) return false;
    survivalNode.SetTransformID(transformId);
    world.FindStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation)
        ->Get(world.FindComponentOwnedBy(character,Vans::VansRuntimeComponentType_Animation))->animationNode=&survivalNode;
    auto* target=survivalNode.GetController();
    target->SetFloat("VehicleAuthoredPose",1);
    survivalNode.SwitchGraphSet("graph-set-vehicle");
    Vans::VansTransform survivalStart=Vans::VansTransformStore::Read(transformId);
    survivalStart.m_Position=vectorFromJson(entrySamples.front()["root"]);
    survivalStart.m_Rotation={-90.f,entrySamples.front()["yawDegrees"].get<float>(),0.f};
    Vans::VansTransformStore::Write(transformId,survivalStart);
    survivalNode.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
    const auto survivalAction=realHost->ActivateAction(Vans::VansMakeStableId<Vans::VansActionIdTag>("Gameplay.DemoHall.Vehicle.Enter"),realContext);
    if (!ExpectGAF(static_cast<bool>(survivalAction),"Survival production vehicle entry did not activate")) return false;
    for (int frame=0;frame<360 && !realHost->ActiveActions().empty();++frame) {
        survivalNode.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,1.f/60});
        eventService->PublishEvaluatedEvents();realRuntime.TickEarly(1.f/60);
    }
    if (!ExpectGAF(realHost->ActiveActions().empty(),"Survival production vehicle entry did not finish")) return false;
    const auto seat=vectorFromJson(entrySamples.back()["pelvis"]);
    target->SetVector3("VehicleSeatPosition",seat);target->SetFloat("VehicleSeatedFit",1);
    survivalNode.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
    survivalNode.EnableRootMotion(false);
    auto seatedRoot=Vans::VansTransformStore::Read(transformId);
    const int survivalPelvis=survival.FindBoneIndex("pelvis");
    const auto beforePose=survivalNode.GetFinalPoseView();
    const auto authoredModels=*beforePose.modelTransforms;
    const auto beforeHip=glm::vec3(seatedRoot.GetModelMatrix()*(*beforePose.modelTransforms)[survivalPelvis][3]);
    const glm::vec3 correction=seat-beforeHip;
    if (!ExpectGAF(glm::length(correction)<.025f,"Actual Survival seated pose missed its anchor")) return false;
    target->SetFloat("VehicleSteeringGrip",1);
    target->SetFloat("VehiclePedalGrip",1);
    target->SetFloat("VehicleSeatedFit",1);
    nlohmann::ordered_json vehicleLayout;
    if (!Vans::VansJsonFileStorage::Read(project/"Tools/VehicleImport/suv_door_layout.json",vehicleLayout,error)) return ExpectGAF(false,error.c_str());
    const std::vector<std::pair<std::string,glm::vec3>> vehicleTargets{
        {"vehicleSteeringLeft",vectorFromJson(vehicleLayout["steeringHandLeftPosition"])},
        {"vehicleSteeringRight",vectorFromJson(vehicleLayout["steeringHandRightPosition"])},
        {"vehicleFootLeft",vectorFromJson(vehicleLayout["driverFootLeftPosition"])},
        {"vehicleFootRight",vectorFromJson(vehicleLayout["driverFootRightPosition"])}};
    const auto driverDoor=std::find_if(vehicleLayout["doors"].begin(),vehicleLayout["doors"].end(),
        [&](const auto& door){return door["id"]==vehicleLayout["driverDoor"];});
    if (!ExpectGAF(driverDoor!=vehicleLayout["doors"].end(),"Vehicle driver door layout is missing")) return false;
    auto setSteeringTargets=[&](const glm::mat4& body,float doorFraction=0){
        target->SetVector3("VehicleSeatPosition",glm::vec3(body*glm::vec4(seat,1)));
        auto input=target->GetAnimationExternalInput();input.targets.clear();
        for (const auto& item:vehicleTargets) {
            VansGraphics::VansResolvedAnimationTarget binding;binding.id=item.first;binding.valid=true;
            binding.positionWorld=glm::vec3(body*glm::vec4(item.second,1));binding.rotationWeight=0;
            if (item.first=="vehicleFootLeft" || item.first=="vehicleFootRight") {
                const auto& rotation=vehicleLayout[item.first=="vehicleFootLeft"?"driverFootLeftRotation":"driverFootRightRotation"];
                binding.rotationWorld=glm::quat_cast(glm::mat3(body))*glm::normalize(glm::quat(
                    rotation[3].get<float>(),rotation[0].get<float>(),rotation[1].get<float>(),rotation[2].get<float>()));
                binding.rotationWeight=1;
            }
            input.targets.push_back(binding);
        }
        const auto hinge=vectorFromJson((*driverDoor)["hingePosition"]);
        const auto doorRotation=glm::angleAxis(glm::radians((*driverDoor)["openAngleDegrees"].get<float>()*doorFraction),glm::vec3(0,1,0));
        for (const auto& contact:std::vector<std::pair<std::string,std::string>>{
            {"vehicleExterior","exteriorHandlePosition"},{"vehicleInterior","interiorHandlePosition"}}) {
            VansGraphics::VansResolvedAnimationTarget binding;binding.id=contact.first;binding.valid=true;binding.rotationWeight=0;
            binding.positionWorld=glm::vec3(body*glm::vec4(hinge+doorRotation*(vectorFromJson((*driverDoor)[contact.second])-hinge),1));
            input.targets.push_back(binding);
        }
        target->SetAnimationExternalInput(std::move(input));
    };
    setSteeringTargets(glm::mat4(1));
    survivalNode.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,0});
    const auto drivingPose=survivalNode.GetFinalPoseView();
    const auto drivingWorld=Vans::VansTransformStore::Read(transformId).GetModelMatrix();
    for (const auto& hand:std::vector<std::pair<std::string,glm::vec3>>{
        {"hand_l",vehicleTargets[0].second},{"hand_r",vehicleTargets[1].second},
        {"foot_l",vehicleTargets[2].second},{"foot_r",vehicleTargets[3].second}}) {
        const auto actual=glm::vec3(drivingWorld*(*drivingPose.modelTransforms)[survival.FindBoneIndex(hand.first)][3]);
        std::cout<<"Survival driving "<<hand.first<<" error="<<glm::length(actual-hand.second)<<'\n';
        if (!ExpectGAF(glm::length(actual-hand.second)<.025f,"Actual Survival vehicle contact missed its target")) return false;
    }
    // 四肢贴合不能牵动脊柱和头；对照未施加接触 IK 的正式重定向姿态。
    for (const char* bone : {"pelvis","spine_01","spine_02","spine_03","spine_04","spine_05",
            "neck_01","neck_02","head"}) {
        const int index=survival.FindBoneIndex(bone);
        for (int column=0;column<4;++column)
            if (!ExpectGAF(glm::length((*drivingPose.modelTransforms)[index][column]-authoredModels[index][column])<.002f,
                    "Driving contact IK changed the authored body pose")) return false;
    }
    for (const char* side: {"l","r"}) {
        const auto hip=glm::vec3((*drivingPose.modelTransforms)[survival.FindBoneIndex(std::string("thigh_")+side)][3]);
        const auto knee=glm::vec3((*drivingPose.modelTransforms)[survival.FindBoneIndex(std::string("calf_")+side)][3]);
        const auto ankle=glm::vec3((*drivingPose.modelTransforms)[survival.FindBoneIndex(std::string("foot_")+side)][3]);
        if (!ExpectGAF(glm::dot(glm::normalize(knee-hip),glm::normalize(ankle-knee))<.95f,
            "Driving pedal IK hyperextended or collapsed a knee")) return false;
    }
    nlohmann::ordered_json poseEvidence;
    poseEvidence["actorWorld"]=nlohmann::ordered_json::array();
    for (int row=0;row<4;++row) poseEvidence["actorWorld"].push_back({drivingWorld[0][row],drivingWorld[1][row],drivingWorld[2][row],drivingWorld[3][row]});
    for (std::size_t index=0;index<survival.bones.size();++index) {
        const auto& matrix=(*drivingPose.modelTransforms)[index];
        auto& value=poseEvidence["bones"][survival.bones[index].name];value=nlohmann::ordered_json::array();
        for (int row=0;row<4;++row) value.push_back({matrix[0][row],matrix[1][row],matrix[2][row],matrix[3][row]});
    }
    std::ofstream(project/"Tools/VehicleImport/ResourceReview/native_survival_driving_pose.json")<<poseEvidence.dump(2);
    const auto bodyId=Vans::VansTransformStore::Allocate();
    TransformCleanup bodyCleanup{bodyId};
    Vans::VansTransform bodyTransform;
    bodyTransform.m_Position=glm::vec3(0);bodyTransform.m_Rotation=glm::vec3(0);bodyTransform.m_Scale=glm::vec3(1);
    Vans::VansTransformStore::Write(bodyId,bodyTransform);
    Vans::VansTransformGraph attachment;
    if (!ExpectGAF(attachment.SetParent(transformId,bodyId,Vans::VansTransformReparentMode::KeepWorld),"Survival could not attach to vehicle body")) return false;
    if (!ExpectGAF(attachment.Resolve(),attachment.GetLastError().c_str())) return false;
    bodyTransform.m_Position={4.f,2.f,-3.f};bodyTransform.m_Rotation={7.f,32.f,9.f};
    Vans::VansTransformStore::Write(bodyId,bodyTransform);attachment.MarkWorldDirty(bodyId);
    if (!ExpectGAF(attachment.Resolve(),attachment.GetLastError().c_str())) return false;
    setSteeringTargets(bodyTransform.GetModelMatrix());
    for (int frame=0;frame<600;++frame) {
        survivalNode.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,1.f/60});
        attachment.Resolve();
        const auto pose=survivalNode.GetFinalPoseView();
        const auto ownerMatrix=Vans::VansTransformStore::Read(transformId).GetModelMatrix();
        const auto bodyMatrix=bodyTransform.GetModelMatrix();
        for (int index=0;index<4;++index) {
            const int bone=survival.FindBoneIndex(index==0?"hand_l":index==1?"hand_r":index==2?"foot_l":"foot_r");
            const auto actual=glm::vec3(ownerMatrix*(*pose.modelTransforms)[bone][3]);
            const auto expected=glm::vec3(bodyMatrix*glm::vec4(vehicleTargets[index].second,1));
            if (!ExpectGAF(glm::length(actual-expected)<.025f,"Driving cycle lost a steering or pedal contact")) return false;
        }
        for (const auto& hand:std::vector<std::pair<std::string,std::string>>{{"l","Left"},{"r","Right"}}) {
            const auto index=glm::vec3(ownerMatrix*(*pose.modelTransforms)[survival.FindBoneIndex("index_01_"+hand.first)][3]);
            const auto pinky=glm::vec3(ownerMatrix*(*pose.modelTransforms)[survival.FindBoneIndex("pinky_01_"+hand.first)][3]);
            const auto contact=glm::vec3(bodyMatrix*glm::vec4(vectorFromJson(vehicleLayout["steeringContact"+hand.second+"Position"]),1));
            if (!ExpectGAF(glm::length((index+pinky)*.5f-contact)<.025f,"Driving palm drifted from the wheel rim")) return false;
        }
    }
    const auto carriedRoot=Vans::VansTransformStore::Read(transformId);
    const auto carriedPose=survivalNode.GetFinalPoseView();
    const auto carriedHip=glm::vec3(carriedRoot.GetModelMatrix()*(*carriedPose.modelTransforms)[survivalPelvis][3]);
    const auto carriedSeat=glm::vec3(bodyTransform.GetModelMatrix()*glm::vec4(seat,1));
    if (!ExpectGAF(survivalNode.GetCurrentStateName()=="SUV_Driving_Idle" && attachment.HasParent(transformId)
        && glm::length(carriedHip-carriedSeat)<.025f,"Actual Survival did not remain seated through vehicle translation and rotation")) return false;
    std::cout<<"Survival actual retarget: seat error="<<glm::length(correction)<<" moving vehicle hip error="<<glm::length(carriedHip-carriedSeat)<<"; ten second driving persistence passed\n";
    if (!ExpectGAF(attachment.ClearParent(transformId,Vans::VansTransformReparentMode::KeepWorld)
        && attachment.Resolve(),"Tilted driver could not detach KeepWorld")) return false;
    auto detached=Vans::VansTransformStore::Read(transformId);
    const auto beforeExitPosition=detached.m_Position;
    const auto beforeExitScale=detached.m_Scale;
    const auto forward=glm::vec3(detached.GetModelMatrix()*glm::vec4(0,-1,0,0));
    const auto projectedHeading=glm::normalize(glm::vec3(forward.x,0,forward.z));
    detached.m_Rotation={-90.f,glm::degrees(std::atan2(forward.x,forward.z)),0.f};
    Vans::VansTransformStore::Write(transformId,detached);attachment.MarkWorldDirty(transformId);
    if (!ExpectGAF(attachment.Resolve(),attachment.GetLastError().c_str())) return false;
    const auto restored=Vans::VansTransformStore::Read(transformId);
    const auto restoredUp=glm::normalize(glm::vec3(restored.GetModelMatrix()*glm::vec4(0,0,1,0)));
    const auto restoredForward=glm::normalize(glm::vec3(restored.GetModelMatrix()*glm::vec4(0,-1,0,0)));
    if (!ExpectGAF(glm::length(restoredUp-glm::vec3(0,1,0))<1e-5f
        && glm::length(restoredForward-projectedHeading)<1e-5f
        && glm::length(restored.m_Position-beforeExitPosition)<1e-6f
        && glm::length(restored.m_Scale-beforeExitScale)<1e-6f,
        "Tilted exit lost upright model basis, landing heading, position or scale")) return false;
    std::cout<<"Tilted vehicle KeepWorld exit: world up, projected heading, position and scale passed\n";
    attachment.Clear();
    // 真实 Source 曲线逐帧更新 Target 参数和旋转车门目标，导出整个上下车的阶段姿态。
    auto capturePose=[&](const std::string& phase,float time,float fraction){
        nlohmann::ordered_json evidence;evidence["phase"]=phase;evidence["time"]=time;evidence["doorFraction"]=fraction;
        const auto owner=Vans::VansTransformStore::Read(transformId).GetModelMatrix();
        const auto pose=survivalNode.GetFinalPoseView();evidence["actorWorld"]=nlohmann::ordered_json::array();
        for (int row=0;row<4;++row) evidence["actorWorld"].push_back({owner[0][row],owner[1][row],owner[2][row],owner[3][row]});
        for (std::size_t index=0;index<survival.bones.size();++index) {
            const auto& matrix=(*pose.modelTransforms)[index];auto& value=evidence["bones"][survival.bones[index].name];
            value=nlohmann::ordered_json::array();
            for (int row=0;row<4;++row) value.push_back({matrix[0][row],matrix[1][row],matrix[2][row],matrix[3][row]});
        }
        return evidence;
    };
    auto sampledCurve=[&](const std::string& name){
        for (const auto& curve:survivalNode.GetCharacterMotionController()->GetSampledCurves())
            if (curve.present && curve.name==name) return curve.value;
        return 0.f;
    };
    nlohmann::ordered_json sequence=nlohmann::ordered_json::array();
    survivalStart.m_Position=vectorFromJson(entrySamples.front()["root"]);
    survivalStart.m_Rotation={-90.f,entrySamples.front()["yawDegrees"].get<float>(),0.f};
    Vans::VansTransformStore::Write(transformId,survivalStart);
    survivalNode.EnableRootMotion(true);
    target->SetFloat("VehicleExteriorGrip",0);target->SetFloat("VehicleInteriorGrip",0);
    target->SetFloat("VehicleSteeringGrip",0);target->SetFloat("VehicleSeatedFit",0);
    for (const auto& phase:std::vector<std::string>{"Enter","Exit"}) {
        if (phase=="Exit") {
            survivalNode.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
        }
        const auto handle=realHost->ActivateAction(Vans::VansMakeStableId<Vans::VansActionIdTag>("Gameplay.DemoHall.Vehicle."+phase),realContext);
        if (!ExpectGAF(static_cast<bool>(handle),"Survival complete cycle action did not activate")) return false;
        const std::vector<int> sampleFrames=phase=="Enter"?std::vector<int>{57,96,156,189,231,282,324}:std::vector<int>{39,96,168,204,234,279};
        for (int frame=1;frame<=360 && !realHost->ActiveActions().empty();++frame) {
            for (const auto& parameter:std::vector<std::pair<std::string,std::string>>{
                {"VehicleExteriorGrip","Vehicle.ExteriorGrip"},{"VehicleInteriorGrip","Vehicle.InteriorGrip"},
                {"VehicleSteeringGrip","Vehicle.SteeringGrip"},{"VehiclePedalGrip","Vehicle.PedalGrip"},
                {"VehicleSeatedFit","Vehicle.SeatedFit"}})
                target->SetFloat(parameter.first,sampledCurve(parameter.second));
            const float fraction=sampledCurve("Vehicle.DoorFraction");
            setSteeringTargets(glm::mat4(1),fraction);
            survivalNode.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,1.f/60});
            if (std::find(sampleFrames.begin(),sampleFrames.end(),frame)!=sampleFrames.end()) sequence.push_back(capturePose(phase,frame/60.f,fraction));
            eventService->PublishEvaluatedEvents();realRuntime.TickEarly(1.f/60);
        }
        if (!ExpectGAF(realHost->ActiveActions().empty(),"Survival complete cycle lost a marker")) return false;
    }
    std::ofstream(project/"Tools/VehicleImport/ResourceReview/native_survival_sequence.json")<<sequence.dump(2);
    // 完整驾驶循环供网格检查；手脚 IK 之外的身体动作必须仍有源动画变化。
    Vans::VansTransformStore::Write(transformId,seatedRoot);
    survivalNode.EnableRootMotion(false);
    target->SetFloat("VehicleAuthoredPose",1);target->SetFloat("VehicleSeatedFit",1);
    target->SetFloat("VehicleSteeringGrip",1);target->SetFloat("VehiclePedalGrip",1);
    target->SetFloat("VehicleExteriorGrip",0);target->SetFloat("VehicleInteriorGrip",0);
    setSteeringTargets(glm::mat4(1));
    survivalNode.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
    nlohmann::ordered_json drivingSequence=nlohmann::ordered_json::array({capturePose("Driving",0,0)});
    for (int frame=1;frame<=300;++frame) {
        survivalNode.Update({VansGraphics::VansAnimationEvaluationPurpose::Gameplay,1.f/60});
        if (frame%30==0) drivingSequence.push_back(capturePose("Driving",frame/60.f,0));
    }
    std::ofstream(project/"Tools/VehicleImport/ResourceReview/native_survival_driving_sequence.json")<<drivingSequence.dump(2);
    Vans::VansTransform sourceSeated=Vans::VansTransformStore::Read(transformId);
    sourceSeated.m_Position=vectorFromJson(entrySamples.back()["root"]);sourceSeated.m_Rotation={-90.f,0.f,0.f};
    Vans::VansTransformStore::Write(transformId,sourceSeated);
    auto* sourceTarget=node.GetController();sourceTarget->SetFloat("VehicleAuthoredPose",1);
    sourceTarget->SetFloat("VehicleSteeringGrip",1);sourceTarget->SetFloat("VehiclePedalGrip",1);
    sourceTarget->SetFloat("VehicleSeatedFit",1);sourceTarget->SetVector3("VehicleSeatPosition",seat);
    auto sourceInput=sourceTarget->GetAnimationExternalInput();sourceInput.targets=target->GetAnimationExternalInput().targets;
    sourceTarget->SetAnimationExternalInput(std::move(sourceInput));node.EnableRootMotion(false);
    node.Play("SUV_Driving_Idle",{VansGraphics::VansAnimationEvaluationPurpose::Gameplay, 0.0f});
    const auto sourceFinal=node.GetFinalPoseView();const auto sourceOwner=Vans::VansTransformStore::Read(transformId).GetModelMatrix();
    for (const auto& contact:std::vector<std::pair<std::string,glm::vec3>>{
        {"pelvis",seat},{"hand_l",vehicleTargets[0].second},{"hand_r",vehicleTargets[1].second},
        {"foot_l",vehicleTargets[2].second},{"foot_r",vehicleTargets[3].second}}) {
        const auto actual=glm::vec3(sourceOwner*(*sourceFinal.modelTransforms)[reference.FindBoneIndex(contact.first)][3]);
        if (!ExpectGAF(glm::length(actual-contact.second)<.025f,"UEFN vehicle contact missed its target")) return false;
    }
    std::cout<<"UEFN source avatar: seat, steering and pedal contacts passed; authored Survival spine/head preserved\n";
    realRuntime.Shutdown();world.Clear();
    std::cout<<"Vehicle GAF: cook, marker order, exclusion, cancellation, timeout, skeleton and production root/event chain passed\n";
    return true;
}
bool TestGAFDemoHallWindowBreakContract()
{
	namespace fs = std::filesystem;
	fs::path workspace = fs::current_path();
	for (int depth = 0; depth < 6 && !fs::exists(workspace / "DemoHallProject"); ++depth)
		workspace = workspace.parent_path();
	const fs::path projectRoot = workspace / "DemoHallProject";
	const fs::path sourceAssets = projectRoot / "Assets/GAF/WindowBreak";
	if (!ExpectGAF(fs::is_directory(sourceAssets),
		"DemoHall window-break GAF assets are missing")) return false;

	Vans::VansGAFProjectConfiguration configuration;
	std::string error;
	nlohmann::ordered_json windowActionSource;
	nlohmann::ordered_json windowActionSetSource;
	nlohmann::ordered_json windowTimelineSource;
	if (!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/GAF/WindowBreak/WindowBreak.vaction", windowActionSource, error) ||
		!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/GAF/WindowBreak/WindowBreak.vactionset", windowActionSetSource, error) ||
		!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/Cinematics/GlassBreakImpact.vtimeline", windowTimelineSource, error))
		return ExpectGAF(false, error.c_str());
	bool hasInputTrigger = false;
	for (const auto& policy : windowActionSource.value(
		"policies", nlohmann::ordered_json::array()))
	{
		hasInputTrigger = hasInputTrigger ||
			policy.value("type", std::string{}) == "Core.Policy.Trigger";
	}
	bool hasInputGrant = false;
	for (const auto& grant : windowActionSetSource.value(
		"grants", nlohmann::ordered_json::array()))
	{
		for (const auto& extension : grant.value(
			"extensions", nlohmann::ordered_json::array()))
		{
			hasInputGrant = hasInputGrant ||
				extension.value("type", std::string{}) == "Gameplay.Input.Binding";
		}
	}
	const auto windowTracks = windowTimelineSource.value(
		"tracks", nlohmann::ordered_json::array());
	const bool audioOnlyTimeline = windowTracks.size() == 1 &&
		windowTracks.front().value("id", std::string{}) == "track-glass-break-audio" &&
		windowTracks.front().value("extensionData", nlohmann::ordered_json::object())
			.value("spatial", false) &&
		windowTracks.front().value("sections", nlohmann::ordered_json::array()).size() == 1 &&
		windowTracks.front().value("sections", nlohmann::ordered_json::array()).front()
			.value("assetGuid", std::string{}) == "b37efcbd-2a4d-42e8-a91a-d4ae485e1a78";
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(
		projectRoot, workspace / "ForestEngine/ForestEngine", configuration, error))
		return ExpectGAF(false, error.c_str());

	const fs::path temporaryRoot =
		fs::temp_directory_path() / "ForestGAFDemoHallWindowBreakContract";
	std::error_code filesystemError;
	fs::remove_all(temporaryRoot, filesystemError);
	struct Cleanup
	{
		fs::path path;
		~Cleanup()
		{
			std::error_code ignored;
			fs::remove_all(path, ignored);
		}
	} cleanup{ temporaryRoot };
	const fs::path assetsRoot = temporaryRoot / "Assets/WindowBreak";
	fs::create_directories(assetsRoot, filesystemError);
	fs::copy(sourceAssets, assetsRoot,
		fs::copy_options::recursive | fs::copy_options::overwrite_existing, filesystemError);
	if (!ExpectGAF(!filesystemError,
		"DemoHall window-break assets could not be copied for validation")) return false;

	Vans::VansAssetDatabase database(temporaryRoot / "Assets", temporaryRoot / "Library/Artifacts");
	const Vans::VansAssetScanResult scan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	if (!ExpectGAF(scan && database.All().size() == 6,
		"DemoHall window-break assets did not scan as six GAF assets")) return false;
	for (const Vans::VansAssetRecord& record : database.All())
	{
		Vans::VansSerializedValue source;
		const fs::path sourcePath = fs::is_regular_file(record.authoringPath)
			? record.authoringPath : record.sourcePath;
		if (!Vans::VansGameplayAssetStorage::LoadSource(sourcePath, source, error))
			return ExpectGAF(false, error.c_str());
		const Vans::VansGameplayCookResult cooked = Vans::VansGameplayAssetStorage::Cook(
			record.type, source, Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &configuration);
		if (!ExpectGAF(static_cast<bool>(cooked),
			"DemoHall window-break asset failed configured GAF Cook")) return false;
	}

	Vans::VansAssetObjectRepository assetObjects;
	if (!BootstrapGameplayMemory(database.All(), assetObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayRuntime runtime;
	Vans::VansGameplayRuntimeDependencies windowRuntimeDependencies;
	windowRuntimeDependencies.contributors.push_back(
		Vans::VansMakeGameplayPrimitivesGAFContributor());
	windowRuntimeDependencies.contributors.push_back(
		MakeProjectSchemaContributor(configuration));
	windowRuntimeDependencies.contributors.push_back(MakeTestTimelineContributor());
	if (!runtime.Initialize(database.All(), assetObjects, configuration.settings,
		windowRuntimeDependencies, error))
		return ExpectGAF(false, error.c_str());
	const auto action = runtime.Assets().ResolveAction("Gameplay.DemoHall.Window.Break");
	const auto actionSet = runtime.Assets().ResolveActionSet(
		"4d408a1b-97bc-4453-b3b0-c8e1426b7e1b");
	const auto* graphDriver = action ? FindCompiledActionRecord(
		action->program.execute.drivers, "Core.Driver.Graph") : nullptr;
	const auto* timelineDriver = action ? FindCompiledActionRecord(
		action->program.execute.drivers, "Timeline.Driver.Session") : nullptr;
	if (!ExpectGAF(action && actionSet && action->executionGraph &&
		CompiledActionReference(graphDriver, "graph") ==
			"d33889f3-b988-4aab-9f09-1868151d18d3" && !timelineDriver,
		"DemoHall window-break Action must not duplicate its scene-owned Timeline session")) return false;

	const Vans::VansEntityHandle owner{ 701, 1 };
	const Vans::VansEntityHandle player{ 702, 1 };
	Vans::VansGameplayActionHostSetup setup;
	setup.actionSets.push_back("4d408a1b-97bc-4453-b3b0-c8e1426b7e1b");
	AddHostTagInitializer(setup, "Target.Destructible.Glass");
	const auto host = runtime.CreateHost(owner, setup, error);
	if (!ExpectGAF(host && host->GrantedActions().size() == 1,
		"DemoHall window ActionHost did not receive its ActionSet")) return false;

	Vans::VansActionContext context;
	context.SetEntity(Vans::VansActionContextSlots::Owner, owner);
	context.SetEntity(Vans::VansActionContextSlots::Instigator, player);
	context.SetEntity(Vans::VansActionContextSlots::Source, player);
	context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, owner);
	const Vans::VansActionResult first = host->ActivateAction(action->id, context);
	const Vans::VansGameplayTagId broken =
		Vans::VansMakeStableId<Vans::VansGameplayTagIdTag>("State.DemoHall.Window.Broken");
	if (!ExpectGAF(first && host->Tags().Has(broken),
		"DemoHall window-break Action did not commit its persistent Broken state")) return false;
	runtime.TickEarly(3.1);
	const Vans::VansActionResult second = host->ActivateAction(action->id, context);
	if (!ExpectGAF(host->ActiveActions().empty() && !second,
		"DemoHall window-break Action did not settle or reject a second activation")) return false;

	nlohmann::ordered_json scene;
	if (!Vans::VansJsonFileStorage::Read(projectRoot / "Scenes/DemoHall.json", scene, error))
		return ExpectGAF(false, error.c_str());
	std::size_t glassCount = 0;
	std::size_t glassHostCount = 0;
	std::size_t glassScriptCount = 0;
	std::size_t glassColliderCount = 0;
	std::vector<std::string> fracturedGlassGuids;
	for (const auto& entity : scene.value("entities", nlohmann::ordered_json::array()))
	{
		if (entity.value("name", std::string{}) != "Glass_Plane_1_Thick")
			continue;
		++glassCount;
		bool foundHost = false;
		bool foundScript = false;
		bool foundCollider = false;
		for (const auto& component : entity.value("components", nlohmann::ordered_json::array()))
		{
			const auto data = component.value("data", nlohmann::ordered_json::object());
			if (component.value("type", std::string{}) == "ActionHost")
			{
				const auto sets = data.value("actionSets", nlohmann::ordered_json::array());
				foundHost = foundHost || (!sets.empty() && sets.front().value("guid", std::string{}) ==
					"4d408a1b-97bc-4453-b3b0-c8e1426b7e1b");
			}
			if (component.value("type", std::string{}) == "Physics")
			{
				foundCollider = data.value("bodyType", std::string{}) == "static" &&
					data.value("colliderType", std::string{}) == "box" &&
					data.value("layer", std::string{}) == "Environment";
			}
			if (component.value("type", std::string{}) == "Script" &&
				data.value("entry", std::string{}) == "GlassBreakShotReceiver")
			{
				const auto fields = data.value("fields", nlohmann::ordered_json::object());
				const auto fractured = fields.value(
					"fracturedGlass", nlohmann::ordered_json::object());
				const auto collider = fields.value(
					"hitCollider", nlohmann::ordered_json::object());
				foundScript = fields.value("breakActionId", std::string{}) ==
						"Gameplay.DemoHall.Window.Break" &&
					fields.value("shotOwnerGuid", std::string{}) ==
						"38dbe7af-653a-4aeb-bfa7-1ca72e2b972c" &&
					fields.value("glassImpactSoundGuid", std::string{}) ==
						"11b7141b-7e92-4497-9339-72551a297a58" &&
					collider.value("domain", std::string{}) == "SceneComponent" &&
					!collider.value("componentGuid", std::string{}).empty() &&
					!fractured.value("entityGuid", std::string{}).empty();
				if (foundScript)
					fracturedGlassGuids.push_back(fractured.value("entityGuid", std::string{}));
			}
		}
		glassHostCount += foundHost ? 1u : 0u;
		glassScriptCount += foundScript ? 1u : 0u;
		glassColliderCount += foundCollider ? 1u : 0u;
	}
	std::size_t configuredFractures = 0;
	for (const std::string& fractureGuid : fracturedGlassGuids)
	{
		for (const auto& entity : scene.value("entities", nlohmann::ordered_json::array()))
		{
			if (entity.value("id", std::string{}) != fractureGuid) continue;
			bool disabledRenderer = false;
			bool disabledAnimation = false;
			for (const auto& component : entity.value("components", nlohmann::ordered_json::array()))
			{
				disabledRenderer = disabledRenderer ||
					(component.value("type", std::string{}) == "ModelRenderer" &&
					 !component.value("enabled", true));
				disabledAnimation = disabledAnimation ||
					(component.value("type", std::string{}) == "Animation" &&
					 !component.value("enabled", true));
			}
			configuredFractures += disabledRenderer && disabledAnimation ? 1u : 0u;
			break;
		}
	}
	std::string script;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Scripts/forest_lua_behaviors.lua", script, error))
		return ExpectGAF(false, error.c_str());
	const std::size_t shotReceiverBegin = script.find("M.GlassBreakShotReceiver");
	const std::size_t shotReceiverEnd = script.find("M.DemoHallInteractionController", shotReceiverBegin);
	const std::string shotReceiverScript = shotReceiverBegin != std::string::npos &&
		shotReceiverEnd != std::string::npos
		? script.substr(shotReceiverBegin, shotReceiverEnd - shotReceiverBegin)
		: std::string{};
	return ExpectGAF(!hasInputTrigger && !hasInputGrant && audioOnlyTimeline &&
		glassCount == 10 && glassHostCount == 10 && glassScriptCount == 10 &&
		glassColliderCount == 10 && configuredFractures == 10 &&
		shotReceiverScript.find("Combat.Shot") != std::string::npos &&
		shotReceiverScript.find("action.try_activate") != std::string::npos &&
		shotReceiverScript.find("play_break_presentation") != std::string::npos &&
		shotReceiverScript.find("vans.audio.play_one_shot_at") != std::string::npos &&
		shotReceiverScript.find("self.hitCollider:set_enabled(false)") != std::string::npos &&
		shotReceiverScript.find("interactions.") == std::string::npos &&
		shotReceiverScript.find("runtime.set_mode") == std::string::npos,
		"DemoHall glass shot response is not wired through all window ActionHosts");
}

bool TestGAFDemoHallPlayerAttackContract()
{
	namespace fs = std::filesystem;
	fs::path workspace = fs::current_path();
	for (int depth = 0; depth < 6 && !fs::exists(workspace / "DemoHallProject"); ++depth)
		workspace = workspace.parent_path();
	const fs::path projectRoot = workspace / "DemoHallProject";
	const fs::path sourceAssets = projectRoot / "Assets/GAF/PlayerAttack";
	const fs::path responseAssets = projectRoot / "Assets/GAF/WhisperCombat";
	if (!ExpectGAF(fs::is_directory(sourceAssets),
		"DemoHall player-attack GAF assets are missing") ||
		!ExpectGAF(fs::is_directory(responseAssets),
		"DemoHall Whisper hit-response GAF assets are missing")) return false;

	Vans::VansGAFProjectConfiguration configuration;
	std::string error;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(
		projectRoot, workspace / "ForestEngine/ForestEngine", configuration, error))
		return ExpectGAF(false, error.c_str());

	const fs::path temporaryRoot =
		fs::temp_directory_path() / "ForestGAFDemoHallPlayerAttackContract";
	std::error_code filesystemError;
	fs::remove_all(temporaryRoot, filesystemError);
	struct Cleanup
	{
		fs::path path;
		~Cleanup()
		{
			std::error_code ignored;
			fs::remove_all(path, ignored);
		}
	} cleanup{ temporaryRoot };
	const fs::path assetsRoot = temporaryRoot / "Assets/PlayerAttack";
	fs::create_directories(assetsRoot, filesystemError);
	fs::copy(sourceAssets, assetsRoot,
		fs::copy_options::recursive | fs::copy_options::overwrite_existing, filesystemError);
	if (!ExpectGAF(!filesystemError,
		"DemoHall player-attack assets could not be copied for validation")) return false;
	fs::copy(responseAssets, assetsRoot / "WhisperCombat",
		fs::copy_options::recursive | fs::copy_options::overwrite_existing, filesystemError);
	if (!ExpectGAF(!filesystemError,
		"DemoHall Whisper response assets could not be copied for validation")) return false;
	for (const char* fileName : { "DemoHallTags.vtagtree", "DemoHallTags.vtagtree.meta" })
	{
		fs::copy_file(projectRoot / "Assets/GAF/WindowBreak" / fileName,
			assetsRoot / fileName, fs::copy_options::overwrite_existing, filesystemError);
		if (!ExpectGAF(!filesystemError,
			"DemoHall player-attack TagTree could not be copied for validation")) return false;
	}

	Vans::VansAssetDatabase database(temporaryRoot / "Assets", temporaryRoot / "Library/Artifacts");
	const Vans::VansAssetScanResult scan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	if (!ExpectGAF(scan && database.All().size() == 16,
		"DemoHall attack, response, and TagTree did not scan as sixteen GAF assets")) return false;
	for (const Vans::VansAssetRecord& record : database.All())
	{
		Vans::VansSerializedValue source;
		const fs::path sourcePath = fs::is_regular_file(record.authoringPath)
			? record.authoringPath : record.sourcePath;
		if (!Vans::VansGameplayAssetStorage::LoadSource(sourcePath, source, error))
			return ExpectGAF(false, error.c_str());
		const Vans::VansGameplayCookResult cooked = Vans::VansGameplayAssetStorage::Cook(
			record.type, source, Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &configuration);
		if (!cooked)
		{
			std::cerr << "[GAF] Cook source: " << sourcePath.string()
				<< " error: " << cooked.error << '\n';
			for (const auto& diagnostic : cooked.diagnostics)
				std::cerr << "[GAF] " << diagnostic.code << " " << diagnostic.fieldPath
					<< ": " << diagnostic.message << '\n';
			return ExpectGAF(false,
				"DemoHall player-attack asset failed configured GAF Cook");
		}
	}

	Vans::VansGameplayRuntimeDependencies runtimeDependencies;
	runtimeDependencies.contributors.push_back(
		Vans::VansMakeGameplayPrimitivesGAFContributor());
	runtimeDependencies.contributors.push_back(MakeProjectSchemaContributor(configuration));
	runtimeDependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Combat", { std::make_shared<Vans::VansFakeActionService>(
			Vans::VansCombatActionCapability()) }));
	runtimeDependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Animation", { std::make_shared<Vans::VansFakeActionService>(
			Vans::VansAnimationActionCapability()) }));
	runtimeDependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Navigation", { std::make_shared<Vans::VansFakeActionService>(
			Vans::VansNavigationActionCapability()) }));
	Vans::VansAssetObjectRepository assetObjects;
	if (!BootstrapGameplayMemory(database.All(), assetObjects, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansGameplayRuntime runtime;
	if (!runtime.Initialize(database.All(), assetObjects,
		configuration.settings, runtimeDependencies, error))
		return ExpectGAF(false, error.c_str());
	const auto crowbarAttack = runtime.Assets().ResolveAction(
		"Gameplay.DemoHall.Player.Attack.Crowbar");
	const auto crowbarTakedown = runtime.Assets().ResolveAction(
		"Gameplay.DemoHall.Player.Attack.Takedown.Crowbar.Attacker");
	const auto whisperHitReact = runtime.Assets().ResolveAction(
		"Gameplay.DemoHall.Whisper.HitReact");
	const auto actionSet = runtime.Assets().ResolveActionSet(
		"4534ddf1-e858-468e-a1ab-9e8b98cf6129");
	const auto whisperActionSet = runtime.Assets().ResolveActionSet(
		"269218a3-6809-48f6-b055-97891161c303");
	if (!ExpectGAF(crowbarAttack && crowbarTakedown && whisperHitReact &&
		actionSet && whisperActionSet &&
		crowbarAttack->executionGraph && crowbarTakedown->executionGraph &&
		whisperHitReact->executionGraph &&
		!crowbarAttack->cancellable && !crowbarAttack->interruptible &&
		!crowbarTakedown->cancellable && !crowbarTakedown->interruptible &&
		crowbarAttack->concurrencyGroup == crowbarTakedown->concurrencyGroup,
		"DemoHall attack or hit-response Action links are incomplete")) return false;
	for (const std::string& capability : crowbarAttack->program.capabilities)
	{
		const Vans::VansActionServiceId required =
			Vans::VansMakeStableId<Vans::VansActionServiceIdTag>(capability);
		if (!runtime.Services().Resolve(required))
			std::cerr << "[GAF] Missing Crowbar service id=" << required.value << '\n';
	}
	const auto combatServiceId = Vans::VansMakeStableId<Vans::VansActionServiceIdTag>(
		"Service.Combat");
	if (!runtime.Services().Resolve(combatServiceId))
		std::cerr << "[GAF] Runtime did not register Service.Combat id="
			<< combatServiceId.value << '\n';

	const Vans::VansActionServiceCapability* combatCapability =
		FindTestActionCapability(
			Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Combat"));
	const Vans::VansActionServiceCapability* navigationCapability =
		FindTestActionCapability(
			Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.Navigation"));
	const auto hasCommand = [](const Vans::VansActionServiceCapability* capability,
		const char* stableName)
	{
		return capability && std::any_of(capability->commandSchemas.begin(),
			capability->commandSchemas.end(), [stableName](const auto& command)
			{ return command.stableName == stableName; });
	};
	if (!ExpectGAF(hasCommand(combatCapability, "Combat.BeginMeleeWindow") &&
		hasCommand(navigationCapability, "Navigation.BlockMovement"),
		"Standard GAF services do not expose melee windows and movement blocking")) return false;
	nlohmann::ordered_json attackGraphSource;
	nlohmann::ordered_json responseGraphSource;
	if (!Vans::VansJsonFileStorage::Read(
		sourceAssets / "CrowbarAttack.vactiongraph", attackGraphSource, error) ||
		!Vans::VansJsonFileStorage::Read(
			responseAssets / "WhisperHitReact.vactiongraph", responseGraphSource, error))
		return ExpectGAF(false, error.c_str());
	bool foundConfiguredMeleeWindow = false;
	for (const auto& node : attackGraphSource.value("nodes", nlohmann::ordered_json::array()))
	{
		const auto properties = node.value("properties", nlohmann::ordered_json::object());
		if (node.value("type", std::string{}) != "Core.Graph.Invoke" ||
			properties.value("operation", std::string{}) != "Combat.BeginMeleeWindow") continue;
		const auto inputs = properties.value("inputs", nlohmann::ordered_json::object());
		const auto literal = [&inputs](const char* name) -> nlohmann::ordered_json
		{
			const auto found = inputs.find(name);
			if (found == inputs.end() || !found->is_object() ||
				found->value("source", std::string{}) != "Literal") return {};
			return found->value("value", nlohmann::ordered_json{});
		};
		foundConfiguredMeleeWindow =
			literal("sourceBase") ==
				"928f6ad1-4aac-4b57-a244-8a021f518401" &&
			literal("sourceTip") ==
				"c28c047e-aebd-4668-8ca6-04de3f348402" &&
			literal("targetLayer") == "Enemy" &&
			literal("targetTag") == "Target.Character.Enemy" &&
			literal("responseAction") ==
				"Gameplay.DemoHall.Whisper.HitReact" &&
			std::abs(literal("startSeconds").get<float>() - 0.72f) < 0.001f &&
			std::abs(literal("endSeconds").get<float>() - 1.38f) < 0.001f &&
			std::abs(literal("sweepRadius").get<float>() - 0.18f) < 0.001f &&
			std::abs(literal("range").get<float>() - 2.2f) < 0.001f &&
			std::abs(literal("halfAngleDegrees").get<float>() - 57.5f) < 0.001f &&
			literal("maximumHits") == 4;
	}
	bool foundMovementBlock = false;
	bool foundHitAnimation = false;
	bool foundResponseWait = false;
	for (const auto& node : responseGraphSource.value("nodes", nlohmann::ordered_json::array()))
	{
		const auto properties = node.value("properties", nlohmann::ordered_json::object());
		const std::string command = properties.value("operation", std::string{});
		foundMovementBlock = foundMovementBlock || command == "Navigation.BlockMovement";
		if (command == "Animation.Play")
		{
			const auto inputs = properties.value("inputs", nlohmann::ordered_json::object());
			foundHitAnimation =
				inputs.value("clip", nlohmann::ordered_json::object()).value(
					"value", std::string{}) == "TakingDamage1" &&
				!inputs.value("loop", nlohmann::ordered_json::object()).value("value", true);
		}
		if (node.value("type", std::string{}) == "Action.Graph.Wait")
			foundResponseWait = std::abs(properties.value("seconds", 0.0f) - 1.333333f) < 0.001f;
	}
	if (!ExpectGAF(foundConfiguredMeleeWindow && foundMovementBlock &&
		foundHitAnimation && foundResponseWait,
		"DemoHall GAF assets lost the melee window or Whisper response configuration")) return false;
	if (!ExpectGAF(
		Vans::VansPointInsideMeleeSector(
			glm::vec3(0.8f, 1.0f, 1.2f), 0.35f, glm::vec3(0.0f),
			glm::vec3(0.0f, 0.0f, 1.0f), 2.2f, 55.0f, 1.0f) &&
		!Vans::VansPointInsideMeleeSector(
			glm::vec3(0.0f, 0.0f, -1.5f), 0.2f, glm::vec3(0.0f),
			glm::vec3(0.0f, 0.0f, 1.0f), 2.2f, 55.0f, 1.0f) &&
		Vans::VansContinuousWeaponPathIntersectsSphere(
			glm::vec3(-1.0f, 1.0f, 1.0f), glm::vec3(-1.0f, 1.0f, 2.0f),
			glm::vec3(1.0f, 1.0f, 1.0f), glm::vec3(1.0f, 1.0f, 2.0f),
			glm::vec3(0.0f, 1.0f, 1.5f), 0.15f),
		"Melee sector validation or cross-frame weapon sweep geometry regressed")) return false;

	const Vans::VansEntityHandle player{ 801, 1 };
	Vans::VansGameplayActionHostSetup setup;
	setup.actionSets.push_back("4534ddf1-e858-468e-a1ab-9e8b98cf6129");
	AddHostTagInitializer(setup, "Target.Character.Player");
	const auto host = runtime.CreateHost(player, setup, error);
	if (!host || host->GrantedActions().size() != 2)
		std::cerr << "[GAF] Player host error: " << error << " grants="
			<< (host ? host->GrantedActions().size() : 0) << '\n';
	if (!ExpectGAF(host && host->GrantedActions().size() == 2,
		"DemoHall player ActionHost did not receive both CloseCombat attacks")) return false;

	Vans::VansActionContext context;
	context.SetEntity(Vans::VansActionContextSlots::Owner, player);
	context.SetEntity(Vans::VansActionContextSlots::Instigator, player);
	context.SetEntity(Vans::VansActionContextSlots::Source, player);
	context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, player);
	const Vans::VansActionResult first = host->ActivateAction(crowbarAttack->id, context);
	const Vans::VansActionResult blocked = host->ActivateAction(crowbarTakedown->id, context);
	if (!ExpectGAF(first && !blocked && host->ActiveActions().size() == 1,
		"DemoHall player attacks did not reject re-entry while an attack was active")) return false;
	runtime.TickEarly(2.6);
	const Vans::VansActionResult second = host->ActivateAction(crowbarTakedown->id, context);
	if (!ExpectGAF(second && host->ActiveActions().size() == 1,
		"Crowbar Takedown did not activate after Crowbar Attack completed")) return false;
	runtime.TickEarly(3.8);
	if (!ExpectGAF(host->ActiveActions().empty(),
		"DemoHall player attack Action Graphs did not complete at authored clip durations")) return false;

	const Vans::VansEntityHandle whisper{ 802, 1 };
	Vans::VansGameplayActionHostSetup whisperSetup;
	whisperSetup.actionSets.push_back("269218a3-6809-48f6-b055-97891161c303");
	AddHostTagInitializer(whisperSetup, "Target.Character.Enemy");
	const auto whisperHost = runtime.CreateHost(whisper, whisperSetup, error);
	Vans::VansActionContext responseContext;
	responseContext.SetEntity(Vans::VansActionContextSlots::Owner, whisper);
	responseContext.SetEntity(Vans::VansActionContextSlots::Instigator, player);
	responseContext.SetEntity(Vans::VansActionContextSlots::Source, player);
	responseContext.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, player);
	const Vans::VansActionResult responseResult = whisperHost
		? whisperHost->ActivateAction(whisperHitReact->id, responseContext)
		: Vans::VansActionResult{};
	if (!ExpectGAF(whisperHost && responseResult && whisperHost->ActiveActions().size() == 1,
		"Whisper hit response could not activate through its own GAF ActionHost")) return false;
	runtime.TickEarly(1.4);
	if (!ExpectGAF(whisperHost->ActiveActions().empty(),
		"Whisper hit response did not release its GAF resources after the configured animation"))
		return false;

	const std::vector<std::pair<fs::path, float>> clips = {
		{ projectRoot / "Assets/Animations/Combat/CloseCombat/A_Crowbar_Attack_Unreal_Take.vclip", 2.533333f },
		{ projectRoot / "Assets/Animations/Combat/CloseCombat/A_TD_Crowbar_Attacker_01_Unreal_Take.vclip", 3.766667f }
	};
	VansGraphics::Skeleton attackClipSkeleton;
	for (const auto& [path, duration] : clips)
	{
		VansGraphics::VansAnimationClip clip;
		VansGraphics::Skeleton skeleton;
		if (!VansGraphics::VansAnimationClipIO::Load(path.string(), clip, skeleton))
			return ExpectGAF(false, "DemoHall attack .vclip could not be loaded");
		auto root = skeleton.boneNameToIndex.find("root");
		if (!ExpectGAF(clip.rootMotion.enabled && clip.rootMotion.boneName == "root" &&
			clip.rootMotion.extractTranslation && clip.rootMotion.extractRotation &&
			root != skeleton.boneNameToIndex.end() &&
			root->second >= 0 && root->second < static_cast<int>(clip.boneKeyframes.size()) &&
			clip.boneKeyframes[root->second].size() > 1 &&
			std::abs(clip.duration - duration) < 0.001f,
			"DemoHall attack .vclip lost its UEFN root-motion contract")) return false;
		const auto& keys = clip.boneKeyframes[root->second];
		float maxTravel = 0.0f;
		for (const auto& key : keys)
		{
			const auto delta = key.position - keys.front().position;
			maxTravel = std::max(maxTravel,
				std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z));
		}
		if (!ExpectGAF(maxTravel > 1.0f,
			"DemoHall attack root-motion track contains no meaningful translation")) return false;

		float maxNonRootTranslation = 0.0f;
		float maxNonRootRotation = 0.0f;
		for (std::size_t boneIndex = 0; boneIndex < clip.boneKeyframes.size(); ++boneIndex)
		{
			if (static_cast<int>(boneIndex) == root->second || clip.boneKeyframes[boneIndex].size() < 2)
				continue;
			const auto& firstKey = clip.boneKeyframes[boneIndex].front();
			for (const auto& key : clip.boneKeyframes[boneIndex])
			{
				const glm::vec3 translationDelta = key.position - firstKey.position;
				maxNonRootTranslation = std::max(maxNonRootTranslation, glm::length(translationDelta));
				maxNonRootRotation = std::max(maxNonRootRotation,
					1.0f - std::abs(glm::dot(key.rotation, firstKey.rotation)));
			}
		}
		if (!ExpectGAF(maxNonRootTranslation > 0.01f || maxNonRootRotation > 0.0001f,
			"DemoHall attack .vclip contains root motion but no animated body pose")) return false;
		if (attackClipSkeleton.bones.empty())
			attackClipSkeleton = skeleton;
	}

	nlohmann::ordered_json animator;
	if (!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator", animator, error))
		return ExpectGAF(false, error.c_str());
	bool foundAttackSet = false;
	bool foundSurvivalAttackSet = false;
	bool survivalAttackSetBindingsValid = false;
	const auto graphSets = animator.value("graphSets", nlohmann::ordered_json::array());
	for (const auto& graphSet : graphSets)
	{
		const std::string graphSetId = graphSet.value("id", std::string{});
		foundAttackSet = foundAttackSet || graphSetId == "graph-set-attack";
		if (graphSetId == "graph-set-default")
		{
			const auto bindings = graphSet.value("bindings", nlohmann::ordered_json::array());
			const auto findBinding = [&bindings](const char* layerId)
				-> nlohmann::ordered_json
			{
				for (const auto& binding : bindings)
					if (binding.value("layerId", std::string{}) == layerId)
						return binding;
				return {};
			};
			const auto base = findBinding("layer-base");
			const auto survivalUpper = findBinding("layer-survival-attack-upper");
			const auto pistolUpper = findBinding("layer-pistol-upper");
			foundSurvivalAttackSet = std::none_of(
				graphSets.begin(), graphSets.end(),
				[](const auto& set) { return set.value("id", std::string{}) == "graph-set-survival-attack"; });
			survivalAttackSetBindingsValid = bindings.size() == 3 &&
				base.value("graphId", std::string{}) == "graph-base" &&
				base.value("enabled", false) &&
				survivalUpper.value("graphId", std::string{}) == "graph-survival-attack" &&
				survivalUpper.value("enabled", false) &&
				pistolUpper.value("graphId", std::string{}) == "graph-pistol-upper" &&
				pistolUpper.value("enabled", false);
		}
	}
	bool attackGraphIsNonMotionMatching = false;
	bool attackStatesUseRootMotion = false;
	bool survivalAttackGraphIsUpperBodyOnly = false;
	bool survivalAttackStatesDisableRootMotion = false;
	int closeCombatClipRefs = 0;
	for (const auto& clipRef : animator.value("clips", nlohmann::ordered_json::array()))
	{
		if (clipRef.value("name", std::string{}).rfind("Attack_", 0) != 0) continue;
		const std::string pathHint = clipRef.value("asset", nlohmann::ordered_json::object())
			.value("pathHint", std::string{});
		if (pathHint.rfind("Assets/Animations/Combat/CloseCombat/", 0) == 0)
			++closeCombatClipRefs;
	}
	for (const auto& graph : animator.value("graphs", nlohmann::ordered_json::array()))
	{
		if (graph.value("id", std::string{}) != "graph-attack") continue;
		attackGraphIsNonMotionMatching = true;
		int rootMotionStates = 0;
		for (const auto& node : graph["graph"].value("nodes", nlohmann::ordered_json::array()))
		{
			attackGraphIsNonMotionMatching = attackGraphIsNonMotionMatching &&
				node.value("type", std::string{}) != "MotionMatching";
			for (const auto& state : node.value("properties", nlohmann::ordered_json::object())
				.value("states", nlohmann::ordered_json::array()))
				if (state.value("rootMotion", false)) ++rootMotionStates;
		}
		attackStatesUseRootMotion = rootMotionStates == 2;
	}
	for (const auto& graph : animator.value("graphs", nlohmann::ordered_json::array()))
	{
		if (graph.value("id", std::string{}) != "graph-survival-attack") continue;
		bool hasStateMachine = false;
		bool hasFullBodySlot = false;
		int rootMotionStates = 0;
		for (const auto& node : graph.value("graph", nlohmann::ordered_json::object())
			.value("nodes", nlohmann::ordered_json::array()))
		{
			const std::string nodeType = node.value("type", std::string{});
			hasStateMachine = hasStateMachine || nodeType == "StateMachine";
			hasFullBodySlot = hasFullBodySlot ||
				(nodeType == "Slot" && node.value("properties", nlohmann::ordered_json::object())
					.value("slotId", std::string{}) == "slot-window-break-full-body");
			for (const auto& state : node.value("properties", nlohmann::ordered_json::object())
				.value("states", nlohmann::ordered_json::array()))
				if (state.value("rootMotion", false)) ++rootMotionStates;
		}
		survivalAttackGraphIsUpperBodyOnly = hasStateMachine && !hasFullBodySlot;
		survivalAttackStatesDisableRootMotion = rootMotionStates == 0;
	}
	bool survivalAttackLayerIsUpperBodyOnly = false;
	for (const auto& layer : animator.value("layers", nlohmann::ordered_json::array()))
	{
		if (layer.value("id", std::string{}) != "layer-survival-attack-upper") continue;
		const auto outputs = layer.value("outputs", nlohmann::ordered_json::object());
		const auto weight = layer.value("weight", nlohmann::ordered_json::object());
		const auto mask = layer.value("mask", nlohmann::ordered_json::object());
		survivalAttackLayerIsUpperBodyOnly =
			layer.value("kind", std::string{}) == "overlay" &&
			mask.value("pathHint", std::string{}) ==
				"Assets/Animations/Combat/CloseCombat/Survival_Attack_UpperBody.vbonemask" &&
			weight.value("source", std::string{}) == "parameter" &&
			weight.value("parameter", std::string{}) == "SurvivalAttackWeight" &&
			outputs.value("rootMotion", std::string{}) == "ignore" &&
			layer.value("activation", nlohmann::ordered_json::object())
				.value("restartOnRise", false) &&
			layer.value("dynamicAdditive", nlohmann::ordered_json::object())
				.value("enabled", false) &&
			layer.value("inertialization", nlohmann::ordered_json::object())
				.value("halfLife", 0.0f) > 0.0f;
	}
	nlohmann::ordered_json survivalMask;
	if (!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/Animations/Combat/CloseCombat/Survival_Attack_UpperBody.vbonemask",
		survivalMask, error)) return ExpectGAF(false, error.c_str());
	const auto explicitMaskWeights = survivalMask.value(
		"explicitWeights", nlohmann::ordered_json::object());
	survivalAttackLayerIsUpperBodyOnly = survivalAttackLayerIsUpperBodyOnly &&
		explicitMaskWeights.value("root", 1.0f) == 0.0f &&
		explicitMaskWeights.value("pelvis", 1.0f) == 0.0f &&
		explicitMaskWeights.value("neck_01", 0.0f) > 0.0f &&
		explicitMaskWeights.value("head", 0.0f) > 0.0f;

	VansGraphics::Skeleton sceneSkeleton;
	if (!LoadContractSkeletonFromModel(
		projectRoot / "Assets/Models/SKM_UEFN_Mannequin.fbx", sceneSkeleton, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(sceneSkeleton.bones.size() == attackClipSkeleton.bones.size(),
		"DemoHall UEFN model and attack clips use different skeleton sizes")) return false;

	VansGraphics::AnimatorAssetData animatorAsset;
	if (!VansGraphics::VansAnimatorIO::Load(
		(projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator").string(), animatorAsset))
		return ExpectGAF(false, "DemoHall UEFN Animator definition could not be loaded");
	animatorAsset.defaultGraphSetId = "graph-set-attack";
	animatorAsset.graphSets.erase(std::remove_if(
		animatorAsset.graphSets.begin(), animatorAsset.graphSets.end(),
		[](const VansGraphics::VansAnimationGraphSetDefinition& graphSet)
		{
			return graphSet.id != "graph-set-attack";
		}), animatorAsset.graphSets.end());
	animatorAsset.graphs.erase(std::remove_if(
		animatorAsset.graphs.begin(), animatorAsset.graphs.end(),
		[](const VansGraphics::AnimatorGraphAsset& graph)
		{
			return graph.id != "graph-attack" && graph.id != "graph-target-post-process";
		}), animatorAsset.graphs.end());
	animatorAsset.graphSetTransitionRules.clear();
	animatorAsset.clipRefs.erase(std::remove_if(
		animatorAsset.clipRefs.begin(), animatorAsset.clipRefs.end(),
		[](const VansGraphics::AnimatorClipRef& ref)
		{
			return ref.name.rfind("Attack_", 0) != 0;
		}), animatorAsset.clipRefs.end());

	VansGraphics::VansAnimatorRuntimeCompileOptions compileOptions;
	// 此契约只验证 CloseCombat Graph 与 Root Motion；目标后处理图属于另一条
	// 已有专用契约，不能让它的世界查询等待阻塞攻击配置验收。
	compileOptions.enableTargetPostProcess = false;
	compileOptions.enableRootMotion = true;
	compileOptions.queryProfileResolver = [](
		const std::string&, std::uint32_t& collisionMask, std::string&)
	{
		collisionMask = 0xFFFFFFFFu;
		return true;
	};
	compileOptions.rigResolver = [&projectRoot](
		const std::string&, std::string& resolveError)
	{
		return LoadRigForContract(
			projectRoot / "Assets/AnimationRigs/UEFN.vanimrig", resolveError);
	};
		auto attackController = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
		animatorAsset,
		sceneSkeleton,
		[&projectRoot](const VansGraphics::AnimatorClipRef& ref,
			std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			std::string& resolveError)
		{
			return LoadAnimationClipAssetForContract(
				projectRoot / ref.pathHint, clip, resolveError);
		},
		ProjectMaskResolverForContract(projectRoot),
		compileOptions,
		error);
	if (!ExpectGAF(attackController != nullptr, error.c_str())) return false;
	attackController->SetInt("AttackVariant", 0);
	attackController->Play();
	attackController->Update(0.0f, sceneSkeleton);
	const std::vector<glm::mat4> attackPoseStart = attackController->GetCachedGlobalTransforms();
	attackController->Update(0.4f, sceneSkeleton);
	const std::vector<glm::mat4>& attackPoseAdvanced = attackController->GetCachedGlobalTransforms();
	float maxRuntimePoseDelta = 0.0f;
	for (std::size_t boneIndex = 0;
		boneIndex < std::min(attackPoseStart.size(), attackPoseAdvanced.size()); ++boneIndex)
	{
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				maxRuntimePoseDelta = std::max(maxRuntimePoseDelta,
					std::abs(attackPoseAdvanced[boneIndex][column][row]
						- attackPoseStart[boneIndex][column][row]));
	}
	if (!ExpectGAF(attackController->GetCurrentStateName() == "Crowbar Attack" &&
		attackController->GetCurrentPlayTime() > 0.35f && maxRuntimePoseDelta > 0.001f,
		"The non-Motion-Matching DemoHall attack Graph did not advance its runtime pose"))
		return false;

	nlohmann::ordered_json scene;
	if (!Vans::VansJsonFileStorage::Read(projectRoot / "Scenes/DemoHall.json", scene, error))
		return ExpectGAF(false, error.c_str());
	bool foundMannequinHost = false;
	bool foundMannequinController = false;
	bool foundSurvivalHost = false;
	bool foundSurvivalController = false;
	bool survivalControllerUsesUpperBodyAttack = false;
	bool foundAxeHitBase = false;
	bool foundAxeHitTip = false;
	bool foundWhisperHurtBody = false;
	bool foundWhisperResponseHost = false;
	const auto hasLocalPosition = [](const nlohmann::ordered_json& entity,
		const glm::vec3& expected)
	{
		for (const auto& component : entity.value(
			"components", nlohmann::ordered_json::array()))
		{
			if (component.value("type", std::string{}) != "Transform") continue;
			const auto position = component.value("data", nlohmann::ordered_json::object())
				.value("position", nlohmann::ordered_json::array());
			return position.size() == 3 &&
				std::abs(position[0].get<float>() - expected.x) < 0.001f &&
				std::abs(position[1].get<float>() - expected.y) < 0.001f &&
				std::abs(position[2].get<float>() - expected.z) < 0.001f;
		}
		return false;
	};
	const auto& sceneEntities = scene.at("entities");
	for (const auto& entity : sceneEntities)
	{
		const std::string entityId = entity.value("id", std::string{});
		const auto& parent = entity.at("parent");
		const bool isAxeChild = parent.is_object() &&
			parent.value("kind", std::string{}) == "entity" &&
			parent.value("entityGuid", std::string{}) ==
				"d12e84ac-99d2-4a35-8e13-33a6c9032f27";
		foundAxeHitBase = foundAxeHitBase ||
			(entityId == "928f6ad1-4aac-4b57-a244-8a021f518401" && isAxeChild &&
			hasLocalPosition(entity, glm::vec3(-14.58f, 72.0f, 21.46f)));
		foundAxeHitTip = foundAxeHitTip ||
			(entityId == "c28c047e-aebd-4668-8ca6-04de3f348402" && isAxeChild &&
				hasLocalPosition(entity, glm::vec3(-14.58f, 154.45f, 19.98f)));
		if (parent.is_object() && parent.value("kind", std::string{}) == "bone" &&
			parent.value("entityGuid", std::string{}) == "d21cfc31-dba5-44cb-a271-f0f2c20cded1")
			for (const auto& component : entity.at("components"))
				if (component.value("type", std::string{}) == "Physics")
				{
					const auto& data = component.at("data");
					foundWhisperHurtBody = foundWhisperHurtBody ||
						(data.value("hitRegion", std::string{}) == "Chest" &&
						data.value("bodyType", std::string{}) == "kinematic" &&
						data.value("layer", std::string{}) == "Enemy" && data.value("isTrigger", false));
				}
		if (entityId == "d21cfc31-dba5-44cb-a271-f0f2c20cded1")
		{
			for (const auto& component : entity.at("components"))
			{
				const auto& data = component.at("data");
				if (component.value("type", std::string{}) == "ActionHost")
				{
					const auto sets = data.value("actionSets", nlohmann::ordered_json::array());
					const auto initializers = data.value(
						"initializers", nlohmann::ordered_json::array());
					foundWhisperResponseHost = !sets.empty() && !initializers.empty() &&
						sets.front().value("guid", std::string{}) ==
							"269218a3-6809-48f6-b055-97891161c303" &&
						initializers.front().value("type", std::string{}) ==
							"Gameplay.Tags.Initialize" &&
						initializers.front().value("inputs", nlohmann::ordered_json::object())
							.value("tag", std::string{}) == "Target.Character.Enemy";
				}
			}
		}
		const bool isMannequin = entityId == "4186c86d-7c0a-4556-8077-d1f80ebc1da5";
		const bool isSurvival = entityId == "38dbe7af-653a-4aeb-bfa7-1ca72e2b972c";
		if (!isMannequin && !isSurvival)
			continue;
		for (const auto& component : entity.at("components"))
		{
			const auto& data = component.at("data");
			if (component.value("type", std::string{}) == "ActionHost")
			{
				const auto sets = data.value("actionSets", nlohmann::ordered_json::array());
				const bool configured = !sets.empty() &&
					sets.front().value("guid", std::string{}) ==
						"4534ddf1-e858-468e-a1ab-9e8b98cf6129";
				if (isMannequin) foundMannequinHost = configured;
				if (isSurvival) foundSurvivalHost = configured;
			}
			if (component.value("type", std::string{}) == "Script" &&
				data.value("entry", std::string{}) == "PlayerAttackController")
			{
				const auto fields = data.value("fields", nlohmann::ordered_json::object());
				const auto attackWeapon = fields.value(
					"attackWeapon", nlohmann::ordered_json::object());
				const bool weaponConfigured = !isSurvival ||
					(attackWeapon.value("domain", std::string{}) == "SceneEntity" &&
					attackWeapon.value("entityGuid", std::string{}) ==
						"d12e84ac-99d2-4a35-8e13-33a6c9032f27" &&
					fields.value("weaponAnimationComponentGuid", std::string{}) ==
						"87f6e3d4-c8fe-458d-82f2-3e56f20b93e5" &&
					fields.value("weaponHandSocketGuid", std::string{}) ==
						"7a33b99b-0664-4b5b-bc86-a5a85ddf03b7" &&
					fields.value("weaponBackSocketGuid", std::string{}) ==
						"0cf5406a-6809-4b8a-9d82-062643893f56");
				const bool configured =
					fields.value("actionHostOwnerGuid", std::string{}) == entityId &&
					fields.value("crowbarAttackActionId", std::string{}) ==
						"Gameplay.DemoHall.Player.Attack.Crowbar" &&
					fields.value("crowbarTakedownAttackerActionId", std::string{}) ==
						"Gameplay.DemoHall.Player.Attack.Takedown.Crowbar.Attacker" &&
					fields.value("attackGraphSetId", std::string{}) ==
						"graph-set-attack" &&
					(!isSurvival ||
						(fields.value("attackLayerId", std::string{}) ==
							"layer-survival-attack-upper" &&
						 fields.value("attackWeightParameter", std::string{}) ==
							"SurvivalAttackWeight")) &&
					fields.value("locomotionGraphSetId", std::string{}) == "graph-set-default" &&
					weaponConfigured;
				if (isMannequin) foundMannequinController = configured;
				if (isSurvival)
				{
					foundSurvivalController = configured;
					survivalControllerUsesUpperBodyAttack =
						fields.value("upperBodyAttack", false);
				}
			}
		}
	}
	nlohmann::ordered_json whisperAnimator;
	if (!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/Characters/Whisper/Animation/Whisper.vanimator",
		whisperAnimator, error)) return ExpectGAF(false, error.c_str());
	bool foundWhisperHitAnimation = false;
	for (const auto& graph : whisperAnimator.value("graphs", nlohmann::ordered_json::array()))
		for (const auto& node : graph.value("graph", nlohmann::ordered_json::object())
			.value("nodes", nlohmann::ordered_json::array()))
			for (const auto& state : node.value("properties", nlohmann::ordered_json::object())
				.value("states", nlohmann::ordered_json::array()))
				foundWhisperHitAnimation = foundWhisperHitAnimation ||
					(state.value("name", std::string{}) == "TakingDamage1" &&
					!state.value("loop", true));
	std::string script;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Scripts/forest_lua_behaviors.lua", script, error))
		return ExpectGAF(false, error.c_str());
	const std::size_t attackScriptBegin = script.find("M.PlayerAttackController");
	// 按下一个模块声明限定近战脚本，新增其他控制器不会污染近战契约检查。
	const std::size_t attackScriptEnd = script.find("\nM.", attackScriptBegin);
	const std::string attackScript = attackScriptBegin != std::string::npos
		? script.substr(attackScriptBegin, attackScriptEnd - attackScriptBegin) : std::string{};
	return ExpectGAF(foundAttackSet && foundSurvivalAttackSet &&
		survivalAttackSetBindingsValid && attackGraphIsNonMotionMatching &&
		survivalAttackGraphIsUpperBodyOnly && survivalAttackStatesDisableRootMotion &&
		survivalAttackLayerIsUpperBodyOnly && closeCombatClipRefs == 2 &&
		attackStatesUseRootMotion && foundMannequinHost && foundMannequinController &&
		foundSurvivalHost && foundSurvivalController && survivalControllerUsesUpperBodyAttack &&
		foundAxeHitBase && foundAxeHitTip &&
		foundWhisperHurtBody && foundWhisperResponseHost && foundWhisperHitAnimation &&
		attackScript.find("is_key_pressed(\"J\")") != std::string::npos &&
		attackScript.find("self.characterName ~= (character_state.activeName") != std::string::npos &&
		attackScript.find("DemoHall player attack input: KEY_J") != std::string::npos &&
		attackScript.find("DemoHall player attack Graph Set settled") != std::string::npos &&
		attackScript.find("vans.action") != std::string::npos &&
		attackScript.find("try_activate") != std::string::npos &&
		attackScript.find("switch_graph_set") != std::string::npos &&
		attackScript.find("upperBodyAttack") != std::string::npos &&
		attackScript.find("character_state.upperBodyAttackActive") != std::string::npos &&
		attackScript.find("anim:set_root_motion_enabled(not self.upperBodyAttack)") !=
			std::string::npos &&
		attackScript.find("attackLayerId") != std::string::npos &&
		attackScript.find("attackWeightParameter") != std::string::npos &&
		attackScript.find("anim:restart_layer(self.attackLayerId)") != std::string::npos &&
		attackScript.find("anim:set_root_motion_enabled(true)") == std::string::npos &&
		attackScript.find("bind_to_socket_profile") != std::string::npos &&
		attackScript.find("self:restore_attack_weapon()") != std::string::npos &&
		attackScript.find("weapon:bind_to_socket_profile(") != std::string::npos &&
		attackScript.find("self.weaponAnimationComponentGuid, socketGuid") != std::string::npos &&
		attackScript.find("configured_string") != std::string::npos &&
		attackScript.find("request_cancel") == std::string::npos,
		"DemoHall player attack is not wired through GAF into the full-body Graph Set and Survival upper-body layer");
}

bool TestDemoHallHurtBodiesContract()
{
	using namespace VansGraphics;
	using namespace VansEngine;
	namespace fs = std::filesystem;
	// 长胶囊端部、斜向胶囊、退化武器路径以及靠近但未接触的反例。
	const glm::vec3 p(-1, 0.75f, -0.2f), q(-1, 0.75f, 0.2f);
	if (!ExpectGAF(Vans::VansContinuousWeaponPathIntersectsCapsule(p, q,
		-p + glm::vec3(0, 1.5f, 0), -q + glm::vec3(0, 1.5f, 0),
		glm::vec3(0, -0.8f, 0), glm::vec3(0, 0.8f, 0), 0.05f) &&
		!Vans::VansContinuousWeaponPathIntersectsSphere(p, q,
		glm::vec3(1, 0.75f, -0.2f), glm::vec3(1, 0.75f, 0.2f), glm::vec3(0), 0.05f) &&
		!Vans::VansContinuousWeaponPathIntersectsCapsule(glm::vec3(-1, 1.1f, 0), glm::vec3(1, 1.1f, 0),
		glm::vec3(-1, 1.1f, 0), glm::vec3(1, 1.1f, 0), glm::vec3(0, -0.8f, 0), glm::vec3(0, 0.8f, 0), 0.1f),
		"Capsule narrow phase ignored the segment or produced a near-miss hit")) return false;
	fs::path workspace = fs::current_path();
	for (int depth = 0; depth < 6 && !fs::exists(workspace / "DemoHallProject"); ++depth) workspace = workspace.parent_path();
	const auto project = workspace / "DemoHallProject";
	nlohmann::ordered_json scene;
	std::string error;
	if (!Vans::VansJsonFileStorage::Read(project / "Scenes/DemoHall.json", scene, error)) return ExpectGAF(false, error.c_str());
	VansCollisionLayerConfig layers;
	if (!ExpectGAF(VansCollisionLayerStorage::Load((project / "ProjectSettings/PhysicsLayers.json").string(),layers,error)
		== VansCollisionLayerLoadStatus::Loaded,error.c_str())) return false;
	VansCollisionLayerManager::Get().ApplyConfig(layers);
	auto& physics = VansPhysicsSystem::GetInstance();
	if (!ExpectGAF(physics.Initialize(), "Hurt body PhysX initialization failed")) return false;
	struct PhysicsCleanup { VansPhysicsSystem& physics; ~PhysicsCleanup() { physics.Shutdown(); } } physicsCleanup{physics};
	std::size_t checked = 0;
	for (bool survival : { false, true })
	{
		const std::string ownerName = survival ? "SurvivalCharacter" : "Whisper";
		const auto& owner = *std::find_if(scene["entities"].begin(), scene["entities"].end(),
			[&](const auto& e) { return e.value("name", std::string{}) == ownerName; });
		Skeleton skeleton;
		if (!LoadContractSkeletonFromModel(project / (survival
			? "Assets/Characters/Survival/Models/survival_character.fbx" : "Assets/Characters/Whisper/Models/SK_Whisper.glb"), skeleton, error))
			return ExpectGAF(false, error.c_str());
		auto controller = std::make_unique<VansAnimationController>();
		VansAnimationController* controllerView = controller.get();
		VansAnimationNode animation("Hurt body anchor contract");
		animation.SetSkeleton(skeleton);
		if (!ExpectGAF(animation.SetController(std::move(controller)), "Hurt body controller binding failed")) return false;
		VansSkeletonAnchorRegistry anchors;
		const auto instance = anchors.RegisterInstance(animation);
		Vans::VansTransformGraph graph(&anchors);
		std::vector<uint32_t> transforms;
		std::vector<std::unique_ptr<VansPhysicsNode>> nodes;
		struct Cleanup
		{
			std::vector<uint32_t>& transforms;
			std::vector<std::unique_ptr<VansPhysicsNode>>& nodes;
			~Cleanup() { nodes.clear(); for (auto id : transforms) Vans::VansTransformStore::Release(id); }
		} cleanup{ transforms, nodes };
		const auto allocate = [&]() { const auto id = Vans::VansTransformStore::Allocate(); transforms.push_back(id); return id; };
		const auto ownerId = allocate();
		Vans::VansTransform ownerTransform = Vans::VansTransformStore::Read(ownerId);
		ownerTransform.m_Position = glm::vec3(0);
		ownerTransform.m_Rotation = survival ? glm::vec3(-90, 35, 0) : glm::vec3(0, -25, 0);
		ownerTransform.m_Scale = glm::vec3(survival ? .01f : 1.f);
		Vans::VansTransformStore::Write(ownerId, ownerTransform);
		std::vector<glm::mat4> pose(skeleton.bones.size());
		const auto poseAt = [&](bool articulated)
		{
			for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
			{
				const auto& bone = skeleton.bones[i];
				glm::mat4 local = bone.localTransform;
				if (articulated && (bone.name == "lowerarm_l" || bone.name == "calf_r" || bone.name == "head"))
					local *= glm::rotate(glm::mat4(1), glm::radians(65.0f), glm::vec3(0, 0, 1));
				pose[i] = bone.parentIndex < 0 ? local : pose[bone.parentIndex] * local;
			}
			return controllerView->SubmitExternalModelPose(pose, skeleton, 0.016f, VansExternalPoseEvaluationMode::DirectFinalPose);
		};
		if (!ExpectGAF(poseAt(false), "Bind pose publication failed")) return false;
		std::unordered_set<std::string> regions;
		std::string animationGuid;
		for (const auto& c : owner["components"])
		{
			if (c.value("type", std::string{}) == "Animation") animationGuid = c["id"].get<std::string>();
			if (c.value("type", std::string{}) == "Physics")
				return ExpectGAF(false, "Character still has the obsolete root hurt capsule");
		}
		for (const auto& entity : scene["entities"])
		{
			const auto& parent = entity["parent"];
			if (!parent.is_object() || parent.value("entityGuid", std::string{}) != owner["id"].get<std::string>()) continue;
			const auto components = Vans::VansScenePhysicsComponentReader::ReadAuthoringComponents(Vans::DecodeSerializedValueJson(entity));
			if (!components.physics || !components.physics->hitRegion) continue;
			const auto& c = *components.physics;
			const auto boneGuid = parent.value("anchorGuid", std::string{});
			if (!ExpectGAF(parent.value("kind", std::string{}) == "bone" &&
				parent.value("animationComponentGuid", std::string{}) == animationGuid &&
				skeleton.boneGuidToIndex.count(boneGuid) && regions.insert(*c.hitRegion).second &&
				c.isTrigger.value_or(false) && c.bodyType.value_or("") == "kinematic" &&
				c.colliderType.value_or("") == "capsule" && c.layer.value_or("") == (survival ? "Player" : "Enemy"),
				"Hurt body region, bone binding, trigger or layer configuration is invalid")) return false;
			Vans::VansLocalTransform local;
			for (const auto& transform : entity["components"])
				if (transform.value("type", std::string{}) == "Transform")
				{
					const auto& d = transform["data"];
					local.position = glm::vec3(d["position"][0], d["position"][1], d["position"][2]);
					local.rotation = glm::quat(d["rotation"][3], d["rotation"][0], d["rotation"][1], d["rotation"][2]);
				}
			const auto id = allocate();
			if (!ExpectGAF(graph.SetAnchorWithLocalTransform(id, ownerId,
				anchors.MakeAnchorHandle(instance, Vans::VansTransformAnchorKind::Bone, boneGuid), local) && graph.Resolve(),
				"Runtime skeleton anchor did not resolve a configured hurt body")) return false;
			PhysicsNodeProperties properties;
			properties.enabled = true;
			properties.bodyType = PhysicsBodyType::Kinematic;
			properties.colliderType = PhysicsColliderType::Capsule;
			properties.isTrigger = true;
			properties.hitRegion = *c.hitRegion;
			properties.layerName = *c.layer;
			properties.capsuleRadius = c.capsuleRadius.value_or(0);
			properties.capsuleHalfHeight = c.capsuleHalfHeight.value_or(0);
			auto node = std::make_unique<VansPhysicsNode>();
			node->SetName(entity["name"].get<std::string>());
			node->Initialize(properties, id);
			nodes.push_back(std::move(node));
		}
		if (!ExpectGAF(regions.size() == 17, "Both DemoHall characters require 17 distinct hurt regions")) return false;
		std::vector<glm::vec3> initialCenters;
		for (const auto& node : nodes) initialCenters.push_back(Vans::VansTransformStore::Read(node->GetTransformID()).m_Position);
		float maximumMotion = 0;
		for (bool articulated : { false, true })
		{
			if (!ExpectGAF(poseAt(articulated) && graph.Resolve(), "Animated hurt body pose did not resolve")) return false;
			for (std::size_t i = 0; i < nodes.size(); ++i)
			{
				auto& node = *nodes[i];
				node.SyncActorFromTransform();
				const auto& t = Vans::VansTransformStore::Read(node.GetTransformID());
				const glm::quat rotation(glm::radians(t.m_Rotation));
				const auto axis = rotation * glm::vec3(1,0,0);
				const auto direction = rotation * glm::vec3(0,1,0);
				const float radius = node.GetProperties().capsuleRadius * t.m_Scale.x;
				const float halfHeight = node.GetProperties().capsuleHalfHeight * t.m_Scale.y;
				if (!ExpectGAF(radius > .02f && radius < .3f && halfHeight < .5f,
					"Hurt body world units or dimensions are incorrect")) return false;
				const auto origin = t.m_Position + direction * radius * 4.f;
				VansEngine::VansPhysicsRaycastRequest query;
				query.origin = origin;
				query.direction = -direction;
				query.distance = radius * 8.f;
				query.filter.accept = [&node](const VansEngine::VansPhysicsQueryCandidate& candidate)
				{
					return candidate.actorIdentity == node.GetActorIdentity();
				};
				VansEngine::VansPhysicsQueryHit result;
				const bool hit = VansEngine::VansPhysicsQuery::RaycastClosest(query, result);
				if (!ExpectGAF(hit && result.actorIdentity == node.GetActorIdentity() &&
					std::abs(result.distance - radius*3.f) < .005f,
					"PhysX ray did not hit the current bone-bound capsule at its expected surface")) return false;
				if (!ExpectGAF(Vans::VansContinuousWeaponPathIntersectsCapsule(origin, origin,
					t.m_Position - direction * radius * 4.f, t.m_Position - direction * radius * 4.f,
					t.m_Position - axis * halfHeight, t.m_Position + axis * halfHeight, radius),
					"Melee query missed a body hit by PhysX")) return false;
				maximumMotion = std::max(maximumMotion, glm::length(t.m_Position - initialCenters[i]));
				++checked;
			}
		}
		if (!ExpectGAF(maximumMotion > .05f, "Articulated bones did not move their hurt bodies")) return false;
		std::cout << "[HurtBodies] " << ownerName << " regions=" << regions.size()
			<< " posedMotion=" << maximumMotion << " rayAndMelee=34\n";
	}
	std::cout << "[HurtBodies] PASS regions=34 posedShapeChecks=" << checked << '\n';
	return true;
}

static bool TestRadialEventRuntime(const Vans::VansGameplayAssetLibrary& assets)
{
    using namespace Vans;using V=VansSerializedValue;
    VansRuntimeWorld world;
    struct Runtime final : IVansGameplayServiceRuntime {
        VansEntityHandle target;std::vector<VansActionEvent> events;
        bool HasHost(VansEntityHandle owner) const override { return owner==target; }
        bool IsActionActive(VansEntityHandle,VansActionHandle) const override { return true; }
        bool HasTag(VansEntityHandle,VansGameplayTagId) const override { return false; }
        bool EnqueueActionEvent(VansEntityHandle,VansActionHandle,VansActionEvent,std::string&) override { return true; }
        bool PublishGameplayEvent(VansEntityHandle,VansActionEvent event) override { events.push_back(std::move(event));return true; }
        bool ReadAttribute(VansEntityHandle owner,VansAttributeId,double& value) const override { value=100;return HasHost(owner); }
        bool ApplyBaseAttribute(VansEntityHandle,VansAttributeId,VansAttributeBaseOperation,double,double&) override { return false; }
        VansActionResult ActivateAction(VansEntityHandle,VansActionId,VansActionContext,VansTargetData) override { return {}; }
        bool ForgetCompletedWorldResource(VansActionServiceId,VansGenerationHandle) override { return false; }
    } runtime;
    std::vector<std::uint32_t> transforms;
    std::vector<std::unique_ptr<VansEngine::VansPhysicsNode>> bodies;
    struct Cleanup {
        VansRuntimeWorld& world;decltype(bodies)& bodies;decltype(transforms)& transforms;
        ~Cleanup() { world.Clear();bodies.clear();for(auto id:transforms)VansTransformStore::Release(id); }
    } cleanup{world,bodies,transforms};
    const auto addTransform=[&](VansEntityHandle entity,glm::vec3 position,const std::string& key) {
        auto id=VansTransformStore::Allocate();transforms.push_back(id);
        auto t=VansTransformStore::Read(id);t.m_Position=position;t.m_Scale=glm::vec3(1);VansTransformStore::Write(id,t);
        world.AddComponent(entity,VansRuntimeComponentType_Transform,VansRuntimeTransformComponent{id},key);return id;
    };
    const auto source=world.CreateEntity({"radial-source","Radial Source"});addTransform(source,{0,10,0},"radial-source-transform");
    runtime.target=world.CreateEntity({"radial-target","Radial Target"});addTransform(runtime.target,{4,0,0},"radial-target-transform");
    unsigned eyeQueries=0;
    VansCombatSceneBackend backend;
    backend.viewPoint=[&](VansEntityHandle owner,const std::string& name,glm::vec3& point) {
        ++eyeQueries;point={4,10,0};return owner==runtime.target && name=="test-eye";
    };
    std::string error;auto combat=VansCombatActionService::Create(world,runtime,assets,error,backend);
    if(!ExpectGAF(bool(combat),"Radial fixture Combat service failed"))return false;
    VansActionCommand command;command.stableName="Combat.EmitRadialEvent";
    command.context.SetEntity(VansActionContextSlots::Source,source);
    command.payload=V::Object({{"origin",V::Object({{"x",V::Float(0)},{"y",V::Float(10)},{"z",V::Float(0)}})},
        {"event",V::String("Combat.FlashReceived")},{"blockingLayers",V::Array({V::String("Default")})},
        {"radius",V::Float(20)},{"duration",V::Float(5)},{"eyeHeight",V::Float(0)},{"eyeBone",V::String("test-eye")}});
    const auto probes=V::Array({V::Object({{"left",V::Float(0)},{"up",V::Float(1.27)},{"weight",V::Float(.167)}}),
        V::Object({{"left",V::Float(-1.905)},{"up",V::Float(.254)},{"weight",V::Float(.167)}}),
        V::Object({{"left",V::Float(1.905)},{"up",V::Float(.254)},{"weight",V::Float(.167)}})});
    SetSerializedObjectField(command.payload,"visibilityProbes",probes);
    for(int count=0;count<=3;++count) {
        const glm::vec3 extent=count==0 ? glm::vec3(.02f,10,10) : count==1 ? glm::vec3(.02f,.2f,10)
            : count==2 ? glm::vec3(.02f,10,.4f) : glm::vec3(.02f,.05f,.05f);
        auto wall=world.CreateEntity({"radial-wall-"+std::to_string(count),"Radial Wall"});
        const auto id=addTransform(wall,{2,10,0},"radial-wall-transform-"+std::to_string(count));
        auto body=std::make_unique<VansEngine::VansPhysicsNode>();VansEngine::PhysicsNodeProperties props;
        props.enabled=true;props.bodyType=VansEngine::PhysicsBodyType::Static;props.layerName="Default";props.boxExtents=extent;
        body->Initialize(props,id);bodies.push_back(std::move(body));runtime.events.clear();
        if(!ExpectGAF(bool(combat->Execute(command)),"Radial event command rejected"))return false;
        if(!ExpectGAF(runtime.events.size()==(count ? 1 : 0),"Radial event blocked/partial routing failed"))return false;
        if(count) {
            const auto& event=runtime.events.front();
            const auto* visibility=FindObjectField(event.payload,"visibility");const auto* duration=FindObjectField(event.payload,"duration");
            if(!ExpectGAF(visibility && duration && std::abs(ReadSerializedNumber(*visibility,-1)-.167*count)<1.e-6 &&
                std::abs(ReadSerializedNumber(*duration,-1)-4*.167*count)<1.e-5,
                "Radial partial visibility must attenuate distance duration exactly once"))return false;
        }
        bodies.back()->SetEnabled(false);
    }
    runtime.events.clear();SetSerializedObjectField(command.payload,"visibilityProbes",V::Array({}));
    if(!ExpectGAF(bool(combat->Execute(command)) && runtime.events.size()==1 &&
        !FindObjectField(runtime.events.front().payload,"visibility"),"Default radial event payload must retain previous schema"))return false;
    SetSerializedObjectField(command.payload,"visibilityProbes",V::Array({V::Object({{"left",V::Float(0)},{"up",V::Float(0)},{"weight",V::Float(2)}})}));
    if(!ExpectGAF(!combat->Execute(command) && eyeQueries==5,"Invalid probes must reject before target queries"))return false;
    std::cout<<"[GAF Radial] PASS PhysX partialScores=0,.167,.334,.501 viewpoint=1 defaultPayload=1 invalidProbe=1\n";
    return true;
}

static bool TestSurfaceDamageRuntime(const Vans::VansGameplayAssetLibrary& assets)
{
    if(!TestRadialEventRuntime(assets))return false;
    using namespace Vans;
    using V=VansSerializedValue;
    VansRuntimeWorld world;
    struct Runtime final : IVansGameplayServiceRuntime {
        std::unordered_map<std::uint32_t,double> health,armor;
        unsigned received=0,deaths=0,fieldStopped=0;
        std::string fieldStopReason;
        std::function<void()> callback;
        bool HasHost(VansEntityHandle owner) const override { return health.find(owner.index)!=health.end(); }
        bool IsActionActive(VansEntityHandle,VansActionHandle) const override { return true; }
        bool HasTag(VansEntityHandle,VansGameplayTagId) const override { return false; }
        bool EnqueueActionEvent(VansEntityHandle,VansActionHandle,VansActionEvent event,std::string&) override {
            if (event.stableName=="VFX.SurfaceFieldStopped") {
                ++fieldStopped; fieldStopReason=ReadSerializedStringField(event.payload,"reason");
            } return true;
        }
        bool PublishGameplayEvent(VansEntityHandle,VansActionEvent event) override {
            if (event.stableName=="Combat.DamageReceived") ++received;
            if (event.stableName=="Combat.Died") ++deaths;
            if (callback) { auto invoke=std::move(callback); invoke(); }
            return true;
        }
        bool ReadAttribute(VansEntityHandle owner,VansAttributeId attribute,double& value) const override {
            if (attribute==VansMakeStableId<VansAttributeIdTag>("Armor")) {
                auto found=armor.find(owner.index); value=found==armor.end() ? 0 : found->second; return HasHost(owner);
            }
            auto found=health.find(owner.index); if (found==health.end()) return false;
            value=found->second; return true;
        }
        bool ApplyBaseAttribute(VansEntityHandle owner,VansAttributeId attribute,VansAttributeBaseOperation operation,double amount,double& value) override {
            if (!HasHost(owner) || operation!=VansAttributeBaseOperation::Add) return false;
            auto& base=attribute==VansMakeStableId<VansAttributeIdTag>("Armor") ? armor[owner.index] : health[owner.index];
            value=base=std::max(0.,base+amount); return true;
        }
        VansActionResult ActivateAction(VansEntityHandle,VansActionId,VansActionContext,VansTargetData) override { return {}; }
        bool ForgetCompletedWorldResource(VansActionServiceId,VansGenerationHandle) override { return false; }
    } runtime;
    std::vector<std::uint32_t> transforms;
    std::vector<std::unique_ptr<VansEngine::VansPhysicsNode>> bodies;
    struct Cleanup {
        VansRuntimeWorld& world; decltype(bodies)& bodies; decltype(transforms)& transforms;
        ~Cleanup() { world.Clear(); bodies.clear(); for (auto id : transforms) VansTransformStore::Release(id); }
    } cleanup{world,bodies,transforms};
    const auto addTransform=[&](VansEntityHandle entity,glm::vec3 position,const std::string& id) {
        const auto tid=VansTransformStore::Allocate(); transforms.push_back(tid);
        auto pose=VansTransformStore::Read(tid); pose.m_Position=position; pose.m_Scale=glm::vec3(1); VansTransformStore::Write(tid,pose);
        world.AddComponent(entity,VansRuntimeComponentType_Transform,VansRuntimeTransformComponent{tid},id); return tid;
    };
    const auto addBody=[&](VansEntityHandle entity,glm::vec3 position,const std::string& id,bool wall=false,glm::vec3 extent=glm::vec3(0)) {
        const auto tid=addTransform(entity,position,id+"-transform");
        auto body=std::make_unique<VansEngine::VansPhysicsNode>();
        VansEngine::PhysicsNodeProperties props; props.enabled=true;
        props.bodyType=wall ? VansEngine::PhysicsBodyType::Static : VansEngine::PhysicsBodyType::Kinematic;
        props.isTrigger=!wall; props.layerName="Default"; props.boxExtents=wall ? glm::vec3(.03f,1,.4f) : glm::vec3(.15f);
        if (glm::length(extent)>0) props.boxExtents=extent;
        body->Initialize(props,tid); world.AddComponent(entity,VansRuntimeComponentType_Physics,VansRuntimePhysicsComponent{body.get()},id);
        bodies.push_back(std::move(body));
    };
    const auto source=world.CreateEntity({"surface-source","Surface Source"}); runtime.health[source.index]=0;
    const auto target=world.CreateEntity({"surface-victim","Surface Victim"}); runtime.health[target.index]=100;
    const auto targetTransform=addTransform(target,{0,10,0},"surface-victim-transform");
    for (int i=0;i<19;++i) {
        auto id="surface-part-"+std::to_string(i); auto child=world.CreateEntity({id,id,target}); addBody(child,{0,10+.03f*i,0},id);
    }
    const auto elevated=world.CreateEntity({"surface-elevated","Elevated Victim"}); runtime.health[elevated.index]=100;
    addBody(elevated,{0,12.3f,0},"surface-elevated-body");
    const auto outside=world.CreateEntity({"surface-outside","Outside Victim"}); runtime.health[outside.index]=100;
    addBody(outside,{4,10,0},"surface-outside-body");
    const auto covered=world.CreateEntity({"surface-covered","Covered Victim"}); runtime.health[covered.index]=100;
    addBody(covered,{.7f,10,0},"surface-covered-body");
    addBody(world.CreateEntity({"surface-wall","Surface Wall"}),{.5f,10,0},"surface-wall-body",true);
    auto fields=std::make_shared<VansSurfaceFieldRegistry>();
    VansSurfaceFieldSnapshot field; field.owner=source; field.origin={0,10,0}; field.radius=3; field.duration=5.5; field.active=true;
    field.cellCount=2; field.cells[0]={{0,10,0},{0,1,0},0}; field.cells[1]={{.2f,10,0},{0,1,0},0};
    const VansGenerationHandle reference{0,1}; fields->Publish(reference,field);
    VansCombatSceneBackend backend; backend.surfaceFields=fields;
    std::string error;
    auto combat=VansCombatActionService::Create(world,runtime,assets,error,backend);
    VansActionCommand command; command.stableName="Combat.SurfaceDamageField";
    command.context.SetEntity(VansActionContextSlots::Owner,source);
    command.payload=V::Object({{"field",V::Object({{"index",V::Int(0)},{"generation",V::Int(1)}})},
        {"blockingLayers",V::Array({V::String("Default")})},{"healthAttribute",V::String("Health")},
        {"damageType",V::String("Burn")},{"period",V::Float(.2)},{"damagePerTick",V::Float(8)},
        {"rampSeconds",V::Float(2)},{"cellRadius",V::Float(.8)},
        {"characterHeightOffset",V::Float(.762)},{"broadphaseHalfHeight",V::Float(.8128)}});
    const auto started=combat->Execute(command);
    if (!ExpectGAF(bool(started) && !combat->Execute(command),"Surface damage field create or duplicate rejection failed")) return false;
    for (int i=1;i<=10;++i) { field.age=i*.2; fields->Publish(reference,field); combat->Tick(.2); }
    if (!ExpectGAF(std::abs(runtime.health[target.index]-56)<1.e-4 && runtime.received==10
        && runtime.health[elevated.index]==100 && runtime.health[outside.index]==100 && runtime.health[covered.index]==100,
        "Surface damage cadence, nineteen-part/cell deduplication, ramp, height, range or wall rejection failed")) return false;
    auto pose=VansTransformStore::Read(targetTransform); pose.m_Position.x=3; VansTransformStore::Write(targetTransform,pose);
    for (int i=0;i<19;++i) bodies[i]->SetEnabled(false);
    field.age=2.2; fields->Publish(reference,field); combat->Tick(.2);
    if (!ExpectGAF(std::abs(runtime.health[target.index]-56)<1.e-4 && runtime.received==10,"Leaving the visible cells did not stop burn damage")) return false;
    pose.m_Position.x=0; VansTransformStore::Write(targetTransform,pose);
    for (int i=0;i<19;++i) bodies[i]->SetEnabled(true);
    for (int i=12;i<=19;++i) { field.age=i*.2; fields->Publish(reference,field); combat->Tick(.2); }
    if (!ExpectGAF(runtime.health[target.index]==0 && runtime.deaths==1 && runtime.received==17,"Burn lethality or dead-target suppression failed")) return false;
    field.active=false; fields->Publish(reference,field); combat->Tick(.2);
    if (!ExpectGAF(combat->Release(started.resource,error) && !combat->Execute(command),"Inactive field cleanup or start rejection failed")) return false;
    fields->Remove(reference); field.active=true; field.age=0; fields->Publish({0,2},field);
    if (!ExpectGAF(!combat->Execute(command),"Surface field generation reuse accepted a stale reference")) return false;
    command.payload.objectFields[0].second=V::Object({{"index",V::Int(0)},{"generation",V::Int(2)}});
    auto second=combat->Execute(command); runtime.health[target.index]=100;
    runtime.callback=[&] { std::string releaseError; if (!combat->Release(second.resource,releaseError)) throw std::runtime_error(releaseError); };
    field.age=.2; fields->Publish({0,2},field); combat->Tick(.2);
    if (!ExpectGAF(bool(second) && runtime.health[target.index]<100,"Receiver resource release invalidated the active damage iteration")) return false;
    field.age=0; fields->Publish({0,2},field); runtime.health[target.index]=100; runtime.armor[target.index]=100;
    for (const auto& entry : V::Object({{"armorAttribute",V::String("Armor")},{"armorRatio",V::Float(.5)},
        {"armorScale",V::Float(.5)},{"armorMultiplier",V::Float(20)},{"minimumArmorConsumption",V::Float(1)},
        {"integralArmor",V::Bool(true)}}).objectFields) command.payload.objectFields.push_back(entry);
    const auto protectedField=combat->Execute(command);
    field.age=.2; fields->Publish({0,2},field); combat->Tick(.2);
    if (!ExpectGAF(protectedField && std::abs(runtime.health[target.index]-99.6)<1.e-4 && runtime.armor[target.index]==96,
        "Burn protection or twenty-fold integer armor consumption failed")) return false;
    runtime.armor[target.index]=1; field.age=.4; fields->Publish({0,2},field); combat->Tick(.2);
    if (!ExpectGAF(std::abs(runtime.health[target.index]-99.6)<1.e-4 && runtime.armor[target.index]==0,
        "Burn armor exhaustion branch or nonnegative health damage failed")) return false;
    field.age=.6; fields->Publish({0,2},field); combat->Tick(.2);
    if (!ExpectGAF(std::abs(runtime.health[target.index]-97.2)<1.e-4 && combat->Release(protectedField.resource,error),
        "Burn damage did not resume after armor depletion")) return false;
    bodies.back()->SetEnabled(false);
    addBody(world.CreateEntity({"surface-floor","Surface Floor"}),{0,9.8f,0},"surface-floor-body",true,{4,.1f,4});
    unsigned instance=0,drains=0,feedback=0,secondCloudInstance=0;
    std::vector<VansVFXSpawnRequest> extinguishRequests;
    float extinction=.03f; bool allCells=false,splitClouds=false;
    VansVFXSceneBackend effects;
    effects.surfaceFields=std::make_shared<VansSurfaceFieldRegistry>();
    effects.spawn=[&](const auto&,std::string&) { return VansGenerationHandle{++instance,1}; };
    effects.stop=[&](auto,auto) { ++drains; return true; };
    effects.destroy=[](auto) { return true; }; effects.finished=[](auto) { return false; };
    effects.setEmissionPoints=[](auto,const auto&) { return true; };
    effects.pulse=[&](const auto& request,std::string&) {
        if (!request.worldPosition) return false;
        extinguishRequests.push_back(request); ++feedback; return true;
    };
    effects.sampleExtinction=[&](auto cloudInstance,const auto& positions,auto& values) {
        values.resize(positions.size());
        for (std::size_t i=0;i<values.size();++i) values[i]=(splitClouds
            ? i/5==(cloudInstance.index==secondCloudInstance ? 1u : 0u)
            : allCells || i<5) ? extinction : 0;
        return true;
    };
    auto registry=effects.surfaceFields;
    VansVFXActionService vfx(runtime,std::move(effects));
    VansActionCommand create; create.stableName="VFX.SurfaceField"; create.context.SetEntity(VansActionContextSlots::Owner,source);
    const auto vector=[](glm::vec3 p) { return V::Object({{"x",V::Float(p.x)},{"y",V::Float(p.y)},{"z",V::Float(p.z)}}); };
    create.payload=V::Object({{"effect",V::String("a32d8f68-cd19-59e0-8edd-93983add9025")},{"position",vector({0,10,0})},
        {"surfaceLayers",V::Array({V::String("Default")})},{"radius",V::Float(2)},{"spacing",V::Float(1)},
        {"duration",V::Float(5.5)},{"spreadDuration",V::Float(3)},{"spawnInterval",V::Float(.1)},{"maxSurfaces",V::Int(3)}});
    auto supported=vfx.Execute(create);
    vfx.Tick(.31);
    VansSurfaceFieldSnapshot supportedSnapshot;
    if (!ExpectGAF(supported && registry->Read(supported.resource,supportedSnapshot) && supportedSnapshot.cellCount==3,
        "Supported VFX cells were not published to the shared gameplay snapshot")) return false;
    if (!ExpectGAF(std::abs(supportedSnapshot.cells[1].bornTime-.1f)<1.e-5f
        && std::abs(supportedSnapshot.cells[2].bornTime-.2f)<1.e-5f,
        "Long-frame surface spreading did not preserve the scheduled cell birth clocks")) return false;
    VansActionCommand smoke; smoke.stableName="VFX.ExtinguishingVolume"; smoke.context=create.context;
    smoke.payload=V::Object({{"effect",V::String("90be03fb-4c7e-5d5a-af19-b559c345cf36")},{"position",vector(supportedSnapshot.cells[0].position)},
        {"extinguishEffect",V::String("36dc83be-9195-5727-95df-2cfe4cc1c36a")},{"extinctionThreshold",V::Float(.03)},
        {"zeroDistanceDirection",vector({0,-1,0})},
        {"minimumCells",V::Int(3)},{"fullExtinguishFraction",V::Float(1./3)},{"samplePeriod",V::Float(.1)},
        {"sampleOffsets",V::Array({vector({0,.508f,0}),vector({.508f,.508f,0}),vector({-.508f,.508f,0}),
            vector({0,.508f,.508f}),vector({0,.508f,-.508f})})}});
    const auto cloud=vfx.Execute(smoke); vfx.Tick(.11);
    registry->Read(supported.resource,supportedSnapshot);
    if (!ExpectGAF(cloud && supportedSnapshot.cells[0].active && drains==0,"Extinction threshold must use strict greater-than")) return false;
    extinction=.031f; vfx.Tick(.11); registry->Read(supported.resource,supportedSnapshot);
    if (!ExpectGAF(!supportedSnapshot.cells[0].active && supportedSnapshot.active && drains==0 && feedback==1
        && glm::length(*extinguishRequests.back().worldPosition-supportedSnapshot.cells[0].position)<1.e-5f
        && extinguishRequests.back().worldDirection && *extinguishRequests.back().worldDirection==glm::vec3(0,-1,0),
        "Exactly one-third should extinguish the touched cell without stopping the whole inferno")) return false;
    if (!ExpectGAF(vfx.Release(supported.resource,error) && !registry->Read(supported.resource,supportedSnapshot),"VFX field release retained a stale gameplay snapshot")) return false;
    extinction=0; supported=vfx.Execute(create); for (int i=0;i<4;++i) vfx.Tick(.11);
    allCells=true; extinction=.031f; vfx.Tick(.11); registry->Read(supported.resource,supportedSnapshot);
    if (!ExpectGAF(!supportedSnapshot.active && drains==1 && feedback==4
        && runtime.fieldStopped==1 && runtime.fieldStopReason=="Extinguished"
        && vfx.Release(supported.resource,error) && vfx.Release(cloud.resource,error),
        "Smoke did not stop the covered inferno, notify its action once or release resources")) return false;
    for (std::size_t i=0;i<supportedSnapshot.cellCount;++i)
        if (!ExpectGAF(glm::length(*extinguishRequests[i+1].worldPosition-supportedSnapshot.cells[i].position)<1.e-5f
            && extinguishRequests[i+1].worldDirection,"Covered cells lost their individual root position or direction")) return false;
    supported=vfx.Execute(create); for (int i=0;i<4;++i) vfx.Tick(.11);
    splitClouds=true; allCells=false;
    *FindObjectField(smoke.payload,"position")=vector({-2,10,0});
    const auto firstCloud=vfx.Execute(smoke);
    secondCloudInstance=instance+1;
    *FindObjectField(smoke.payload,"position")=vector({2,10,0});
    const auto secondCloud=vfx.Execute(smoke);
    vfx.Tick(.11); registry->Read(supported.resource,supportedSnapshot);
    if (!ExpectGAF(firstCloud && secondCloud && !supportedSnapshot.active && drains==2 && feedback==7 && runtime.fieldStopped==2
        && vfx.Release(supported.resource,error) && vfx.Release(firstCloud.resource,error) && vfx.Release(secondCloud.resource,error),
        "Two smoke volumes must aggregate disjoint coverage against the initial inferno cell count")) return false;
    if (!ExpectGAF(extinguishRequests[4].emissionGroup==supported.resource
        && extinguishRequests[4].emissionGroup!=extinguishRequests[0].emissionGroup
        && extinguishRequests[4].worldDirection && extinguishRequests[5].worldDirection
        && glm::length(*extinguishRequests[4].worldDirection-glm::normalize(supportedSnapshot.cells[0].position-glm::vec3(-2,10,0)))<1.e-5f
        && glm::length(*extinguishRequests[5].worldDirection-glm::normalize(supportedSnapshot.cells[1].position-glm::vec3(2,10,0)))<1.e-5f
        && !extinguishRequests[6].worldDirection
        && glm::length(*extinguishRequests[6].worldPosition-supportedSnapshot.cells[2].position)<1.e-5f,
        "Local roots must use their covering smoke origin; remaining full-clear roots must keep identity orientation")) return false;
    *FindObjectField(create.payload,"maxSurfaces")=V::Int(2);
    extinction=0; splitClouds=false; supported=vfx.Execute(create); for (int i=0;i<4;++i) vfx.Tick(.11);
    const auto smallCloud=vfx.Execute(smoke); allCells=true; extinction=.031f;
    vfx.Tick(.11); registry->Read(supported.resource,supportedSnapshot);
    if (!ExpectGAF(smallCloud && !supportedSnapshot.active && feedback==9 && drains==3
        && runtime.fieldStopped==3 && runtime.fieldStopReason=="Empty"
        && vfx.Release(supported.resource,error) && vfx.Release(smallCloud.resource,error),
        "A locally emptied field below minimumCells must not report the full-extinguish sound branch")) return false;
    auto connected=create;
    *FindObjectField(connected.payload,"maxSurfaces")=V::Int(16);
    *FindObjectField(connected.payload,"radius")=V::Float(2.794);
    *FindObjectField(connected.payload,"spacing")=V::Float(1.0668);
    *FindObjectField(connected.payload,"spawnInterval")=V::Float(.02);
    for (const auto& entry : V::Object({{"connectedPropagation",V::Bool(true)},{"spreadSpeed",V::Float(10)},
        {"childIntervalMultiplier",V::Float(.1)},{"maxChildInterval",V::Float(.5)},{"maxDepth",V::Int(4)}}).objectFields)
        connected.payload.objectFields.push_back(entry);
    const auto growth=vfx.Execute(connected);
    for (int i=0;i<100;++i) vfx.Tick(.01);
    VansSurfaceFieldSnapshot grown;
    if (!ExpectGAF(growth && registry->Read(growth.resource,grown) && grown.active && grown.cellCount>=8 && grown.cellCount<=16,
        "Connected propagation did not fill supported ground within its capacity")) return false;
    float extent=0;
    for (std::size_t i=0;i<grown.cellCount;++i) {
        extent=std::max(extent,glm::distance(grown.cells[i].position,grown.origin));
        if (!ExpectGAF(glm::distance(grown.cells[i].position,grown.origin)<=2.795f && grown.cells[i].bornTime<1,
            "Connected propagation exceeded its ignition radius or delayed its birth clock")) return false;
        for (std::size_t j=0;j<i;++j)
            if (!ExpectGAF(glm::distance(grown.cells[i].position,grown.cells[j].position)>=1.065f,
                "Connected propagation packed cells below the requested minimum spacing")) return false;
    }
    if (!ExpectGAF(extent>2.5f,"Connected growth still rounded its extent down to a complete ring")) return false;
    vfx.Tick(4.4);registry->Read(growth.resource,grown);
    if (!ExpectGAF(grown.active,"Late child cells shortened the whole-field lifetime")) return false;
    vfx.Tick(.101);registry->Read(growth.resource,grown);
    if (!ExpectGAF(!grown.active && runtime.fieldStopReason=="Completed" && vfx.Release(growth.resource,error),
        "Connected growth extended lifetime from its final child or failed to notify expiry")) return false;
    std::cout << "[ConnectedSurface] cells=" << grown.cellCount << " extent=" << extent << " lifetime=5.5 spacing=1.0668 queryBudget=64\n";
    std::cout << "[SurfaceDamage] realPhysics=1 parts=19 cadence=.2 ramp=2 wall=1 elevation=1 exit=1 lethal=1 stale=1 callbackRelease=1 armor=1\n";
    std::cout << "[SmokeExtinguish] publishedCells=3 densityThresholdStrict=1 exactOneThirdPartial=1 full=1 combinedVolumes=1 perCellRoots=1 localDirections=1 coincidentDirection=1 fullIdentity=1 fieldGroups=1 smallFieldNoFullSound=1 notifiedOnce=1 staleCleanup=1\n";
    return true;
}

static bool TestDemoHallCombatHitRuntime(bool hitscan, bool damageTest = false)
{
	namespace fs = std::filesystem;
	const auto workspace = VansTests::FixtureWorkspace("DemoHall2Project");
	if (!ExpectGAF(!workspace.empty(), "Missing DemoHall2Project combat fixtures")) return false;
	const fs::path projectRoot = workspace / "DemoHall2Project";
	const fs::path temporaryRoot =
		fs::temp_directory_path() / (hitscan ? "ForestGAFDemoHallPistolHitRuntimeContract" : "ForestGAFDemoHallMeleeHitRuntimeContract");
	std::error_code filesystemError;
	fs::remove_all(temporaryRoot, filesystemError);
	struct TemporaryCleanup
	{
		fs::path path;
		~TemporaryCleanup()
		{
			std::error_code ignored;
			fs::remove_all(path, ignored);
		}
	} temporaryCleanup{ temporaryRoot };

	const fs::path assetsRoot = temporaryRoot / "Assets/PlayerAttack";
	fs::create_directories(assetsRoot, filesystemError);
	if (damageTest)
	{
		for (const auto& source : {workspace / "DustV3Project/Assets/CS2/FirstPerson/AK47/GAF/AK47.vdamage",
			workspace / "DustV3Project/Assets/CS2/Characters/T_Phoenix_A/GAF/Character.vattributeset"})
		{
			for (const auto& file : {source, fs::path(source.string() + ".meta")})
				if (!fs::copy_file(file, assetsRoot / file.filename(), fs::copy_options::overwrite_existing, filesystemError))
					return ExpectGAF(false, ("Cannot copy damage fixture: " + file.string() + " " + filesystemError.message()).c_str());
		}
	}
	fs::copy(projectRoot / "Assets/GAF/PlayerAttack", assetsRoot,
		fs::copy_options::recursive | fs::copy_options::overwrite_existing,
		filesystemError);
	if (!ExpectGAF(!filesystemError,
		"DemoHall player-attack assets could not be copied for the runtime hit test"))
		return false;
	fs::copy(projectRoot / "Assets/GAF/WhisperCombat", assetsRoot / "WhisperCombat",
		fs::copy_options::recursive | fs::copy_options::overwrite_existing,
		filesystemError);
	if (!ExpectGAF(!filesystemError,
		"DemoHall Whisper response assets could not be copied for the runtime hit test"))
		return false;
	for (const char* fileName : { "DemoHallTags.vtagtree", "DemoHallTags.vtagtree.meta" })
	{
		fs::copy_file(projectRoot / "Assets/GAF/WindowBreak" / fileName,
			assetsRoot / fileName, fs::copy_options::overwrite_existing, filesystemError);
		if (!ExpectGAF(!filesystemError,
			"DemoHall TagTree could not be copied for the runtime hit test")) return false;
	}

	if (hitscan)
	{
		fs::copy(projectRoot / "Assets/GAF/PlayerPistol", assetsRoot / "PlayerPistol",
			fs::copy_options::recursive | fs::copy_options::overwrite_existing, filesystemError);
		if (!ExpectGAF(!filesystemError, "Pistol assets could not be copied for the hit test")) return false;
		for (const char* file : { "usp_03_spatial.wav", "usp_03_spatial.wav.meta" })
			fs::copy_file(projectRoot / "Assets/Audio/Weapons" / file, assetsRoot / file);
	}

	Vans::VansGAFProjectConfiguration configuration;
	std::string error;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(
		projectRoot, workspace / "ForestEngine/ForestEngine", configuration, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansAssetDatabase database(
		temporaryRoot / "Assets", temporaryRoot / "Library/Artifacts");
	const Vans::VansAssetScanResult scan =
		database.Scan(Vans::VansAssetOperationPolicy::Authoring());
	if (!ExpectGAF(scan && database.All().size() == (hitscan ? 28 : 16) + (damageTest ? 2 : 0),
		"DemoHall melee runtime fixture did not scan as sixteen GAF assets")) return false;

	VansGraphics::VansAnimationClip referenceClip;
	VansGraphics::Skeleton whisperSkeleton;
	if (!VansGraphics::VansAnimationClipIO::Load(
		(projectRoot / "Assets/Characters/Whisper/Animations/"
			"Anim_Whisper_Taking_Damage1_Unreal_Take.vclip").string(),
		referenceClip, whisperSkeleton))
		return ExpectGAF(false, "Whisper hit clip could not provide the runtime skeleton");
	VansGraphics::AnimatorAssetData whisperAnimatorAsset;
	if (!VansGraphics::VansAnimatorIO::Load(
		(projectRoot / "Assets/Characters/Whisper/Animation/Whisper.vanimator").string(),
		whisperAnimatorAsset))
		return ExpectGAF(false, "Whisper Animator could not be loaded for the runtime hit test");
	VansGraphics::VansAnimatorRuntimeCompileOptions compileOptions;
	compileOptions.enableTargetPostProcess = false;
	compileOptions.enableRootMotion = false;
	compileOptions.rigResolver = [&projectRoot](
		const std::string&, std::string& resolveError)
	{
		return LoadRigForContract(projectRoot /
			"Assets/Characters/Whisper/Animation/Whisper.vanimrig", resolveError);
	};
	auto whisperController = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
		whisperAnimatorAsset, whisperSkeleton,
		[&projectRoot](const VansGraphics::AnimatorClipRef& ref,
			std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			std::string& resolveError)
		{
			return LoadAnimationClipAssetForContract(
				projectRoot / ref.pathHint, clip, resolveError);
		},
		[](const VansGraphics::VansAnimationLayerDefinition&,
			std::shared_ptr<const VansGraphics::VansBoneMaskAsset>&,
			std::string& resolveError)
		{
			resolveError = "Whisper base layer unexpectedly requested a Bone Mask";
			return false;
		}, compileOptions, error);
	if (!ExpectGAF(whisperController != nullptr, error.c_str())) return false;
	whisperController->Play();
	whisperController->Update(0.0f, whisperSkeleton);
	const std::string stateBeforeHit = whisperController->GetCurrentStateName();

	Vans::VansRuntimeWorld world;
	const Vans::VansEntityHandle attacker = world.CreateEntity({
		"demohall-melee-attacker", "Survival Runtime Attacker" });
	const Vans::VansEntityHandle hitBase = world.CreateEntity({
		(hitscan ? "e132c11e-1ed8-4c25-b8c7-7ffcf8c23901" : "928f6ad1-4aac-4b57-a244-8a021f518401"), "Weapon Hit Base", attacker });
	const Vans::VansEntityHandle hitTip = world.CreateEntity({
		(hitscan ? "e132c11e-1ed8-4c25-b8c7-7ffcf8c23902" : "c28c047e-aebd-4668-8ca6-04de3f348402"), "Weapon Hit Tip", attacker });
	const Vans::VansEntityHandle whisper = world.CreateEntity({
		"demohall-melee-whisper", "Whisper Runtime Target" });
	if (!ExpectGAF(attacker.IsValid() && hitBase.IsValid() && hitTip.IsValid() &&
		whisper.IsValid(), "DemoHall melee runtime entities could not be created")) return false;

	std::vector<std::uint32_t> transformIds;
	const auto addTransform = [&](Vans::VansEntityHandle owner, const char* guid,
		const glm::vec3& position)
	{
		const std::uint32_t id = Vans::VansTransformStore::Allocate();
		transformIds.push_back(id);
		Vans::VansTransform transform =
			Vans::VansTransformStore::Read(id);
		transform.m_Position = position;
		transform.m_Rotation = glm::vec3(0.0f);
		transform.m_Scale = glm::vec3(1.0f);
		Vans::VansTransformStore::Write(id, transform);
		return world.AddComponent(owner, Vans::VansRuntimeComponentType_Transform,
			Vans::VansRuntimeTransformComponent{ id }, guid).IsValid() ? id : UINT32_MAX;
	};
	const auto setTransformPosition = [](std::uint32_t id, const glm::vec3& position)
	{
		Vans::VansTransform transform = Vans::VansTransformStore::Read(id);
		transform.m_Position = position;
		Vans::VansTransformStore::Write(id, transform);
	};
	const auto setTransformPositionX = [](std::uint32_t id, float x)
	{
		Vans::VansTransform transform = Vans::VansTransformStore::Read(id);
		transform.m_Position.x = x;
		Vans::VansTransformStore::Write(id, transform);
	};
	const std::uint32_t attackerTransform = addTransform(
		attacker, "demohall-melee-attacker-transform", glm::vec3(0.0f));
	const std::uint32_t baseTransform = addTransform(
		hitBase, "demohall-melee-base-transform", glm::vec3(-1.0f, 1.05f, -0.6f));
	const std::uint32_t tipTransform = addTransform(
		hitTip, "demohall-melee-tip-transform", glm::vec3(-1.0f, 1.05f, -1.6f));
	const std::uint32_t whisperTransform = addTransform(
		whisper, "demohall-melee-whisper-transform", glm::vec3(0.0f, 0.0f, -1.1f));
	if (!ExpectGAF(attackerTransform != UINT32_MAX && baseTransform != UINT32_MAX &&
		tipTransform != UINT32_MAX && whisperTransform != UINT32_MAX,
		"DemoHall melee runtime transforms could not be created"))
	{
		for (std::uint32_t id : transformIds) Vans::VansTransformStore::Release(id);
		return false;
	}
	// 生产场景的 Survival 根节点带有 X=-90° 与 0.01 缩放作为模型导入
	// 修正。打击前向只能读取 locomotion yaw，不能经过完整模型矩阵。
	Vans::VansTransform attackerWorld =
		Vans::VansTransformStore::Read(attackerTransform);
	attackerWorld.m_Rotation = glm::vec3(-90.0f, 180.0f, 0.0f);
	attackerWorld.m_Scale = glm::vec3(0.01f);
	Vans::VansTransformStore::Write(attackerTransform, attackerWorld);

	VansEngine::VansPhysicsSystem& physicsSystem =
		VansEngine::VansPhysicsSystem::GetInstance();
	if (!ExpectGAF(physicsSystem.Initialize(),
		"PhysX could not initialize for the production hurt-body runtime test"))
	{
		physicsSystem.Shutdown();
		for (std::uint32_t id : transformIds) Vans::VansTransformStore::Release(id);
		return false;
	}
	{
		// 近战与射线都构建同一生产角色碰撞体，必须先加载该项目的真实层配置。
		VansEngine::VansCollisionLayerConfig layers;
		if (!ExpectGAF(VansEngine::VansCollisionLayerStorage::Load(
			(projectRoot / "ProjectSettings/PhysicsLayers.json").string(), layers, error)
			== VansEngine::VansCollisionLayerLoadStatus::Loaded, error.c_str())) return false;
		VansEngine::VansCollisionLayerManager::Get().ApplyConfig(layers);
	}
	VansEngine::VansPhysicsNode hurtBody;
	VansEngine::PhysicsNodeProperties hurtBodyProperties;
	hurtBodyProperties.enabled = true;
	hurtBodyProperties.bodyType = VansEngine::PhysicsBodyType::Kinematic;
	hurtBodyProperties.colliderType = VansEngine::PhysicsColliderType::Capsule;
	hurtBodyProperties.layerName = "Enemy";
	hurtBodyProperties.isTrigger = true;
	hurtBodyProperties.hitRegion = "Chest";
	hurtBodyProperties.capsuleRadius = 0.38f;
	hurtBodyProperties.capsuleHalfHeight = 0.5f;
	hurtBodyProperties.shapeOffset = glm::vec3(0.0f, 1.05f, 0.0f);
	hurtBody.SetName("Whisper_Chest_HurtBody");
	hurtBody.Initialize(hurtBodyProperties, whisperTransform);
	VansEngine::VansPhysicsNode armBody;
	auto armProperties = hurtBodyProperties;
	armProperties.hitRegion = "RightForearm";
	armProperties.capsuleRadius = .08f;
	armProperties.capsuleHalfHeight = .18f;
	armProperties.shapeOffset.x = hitscan ? 2.0f : .45f;
	armBody.SetName("Whisper_RightForearm_HurtBody");
	armBody.Initialize(armProperties, whisperTransform);
	VansEngine::VansPhysicsNode playerBody;
	auto playerProperties = armProperties;
	playerProperties.hitRegion = "Head";
	playerProperties.layerName = hitscan ? "Enemy" : "Player";
	playerProperties.shapeOffset = glm::vec3(0);
	const auto playerHead = world.CreateEntity({ "survival-head", "Survival Head", attacker });
	const auto playerHeadTransform = addTransform(playerHead, "survival-head-transform", glm::vec3(0,1.05f,0));
	playerBody.SetName("Survival_Head_HurtBody");
	playerBody.Initialize(playerProperties, playerHeadTransform);
	world.AddComponent(playerHead, Vans::VansRuntimeComponentType_Physics,
		Vans::VansRuntimePhysicsComponent{ &playerBody }, "demohall-survival-head-body");
	const auto armEntity = world.CreateEntity({ "whisper-arm", "Whisper Arm", whisper });
	world.AddComponent(armEntity, Vans::VansRuntimeComponentType_Physics,
		Vans::VansRuntimePhysicsComponent{ &armBody }, "demohall-whisper-arm-body");
	VansEngine::VansCharacterControllerNode whisperCct;
	VansGraphics::VansAnimationNode whisperAnimation("Whisper Runtime Animation");
	whisperAnimation.SetSkeleton(whisperSkeleton);
	const bool controllerBound = whisperAnimation.SetController(std::move(whisperController));
	const auto chestEntity = world.CreateEntity({ "whisper-chest", "Whisper Chest", whisper });
	const Vans::VansComponentHandle hurtBodyComponent = world.AddComponent(
		chestEntity, Vans::VansRuntimeComponentType_Physics,
		Vans::VansRuntimePhysicsComponent{ &hurtBody }, "demohall-whisper-hurt-body");
	const Vans::VansComponentHandle cctComponent = world.AddComponent(
		whisper, Vans::VansRuntimeComponentType_CharacterController,
		Vans::VansRuntimeCharacterControllerComponent{ &whisperCct },
		"demohall-whisper-cct");
	const Vans::VansComponentHandle animationComponent = world.AddComponent(
		whisper, Vans::VansRuntimeComponentType_Animation,
		Vans::VansRuntimeAnimationComponent{ &whisperAnimation },
		"demohall-whisper-animation");

	Vans::VansGameplayRuntime gameplayRuntime;
	struct RuntimeCleanup
	{
		Vans::VansGameplayRuntime& gameplayRuntime;
		Vans::VansRuntimeWorld& world;
		VansEngine::VansPhysicsNode& hurtBody;
		VansEngine::VansPhysicsNode& armBody;
		VansEngine::VansPhysicsNode& playerBody;
		VansEngine::VansCharacterControllerNode& cct;
		VansEngine::VansPhysicsSystem& physicsSystem;
		std::vector<std::uint32_t>& transformIds;
		~RuntimeCleanup()
		{
			gameplayRuntime.Shutdown();
			world.Clear();
			hurtBody.Shutdown();
			armBody.Shutdown();
			playerBody.Shutdown();
			cct.Release();
			for (std::uint32_t id : transformIds)
				Vans::VansTransformStore::Release(id);
			physicsSystem.Shutdown();
		}
	} runtimeCleanup{
		gameplayRuntime, world, hurtBody, armBody, playerBody, whisperCct, physicsSystem, transformIds };
	if (!ExpectGAF(hurtBody.IsEnabled() && controllerBound &&
		hurtBodyComponent.IsValid() && cctComponent.IsValid() && animationComponent.IsValid(),
		"Whisper production hurt-body, CCT, or Animation component is unavailable")) return false;

	glm::vec3 shotOrigin(0,1.05f,2), shotDirection(0,0,-1);
	bool shotCameraAvailable = true, preciseWall = false;
	Vans::VansSurfaceImpact preciseSurface;
	VansGraphics::VansSceneSurfaceQuery sceneSurfaceQuery(world, {
		[&](const Vans::VansSurfaceQueryRequest& request,
			Vans::VansSurfaceImpact& impact, std::string&) {
			impact = preciseSurface;
			if (impact.hit.distance > request.maximumDistance) impact = {};
			return true;
		},
		[&](Vans::VansEntityHandle entity) {
			return preciseWall && entity == world.Entities().FindByGuid("pistol-wall");
		}
	});
	auto combatService = Vans::VansCombatActionService::Create(
		world, gameplayRuntime, gameplayRuntime.Assets(), error, {
			[&](glm::vec3& origin, glm::vec3& direction) { origin=shotOrigin; direction=shotDirection; return shotCameraAvailable; },
			[&](const Vans::VansSurfaceQueryRequest& request,
				Vans::VansSurfaceImpact& impact, std::string& queryError) {
				return sceneSurfaceQuery.Query(request, impact, queryError);
			}
		});
	auto animationService = Vans::VansAnimationActionService::Create(world, error);
	auto navigationService = Vans::VansNavigationActionService::Create(world, error);
	if (!ExpectGAF(combatService && animationService && navigationService, error.c_str()))
		return false;
	Vans::VansGameplayRuntimeDependencies dependencies;
	dependencies.contributors.push_back(
		Vans::VansMakeGameplayPrimitivesGAFContributor());
	dependencies.contributors.push_back(MakeProjectSchemaContributor(configuration));
	dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Combat", { combatService }, Vans::VansRegisterCombatGameplayAssetCompilers, Vans::VansRegisterCombatGameplayAssetSchemas));
	dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Animation", { animationService }));
	dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Navigation", { navigationService }));
	if (hitscan) dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.AnimationEvents", { std::make_shared<Vans::VansFakeActionService>(
			Vans::VansAnimationEventActionCapability()) }));
	if (hitscan) dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Audio", { std::make_shared<Vans::VansFakeActionService>(Vans::VansAudioActionCapability()) }));
    if (hitscan) dependencies.contributors.push_back(MakeTestRuntimeContributor(
        "Gameplay.VFX", { std::make_shared<Vans::VansFakeActionService>(Vans::VansVFXActionCapability()) }));
	if (hitscan) dependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Gameplay.Decal", { std::make_shared<Vans::VansDecalActionService>(Vans::VansDecalSceneBackend{}) }));
	Vans::VansAssetObjectRepository assetObjects;
	if (!BootstrapGameplayMemory(database.All(), assetObjects, error))
		return ExpectGAF(false, error.c_str());
	if (!gameplayRuntime.Initialize(
		database.All(), assetObjects, configuration.settings, dependencies, error))
		return ExpectGAF(false, error.c_str());

	Vans::VansGameplayActionHostSetup attackerSetup;
	attackerSetup.actionSets.push_back("4534ddf1-e858-468e-a1ab-9e8b98cf6129");
	AddHostTagInitializer(attackerSetup, "Target.Character.Player");
	if (hitscan)
	{
		attackerSetup.actionSets.push_back("8ffba417-35f5-5961-a151-789cb8e1d107");
		AddHostTagInitializer(attackerSetup, "State.Weapon.Pistol.Equipped");
		AddHostTagInitializer(attackerSetup, "State.Weapon.Pistol.Aiming");
	}

	const auto attackerHost = gameplayRuntime.CreateHost(attacker, attackerSetup, error);
	Vans::VansGameplayActionHostSetup whisperSetup;
	whisperSetup.actionSets.push_back("269218a3-6809-48f6-b055-97891161c303");
	AddHostTagInitializer(whisperSetup, "Target.Character.Enemy");
	const auto whisperHost = gameplayRuntime.CreateHost(whisper, whisperSetup, error);
    if (damageTest && !TestSurfaceDamageRuntime(gameplayRuntime.Assets())) return false;

	if (hitscan)
	{
		if (!ExpectGAF(attackerHost && whisperHost, "Pistol hit test hosts are unavailable")) return false;
		const auto shotAction = gameplayRuntime.Assets().ResolveAction("Gameplay.DemoHall.Player.Pistol.Shot");
		if (!ExpectGAF(shotAction != nullptr, "Pistol Shot Action did not resolve")) return false;
		std::vector<std::unique_ptr<VansEngine::VansPhysicsNode>> extraBodies;
		const auto addBody = [&](const char* id, const char* region, glm::vec3 position, bool trigger,
			Vans::VansEntityHandle parent, const char* layer, bool mapped = true)
		{
			const auto entity = world.CreateEntity({ id, id, parent });
			const auto transform = addTransform(entity, id, position);
			auto body = std::make_unique<VansEngine::VansPhysicsNode>();
			auto properties = hurtBodyProperties;
			properties.hitRegion = region; properties.layerName = layer;
			properties.isTrigger = trigger; properties.shapeOffset = glm::vec3(0);
			if (!trigger) properties.bodyType = VansEngine::PhysicsBodyType::Static;
			properties.colliderType = trigger ? VansEngine::PhysicsColliderType::Capsule : VansEngine::PhysicsColliderType::Box;
			properties.capsuleRadius = .12f; properties.capsuleHalfHeight = .15f;
			properties.boxExtents = glm::vec3(.2f);
			body->SetName(id); body->Initialize(properties, transform);
			if (mapped) world.AddComponent(entity, Vans::VansRuntimeComponentType_Physics,
				Vans::VansRuntimePhysicsComponent{body.get()}, id);
			auto* result = body.get(); extraBodies.push_back(std::move(body)); return result;
		};
		addBody("whisper-head-body", "Head", glm::vec3(-2,1.05f,-1.1f), true, whisper, "Enemy");
		addBody("whisper-shin-body", "LeftShin", glm::vec3(-4,1.05f,-1.1f), true, whisper, "Enemy");
		addBody("whisper-far-body", "Abdomen", glm::vec3(0,1.05f,-3), true, whisper, "Enemy");
		auto* wall = addBody("pistol-wall", "", glm::vec3(0,1.05f,.8f), false, {}, "Environment");
		wall->SetEnabled(false);
		// 普通 Trigger 与移动胶囊不得抢占人体肢体命中。
		addBody("pistol-trigger", "", glm::vec3(0,1.05f,.5f), true, {}, "Enemy");
		VansEngine::CharControllerProperties cctProperties;
		cctProperties.m_LayerName = "Default";
		if (!ExpectGAF(whisperCct.Initialize(
			cctProperties, whisperTransform, glm::vec3(0,1.05f,.2f)),
			"Pistol CCT exclusion fixture did not initialize")) return false;
		Vans::VansActionContext context;
		context.SetEntity(Vans::VansActionContextSlots::Owner, attacker);
		context.SetEntity(Vans::VansActionContextSlots::Instigator, attacker);
		context.SetEntity(Vans::VansActionContextSlots::Source, attacker);
		context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, attacker);
		int shots = 0, hits = 0;
		Vans::VansActionHandle previousResponse;
		const auto fire = [&](float x, const std::string& region)
		{
			shotOrigin = glm::vec3(x,1.05f,2);
			// 故意使枪械节点与相机射线无关，防止退回枪身方向查询。
			setTransformPosition(baseTransform, glm::vec3(100,100,100));
			setTransformPosition(tipTransform, glm::vec3(100,100,100));
			Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
			std::vector<Vans::VansActionEventNotification> messages;
			Vans::VansScopedEventConnections messageConnection;
			messageConnection.Add(Vans::VansEventBus::Get().Subscribe<Vans::VansActionEventNotification>(
				[&](const auto& notification) { if (notification.owner == attacker && notification.event.stableName == "Combat.Shot") messages.push_back(notification); },
				Vans::VansEventLane::GameLogic));
			const auto shot = attackerHost->ActivateAction(shotAction->id, context);
			if (!ExpectGAF(static_cast<bool>(shot), shot.message.c_str())) return false;
			++shots;
			if (!ExpectGAF(!attackerHost->ActivateAction(shotAction->id, context), "Pistol accepted a duplicate fire during the same animation")) return false;
			gameplayRuntime.TickEarly(0.0);
			Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
			Vans::VansSurfaceImpact delivered;
			const auto* deliveredValue = messages.size() == 1 ? Vans::FindObjectField(messages.front().event.payload, "surfaceImpact") : nullptr;
			if (!ExpectGAF(deliveredValue && Vans::VansDecodeSurfaceImpact(*deliveredValue, delivered, error)
				&& (region.empty() || (delivered.layerName == "Enemy" && delivered.hit.region == region && delivered.hit.entity == whisper)),
				"Accepted shot message lost target, layer or region, or duplicate input emitted feedback")) return false;
			if (!region.empty())
			{
				++hits;
				const auto responses = whisperHost->ActiveActions();
				const bool movementBlocked = whisperCct.IsGameplayMovementBlocked();
				const std::string currentStateName = whisperAnimation.GetCurrentStateName();
				if (!ExpectGAF(responses.size() == 1 && movementBlocked
					&& currentStateName == "TakingDamage1", "Pistol did not start Whisper hit feedback")) return false;
				const auto& response = responses.front();
				const auto* hit = response.targetData.values.size() == 1 ? std::get_if<Vans::VansTargetHitResult>(&response.targetData.values.front()) : nullptr;
				if (!ExpectGAF(hit && hit->entity == whisper && hit->hitEntity != whisper && hit->region == region
					&& !hit->componentGuid.empty() && hit->distance > 0 && hit->distance < 4
					&& response.handle != previousResponse, "Pistol hit lost region, closest contact or response restart")) return false;
				previousResponse = response.handle;
				Vans::VansTargetData decoded;
				if (!Vans::VansDecodeTargetData(Vans::VansEncodeTargetData(response.targetData), decoded, error)) return false;
				const auto& roundTrip = std::get<Vans::VansTargetHitResult>(decoded.values.front());
				if (!ExpectGAF(roundTrip.hitEntity == hit->hitEntity && roundTrip.region == region
					&& roundTrip.componentGuid == hit->componentGuid && roundTrip.position == hit->position,
					"Pistol TargetData round trip lost body identity")) return false;
			}
			else if (!ExpectGAF(whisperHost->ActiveActions().empty() && !whisperCct.IsGameplayMovementBlocked(),
				"Miss or occluded shot triggered a hit response")) return false;
			const auto active = attackerHost->ActiveActions();
			if (!ExpectGAF(active.size() == 1, "Pistol lost its animation wait")) return false;
			const auto countEvent = [&](const char* name) { return std::count_if(active.front().recentEvents.begin(),
				active.front().recentEvents.end(), [&](const auto& event) { return event.stableName == name; }); };
			if (!ExpectGAF(countEvent("Combat.Shot") == 1 && countEvent("Combat.Hit") == (region.empty() ? 0 : 1),
				"Pistol emitted missing or duplicate combat events")) return false;
			// 本夹具隔离射击与受击交互；完整场景另用真实射击动画发送此完成信号。
			Vans::VansActionEvent finished;
			finished.stableName = "Pistol_Shot.Finished";
			finished.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>(finished.stableName);
			finished.source = finished.target = attacker;
			if (!attackerHost->EnqueueEvent(shot.action, std::move(finished), error)) return false;
			gameplayRuntime.TickEarly(.31);
			return ExpectGAF(attackerHost->ActiveActions().empty(), "Pistol did not finish after its animation signal");
		};
		if (!fire(0, "Chest") || !fire(2, "RightForearm") || !fire(-2, "Head") || !fire(-4, "LeftShin")) return false;
		gameplayRuntime.TickEarly(1.4);
		if (!ExpectGAF(whisperHost->ActiveActions().empty() && !whisperCct.IsGameplayMovementBlocked()
			&& whisperAnimation.GetCurrentStateName() == stateBeforeHit, "Repeated shots left hit animation or movement locked")) return false;
		wall->SetEnabled(true);
		if (!fire(0, "")) return false;
		wall->SetEnabled(false);
		if (!fire(10, "")) return false;
		if (!fire(0, "Chest")) return false;
		gameplayRuntime.TickEarly(1.4);
		// 从正式图读取命令参数，验证超距与非法方向不产生受击。
		nlohmann::ordered_json graph;
		std::ifstream(projectRoot / "Assets/GAF/PlayerPistol/PistolShot.vactiongraph") >> graph;
		nlohmann::ordered_json payload;
		for (const auto& node : graph["nodes"])
			if (node["guid"] == "fire-hitscan") for (const auto& input : node["properties"]["inputs"].items())
				payload[input.key()] = input.value()["value"];
		Vans::VansActionCommand query;
		query.stableName = "Combat.FireHitscan"; query.context = context;
		payload["range"] = .1; query.payload = Vans::DecodeSerializedValueJson(payload);
		const auto outOfRange = combatService->Execute(query);
		if (!ExpectGAF(outOfRange && !Vans::ReadSerializedBoolField(outOfRange.payload, "hit")
			&& whisperHost->ActiveActions().empty(), "Out-of-range shot triggered a response")) return false;
		payload["range"] = 100.0;
		wall->SetEnabled(true);
		query.payload = Vans::DecodeSerializedValueJson(payload);
		const auto wallResult = combatService->Execute(query);
		Vans::VansSurfaceImpact wallImpact;
		const auto* surfaceImpact = Vans::FindObjectField(wallResult.payload, "surfaceImpact");
		if (!ExpectGAF(wallResult && !Vans::ReadSerializedBoolField(wallResult.payload,"hit") &&
			Vans::ReadSerializedBoolField(wallResult.payload,"blocked") && surfaceImpact &&
			Vans::VansDecodeSurfaceImpact(*surfaceImpact,wallImpact,error) && wallImpact.kind==Vans::VansSurfaceImpactKind::Rigid &&
			wallImpact.hit.hitEntity==world.Entities().FindByGuid("pistol-wall") && wallImpact.hit.componentGuid=="pistol-wall" &&
			std::abs(wallImpact.hit.position[2]-1.0)<.001 && wallImpact.hit.normal[2]>.99 && wallImpact.hit.distance>.9,
			"Wall impact lost real collider, contact point or normal, or altered damage semantics")) return false;
		wall->SetEnabled(false);
		payload["targetLayer"] = "MissingLayer"; query.payload = Vans::DecodeSerializedValueJson(payload);
		if (!ExpectGAF(!combatService->Execute(query), "Unknown hitscan layer silently selected Default")) return false;
		payload["targetLayer"] = "Enemy"; query.payload = Vans::DecodeSerializedValueJson(payload);
		// 世界武器的发射线与相机无关；不完整或非法显式向量必须拒绝，不能借用相机。
		payload["origin"] = {{"x",10.0},{"y",20.0},{"z",30.0}};
		payload["direction"] = {{"x",2.0},{"y",0.0},{"z",0.0}};
		query.payload = Vans::DecodeSerializedValueJson(payload);
		const auto worldShot = combatService->Execute(query);
		const auto* worldOrigin = Vans::FindObjectField(worldShot.payload,"origin");
		const auto* worldDirection = Vans::FindObjectField(worldShot.payload,"direction");
		if (!ExpectGAF(worldShot && worldOrigin && worldDirection &&
			Vans::ReadSerializedNumber(*Vans::FindObjectField(*worldOrigin,"x"),0)==10 &&
			Vans::ReadSerializedNumber(*Vans::FindObjectField(*worldDirection,"x"),0)==1,
			"Explicit world shot used the camera ray or failed to normalize direction")) return false;
		payload["direction"]["x"] = 0.0; query.payload = Vans::DecodeSerializedValueJson(payload);
		if (!ExpectGAF(!combatService->Execute(query),"Zero explicit direction accepted")) return false;
		payload.erase("direction"); query.payload = Vans::DecodeSerializedValueJson(payload);
		if (!ExpectGAF(!combatService->Execute(query),"Incomplete explicit ray fell back to the camera")) return false;
		payload.erase("origin");
		// 偏转必须同时送入精确网格和 PhysX，并返回真正使用的方向。
		payload["spreadRight"] = 1.0;
		query.payload = Vans::DecodeSerializedValueJson(payload);
		const auto spreadResult = combatService->Execute(query);
		const auto* spreadDirection = Vans::FindObjectField(spreadResult.payload, "direction");
		if (!ExpectGAF(spreadResult && spreadDirection &&
			std::abs(Vans::ReadSerializedNumber(*Vans::FindObjectField(*spreadDirection, "x"), 0) - std::sqrt(.5)) < .0001 &&
			!Vans::ReadSerializedBoolField(spreadResult.payload, "hit"), "Spread did not change the physical shot ray")) return false;
		payload["spreadRight"] = 0.0; payload["pitchOffsetDegrees"] = 30.0;
		query.payload = Vans::DecodeSerializedValueJson(payload);
		const auto elevated = combatService->Execute(query);
		const auto* elevatedDirection = Vans::FindObjectField(elevated.payload, "direction");
		if (!ExpectGAF(elevated && elevatedDirection &&
			std::abs(Vans::ReadSerializedNumber(*Vans::FindObjectField(*elevatedDirection, "y"), 0) - .5) < .0001,
			"Positive ballistic pitch must raise the ray without changing the view")) return false;
		payload["pitchOffsetDegrees"] = 90.0;
		query.payload = Vans::DecodeSerializedValueJson(payload);
		if (!ExpectGAF(!combatService->Execute(query), "Invalid ballistic pitch accepted")) return false;
		payload.erase("pitchOffsetDegrees"); payload.erase("spreadRight");
		query.payload = Vans::DecodeSerializedValueJson(payload);
		// 精确墙面替换凸出的简化盒面，仍按统一距离遮挡后方人物。
		preciseWall = true; wall->SetEnabled(true);
		preciseSurface.kind = Vans::VansSurfaceImpactKind::Render;
		preciseSurface.hit.entity = preciseSurface.hit.hitEntity = world.Entities().FindByGuid("pistol-wall");
		preciseSurface.hit.componentGuid = "precise-wall-render";
		preciseSurface.hit.position = {0,1.05,.7}; preciseSurface.hit.normal = {0,0,1}; preciseSurface.hit.distance = 1.3;
		const auto preciseResult = combatService->Execute(query);
		surfaceImpact = Vans::FindObjectField(preciseResult.payload,"surfaceImpact");
		if (!ExpectGAF(preciseResult && surfaceImpact && Vans::VansDecodeSurfaceImpact(*surfaceImpact,wallImpact,error) &&
			wallImpact.kind==Vans::VansSurfaceImpactKind::Render && std::abs(wallImpact.hit.position[2]-.7)<.001 &&
			whisperHost->ActiveActions().empty(),"Approximate wall still won over precise surface or failed to occlude character")) return false;
		// 更近的原生物理物体获胜时，不能继承后方网格的实体与接收组件。
		auto* nativeWall = addBody("native-pistol-wall", "", glm::vec3(0,1.05f,1.4f), false, {}, "Environment", false);
		const auto nativeResult = combatService->Execute(query);
		surfaceImpact = Vans::FindObjectField(nativeResult.payload,"surfaceImpact");
		if (!ExpectGAF(nativeResult && surfaceImpact && Vans::VansDecodeSurfaceImpact(*surfaceImpact,wallImpact,error) &&
			wallImpact.kind==Vans::VansSurfaceImpactKind::Unmapped && !wallImpact.hit.entity.IsValid() &&
			!wallImpact.hit.hitEntity.IsValid() && wallImpact.hit.componentGuid.empty() &&
			std::abs(wallImpact.hit.distance-.4)<.001,"Closer native hit inherited a rear mesh identity")) return false;
		nativeWall->SetEnabled(false);
		// 精确网格的洞口没有交点时，不能仍被同一个包围盒遮住。
		preciseSurface = {};
		const auto holeResult = combatService->Execute(query);
		if (!ExpectGAF(holeResult && Vans::ReadSerializedBoolField(holeResult.payload,"hit"),"Empty mesh aperture was blocked by its collision box")) return false;
		gameplayRuntime.TickEarly(1.4);
		shotCameraAvailable = false;
		if (!ExpectGAF(!combatService->Execute(query),"Missing camera silently used weapon direction")) return false;
		shotCameraAvailable = true; shotDirection = glm::vec3(0);
		if (!ExpectGAF(!combatService->Execute(query), "Zero-length shot direction was accepted")) return false;
		if (damageTest)
		{
			using V = Vans::VansSerializedValue;
			const auto health = Vans::VansMakeStableId<Vans::VansAttributeIdTag>("Health");
			preciseSurface={}; preciseWall=false; wall->SetEnabled(false);
			shotDirection=glm::vec3(0,0,-1); payload["responseAction"]=""; payload["targetTag"]="";
			query.payload=Vans::DecodeSerializedValueJson(payload);
			int damageEvents=0, deathEvents=0;
			Vans::VansScopedEventConnections connection;
			connection.Add(Vans::VansEventBus::Get().Subscribe<Vans::VansActionEventNotification>([&](const auto& notification) {
				if (notification.owner!=whisper) return;
				if (notification.event.stableName=="Combat.DamageReceived") ++damageEvents;
				if (notification.event.stableName=="Combat.Died") ++deathEvents;
			},Vans::VansEventLane::GameLogic));
			const auto damageShot = [&](float x, bool expectedHit, double expectedBase) {
				shotOrigin=glm::vec3(x,1.05f,2);
				const auto hit=combatService->Execute(query);
				if (!hit) return false;
				Vans::VansActionCommand apply; apply.stableName="Combat.ApplyDamageProfile";
				apply.context=context; apply.action=query.action;
				apply.payload=V::Object({{"target",*Vans::FindObjectField(hit.payload,"shot")},
					{"damageProfile",V::String("Damage.DustV3.AK47")},{"scale",V::Float(1)}});
				const double before=whisperHost->Attributes().Current(health);
				const auto result=combatService->Execute(apply);
				if (!ExpectGAF(result && Vans::ReadSerializedBoolField(result.payload,"applied")==expectedHit,
					"Damage hit/miss result incorrect")) return false;
				if (expectedHit) {
					const double distance=Vans::ReadSerializedNumber(*Vans::FindObjectField(hit.payload,"distance"));
					const double expected=(std::max)(0.,before-expectedBase*std::pow(.98,distance/12.7));
					if (!ExpectGAF(std::abs(whisperHost->Attributes().Current(health)-expected)<1e-5,"Regional/range damage incorrect")) return false;
				}
				const auto again=combatService->Execute(apply);
				if (!ExpectGAF(again && !Vans::ReadSerializedBoolField(again.payload,"applied"),"Shot damaged twice")) return false;
				apply.action={{999,1}};
				if (!ExpectGAF(!combatService->Execute(apply),"Cross-action receipt accepted")) return false;
				return true;
			};
			whisperHost->Attributes().ApplyBase(
				health, Vans::VansAttributeBaseOperation::Set, 100);
			if (!damageShot(10,false,0)) return false;
			wall->SetEnabled(true); if (!damageShot(0,false,0)) return false; wall->SetEnabled(false);
			if (!damageShot(0,true,36) || !damageShot(2,true,36) || !damageShot(-4,true,27)) return false;
			if (!ExpectGAF(whisperHost->Attributes().Current(health)>0,"Mixed nonlethal shots killed target early")) return false;
			if (!damageShot(-2,true,144) || !damageShot(0,false,0)) return false;
			Vans::VansEventBus::Get().Flush(Vans::VansEventLane::GameLogic);
			if (!ExpectGAF(damageEvents==4 && deathEvents==1 && whisperHost->Attributes().Current(health)==0,
				"Target damage/death events or Health clamp incorrect")) return false;
			whisperHost->Attributes().ApplyBase(
				health, Vans::VansAttributeBaseOperation::Set, 100);
			hurtBody.SetEnabled(false); armBody.SetEnabled(false);
			if (!damageShot(0,true,45)) return false;
			std::cout << "[GAF Damage] PASS regions=5 range=1 wall=1 miss=1 dedup=1 crossAction=1 lethalOnce=1 deadReject=1\n";
		}
		std::cout << "[GAF] Pistol hitscan passed shots=" << shots << " hits=" << hits
			<< " regions=Chest,RightForearm,Head,LeftShin nearestOnly=1 selfAndCctExcluded=1 wallAndMiss=1 repeatedFeedback=1 cleanup=1\n";
		return true;
	}
	const auto crowbarAttack = gameplayRuntime.Assets().ResolveAction(
		"Gameplay.DemoHall.Player.Attack.Crowbar");
	if (!ExpectGAF(attackerHost && whisperHost && crowbarAttack,
		"Production GAF hosts or Crowbar attack did not resolve")) return false;

	Vans::VansActionContext attackContext;
	attackContext.SetEntity(Vans::VansActionContextSlots::Owner, attacker);
	attackContext.SetEntity(Vans::VansActionContextSlots::Instigator, attacker);
	attackContext.SetEntity(Vans::VansActionContextSlots::Source, attacker);
	attackContext.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, whisper);
	const Vans::VansActionResult attackResult =
		attackerHost->ActivateAction(crowbarAttack->id, attackContext);
	if (!ExpectGAF(attackResult && attackerHost->ActiveActions().size() == 1,
		"Production Crowbar GAF Action did not open its configured melee resource"))
		return false;

	combatService->Tick(0.25);
	combatService->Tick(0.25);
	setTransformPositionX(baseTransform, 1.0f);
	setTransformPositionX(tipTransform, 1.0f);
	combatService->Tick(0.25);
	const Vans::VansCombatDebugSnapshot hitSnapshot =
		combatService->CaptureDebugSnapshot();
	const bool debugWindowValidated = hitSnapshot.available &&
		!hitSnapshot.windows.empty() && hitSnapshot.windows.front().active &&
		hitSnapshot.windows.front().window == "PrimaryMeleeHit" &&
		glm::length(hitSnapshot.windows.front().forward - glm::vec3(0.0f, 0.0f, -1.0f)) < 0.001f &&
		hitSnapshot.windows.front().hitCount == 1;
	const bool hurtBodyValidated = std::any_of(
		hitSnapshot.hurtBodies.begin(), hitSnapshot.hurtBodies.end(),
		[](const Vans::VansCombatDebugHurtBody& body)
		{
			return body.target == "Whisper Runtime Target" && body.hit &&
				body.region == "Chest" && body.componentGuid == "demohall-whisper-hurt-body" &&
				std::abs(body.radius - 0.38f) < 0.001f;
		});
	if (!(debugWindowValidated && hurtBodyValidated &&
		whisperHost->ActiveActions().size() == 1 &&
		whisperCct.IsGameplayMovementBlocked() &&
		whisperAnimation.GetCurrentStateName() == "TakingDamage1"))
	{
		std::cerr << "[GAF] Runtime hit diagnostic: window=" << debugWindowValidated
			<< " hurtBody=" << hurtBodyValidated
			<< " responseActions=" << whisperHost->ActiveActions().size()
			<< " movementBlocked=" << whisperCct.IsGameplayMovementBlocked()
			<< " animation='" << whisperAnimation.GetCurrentStateName() << "'\n";
	}
	if (!ExpectGAF(debugWindowValidated && hurtBodyValidated &&
		whisperHost->ActiveActions().size() == 1 &&
		whisperCct.IsGameplayMovementBlocked() &&
		whisperAnimation.GetCurrentStateName() == "TakingDamage1",
		"Validated production melee hit did not block Whisper movement and play TakingDamage1"))
		return false;
	const auto responseSnapshot = whisperHost->ActiveActions().front();
	const auto* detailedHit = responseSnapshot.targetData.values.empty() ? nullptr :
		std::get_if<Vans::VansTargetHitResult>(&responseSnapshot.targetData.values.front());
	if (!ExpectGAF(detailedHit && detailedHit->entity == whisper && detailedHit->hitEntity == chestEntity &&
		detailedHit->region == "Chest" && detailedHit->componentGuid == "demohall-whisper-hurt-body" &&
		std::count_if(hitSnapshot.hurtBodies.begin(), hitSnapshot.hurtBodies.end(),
			[](const auto& body) { return body.hit; }) == 1,
		"Multi-part hit lost its region, collider identity or character-level deduplication")) return false;
	Vans::VansTargetData decodedHit;
	if (!Vans::VansDecodeTargetData(Vans::VansEncodeTargetData(responseSnapshot.targetData), decodedHit, error))
		return ExpectGAF(false, error.c_str());
	const auto& roundTrip = std::get<Vans::VansTargetHitResult>(decodedHit.values.front());
	if (!ExpectGAF(roundTrip.region == detailedHit->region && roundTrip.hitEntity == chestEntity &&
		roundTrip.componentGuid == detailedHit->componentGuid && roundTrip.position == detailedHit->position,
		"TargetData serialization discarded detailed body hit data")) return false;
	// Survival 尚未配置受击表现时，也必须能够发出分部位检测结果。
	Vans::VansActionCommand reverse;
	reverse.action = responseSnapshot.handle;
	reverse.stableName = "Combat.BeginMeleeWindow";
	reverse.context.SetEntity(Vans::VansActionContextSlots::Owner, whisper);
	reverse.payload = Vans::DecodeSerializedValueJson(nlohmann::ordered_json{
		{ "sourceBase", "928f6ad1-4aac-4b57-a244-8a021f518401" },
		{ "sourceTip", "c28c047e-aebd-4668-8ca6-04de3f348402" },
		{ "window", "SurvivalProbe" }, { "startSeconds", 0 }, { "endSeconds", .5 },
		{ "targetLayer", "Player" }, { "targetTag", "Target.Character.Player" },
		{ "sweepRadius", .02 }, { "range", 2.2 }, { "halfAngleDegrees", 180 }, { "verticalTolerance", 2 }
	});
	const auto reverseWindow = combatService->Execute(reverse);
	if (!ExpectGAF(static_cast<bool>(reverseWindow), "Detection-only melee window was rejected")) return false;
	setTransformPosition(baseTransform, glm::vec3(-1,1.05f,-.3f));
	setTransformPosition(tipTransform, glm::vec3(-1,1.05f,.3f));
	combatService->Tick(.01);
	setTransformPositionX(baseTransform, 1.0f);
	setTransformPositionX(tipTransform, 1.0f);
	combatService->Tick(.01);
	const auto reverseSnapshot = combatService->CaptureDebugSnapshot();
	if (!ExpectGAF(std::any_of(reverseSnapshot.hurtBodies.begin(), reverseSnapshot.hurtBodies.end(),
		[](const auto& body) { return body.hit && body.region == "Head" && body.target == "Survival Runtime Attacker"; }) &&
		attackerHost->ActiveActions().size() == 1,
		"Survival detection required a response animation or targeted the body entity as a separate character")) return false;
	if (!combatService->Release(reverseWindow.resource, error)) return ExpectGAF(false, error.c_str());
	std::cout << "[GAF] Detailed hits: Whisper=Chest Survival=Head multipartDedup=1 targetDataRoundTrip=1\n";

	combatService->Tick(0.25);
	if (!ExpectGAF(whisperHost->ActiveActions().size() == 1 &&
		combatService->CaptureDebugSnapshot().windows.front().hitCount == 1,
		"A single attack window applied the Whisper response more than once")) return false;
	gameplayRuntime.TickEarly(1.4);
	if (!ExpectGAF(whisperHost->ActiveActions().empty() &&
		!whisperCct.IsGameplayMovementBlocked() &&
		whisperAnimation.GetCurrentStateName() == stateBeforeHit,
		"Whisper hit response did not release movement and restore animation state")) return false;

	std::cout << "[GAF] Production melee hit validated: window=PrimaryMeleeHit"
		" hits=1 response=TakingDamage1 movementBlockReleased=1\n";
	return true;
}

bool TestGAFDemoHallMeleeHitRuntimeContract() { return TestDemoHallCombatHitRuntime(false); }
bool TestGAFDemoHallPistolHitRuntimeContract() { return TestDemoHallCombatHitRuntime(true); }
bool TestGAFDamageRuntimeContract() { return TestDemoHallCombatHitRuntime(true, true); }

bool TestDemoHallCharacterFacingContract()
{
    using namespace VansGraphics;
    auto workspace=std::filesystem::current_path();
    for(int depth=0;depth<6 && !std::filesystem::is_regular_file(workspace/"DemoHallProject/ForestProject.json");++depth)
        workspace=workspace.parent_path();
    for(const auto& projectName:{std::string("DemoHallProject"),std::string("DemoHall2Project")})
    {
    const auto project=workspace/projectName;
    std::string error;nlohmann::ordered_json scene;
    const auto scenePath=project/"Scenes"/(projectName=="DemoHallProject"?"DemoHall.json":"DemoHall2.json");
    if(!Vans::VansJsonFileStorage::Read(scenePath,scene,error))return ExpectGAF(false,error.c_str());
    Vans::VansAssetDatabase authoringAssets(project/"Assets",project/"Library/Artifacts");
    const auto scan=authoringAssets.Scan(Vans::VansAssetOperationPolicy::ReadOnly());
    if(!ExpectGAF(static_cast<bool>(scan),scan.errors.empty()?"Facing asset index failed":scan.errors.front().c_str()))return false;
    Skeleton source,target;
    if(!LoadContractSkeletonFromModel(project/"Assets/Models/SKM_UEFN_Mannequin.fbx",source,error) ||
        !LoadContractSkeletonFromModel(project/"Assets/Characters/Survival/Models/survival_character.fbx",target,error))
        return ExpectGAF(false,error.c_str());
    AnimatorAssetData asset;
    if(!VansAnimatorIO::Load((project/"Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator").string(),asset))
        return ExpectGAF(false,"Cannot load the actual movement Animator");
    VansAnimationRigAsset rig;VansCompiledAnimationRig compiled;VansRetargetProfileAsset profile;
    if(!VansAnimationRigStorage::Load(project/"Assets/AnimationRigs/Survival.vanimrig",rig,error) ||
        !VansAnimationRigCompiler::Compile(rig,target,compiled,error) ||
        !VansRetargetProfileStorage::Load(project/"Assets/Retarget/RTG_UEFN_To_Survival.vretarget",profile,error))
        return ExpectGAF(false,error.c_str());
    VansRetargetRuntimeDesc desc;desc.translationScaleMode=profile.translationScaleMode;
    desc.translationScale=profile.explicitTranslationScale;desc.rootAlignment=profile.rootAlignment;
    desc.targetModelSpaceAlignment=profile.targetModelSpaceAlignment;desc.limbChains=profile.limbChains;
    VansRetargetProcessor processor;
    if(!processor.Build(source,target,compiled,desc))return ExpectGAF(false,"Actual Survival retarget could not build");
    const auto toeForward=[](const Skeleton& skeleton,const std::vector<glm::mat4>& globals)
    {
        glm::vec3 forward(0);
        for(const auto& side:{std::string("l"),std::string("r")})
        {
            const int foot=skeleton.FindBoneIndex("foot_"+side),toe=skeleton.FindBoneIndex("ball_"+side);
            if(foot<0 || toe<0)return glm::vec3(0);
            forward+=glm::vec3(globals[toe][3])-glm::vec3(globals[foot][3]);
        }
        return forward;
    };
    for(const auto& clipName:{std::string("Idle_Stand"),std::string("Walk_F")})
    {
        const auto ref=std::find_if(asset.clipRefs.begin(),asset.clipRefs.end(),[&](const auto& candidate){return candidate.name==clipName;});
        if(ref==asset.clipRefs.end())return ExpectGAF(false,"Actual facing clip is missing");
        VansAnimationClip clip;Skeleton clipSkeleton;
        if(!VansAnimationClipIO::Load((project/ref->pathHint).string(),clip,clipSkeleton))return ExpectGAF(false,"Cannot load actual facing clip");
        VansAnimationSampleRequest request;request.currentTime=.5f;request.endTime=clip.duration;request.loop=true;
        VansPosePayload payload;
        if(!VansAnimationSampler::Sample(clip,source,request,payload))return ExpectGAF(false,"Cannot sample actual facing pose");
        std::vector<glm::mat4> globals(source.bones.size(),glm::mat4(1));
        for(int bone:source.topologicalOrder)
        {
            const int parent=source.bones[bone].parentIndex;
            globals[bone]=(parent>=0?globals[parent]:glm::mat4(1))*VansPoseMath::Compose(payload.localPose[bone]);
        }
        std::vector<glm::mat4> targetGlobals;
        if(!processor.Process(globals,source,target,targetGlobals))return ExpectGAF(false,"Actual facing retarget failed");
        for(const auto& entity:scene.at("entities"))
        {
            const std::string name=entity.at("name");
            if(name!="SurvivalCharacter" && name!="AnimatedCharacter")continue;
            const auto& components=entity.at("components");
            const auto transform=std::find_if(components.begin(),components.end(),[](const auto& c){return c.at("type")=="Transform";});
            const auto script=std::find_if(components.begin(),components.end(),[](const auto& c){return c.at("type")=="Script" && c.at("data").value("entry",std::string{})=="CharacterMove";});
            if(transform==components.end() || script==components.end())return ExpectGAF(false,"Facing owner configuration is missing");
            const auto& rotation=transform->at("data").at("rotation");
            Vans::VansSceneAuthoringEntityProjection projection;
            if(!Vans::VansSceneRuntimeProjection::ProjectAuthoringEntity(Vans::DecodeSerializedValueJson(entity),projection) ||
                !projection.transform || !projection.transform->rotation)
                return ExpectGAF(false,"Actual scene character rotation did not project");
            const auto q=*projection.transform->rotation;
            Vans::VansSceneContentBuildPlan runtimePlan;
            if(!Vans::VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(
                Vans::VansSerializedValue::Array({Vans::DecodeSerializedValueJson(entity)}),
                [&](Vans::VansAssetGuid guid){return authoringAssets.Find(guid);},runtimePlan,error) || runtimePlan.objects.objects.size()!=1)
                return ExpectGAF(false,error.empty()?"Actual runtime character did not project":error.c_str());
            if(!runtimePlan.objects.objects.front().transform)return ExpectGAF(false,"Runtime character transform is missing");
            const auto runtimeDegrees=runtimePlan.objects.objects.front().transform->rotation;
            const auto editorRotation=glm::mat4_cast(glm::quat(q[3],q[0],q[1],q[2]));
            const auto runtimeRotation=glm::mat4_cast(glm::quat(glm::radians(glm::vec3(runtimeDegrees[0],runtimeDegrees[1],runtimeDegrees[2]))));
            for(int column=0;column<3;++column)for(int row=0;row<3;++row)
                if(!ExpectGAF(std::abs(editorRotation[column][row]-runtimeRotation[column][row])<1.e-6f,
                    "Editor and runtime character heading projection differ"))return false;
            const auto degrees=runtimeDegrees;
            Vans::VansTransform initial;initial.m_Position=glm::vec3(0);initial.m_Scale=glm::vec3(1);
            initial.m_Rotation={degrees[0],degrees[1],degrees[2]};
            const auto authored=glm::mat4_cast(glm::normalize(glm::quat(rotation[3].get<float>(),rotation[0].get<float>(),rotation[1].get<float>(),rotation[2].get<float>())));
            const auto projected=initial.GetModelMatrix();
            for(int column=0;column<4;++column)for(int row=0;row<4;++row)
                if(!ExpectGAF(std::abs(authored[column][row]-projected[column][row])<1.e-5f,
                    "Character heading projection changed its authored initial pose"))return false;
            for(const float cameraHeading:{180.f,135.f,225.f})
            {
                Vans::VansTransform owner;owner.m_Position=glm::vec3(0);owner.m_Scale=glm::vec3(1);
                owner.m_Rotation={degrees[0],cameraHeading+script->at("data").at("fields").value("rotationOffset",0.f),degrees[2]};
                glm::vec3 forward=glm::mat3(owner.GetModelMatrix())*(name=="SurvivalCharacter"?toeForward(target,targetGlobals):toeForward(source,globals));
                forward.y=0;
                if(glm::length(forward)<1.e-5f)return ExpectGAF(false,"Actual toe-facing oracle is degenerate");
                forward=glm::normalize(forward);
                const glm::vec3 viewForward(std::sin(glm::radians(cameraHeading)),0,std::cos(glm::radians(cameraHeading)));
                const float alignment=glm::dot(forward,viewForward);
                std::cout<<"[DemoHallCharacterFacing] project="<<projectName<<" owner="<<name<<" clip="<<clipName<<" cameraHeading="<<cameraHeading
                    <<" renderedForward="<<forward.x<<','<<forward.z<<" dot="<<alignment<<'\n';
                if(!ExpectGAF(alignment>.9f,"Actual rendered character faces opposite its camera-derived motion heading"))return false;
            }
        }
    }
    }
    return true;
}

bool TestDemoHallCrouchLocomotionContract()
{
	namespace fs = std::filesystem;
	fs::path workspace = fs::current_path();
	for (int depth = 0; depth < 6 && !fs::exists(workspace / "DemoHallProject"); ++depth)
		workspace = workspace.parent_path();
	const fs::path projectRoot = workspace / "DemoHallProject";
	std::string error;

	nlohmann::ordered_json animator;
	if (!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator", animator, error))
		return ExpectGAF(false, error.c_str());

	struct StanceGraphExpectation
	{
		const char* graphSetId;
		const char* graphId;
		const char* clipName;
	};
	const std::array<StanceGraphExpectation, 2> expectedGraphs = {{
		{ "graph-set-crouch-enter", "graph-crouch-enter", "StandToCrouch" },
		{ "graph-set-crouch-exit", "graph-crouch-exit", "CrouchToStand" }
	}};
	for (const StanceGraphExpectation& expected : expectedGraphs)
	{
		bool foundSet = false;
		for (const auto& graphSet : animator.value("graphSets", nlohmann::ordered_json::array()))
		{
			if (graphSet.value("id", std::string{}) != expected.graphSetId) continue;
			const auto bindings = graphSet.value("bindings", nlohmann::ordered_json::array());
			foundSet = !bindings.empty() && bindings.front().value("enabled", false) &&
				bindings.front().value("graphId", std::string{}) == expected.graphId &&
				bindings.front().value("layerId", std::string{}) == "layer-base";
		}
		if (!ExpectGAF(foundSet, "DemoHall crouch Graph Set binding is missing")) return false;

		bool foundGraph = false;
		for (const auto& graph : animator.value("graphs", nlohmann::ordered_json::array()))
		{
			if (graph.value("id", std::string{}) != expected.graphId) continue;
			bool containsMotionMatching = false;
			bool preservesWindowBreakSlot = false;
			int matchingStates = 0;
			for (const auto& node : graph["graph"].value("nodes", nlohmann::ordered_json::array()))
			{
				containsMotionMatching = containsMotionMatching ||
					node.value("type", std::string{}) == "MotionMatching";
				preservesWindowBreakSlot = preservesWindowBreakSlot ||
					(node.value("type", std::string{}) == "Slot" &&
					node.value("properties", nlohmann::ordered_json::object())
						.value("slotId", std::string{}) == "slot-window-break-full-body");
				for (const auto& state : node.value("properties", nlohmann::ordered_json::object())
					.value("states", nlohmann::ordered_json::array()))
				{
					if (state.value("name", std::string{}) == expected.clipName &&
						state.value("clip", std::string{}) == expected.clipName &&
						!state.value("loop", true) && state.value("rootMotion", false) &&
						std::abs(state.value("speed", 0.0f) - 1.0f) < 0.0001f)
						++matchingStates;
				}
			}
			foundGraph = !containsMotionMatching && preservesWindowBreakSlot && matchingStates == 1;
		}
		if (!ExpectGAF(foundGraph,
			"DemoHall crouch Graph must be a non-MM root-motion one-shot and preserve the full-body Slot")) return false;
	}

	auto hasTransitionRule = [&](const char* from, const char* to, float duration)
	{
		for (const auto& rule : animator.value("graphSetTransitions", nlohmann::ordered_json::object())
			.value("rules", nlohmann::ordered_json::array()))
		{
			if (rule.value("from", std::string{}) != from ||
				rule.value("to", std::string{}) != to) continue;
			const auto policy = rule.value("policy", nlohmann::ordered_json::object());
			return policy.value("phase", std::string{}) == "matchNormalizedTime" &&
				!policy.value("requireStateMatch", true) &&
				policy.value("interruption", std::string{}) == "reject" &&
				policy.value("rootMotion", std::string{}) == "incomingOnly" &&
				std::abs(policy.value("duration", 0.0f) - duration) < 0.001f;
		}
		return false;
	};
	if (!ExpectGAF(
		hasTransitionRule("graph-set-default", "graph-set-crouch-enter", 0.08f) &&
		hasTransitionRule("graph-set-crouch-enter", "graph-set-default", 0.12f) &&
		hasTransitionRule("graph-set-default", "graph-set-crouch-exit", 0.08f) &&
		hasTransitionRule("graph-set-crouch-exit", "graph-set-default", 0.12f),
		"DemoHall crouch Graph Set transitions lost phase handoff/reject/incoming-only ownership")) return false;

	nlohmann::ordered_json scene;
	if (!Vans::VansJsonFileStorage::Read(projectRoot / "Scenes/DemoHall.json", scene, error))
		return ExpectGAF(false, error.c_str());
	int configuredCharacters = 0;
	std::optional<VansGraphics::MotionMatchingSettings> sceneMotionMatching;
	for (const auto& entity : scene.value("entities", nlohmann::ordered_json::array()))
	{
		const std::string entityId = entity.value("id", std::string{});
		if (entityId != "4186c86d-7c0a-4556-8077-d1f80ebc1da5" &&
			entityId != "38dbe7af-653a-4aeb-bfa7-1ca72e2b972c") continue;
		bool hasSingleOwnerMotionMatching = false;
		bool hasCharacterMove = false;
		for (const auto& component : entity.value("components", nlohmann::ordered_json::array()))
		{
			const auto data = component.value("data", nlohmann::ordered_json::object());
			if (component.value("type", std::string{}) == "Animation")
			{
				if (!sceneMotionMatching)
				{
					const Vans::VansSceneAnimationComponentConfig animationConfig =
						Vans::VansSceneAnimationComponentReader::ReadAuthoringAnimationComponent(
							Vans::DecodeSerializedValueJson(component));
					if (animationConfig.motionMatching)
						sceneMotionMatching = *animationConfig.motionMatching;
				}
				const auto motionMatching = data.value("motion_matching", nlohmann::ordered_json::object());
				bool hasStanceDatabase = false;
				for (const auto& database : motionMatching.value("databases", nlohmann::ordered_json::array()))
					hasStanceDatabase = hasStanceDatabase ||
						database.value("name", std::string{}) == "PSD_DemoHall_Stance_Transitions";
				bool hasStanceSelector = false;
				bool hasStandGraphSetHandoff = false;
				bool hasCrouchGraphSetHandoff = false;
				for (const auto& selector : motionMatching.value("selector", nlohmann::ordered_json::array()))
				{
					const std::string selectorName = selector.value("name", std::string{});
					hasStanceSelector = hasStanceSelector || selectorName == "StanceTransition";
					const auto databases = selector.value("databases", nlohmann::ordered_json::array());
					const bool targetsSingleDatabase = databases.size() == 1;
					hasStandGraphSetHandoff = hasStandGraphSetHandoff ||
						(selectorName == "StandGraphSetHandoff" &&
						selector.value("stance", std::string{}) == "Stand" &&
						selector.value("phase", std::string{}) == "Transition" &&
						selector.value("move_states", nlohmann::ordered_json::array()) ==
							nlohmann::ordered_json::array({ 0 }) && targetsSingleDatabase &&
						databases.front() == "PSD_DemoHall_Stand_Idles");
					hasCrouchGraphSetHandoff = hasCrouchGraphSetHandoff ||
						(selectorName == "CrouchGraphSetHandoff" &&
						selector.value("stance", std::string{}) == "Crouch" &&
						selector.value("phase", std::string{}) == "Transition" &&
						selector.value("move_states", nlohmann::ordered_json::array()) ==
							nlohmann::ordered_json::array({ 4 }) && targetsSingleDatabase &&
						databases.front() == "PSD_DemoHall_Crouch_Idles");
				}
				hasSingleOwnerMotionMatching = motionMatching.value("enabled", false) &&
					!hasStanceDatabase && !hasStanceSelector &&
					hasStandGraphSetHandoff && hasCrouchGraphSetHandoff;
			}
			else if (component.value("type", std::string{}) == "Script" &&
				data.value("entry", std::string{}) == "CharacterMove")
				hasCharacterMove = true;
		}
		if (hasSingleOwnerMotionMatching && hasCharacterMove) ++configuredCharacters;
	}
	if (!ExpectGAF(configuredCharacters == 2,
		"Both DemoHall characters must route stance transitions outside Motion Matching")) return false;

	std::string script;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Scripts/forest_lua_behaviors.lua", script, error))
		return ExpectGAF(false, error.c_str());
	const std::size_t moveBegin = script.find("M.CharacterMove");
	const std::size_t moveEnd = script.find("M.AnimationControl", moveBegin);
	const std::string moveScript = moveBegin != std::string::npos && moveEnd != std::string::npos
		? script.substr(moveBegin, moveEnd - moveBegin) : std::string{};
	if (!ExpectGAF(
		moveScript.find("is_key_pressed(\"LEFT_CONTROL\")") != std::string::npos &&
		moveScript.find("is_key_down(\"LEFT_CONTROL\")") == std::string::npos &&
		moveScript.find("self.requestedCrouching") != std::string::npos &&
		moveScript.find("self.resolvedCrouching") != std::string::npos &&
		moveScript.find("self:hold_stance_motion(nil)") != std::string::npos &&
		moveScript.find("self:write_stance_parameters(self.resolvedCrouching") != std::string::npos &&
		moveScript.find("self.crouchEnterGraphSetId") != std::string::npos &&
		moveScript.find("self.crouchExitGraphSetId") != std::string::npos &&
		moveScript.find("anim:switch_graph_set(self.locomotionGraphSetId)") != std::string::npos &&
		moveScript.find("set_root_motion_enabled(false)") == std::string::npos,
		"DemoHall CharacterMove does not own a persistent toggle crouch Graph Set flow")) return false;

	VansGraphics::Skeleton sceneSkeleton;
	if (!LoadContractSkeletonFromModel(
		projectRoot / "Assets/Models/SKM_UEFN_Mannequin.fbx", sceneSkeleton, error))
		return ExpectGAF(false, error.c_str());
	for (const StanceGraphExpectation& expected : expectedGraphs)
	{
		VansGraphics::AnimatorAssetData stanceAsset;
		if (!VansGraphics::VansAnimatorIO::Load(
			(projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator").string(), stanceAsset))
			return ExpectGAF(false, "DemoHall animator could not be loaded for crouch Graph validation");
		stanceAsset.defaultGraphSetId = expected.graphSetId;
		// 此处只验证基础蹲起 Clip；完整叠层由下方往返和手枪对照测试覆盖。
		stanceAsset.layers.resize(1);
		for (auto& graphSet : stanceAsset.graphSets) graphSet.bindings.resize(1);
		stanceAsset.graphSets.erase(std::remove_if(
			stanceAsset.graphSets.begin(), stanceAsset.graphSets.end(),
			[&](const VansGraphics::VansAnimationGraphSetDefinition& graphSet)
			{
				return graphSet.id != expected.graphSetId;
			}), stanceAsset.graphSets.end());
		stanceAsset.graphs.erase(std::remove_if(
			stanceAsset.graphs.begin(), stanceAsset.graphs.end(),
			[&](const VansGraphics::AnimatorGraphAsset& graph)
			{
				return graph.id != expected.graphId;
			}), stanceAsset.graphs.end());
		stanceAsset.graphSetTransitionRules.clear();
		stanceAsset.clipRefs.erase(std::remove_if(
			stanceAsset.clipRefs.begin(), stanceAsset.clipRefs.end(),
			[&](const VansGraphics::AnimatorClipRef& ref)
			{
				return ref.name != expected.clipName;
			}), stanceAsset.clipRefs.end());
		VansGraphics::VansAnimatorRuntimeCompileOptions options;
		options.enableTargetPostProcess = false;
		options.enableRootMotion = true;
		options.rigResolver = [&projectRoot](
			const std::string&, std::string& resolveError)
		{
			return LoadRigForContract(
				projectRoot / "Assets/AnimationRigs/UEFN.vanimrig", resolveError);
		};
		auto controller = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
			stanceAsset, sceneSkeleton,
			[&projectRoot](const VansGraphics::AnimatorClipRef& ref,
				std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
				std::string& resolveError)
			{
				return LoadAnimationClipAssetForContract(
					projectRoot / ref.pathHint, clip, resolveError);
			},
			ProjectMaskResolverForContract(projectRoot),
			options, error);
		if (!ExpectGAF(controller != nullptr, error.c_str())) return false;
		controller->Play();
		controller->Update(0.0f, sceneSkeleton);
		controller->Update(1.0f / 30.0f, sceneSkeleton);
		if (!ExpectGAF(controller->GetCurrentStateName() == expected.clipName &&
			controller->GetCurrentPlayTime() > 0.0f && controller->HasRootMotionDelta(),
			"DemoHall crouch Graph did not evaluate its authored root-motion one-shot")) return false;
	}

	if (!ExpectGAF(sceneMotionMatching.has_value(),
		"DemoHall crouch contract could not resolve the scene Motion Matching settings")) return false;
	VansGraphics::AnimatorAssetData roundTripAsset;
	if (!VansGraphics::VansAnimatorIO::Load(
		(projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator").string(), roundTripAsset))
		return ExpectGAF(false, "DemoHall Animator could not be loaded for stance round-trip validation");
	VansGraphics::VansAnimatorRuntimeCompileOptions roundTripOptions;
	roundTripOptions.enableTargetPostProcess = false;
	roundTripOptions.enableRootMotion = true;
	roundTripOptions.rigResolver = [&projectRoot](
		const std::string&, std::string& resolveError)
	{
		return LoadRigForContract(
			projectRoot / "Assets/AnimationRigs/UEFN.vanimrig", resolveError);
	};
	auto roundTripController = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
		roundTripAsset, sceneSkeleton,
		[&projectRoot](const VansGraphics::AnimatorClipRef& ref,
			std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			std::string& resolveError)
		{
			return LoadAnimationClipAssetForContract(
				projectRoot / ref.pathHint, clip, resolveError);
		},
		ProjectMaskResolverForContract(projectRoot),
		roundTripOptions, error);
	if (!ExpectGAF(roundTripController != nullptr, error.c_str()) ||
		!ExpectGAF(roundTripController->ConfigureMotionMatching(*sceneMotionMatching, error), error.c_str()))
		return false;

	auto updateFrames = [&](int count)
	{
		for (int frame = 0; frame < count; ++frame)
			roundTripController->Update(1.0f / 60.0f, sceneSkeleton);
	};
	auto hasActiveDatabase = [&](const char* databaseName)
	{
		const auto* debug = roundTripController->GetMotionMatchingDebugData();
		return debug && std::find(debug->activeDatabases.begin(), debug->activeDatabases.end(),
			databaseName) != debug->activeDatabases.end();
	};
	auto setStance = [&](bool crouching)
	{
		roundTripController->SetFloat("Speed", 0.0f);
		roundTripController->SetFloat("Direction", 0.0f);
		roundTripController->SetFloat("IsCrouching", crouching ? 1.0f : 0.0f);
		roundTripController->SetFloat("IsAirborne", 0.0f);
		roundTripController->SetInt("MoveState", crouching ? 4 : 0);
	};
	auto switchGraphSet = [&](const char* graphSetId)
	{
		const auto result = roundTripController->SwitchGraphSet(graphSetId);
		return result == VansGraphics::VansGraphSetSwitchResult::Started ||
			result == VansGraphics::VansGraphSetSwitchResult::Completed ||
			result == VansGraphics::VansGraphSetSwitchResult::AlreadyActive;
	};

	setStance(false);
	roundTripController->Play();
	roundTripController->Update(0.0f, sceneSkeleton);
	updateFrames(12);
	const auto* standDebug = roundTripController->GetMotionMatchingDebugData();
	if (!ExpectGAF(standDebug && standDebug->activeClip == "Idle_Stand" &&
		hasActiveDatabase("PSD_DemoHall_Stand_Idles"),
		"DemoHall default Graph Set did not begin in standing Motion Matching")) return false;

	if (!ExpectGAF(switchGraphSet("graph-set-crouch-enter"),
		"DemoHall standing Graph Set rejected the crouch-enter switch")) return false;
	updateFrames(6);
	if (!ExpectGAF(roundTripController->GetActiveGraphSetId() == "graph-set-crouch-enter" &&
		roundTripController->GetCurrentStateName() == "StandToCrouch",
		"DemoHall crouch-enter Graph Set did not take animation ownership")) return false;
	updateFrames(150);
	setStance(true);
	if (!ExpectGAF(switchGraphSet("graph-set-default"),
		"DemoHall crouch-enter Graph Set rejected the locomotion return")) return false;
	updateFrames(12);
	const auto* crouchDebug = roundTripController->GetMotionMatchingDebugData();
	const bool crouchReturnValid =
		roundTripController->GetActiveGraphSetId() == "graph-set-default" &&
		!roundTripController->IsGraphSetTransitioning() && crouchDebug &&
		crouchDebug->activeClip == "Crouch_Idle" &&
		hasActiveDatabase("PSD_DemoHall_Crouch_Idles") &&
		!hasActiveDatabase("PSD_DemoHall_Stand_Idles");
	if (!crouchReturnValid && crouchDebug)
	{
		std::cout << "[GAF] Crouch return debug: graphSet="
			<< roundTripController->GetActiveGraphSetId()
			<< " transitioning=" << roundTripController->IsGraphSetTransitioning()
			<< " activeClip=" << crouchDebug->activeClip
			<< " selectedClip=" << crouchDebug->selectedClip
			<< " switches=" << crouchDebug->switches << " databases=";
		for (const std::string& database : crouchDebug->activeDatabases)
			std::cout << database << ',';
		std::cout << '\n';
	}
	if (!ExpectGAF(crouchReturnValid,
		"DemoHall crouch-enter return did not resolve to crouching Motion Matching")) return false;

	if (!ExpectGAF(switchGraphSet("graph-set-crouch-exit"),
		"DemoHall crouching Graph Set rejected the crouch-exit switch")) return false;
	updateFrames(6);
	if (!ExpectGAF(roundTripController->GetActiveGraphSetId() == "graph-set-crouch-exit" &&
		roundTripController->GetCurrentStateName() == "CrouchToStand",
		"DemoHall crouch-exit Graph Set did not take animation ownership")) return false;
	updateFrames(150);
	setStance(false);
	if (!ExpectGAF(switchGraphSet("graph-set-default"),
		"DemoHall crouch-exit Graph Set rejected the locomotion return")) return false;
	updateFrames(12);
	const auto* returnedStandDebug = roundTripController->GetMotionMatchingDebugData();
	if (!ExpectGAF(roundTripController->GetActiveGraphSetId() == "graph-set-default" &&
		!roundTripController->IsGraphSetTransitioning() && returnedStandDebug &&
		returnedStandDebug->activeClip == "Idle_Stand" &&
		hasActiveDatabase("PSD_DemoHall_Stand_Idles") &&
		!hasActiveDatabase("PSD_DemoHall_Crouch_Idles"),
		"DemoHall crouch-exit return did not resolve to standing Motion Matching")) return false;
	return true;
}

bool TestDemoHallPlayerVaultContract()
{
	namespace fs = std::filesystem;
	fs::path workspace = fs::current_path();
	for (int depth = 0; depth < 6 && !fs::exists(workspace / "DemoHallProject"); ++depth)
		workspace = workspace.parent_path();
	const fs::path projectRoot = workspace / "DemoHallProject";
	const fs::path clipPath = projectRoot /
		"Assets/Animations/Traversal/Vault/anim_Vault_Unreal_Take.vclip";
	std::string error;

	VansGraphics::VansAnimationClip vaultClip;
	VansGraphics::Skeleton vaultSkeleton;
	if (!VansGraphics::VansAnimationClipIO::Load(clipPath.string(), vaultClip, vaultSkeleton))
		return ExpectGAF(false, "DemoHall vault .vclip could not be loaded");
	const auto root = vaultSkeleton.boneNameToIndex.find("root");
	if (!ExpectGAF(vaultClip.rootMotion.enabled && vaultClip.rootMotion.boneName == "root" &&
		vaultClip.rootMotion.extractTranslation && vaultClip.rootMotion.extractRotation &&
		std::abs(vaultClip.duration - 1.6f) < 0.001f &&
		root != vaultSkeleton.boneNameToIndex.end() && root->second >= 0 &&
		root->second < static_cast<int>(vaultClip.boneKeyframes.size()) &&
		vaultClip.boneKeyframes[root->second].size() > 1,
		"DemoHall vault clip lost its 1.6 second root-motion contract")) return false;
	float authoredRootTravel = 0.0f;
	const auto& rootKeys = vaultClip.boneKeyframes[root->second];
	for (const auto& key : rootKeys)
		authoredRootTravel = std::max(authoredRootTravel,
			glm::length(key.position - rootKeys.front().position));
	if (!ExpectGAF(authoredRootTravel > 100.0f,
		"DemoHall vault clip contains no meaningful authored traversal")) return false;

	nlohmann::ordered_json animator;
	if (!Vans::VansJsonFileStorage::Read(
		projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator", animator, error))
		return ExpectGAF(false, error.c_str());
	bool foundVaultClip = false;
	for (const auto& ref : animator.value("clips", nlohmann::ordered_json::array()))
	{
		const auto asset = ref.value("asset", nlohmann::ordered_json::object());
		foundVaultClip = foundVaultClip ||
			(ref.value("name", std::string{}) == "Vault" &&
			asset.value("guid", std::string{}) == "680c6d8e-9fa0-4401-879a-7211eb07f3f6" &&
			asset.value("pathHint", std::string{}) ==
				"Assets/Animations/Traversal/Vault/anim_Vault_Unreal_Take.vclip");
	}
	bool foundVaultSet = false;
	for (const auto& graphSet : animator.value("graphSets", nlohmann::ordered_json::array()))
	{
		if (graphSet.value("id", std::string{}) != "graph-set-vault") continue;
		const auto bindings = graphSet.value("bindings", nlohmann::ordered_json::array());
		foundVaultSet = !bindings.empty() &&
			bindings.front().value("graphId", std::string{}) == "graph-vault" &&
			bindings.front().value("layerId", std::string{}) == "layer-base" &&
			bindings.front().value("enabled", false);
	}
	bool vaultGraphValid = false;
	for (const auto& graph : animator.value("graphs", nlohmann::ordered_json::array()))
	{
		if (graph.value("id", std::string{}) != "graph-vault") continue;
		int vaultStates = 0;
		bool containsMotionMatching = false;
		for (const auto& node : graph["graph"].value("nodes", nlohmann::ordered_json::array()))
		{
			containsMotionMatching = containsMotionMatching ||
				node.value("type", std::string{}) == "MotionMatching";
			for (const auto& state : node.value("properties", nlohmann::ordered_json::object())
				.value("states", nlohmann::ordered_json::array()))
			{
				if (state.value("name", std::string{}) == "Vault" &&
					state.value("clip", std::string{}) == "Vault" &&
					!state.value("loop", true) && state.value("rootMotion", false))
					++vaultStates;
			}
		}
		vaultGraphValid = !containsMotionMatching && vaultStates == 1;
	}
	bool hasVaultEnterRule = false;
	bool hasVaultExitRule = false;
	for (const auto& rule : animator.value("graphSetTransitions", nlohmann::ordered_json::object())
		.value("rules", nlohmann::ordered_json::array()))
	{
		const auto policy = rule.value("policy", nlohmann::ordered_json::object());
		const bool rootMotionIncoming =
			policy.value("rootMotion", std::string{}) == "incomingOnly" &&
			policy.value("phase", std::string{}) == "restart";
		hasVaultEnterRule = hasVaultEnterRule || (rootMotionIncoming &&
			rule.value("from", std::string{}) == "graph-set-default" &&
			rule.value("to", std::string{}) == "graph-set-vault");
		hasVaultExitRule = hasVaultExitRule || (rootMotionIncoming &&
			rule.value("from", std::string{}) == "graph-set-vault" &&
			rule.value("to", std::string{}) == "graph-set-default");
	}

	VansGraphics::Skeleton sceneSkeleton;
	if (!LoadContractSkeletonFromModel(
		projectRoot / "Assets/Models/SKM_UEFN_Mannequin.fbx", sceneSkeleton, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(sceneSkeleton.bones.size() == vaultSkeleton.bones.size(),
		"DemoHall UEFN model and vault clip use different skeleton sizes")) return false;

	VansGraphics::AnimatorAssetData animatorAsset;
	if (!VansGraphics::VansAnimatorIO::Load(
		(projectRoot / "Assets/MotionMatchDataBase/UEFN_Mannequin.vanimator").string(), animatorAsset))
		return ExpectGAF(false, "DemoHall UEFN Animator definition could not be loaded for vault");
	animatorAsset.defaultGraphSetId = "graph-set-vault";
	animatorAsset.graphSets.erase(std::remove_if(
		animatorAsset.graphSets.begin(), animatorAsset.graphSets.end(),
		[](const VansGraphics::VansAnimationGraphSetDefinition& graphSet)
		{
			return graphSet.id != "graph-set-vault";
		}), animatorAsset.graphSets.end());
	animatorAsset.graphs.erase(std::remove_if(
		animatorAsset.graphs.begin(), animatorAsset.graphs.end(),
		[](const VansGraphics::AnimatorGraphAsset& graph)
		{
			return graph.id != "graph-vault" && graph.id != "graph-target-post-process";
		}), animatorAsset.graphs.end());
	animatorAsset.graphSetTransitionRules.clear();
	animatorAsset.clipRefs.erase(std::remove_if(
		animatorAsset.clipRefs.begin(), animatorAsset.clipRefs.end(),
		[](const VansGraphics::AnimatorClipRef& ref)
		{
			return ref.name != "Vault";
		}), animatorAsset.clipRefs.end());
	VansGraphics::VansAnimatorRuntimeCompileOptions compileOptions;
	compileOptions.enableTargetPostProcess = true;
	compileOptions.enableRootMotion = true;
	compileOptions.queryProfileResolver = [](
		const std::string&, std::uint32_t& collisionMask, std::string&)
	{
		collisionMask = 0xFFFFFFFFu;
		return true;
	};
	compileOptions.rigResolver = [&projectRoot](
		const std::string&, std::string& resolveError)
	{
		return LoadRigForContract(
			projectRoot / "Assets/AnimationRigs/UEFN.vanimrig", resolveError);
	};
	auto vaultController = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
		animatorAsset, sceneSkeleton,
		[&projectRoot](const VansGraphics::AnimatorClipRef& ref,
			std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			std::string& resolveError)
		{
			return LoadAnimationClipAssetForContract(
				projectRoot / ref.pathHint, clip, resolveError);
		},
		ProjectMaskResolverForContract(projectRoot),
		compileOptions, error);
	if (!ExpectGAF(vaultController != nullptr, error.c_str())) return false;
	vaultController->Play();
	vaultController->Update(0.0f, sceneSkeleton);
	float runtimeRootTravel = 0.0f;
	for (int frame = 0; frame < 36; ++frame)
	{
		vaultController->Update(1.0f / 30.0f, sceneSkeleton);
		if (vaultController->HasRootMotionDelta())
			runtimeRootTravel += glm::length(vaultController->GetRootMotionDelta());
	}
	if (!ExpectGAF(vaultController->GetCurrentStateName() == "Vault" &&
		vaultController->GetCurrentPlayTime() > 1.1f && runtimeRootTravel > 50.0f,
		"DemoHall vault Graph did not evaluate its root-motion clip at runtime")) return false;

	nlohmann::ordered_json scene;
	if (!Vans::VansJsonFileStorage::Read(projectRoot / "Scenes/DemoHall.json", scene, error))
		return ExpectGAF(false, error.c_str());
	int configuredCharacters = 0;
	for (const auto& entity : scene.value("entities", nlohmann::ordered_json::array()))
	{
		const std::string entityId = entity.value("id", std::string{});
		if (entityId != "4186c86d-7c0a-4556-8077-d1f80ebc1da5" &&
			entityId != "38dbe7af-653a-4aeb-bfa7-1ca72e2b972c") continue;
		bool animationRoutesRootMotion = false;
		bool hasCct = false;
		bool hasVaultScript = false;
		for (const auto& component : entity.value("components", nlohmann::ordered_json::array()))
		{
			const auto data = component.value("data", nlohmann::ordered_json::object());
			const std::string type = component.value("type", std::string{});
			if (type == "Animation")
			{
				const auto motionModel = data.value("motion_matching", nlohmann::ordered_json::object())
					.value("motion_model", nlohmann::ordered_json::object());
				animationRoutesRootMotion = data.value("root_motion", false) &&
					motionModel.value("drive_mode", std::string{}) == "root_motion" &&
					std::abs(motionModel.value("root_motion_to_world_scale", 0.0f) - 0.01f) < 0.0001f;
			}
			else if (type == "CharacterController")
				hasCct = true;
			else if (type == "Script" &&
				data.value("entry", std::string{}) == "PlayerVaultController")
			{
				const auto fields = data.value("fields", nlohmann::ordered_json::object());
				hasVaultScript = fields.value("vaultGraphSetId", std::string{}) == "graph-set-vault" &&
					fields.value("locomotionGraphSetId", std::string{}) == "graph-set-default" &&
					std::abs(fields.value("vaultDuration", 0.0f) - 1.6f) < 0.001f;
			}
		}
		if (animationRoutesRootMotion && hasCct && hasVaultScript) ++configuredCharacters;
	}
	std::string script;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Scripts/forest_lua_behaviors.lua", script, error))
		return ExpectGAF(false, error.c_str());
	const std::size_t vaultScriptBegin = script.find("M.PlayerVaultController");
	const std::size_t vaultScriptEnd = script.find("M.RuntimeStartGame", vaultScriptBegin);
	const std::string vaultScript = vaultScriptBegin != std::string::npos
		? script.substr(vaultScriptBegin, vaultScriptEnd - vaultScriptBegin) : std::string{};
	return ExpectGAF(foundVaultClip && foundVaultSet && vaultGraphValid &&
		hasVaultEnterRule && hasVaultExitRule && configuredCharacters == 2 &&
		vaultScript.find("is_key_pressed(\"V\")") != std::string::npos &&
		vaultScript.find("set_root_motion_enabled(true)") != std::string::npos &&
		vaultScript.find("switch_graph_set") != std::string::npos &&
		vaultScript.find("self.vaultElapsed >= self.vaultDuration") != std::string::npos &&
		script.find("character_state.fullBodyActionActive") != std::string::npos &&
		script.find("character_state.attackActive") == std::string::npos,
		"DemoHall vault is not wired through input, Graph Set, root motion, and CCT ownership");
}

static bool RunDemoHallWhisperAIContractForProject(const std::filesystem::path& projectRoot)
{
	namespace fs = std::filesystem;
	const auto workspace = projectRoot.parent_path();
	const fs::path whisperRoot = projectRoot / "Assets/Characters/Whisper";
	std::string error;

	VansGraphics::Skeleton modelSkeleton;
	if (!LoadContractSkeletonFromModel(
		whisperRoot / "Models/SK_Whisper.glb", modelSkeleton, error))
		return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(modelSkeleton.bones.size() == 68 &&
		modelSkeleton.boneNameToIndex.find("root") != modelSkeleton.boneNameToIndex.end() &&
		modelSkeleton.boneNameToIndex.find("pelvis") != modelSkeleton.boneNameToIndex.end() &&
		modelSkeleton.boneNameToIndex.find("head") != modelSkeleton.boneNameToIndex.end() &&
		modelSkeleton.boneNameToIndex.find("foot_l") != modelSkeleton.boneNameToIndex.end() &&
		modelSkeleton.boneNameToIndex.find("foot_r") != modelSkeleton.boneNameToIndex.end() &&
		modelSkeleton.boneNameToIndex.find("ball_l") != modelSkeleton.boneNameToIndex.end() &&
		modelSkeleton.boneNameToIndex.find("ball_r") != modelSkeleton.boneNameToIndex.end(),
		"DemoHall Whisper model did not retain its weighted 68-bone skeleton")) return false;
	std::vector<glm::mat4> whisperBindGlobals(
		modelSkeleton.bones.size(), glm::mat4(1.0f));
	for (int bone : modelSkeleton.topologicalOrder)
	{
		whisperBindGlobals[static_cast<std::size_t>(bone)] =
			modelSkeleton.bones[static_cast<std::size_t>(bone)].localTransform;
		const int parent = modelSkeleton.bones[static_cast<std::size_t>(bone)].parentIndex;
		if (parent >= 0)
			whisperBindGlobals[static_cast<std::size_t>(bone)] =
				whisperBindGlobals[static_cast<std::size_t>(parent)] *
				whisperBindGlobals[static_cast<std::size_t>(bone)];
	}
	const auto bindPosition = [&whisperBindGlobals](int bone)
	{
		return glm::vec3(whisperBindGlobals[static_cast<std::size_t>(bone)][3]);
	};
	glm::vec3 whisperAuthoredToeForward =
		(bindPosition(modelSkeleton.boneNameToIndex.at("ball_l")) -
		 bindPosition(modelSkeleton.boneNameToIndex.at("foot_l"))) +
		(bindPosition(modelSkeleton.boneNameToIndex.at("ball_r")) -
		 bindPosition(modelSkeleton.boneNameToIndex.at("foot_r")));
	whisperAuthoredToeForward.y = 0.0f;
	if (!ExpectGAF(glm::length(whisperAuthoredToeForward) > 1.0e-4f,
		"DemoHall Whisper bind pose does not expose a stable anatomical forward")) return false;
	whisperAuthoredToeForward = glm::normalize(whisperAuthoredToeForward);

	struct ClipExpectation
	{
		const char* file;
		float duration;
	};
	static constexpr ClipExpectation Clips[] = {
		{ "Anim_WhisperDead_Unreal_Take.vclip", 0.1f },
		{ "anima_whisper_sittoidle_Unreal_Take.vclip", 3.0f },
		{ "Anim_Whisper_Idle1_Unreal_Take.vclip", 1.9f },
		{ "Anim_Whisper_Idle2_Unreal_Take.vclip", 11.266666f },
		{ "Anim_Whisper_Idle3_Unreal_Take.vclip", 1.833333f },
		{ "Anim_Whisper_Idle4_Unreal_Take.vclip", 11.266666f },
		{ "Anim_Whisper_Walk1_Unreal_Take.vclip", 1.366667f },
		{ "Anim_Whisper_Walk2_Unreal_Take.vclip", 1.333333f },
		{ "Anim_Whisper_Walk_Back_Unreal_Take.vclip", 1.366667f },
		{ "Anim_Whisper_Walk_Left_Unreal_Take.vclip", 1.266667f },
		{ "Anim_Whisper_Walk_Right_Unreal_Take.vclip", 1.266667f },
		{ "Anim_Whisper_Run_Unreal_Take.vclip", 0.633333f },
		{ "Anim_Whisper_Attack1_Unreal_Take.vclip", 1.833333f },
		{ "Anim_Whisper_Attack2_Unreal_Take.vclip", 1.733333f },
		{ "Anim_Whisper_Attack3_Unreal_Take.vclip", 2.1f },
		{ "Anim_Whisper_Taking_Damage1_Unreal_Take.vclip", 1.333333f },
		{ "Anim_Whisper_Taking_Damage2_Unreal_Take.vclip", 0.866667f },
		{ "Anim_Whisper_Death_Unreal_Take.vclip", 2.166667f },
	};
	for (const auto& expected : Clips)
	{
		VansGraphics::VansAnimationClip clip;
		VansGraphics::Skeleton clipSkeleton;
		if (!VansGraphics::VansAnimationClipIO::Load(
			(whisperRoot / "Animations" / expected.file).string(), clip, clipSkeleton))
			return ExpectGAF(false, "DemoHall Whisper preview clip could not be loaded");
		if (!ExpectGAF(std::abs(clip.duration - expected.duration) < 0.002f &&
			clipSkeleton.bones.size() == modelSkeleton.bones.size() &&
			clip.boneKeyframes.size() == modelSkeleton.bones.size(),
			"DemoHall Whisper preview clip duration or skeleton binding changed")) return false;
		for (std::size_t bone = 0; bone < modelSkeleton.bones.size(); ++bone)
			if (!ExpectGAF(clipSkeleton.bones[bone].name == modelSkeleton.bones[bone].name,
				"DemoHall Whisper clip bone order does not match its model")) return false;
		const int spineIndex = modelSkeleton.boneNameToIndex.at("spine_01");
		const auto& spineKeys = clip.boneKeyframes[static_cast<std::size_t>(spineIndex)];
		const glm::vec3 spineBind = glm::vec3(
			modelSkeleton.bones[static_cast<std::size_t>(spineIndex)].localTransform[3]);
		const bool spineTranslationIsValid = !spineKeys.empty() &&
			std::isfinite(spineKeys.front().position.x) &&
			std::isfinite(spineKeys.front().position.y) &&
			std::isfinite(spineKeys.front().position.z) &&
			glm::length(spineKeys.front().position - spineBind) < 0.001f;
		if (!ExpectGAF(spineTranslationIsValid,
			"DemoHall Whisper clip coordinates do not match the glTF skeleton space")) return false;
		if (std::string(expected.file) == "Anim_Whisper_Idle1_Unreal_Take.vclip" &&
			!ExpectGAF(std::abs(spineKeys.front().rotation.y + 0.1038613f) < 0.001f &&
				std::abs(spineKeys.front().rotation.z - 0.0059622f) < 0.001f,
				"DemoHall Whisper clip rotation axes do not match the glTF skeleton space")) return false;
	}

	const auto sampleWhisperClipGlobals = [&whisperRoot, &modelSkeleton](
		const char* file, float requestedTime, std::vector<glm::mat4>& outGlobals)
	{
		VansGraphics::VansAnimationClip clip;
		VansGraphics::Skeleton clipSkeleton;
		if (!VansGraphics::VansAnimationClipIO::Load(
			(whisperRoot / "Animations" / file).string(), clip, clipSkeleton)) return false;
		VansGraphics::VansAnimationSampleRequest request;
		request.currentTime = std::min(requestedTime, std::max(0.0f, clip.duration - 0.0001f));
		request.endTime = clip.duration;
		request.loop = false;
		VansGraphics::VansPosePayload pose;
		if (!VansGraphics::VansAnimationSampler::Sample(
			clip, modelSkeleton, request, pose)) return false;
		outGlobals.assign(modelSkeleton.bones.size(), glm::mat4(1.0f));
		for (std::size_t bone = 0; bone < outGlobals.size(); ++bone)
			outGlobals[bone] = VansGraphics::VansPoseMath::Compose(pose.localPose[bone]);
		for (int bone : modelSkeleton.topologicalOrder)
		{
			const int parent = modelSkeleton.bones[static_cast<std::size_t>(bone)].parentIndex;
			if (parent >= 0)
				outGlobals[static_cast<std::size_t>(bone)] =
					outGlobals[static_cast<std::size_t>(parent)] *
					outGlobals[static_cast<std::size_t>(bone)];
		}
		return true;
	};
	std::vector<glm::mat4> sitEndGlobals;
	std::vector<glm::mat4> idleStartGlobals;
	std::vector<glm::mat4> walkStartGlobals;
	if (!sampleWhisperClipGlobals(
		"anima_whisper_sittoidle_Unreal_Take.vclip", 3.0f, sitEndGlobals) ||
		!sampleWhisperClipGlobals(
			"Anim_Whisper_Idle1_Unreal_Take.vclip", 0.0f, idleStartGlobals) ||
		!sampleWhisperClipGlobals(
			"Anim_Whisper_Walk1_Unreal_Take.vclip", 0.0f, walkStartGlobals))
		return ExpectGAF(false, "DemoHall Whisper facing diagnostic clips could not be sampled");
	const auto rotationDifferenceDegrees = [](const glm::mat4& lhs, const glm::mat4& rhs)
	{
		const glm::quat lhsRotation = glm::normalize(glm::quat_cast(glm::mat3(lhs)));
		const glm::quat rhsRotation = glm::normalize(glm::quat_cast(glm::mat3(rhs)));
		const float cosine = glm::clamp(std::abs(glm::dot(lhsRotation, rhsRotation)), 0.0f, 1.0f);
		return 2.0f * std::acos(cosine) * 57.2957795f;
	};
	const int rootIndex = modelSkeleton.boneNameToIndex.at("root");
	const int pelvisIndex = modelSkeleton.boneNameToIndex.at("pelvis");
	const float sitToIdleRootDelta = rotationDifferenceDegrees(
			sitEndGlobals[static_cast<std::size_t>(rootIndex)],
			idleStartGlobals[static_cast<std::size_t>(rootIndex)]);
	const float sitToIdlePelvisDelta = rotationDifferenceDegrees(
			sitEndGlobals[static_cast<std::size_t>(pelvisIndex)],
			idleStartGlobals[static_cast<std::size_t>(pelvisIndex)]);
	const float sitToWalkRootDelta = rotationDifferenceDegrees(
			sitEndGlobals[static_cast<std::size_t>(rootIndex)],
			walkStartGlobals[static_cast<std::size_t>(rootIndex)]);
	const float sitToWalkPelvisDelta = rotationDifferenceDegrees(
			sitEndGlobals[static_cast<std::size_t>(pelvisIndex)],
			walkStartGlobals[static_cast<std::size_t>(pelvisIndex)]);
	std::cout << "[GAF] Whisper facing deltas: SitEnd->IdleStart root="
		<< sitToIdleRootDelta << " pelvis=" << sitToIdlePelvisDelta
		<< " SitEnd->WalkStart root=" << sitToWalkRootDelta
		<< " pelvis=" << sitToWalkPelvisDelta << '\n';
	if (!ExpectGAF(sitToIdleRootDelta < 0.1f && sitToIdlePelvisDelta < 1.0f &&
		sitToWalkRootDelta < 0.1f && sitToWalkPelvisDelta < 20.0f,
		"DemoHall Whisper stand-up, Idle, and Walk clips do not share one facing basis"))
	{
		return false;
	}

	VansGraphics::VansAnimationClip deformationClip;
	VansGraphics::Skeleton deformationClipSkeleton;
	if (!VansGraphics::VansAnimationClipIO::Load(
		(whisperRoot / "Animations/Anim_Whisper_Idle1_Unreal_Take.vclip").string(),
		deformationClip, deformationClipSkeleton))
		return ExpectGAF(false, "DemoHall Whisper deformation clip could not be loaded");
	VansGraphics::VansAnimationSampleRequest sampleRequest;
	sampleRequest.currentTime = 0.5f;
	sampleRequest.endTime = deformationClip.duration;
	sampleRequest.loop = true;
	VansGraphics::VansPosePayload sampledPose;
	if (!VansGraphics::VansAnimationSampler::Sample(
		deformationClip, modelSkeleton, sampleRequest, sampledPose))
		return ExpectGAF(false, "DemoHall Whisper deformation pose could not be sampled");
	std::vector<glm::mat4> deformationGlobals(modelSkeleton.bones.size(), glm::mat4(1.0f));
	for (std::size_t bone = 0; bone < deformationGlobals.size(); ++bone)
		deformationGlobals[bone] = VansGraphics::VansPoseMath::Compose(sampledPose.localPose[bone]);
	for (int bone : modelSkeleton.topologicalOrder)
	{
		const int parent = modelSkeleton.bones[static_cast<std::size_t>(bone)].parentIndex;
		if (parent >= 0)
			deformationGlobals[static_cast<std::size_t>(bone)] =
				deformationGlobals[static_cast<std::size_t>(parent)] *
				deformationGlobals[static_cast<std::size_t>(bone)];
	}
	VansGraphics::BoneMatricesSSBO deformationMatrices{};
	for (glm::mat4& matrix : deformationMatrices.boneMatrices)
		matrix = glm::mat4(1.0f);
	for (std::size_t bone = 0; bone < modelSkeleton.bones.size(); ++bone)
		deformationMatrices.boneMatrices[bone] = deformationGlobals[bone] *
			modelSkeleton.bones[bone].offsetMatrix;

	Vans::VansAssetMeta whisperModelMeta;
	if (!Vans::VansAssetMetaStorage::Load(
		whisperRoot / "Models/SK_Whisper.glb.meta", whisperModelMeta, error))
		return ExpectGAF(false, error.c_str());
	VansGraphics::VansAnimationPreviewRenderer deformationPreview;
	if (!deformationPreview.PrepareCpu(
		whisperRoot / "Models/SK_Whisper.glb", 1.0f,
		Vans::ReadSkeletalMeshImportSettings(whisperModelMeta), error) ||
		!deformationPreview.RasterizeFrame(
			deformationMatrices, {}, glm::vec3(0.0f), {}, error))
		return ExpectGAF(false, error.c_str());
	const auto& deformationStats = deformationPreview.GetStats();
	std::cout << "[GAF] Whisper skin stats: vertices=" << deformationStats.vertexCount
		<< " unbound=" << deformationStats.unboundVertexCount
		<< " invalidInfluences=" << deformationStats.invalidBoneInfluenceCount
		<< " nonFiniteWeights=" << deformationStats.nonFiniteBoneWeightCount
		<< " maxWeightSumError=" << deformationStats.maxBoneWeightSumError
		<< " invalidDeformed=" << deformationStats.invalidDeformedVertexCount
		<< " radiusRatio=" << deformationStats.deformedRadiusRatio << '\n';
	if (!ExpectGAF(deformationStats.unboundVertexCount == 0 &&
		deformationStats.invalidBoneInfluenceCount == 0 &&
		deformationStats.nonFiniteBoneWeightCount == 0 &&
		deformationStats.maxBoneWeightSumError < 1.0e-5f &&
		deformationStats.invalidDeformedVertexCount == 0 &&
		deformationStats.deformedRadiusRatio > 0.8f &&
		deformationStats.deformedRadiusRatio < 1.25f,
		"DemoHall Whisper asset contains invalid weights or produces exploded CPU skinning")) return false;

	VansGraphics::AnimatorAssetData whisperAnimatorAsset;
	if (!VansGraphics::VansAnimatorIO::Load(
		(whisperRoot / "Animation/Whisper.vanimator").string(), whisperAnimatorAsset))
		return ExpectGAF(false, "DemoHall Whisper Animator definition could not be loaded");
	VansGraphics::VansAnimatorRuntimeCompileOptions whisperCompileOptions;
	whisperCompileOptions.enableTargetPostProcess = false;
	whisperCompileOptions.enableRootMotion = false;
	whisperCompileOptions.rigResolver = [&whisperRoot](
		const std::string&, std::string& resolveError)
	{
		return LoadRigForContract(
			whisperRoot / "Animation/Whisper.vanimrig", resolveError);
	};
	auto whisperController = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
		whisperAnimatorAsset, modelSkeleton,
		[&projectRoot](const VansGraphics::AnimatorClipRef& ref,
			std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			std::string& resolveError)
		{
			return LoadAnimationClipAssetForContract(
				projectRoot / ref.pathHint, clip, resolveError);
		},
		[](const VansGraphics::VansAnimationLayerDefinition&,
			std::shared_ptr<const VansGraphics::VansBoneMaskAsset>&,
			std::string& resolveError)
		{
			resolveError = "DemoHall Whisper base layer unexpectedly requested a Bone Mask";
			return false;
		},
		whisperCompileOptions, error);
	if (!ExpectGAF(whisperController != nullptr, error.c_str())) return false;
	const auto& whisperParameters = whisperController->GetParameters();
	const auto whisperWakeParameter = whisperParameters.find("WakeUp");
	const bool demoHallHasWakeTrigger = whisperWakeParameter != whisperParameters.end() &&
		whisperWakeParameter->second.type == VansGraphics::AnimatorParamType::Trigger;
	whisperController->Play();
	whisperController->Update(0.0f, modelSkeleton);
	const bool demoHallBeganDead = whisperController->GetCurrentStateName() == "Dead";
	if (!deformationPreview.RasterizeFrame(
		whisperController->GetBoneMatricesSSBO(), {}, glm::vec3(0.0f), {}, error))
		return ExpectGAF(false, error.c_str());
	const VansGraphics::VansAnimationPreviewRenderStats deadPreviewStats =
		deformationPreview.GetStats();
	std::cout << "[GAF] Whisper Dead preview: renderedTriangles="
		<< deadPreviewStats.renderedTriangleCount
		<< " invalidDeformed=" << deadPreviewStats.invalidDeformedVertexCount
		<< " boundsMin=(" << deadPreviewStats.deformedBoundsMin.x << ','
		<< deadPreviewStats.deformedBoundsMin.y << ','
		<< deadPreviewStats.deformedBoundsMin.z << ") boundsMax=("
		<< deadPreviewStats.deformedBoundsMax.x << ','
		<< deadPreviewStats.deformedBoundsMax.y << ','
		<< deadPreviewStats.deformedBoundsMax.z << ") radiusRatio="
		<< deadPreviewStats.deformedRadiusRatio << '\n';
	whisperController->Update(0.5f, modelSkeleton);
	const bool demoHallLoopedDead = whisperController->GetCurrentStateName() == "Dead";
	whisperController->SetTrigger("WakeUp");
	whisperController->Update(0.0f, modelSkeleton);
	const bool demoHallEnteredSitToIdle =
		whisperController->GetCurrentStateName() == "SitToIdle";
	for (int frame = 0; frame < 90; ++frame)
		whisperController->Update(1.0f / 60.0f, modelSkeleton);
	if (!deformationPreview.RasterizeFrame(
		whisperController->GetBoneMatricesSSBO(), {}, glm::vec3(0.0f), {}, error))
		return ExpectGAF(false, error.c_str());
	const VansGraphics::VansAnimationPreviewRenderStats sitToIdlePreviewStats =
		deformationPreview.GetStats();
	std::cout << "[GAF] Whisper SitToIdle preview: renderedTriangles="
		<< sitToIdlePreviewStats.renderedTriangleCount
		<< " invalidDeformed=" << sitToIdlePreviewStats.invalidDeformedVertexCount
		<< " radiusRatio=" << sitToIdlePreviewStats.deformedRadiusRatio << '\n';
	// 按正常帧推进等待非循环片段和过渡完成，避免把片段结束时刻等同于状态切换完成。
	for (int frame = 0; frame < 120 && whisperController->GetCurrentStateName() != "Idle1"; ++frame)
		whisperController->Update(1.0f / 60.0f, modelSkeleton);
	const bool demoHallEnteredIdle = whisperController->GetCurrentStateName() == "Idle1";
	whisperController->Update(0.5f, modelSkeleton);
	if (!deformationPreview.RasterizeFrame(
		whisperController->GetBoneMatricesSSBO(), {}, glm::vec3(0.0f), {}, error))
		return ExpectGAF(false, error.c_str());
	const auto& controllerStats = deformationPreview.GetStats();
	// Idle 的进入包含混合时间；独立采样必须使用运行时同一片段相位。
	sampleRequest.currentTime = whisperController->GetNormalizedTime() * deformationClip.duration;
	if (!VansGraphics::VansAnimationSampler::Sample(deformationClip, modelSkeleton, sampleRequest, sampledPose))
		return ExpectGAF(false, "Whisper current Idle phase could not be independently sampled");
	for (std::size_t bone = 0; bone < deformationGlobals.size(); ++bone)
		deformationGlobals[bone] = VansGraphics::VansPoseMath::Compose(sampledPose.localPose[bone]);
	for (int bone : modelSkeleton.topologicalOrder)
	{
		const int parent = modelSkeleton.bones[static_cast<std::size_t>(bone)].parentIndex;
		if (parent >= 0) deformationGlobals[static_cast<std::size_t>(bone)] =
			deformationGlobals[static_cast<std::size_t>(parent)] * deformationGlobals[static_cast<std::size_t>(bone)];
	}
	for (std::size_t bone = 0; bone < modelSkeleton.bones.size(); ++bone)
		deformationMatrices.boneMatrices[bone] = deformationGlobals[bone] * modelSkeleton.bones[bone].offsetMatrix;
	float maxControllerMatrixDiff = 0.0f;
	for (std::size_t bone = 0; bone < modelSkeleton.bones.size(); ++bone)
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				maxControllerMatrixDiff = std::max(maxControllerMatrixDiff,
					std::abs(whisperController->GetBoneMatricesSSBO().boneMatrices[bone][column][row]
						- deformationMatrices.boneMatrices[bone][column][row]));
	std::cout << "[GAF] Whisper runtime flags: wake=" << demoHallHasWakeTrigger << " beganDead=" << demoHallBeganDead
		<< " loopedDead=" << demoHallLoopedDead << " enteredSitToIdle=" << demoHallEnteredSitToIdle
		<< " enteredIdle=" << demoHallEnteredIdle << " current=" << whisperController->GetCurrentStateName()
		<< " idleRadiusRatio=" << controllerStats.deformedRadiusRatio << " invalid=" << controllerStats.invalidDeformedVertexCount
		<< " maxMatrixDiff=" << maxControllerMatrixDiff << '\n';
	if (!ExpectGAF(demoHallHasWakeTrigger && demoHallBeganDead && demoHallLoopedDead &&
		deadPreviewStats.renderedTriangleCount > 0 &&
		deadPreviewStats.invalidDeformedVertexCount == 0 &&
		deadPreviewStats.deformedRadiusRatio > 0.8f &&
		deadPreviewStats.deformedRadiusRatio < 2.0f &&
		demoHallEnteredSitToIdle && demoHallEnteredIdle &&
		sitToIdlePreviewStats.renderedTriangleCount > 0 &&
		sitToIdlePreviewStats.invalidDeformedVertexCount == 0 &&
		sitToIdlePreviewStats.deformedRadiusRatio > 0.8f &&
		sitToIdlePreviewStats.deformedRadiusRatio < 2.0f &&
		whisperController->GetCurrentStateName() == "Idle1" &&
		controllerStats.invalidDeformedVertexCount == 0 &&
		controllerStats.deformedRadiusRatio > 0.8f &&
		controllerStats.deformedRadiusRatio < 1.25f &&
		maxControllerMatrixDiff < 1.0e-5f,
		"DemoHall Whisper runtime controller produced invalid or exploded skinning")) return false;
	const VansGraphics::VansCompiledAnimationRig* whisperRig = whisperController->GetAnimationRig();
	if (!ExpectGAF(whisperRig &&
		glm::dot(whisperRig->modelForward, whisperAuthoredToeForward) > 0.9999f,
		"DemoHall Whisper Rig forward does not match the skeleton toe direction"))
	{
		return false;
	}
	whisperController->SetInt("MoveState", 1);
	whisperController->Update(0.13f, modelSkeleton);
	const bool demoHallEnteredWalk = whisperController->GetCurrentStateName() == "Walk1";
	whisperController->SetInt("MoveState", 2);
	whisperController->Update(0.13f, modelSkeleton);
	const bool demoHallEnteredRun = whisperController->GetCurrentStateName() == "Run";
	whisperController->SetInt("MoveState", 0);
	whisperController->Update(0.13f, modelSkeleton);
	if (!ExpectGAF(demoHallEnteredWalk && demoHallEnteredRun &&
		whisperController->GetCurrentStateName() == "Idle1",
		"DemoHall Whisper MoveState does not route Idle, Walk, and Run")) return false;
	nlohmann::ordered_json animator;
	if (!Vans::VansJsonFileStorage::Read(
		whisperRoot / "Animation/Whisper.vanimator", animator, error))
		return ExpectGAF(false, error.c_str());
	int stateCount = 0;
	int transitionCount = 0;
	bool containsMotionMatching = false;
	bool allStatesDisableRootMotion = true;
	bool defaultsToDead = false;
	for (const auto& graph : animator.value("graphs", nlohmann::ordered_json::array()))
		for (const auto& node : graph.value("graph", nlohmann::ordered_json::object())
			.value("nodes", nlohmann::ordered_json::array()))
		{
			containsMotionMatching = containsMotionMatching ||
				node.value("type", std::string{}) == "MotionMatching";
			const auto properties = node.value("properties", nlohmann::ordered_json::object());
			defaultsToDead = defaultsToDead ||
				properties.value("defaultState", std::string{}) == "Dead";
			for (const auto& state : properties.value("states", nlohmann::ordered_json::array()))
			{
				++stateCount;
				allStatesDisableRootMotion = allStatesDisableRootMotion &&
					!state.value("rootMotion", true);
			}
			transitionCount += static_cast<int>(
				properties.value("transitions", nlohmann::ordered_json::array()).size());
		}
	bool hasMoveParameter = false;
	bool hasWakeParameter = false;
	for (const auto& parameter : animator.value("parameters", nlohmann::ordered_json::array()))
	{
		hasMoveParameter = hasMoveParameter ||
			(parameter.value("name", std::string{}) == "MoveState" &&
			parameter.value("type", std::string{}) == "int" &&
			parameter.value("default", -1) == 0);
		hasWakeParameter = hasWakeParameter ||
			(parameter.value("name", std::string{}) == "WakeUp" &&
			parameter.value("type", std::string{}) == "trigger");
	}
	if (!ExpectGAF(animator.value("clips", nlohmann::ordered_json::array()).size() == 18 &&
		animator.value("graphs", nlohmann::ordered_json::array()).size() == 1 &&
		stateCount == 18 && transitionCount == 8 && defaultsToDead &&
		hasMoveParameter && hasWakeParameter &&
		!containsMotionMatching && allStatesDisableRootMotion,
		"DemoHall Whisper animator is not the Dead-gated gameplay locomotion graph")) return false;

	nlohmann::ordered_json material;
	if (!Vans::VansJsonFileStorage::Read(
		whisperRoot / "Materials/Whisper_Body.mat", material, error))
		return ExpectGAF(false, error.c_str());
	const auto textures = material.value("textures", nlohmann::ordered_json::object());
	if (!ExpectGAF(material.at("shader").at("guid") == Vans::VansBuiltInAssetCatalog::LitShader &&
		textures.size() == 5 &&
		fs::is_regular_file(whisperRoot / "Textures/Whisper_Body_Albedo.png") &&
		fs::is_regular_file(whisperRoot / "Textures/Whisper_Body_Normal.png") &&
		fs::is_regular_file(whisperRoot / "Textures/Whisper_Body_AO.png") &&
		fs::is_regular_file(whisperRoot / "Textures/Whisper_Body_Metallic.png") &&
		fs::is_regular_file(whisperRoot / "Textures/Whisper_Body_Roughness.png"),
		"DemoHall Whisper PBR material or imported textures are incomplete")) return false;

	nlohmann::ordered_json projectConfig, scene;
	if (!Vans::VansJsonFileStorage::Read(projectRoot / "ForestProject.json", projectConfig, error) ||
		!Vans::VansJsonFileStorage::Read(projectRoot / projectConfig.at("defaultScene").get<std::string>(), scene, error))
		return ExpectGAF(false, error.c_str());
	bool foundWhisper = false;
	glm::vec3 whisperPosition(0.0f);
	std::vector<glm::vec3> playerPositions;
	for (const auto& entity : scene.value("entities", nlohmann::ordered_json::array()))
	{
		const bool isWhisperEntity = entity.value("id", std::string{}) ==
			"d21cfc31-dba5-44cb-a271-f0f2c20cded1" &&
			entity.value("name", std::string{}) == "Whisper";
		const auto position = entity.value("components", nlohmann::ordered_json::array());
		glm::vec3 entityPosition(0.0f);
		bool hasTransform = false;
		bool playerTargetTag = false;
		for (const auto& component : position)
		{
			const auto data = component.value("data", nlohmann::ordered_json::object());
			if (component.value("type", std::string{}) == "Transform")
			{
				const auto values = data.value("position", nlohmann::ordered_json::array());
				if (values.size() == 3)
				{
					entityPosition = glm::vec3(values[0].get<float>(),
						values[1].get<float>(), values[2].get<float>());
					hasTransform = true;
				}
			}
			else if (component.value("type", std::string{}) == "ActionHost")
				for (const auto& initializer : data.value(
					"initializers", nlohmann::ordered_json::array()))
					playerTargetTag = playerTargetTag ||
						initializer.value("type", std::string{}) ==
							"Gameplay.Tags.Initialize" &&
						initializer.value("inputs", nlohmann::ordered_json::object())
							.value("tag", std::string{}) == "Target.Character.Player";
		}
		if (hasTransform && playerTargetTag) playerPositions.push_back(entityPosition);
		if (!isWhisperEntity) continue;
		bool hasModel = false;
		bool hasAnimation = false;
		bool hasCharacterController = false;
		bool hasNavigationAgent = false;
		bool hasAIAgent = false;
		bool hasPreviewScript = false;
		whisperPosition = entityPosition;
		for (const auto& component : entity.value("components", nlohmann::ordered_json::array()))
		{
			const std::string type = component.value("type", std::string{});
			const auto data = component.value("data", nlohmann::ordered_json::object());
			if (type == "ModelRenderer")
				hasModel = component.value("enabled", false) &&
					data.value("model", nlohmann::ordered_json::object())
					.value("guid", std::string{}) == "d08d594d-f68c-4497-8663-c85a4695f2d6";
			else if (type == "Animation")
				hasAnimation = component.value("enabled", false) &&
					data.value("mesh_group", std::string{}) == "Whisper" &&
					!data.value("root_motion", true) &&
					data.value("auto_play", false) && !data.contains("motion_matching") &&
					data.value("animator", nlohmann::ordered_json::object())
						.value("guid", std::string{}) == "ec68421a-fff2-4db4-82c4-00cbb052c84c" &&
					data.value("rig", nlohmann::ordered_json::object())
						.value("guid", std::string{}) == "873c655f-18a8-4aea-8632-ff095e6cc7cc";
			else if (type == "CharacterController")
				hasCharacterController = component.value("enabled", false) &&
					data.value("layer", std::string{}) == "Enemy" &&
					std::abs(data.value("radius", 0.0f) - 0.35f) < 0.001f;
			else if (type == "NavigationAgent")
				hasNavigationAgent = component.value("enabled", false) &&
                    data.value("mapId",std::string{})=="World" && data.value("profileId",std::string{})=="Humanoid" &&
                    data.value("queryFilter",std::string{})=="Default" && !data.contains("navigationMesh") && !data.contains("stoppingDistance") &&
					std::abs(data.value("maxSpeed", 0.0f) - 1.5f) < 0.001f &&
					std::abs(data.value("acceleration", 0.0f) - 6.0f) < 0.001f &&
					std::abs(data.value("repathInterval", 0.0f) - 0.25f) < 0.001f &&
					std::abs(data.value("targetMoveThreshold", 0.0f) - 0.75f) < 0.001f &&
					std::abs(data.value("forceRepathDistance", 0.0f) - 6.0f) < 0.001f;
			else if (type == "AIAgent")
			{
				const auto facing = data.value("facing", nlohmann::ordered_json::object());
				const auto sight = data.value("sight", nlohmann::ordered_json::object());
				const auto timing = data.value("timing", nlohmann::ordered_json::object());
				hasAIAgent = component.value("enabled", false) &&
					data.value("behavior", nlohmann::ordered_json::object())
						.value("guid", std::string{}) ==
						"7a8d6d19-57fc-4d5a-9a94-8b1ef226d301" &&
					data.value("targetTag", std::string{}) == "Target.Character.Player" &&
					data.value("readyAnimationState", std::string{}) == "Idle1" &&
					data.value("movementParameter", std::string{}) == "MoveState" &&
					data.value("maxMovementState", 2) == 1 &&
					facing.value("yawOnly", false) &&
					sight.value("enabled", false) &&
					sight.value("blackboardKey", std::string{}) == "HasVisualTarget" &&
					std::abs(sight.value("range", 0.0f) - 14.0f) < 0.001f &&
					std::abs(sight.value("horizontalFovDegrees", 0.0f) - 240.0f) < 0.001f &&
					sight.value("occlusionLayer", std::string{}) == "Environment" &&
                    std::abs(sight.value("loseTargetGraceSeconds",0.f)-15.f)<.001f &&
					std::abs(timing.value("perceptionInterval", 0.0f) - 0.1f) < 0.001f &&
					std::abs(timing.value("decisionInterval", 0.0f) - 0.1f) < 0.001f &&
					std::abs(timing.value("maximumDeltaSeconds", 0.0f) - 0.25f) < 0.001f;
			}
			else if (type == "Script")
				hasPreviewScript = hasPreviewScript ||
					data.value("entry", std::string{}) == "WhisperAnimationPreview";
		}
		foundWhisper = hasTransform && hasModel && hasAnimation &&
			hasCharacterController && hasNavigationAgent && hasAIAgent && !hasPreviewScript;
	}
	Vans::VansAIBehaviorAsset whisperBehavior;
	if (!Vans::VansAIBehaviorAssetStorage::Load(
		projectRoot / "Assets/AI/WhisperChase.vaibehavior", whisperBehavior, error))
		return ExpectGAF(false, error.c_str());
	const auto* dormantState = whisperBehavior.FindState("Dormant");
	const auto* awakeningState = whisperBehavior.FindState("Awakening");
	const auto* armedIdleState = whisperBehavior.FindState("ArmedIdle");
	const auto* patrolState = whisperBehavior.FindState("Patrol");
	const auto* chaseState = whisperBehavior.FindState("Chase");
	const bool behaviorIsPickupGatedChase =
		whisperBehavior.initialState == "Dormant" && dormantState && awakeningState &&
		armedIdleState && patrolState && chaseState &&
		!dormantState->transitions.empty() &&
		dormantState->transitions.front().condition.key == "ActivationRequested" &&
		!awakeningState->transitions.empty() &&
		awakeningState->transitions.front().condition.expectedString == "$ready" &&
		!armedIdleState->transitions.empty() &&
		armedIdleState->transitions.front().targetState == "Patrol" &&
		patrolState->task == Vans::VansAITaskKind::Patrol && patrolState->patrol &&
		std::abs(patrolState->patrol->radius - 4.0f) < 0.001f &&
		!patrolState->transitions.empty() &&
		patrolState->transitions.front().condition.key == "HasVisualTarget" &&
		chaseState->task == Vans::VansAITaskKind::MoveToTarget &&
        std::abs(chaseState->moveToTarget.arrivalRadius-1.6f)<.001f &&
		!chaseState->transitions.empty() &&
		chaseState->transitions.front().condition.key == "HasVisualTarget" &&
		!chaseState->transitions.front().condition.expectedBool;
	Vans::VansNavigationSettings demoHallNavigationSettings;
	if (!Vans::VansNavigationSettingsStorage::Load(
		(projectRoot / "ProjectSettings/NavigationSettings.json").string(),
		demoHallNavigationSettings, error))
		return ExpectGAF(false, error.c_str());
    std::shared_ptr<const Vans::VansNavigationMeshAsset> demoHallAsset;
    auto demoHallNavigation = std::make_shared<Vans::VansNavigationMap>();
    if (!Vans::VansNavigationMeshStorage::Load(projectRoot / "Assets/Navigation/DemoHall.vnavmesh", demoHallAsset, error) ||
        !demoHallNavigation->Initialize(demoHallAsset, demoHallNavigationSettings, "Humanoid", error))
        return ExpectGAF(false, error.c_str());
	Vans::VansNavigationQueryContext demoHallQuery;
	if (!demoHallQuery.Initialize(demoHallNavigation, demoHallNavigationSettings.query, "Default", error))
		return ExpectGAF(false, error.c_str());
	bool allPlayerSpawnsReachable = playerPositions.size() == 2u;
	for (const glm::vec3& playerPosition : playerPositions)
		allPlayerSpawnsReachable = allPlayerSpawnsReachable &&
			demoHallQuery.FindPath(whisperPosition, playerPosition).status ==
			Vans::VansNavigationPathStatus::Complete;
	std::string script;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Scripts/forest_lua_behaviors.lua", script, error))
		return ExpectGAF(false, error.c_str());

	const fs::path itemGafRoot = projectRoot / "Assets/GAF/ItemInteraction";
	Vans::VansGAFProjectConfiguration gafConfiguration;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(
		projectRoot, workspace / "ForestEngine/ForestEngine", gafConfiguration, error))
		return ExpectGAF(false, error.c_str());
	nlohmann::ordered_json pickupAction;
	nlohmann::ordered_json pickupActionSet;
	nlohmann::ordered_json pickupTimeline;
	nlohmann::ordered_json wakeTimeline;
	nlohmann::ordered_json demoHallTags;
	if (!Vans::VansJsonFileStorage::Read(
		itemGafRoot / "FrameStand4Pickup.vaction", pickupAction, error) ||
		!Vans::VansJsonFileStorage::Read(
			itemGafRoot / "FrameStand4Pickup.vactionset", pickupActionSet, error) ||
		!Vans::VansJsonFileStorage::Read(
			projectRoot / "Assets/Cinematics/FrameStand4PickupWake.vtimeline",
			pickupTimeline, error) ||
		!Vans::VansJsonFileStorage::Read(
			projectRoot / "Assets/Cinematics/FrameStand4WhisperWake.vtimeline",
			wakeTimeline, error) ||
		!Vans::VansJsonFileStorage::Read(
			projectRoot / "Assets/GAF/WindowBreak/DemoHallTags.vtagtree",
			demoHallTags, error))
		return ExpectGAF(false, error.c_str());
	const auto gafSourceCompiles = [&error, &gafConfiguration](
		const fs::path& path, Vans::VansAssetType type)
	{
		Vans::VansSerializedValue source;
		if (!Vans::VansGameplayAssetStorage::LoadSource(path, source, error)) return false;
		const Vans::VansGameplayCookResult cooked =
			Vans::VansGameplayAssetStorage::Cook(type, source,
				Vans::VansGameplayAssetSchemaRegistry::BuiltIns(), &gafConfiguration);
		if (!cooked) return false;
		return static_cast<bool>(Vans::VansGameplayAssetCompiler::Compile(cooked.asset));
	};
	const bool pickupGafAssetsCompile =
		gafSourceCompiles(itemGafRoot / "FrameStand4Pickup.vaction",
			Vans::VansAssetType::ActionDefinition) &&
		gafSourceCompiles(itemGafRoot / "FrameStand4Pickup.vactionset",
			Vans::VansAssetType::ActionSet) &&
		gafSourceCompiles(itemGafRoot / "PickupInspect.vactiongraph",
			Vans::VansAssetType::ActionGraph) &&
		gafSourceCompiles(projectRoot / "Assets/GAF/WindowBreak/DemoHallTags.vtagtree",
			Vans::VansAssetType::GameplayTagTree);
	Vans::VansTimelineAsset pickupTimelineAsset;
	if (!Vans::VansTimelineSerialization::Load(
		projectRoot / "Assets/Cinematics/FrameStand4PickupWake.vtimeline",
		pickupTimelineAsset, error))
		return ExpectGAF(false, error.c_str());
	Vans::VansTimelineCompileOptions pickupTimelineCompileOptions;
	pickupTimelineCompileOptions.extensions =
		TimelineCatalog().trackExtensions;
	const Vans::VansTimelineCompileResult compiledPickupTimeline =
		Vans::VansTimelineCompiler::Compile(
			pickupTimelineAsset, pickupTimelineCompileOptions);
	Vans::VansTimelineAsset wakeTimelineAsset;
	if (!Vans::VansTimelineSerialization::Load(
		projectRoot / "Assets/Cinematics/FrameStand4WhisperWake.vtimeline",
		wakeTimelineAsset, error))
		return ExpectGAF(false, error.c_str());
	const Vans::VansTimelineCompileResult compiledWakeTimeline =
		Vans::VansTimelineCompiler::Compile(
			wakeTimelineAsset, pickupTimelineCompileOptions);
	const bool pickupTimelineCompiles = static_cast<bool>(compiledPickupTimeline) &&
		static_cast<bool>(compiledWakeTimeline);

	const fs::path pickupRuntimeRoot =
		fs::temp_directory_path() / "ForestGAFDemoHallFrameStand4PickupContract";
	std::error_code pickupFilesystemError;
	fs::remove_all(pickupRuntimeRoot, pickupFilesystemError);
	struct GafPickupCleanup
	{
		fs::path path;
		~GafPickupCleanup()
		{
			std::error_code ignored;
			fs::remove_all(path, ignored);
		}
	} pickupCleanup{ pickupRuntimeRoot };
	const fs::path pickupRuntimeAssets = pickupRuntimeRoot / "Assets";
	fs::create_directories(pickupRuntimeAssets, pickupFilesystemError);
	const std::vector<std::pair<fs::path, fs::path>> pickupRuntimeFiles = {
		{ itemGafRoot / "FrameStand4Pickup.vaction", pickupRuntimeAssets / "FrameStand4Pickup.vaction" },
		{ itemGafRoot / "FrameStand4Pickup.vaction.meta", pickupRuntimeAssets / "FrameStand4Pickup.vaction.meta" },
		{ itemGafRoot / "FrameStand4Pickup.vactionset", pickupRuntimeAssets / "FrameStand4Pickup.vactionset" },
		{ itemGafRoot / "FrameStand4Pickup.vactionset.meta", pickupRuntimeAssets / "FrameStand4Pickup.vactionset.meta" },
		{ itemGafRoot / "PickupInspect.vactiongraph", pickupRuntimeAssets / "PickupInspect.vactiongraph" },
		{ itemGafRoot / "PickupInspect.vactiongraph.meta", pickupRuntimeAssets / "PickupInspect.vactiongraph.meta" },
		{ itemGafRoot / "ItemOwner.vtargeting", pickupRuntimeAssets / "ItemOwner.vtargeting" },
		{ itemGafRoot / "ItemOwner.vtargeting.meta", pickupRuntimeAssets / "ItemOwner.vtargeting.meta" },
		{ projectRoot / "Assets/GAF/WindowBreak/DemoHallTags.vtagtree", pickupRuntimeAssets / "DemoHallTags.vtagtree" },
		{ projectRoot / "Assets/GAF/WindowBreak/DemoHallTags.vtagtree.meta", pickupRuntimeAssets / "DemoHallTags.vtagtree.meta" },
		{ projectRoot / "Assets/Cinematics/FrameStand4PickupWake.vtimeline", pickupRuntimeAssets / "FrameStand4PickupWake.vtimeline" },
		{ projectRoot / "Assets/Cinematics/FrameStand4PickupWake.vtimeline.meta", pickupRuntimeAssets / "FrameStand4PickupWake.vtimeline.meta" },
	};
	for (const auto& [source, destination] : pickupRuntimeFiles)
	{
		fs::copy_file(source, destination, fs::copy_options::overwrite_existing,
			pickupFilesystemError);
		if (!ExpectGAF(!pickupFilesystemError,
			"Frame_Stand_4 GAF runtime fixture could not be copied")) return false;
	}
	Vans::VansAssetDatabase pickupDatabase(
		pickupRuntimeAssets, pickupRuntimeRoot / "Library/Artifacts");
	const Vans::VansAssetScanResult pickupScan =
		pickupDatabase.Scan(Vans::VansAssetOperationPolicy::Authoring());
	if (!ExpectGAF(pickupScan && pickupDatabase.All().size() == 6,
		"Frame_Stand_4 GAF assets did not scan as a six-asset runtime closure")) return false;
	Vans::VansGameplayRuntime pickupRuntime;
	Vans::VansGameplayRuntimeDependencies pickupRuntimeDependencies;
	pickupRuntimeDependencies.contributors.push_back(
		Vans::VansMakeGameplayPrimitivesGAFContributor());
	pickupRuntimeDependencies.contributors.push_back(
		MakeProjectSchemaContributor(gafConfiguration));
	pickupRuntimeDependencies.contributors.push_back(MakeTestTimelineContributor());
	pickupRuntimeDependencies.contributors.push_back(MakeTestRuntimeContributor(
		"Test.PickupRuntime", {}));
	Vans::VansAssetObjectRepository pickupAssetObjects;
	if (!BootstrapGameplayMemory(pickupDatabase.All(), pickupAssetObjects, error))
		return ExpectGAF(false, error.c_str());
	if (!pickupRuntime.Initialize(
		pickupDatabase.All(), pickupAssetObjects, Vans::VansGAFSettings{},
		pickupRuntimeDependencies, error))
		return ExpectGAF(false, error.c_str());
	const auto runtimePickupAction = pickupRuntime.Assets().ResolveAction(
		"Gameplay.DemoHall.Item.FrameStand4PickupWake");
	const auto* runtimePickupSet = pickupRuntime.Assets().ResolveActionSet(
		"e30100ce-50a7-4a44-95fe-d91fc3ad678d");
	const auto* runtimePickupGraph = runtimePickupAction ? FindCompiledActionRecord(
		runtimePickupAction->program.execute.drivers, "Core.Driver.Graph") : nullptr;
	const auto* runtimePickupTimeline = runtimePickupAction ? FindCompiledActionRecord(
		runtimePickupAction->program.execute.drivers, "Timeline.Driver.Session") : nullptr;
	Vans::VansGameplayActionHostSetup pickupHostSetup;
	pickupHostSetup.actionSets.push_back("e30100ce-50a7-4a44-95fe-d91fc3ad678d");
	AddHostTagInitializer(pickupHostSetup, "Target.Interactable.Item");
	const auto pickupHost = pickupRuntime.CreateHost({ 902, 1 }, pickupHostSetup, error);
	const bool pickupRuntimeLinksResolve = runtimePickupAction && runtimePickupSet &&
		runtimePickupAction->executionGraph &&
		CompiledActionReference(runtimePickupGraph, "graph") ==
			"ad301673-a461-4a6b-8137-c3e95c44c474" && !runtimePickupTimeline &&
		runtimePickupSet->grants.size() == 1 && pickupHost &&
		pickupHost->GrantedActions().size() == 1;
	bool pickupWaitsForExternalCompletion = false;
	if (runtimePickupAction && pickupHost)
	{
		Vans::VansActionContext pickupContext;
		pickupContext.SetEntity(Vans::VansActionContextSlots::Owner, { 902, 1 });
		pickupContext.SetEntity(Vans::VansActionContextSlots::Instigator, { 903, 1 });
		pickupContext.SetEntity(Vans::VansActionContextSlots::Source, { 903, 1 });
		pickupContext.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, { 902, 1 });
		const Vans::VansActionResult activated = pickupHost->ActivateAction(
			runtimePickupAction->id, pickupContext);
		pickupRuntime.TickEarly(5.0);
		const auto held = activated ? pickupHost->Query(activated.action) : std::nullopt;
		const bool heldUntilExplicitExit = held &&
			held->state == Vans::VansActionInstanceState::Waiting;
		Vans::VansActionEvent completion;
		completion.stableName = "Interaction.Pickup.Finished";
		completion.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>(
			completion.stableName);
		if (heldUntilExplicitExit &&
			pickupHost->EnqueueEvent(activated.action, std::move(completion), error))
		{
			pickupRuntime.TickEarly(0.0);
			const auto ended = pickupHost->Query(activated.action);
			pickupWaitsForExternalCompletion = ended &&
				ended->state == Vans::VansActionInstanceState::Ended &&
				ended->endReason == Vans::VansActionEndReason::Completed;
		}
		std::cout << "[GAF] Pickup preview lifecycle: heldAfter5s="
			<< heldUntilExplicitExit << " explicitCompletion="
			<< pickupWaitsForExternalCompletion << " duplicateActionTimeline="
			<< (runtimePickupTimeline != nullptr) << '\n';
	}

	bool hasPickupScriptBridge = false;
	for (const auto& extension : pickupAction.value(
		"extensions", nlohmann::ordered_json::array()))
	{
		const auto inputs = extension.value(
			"inputs", nlohmann::ordered_json::object());
		hasPickupScriptBridge = hasPickupScriptBridge ||
			extension.value("type", std::string{}) == "Script.Action" &&
			inputs.value("entry", std::string{}) == "InteractablePickup" &&
			inputs.value("callback", std::string{}) == "play_pickup_presentation" &&
			inputs.value("timelineComponentGuid", std::string{}) ==
				"296cfa68-af40-4509-b181-a57925cd6337";
	}
	bool hasGraphDriver = false;
	bool hasTimelineDriver = false;
	const auto phases = pickupAction.value("phases", nlohmann::ordered_json::object());
	const auto execute = phases.value("execute", nlohmann::ordered_json::object());
	for (const auto& driver : execute.value("drivers", nlohmann::ordered_json::array()))
	{
		const auto inputs = driver.value("inputs", nlohmann::ordered_json::object());
		hasGraphDriver = hasGraphDriver ||
			driver.value("type", std::string{}) == "Core.Driver.Graph" &&
			inputs.value("graph", nlohmann::ordered_json::object())
				.value("assetGuid", std::string{}) ==
				"ad301673-a461-4a6b-8137-c3e95c44c474";
		hasTimelineDriver = hasTimelineDriver ||
			driver.value("type", std::string{}) == "Timeline.Driver.Session" &&
			inputs.value("timeline", nlohmann::ordered_json::object())
				.value("assetGuid", std::string{}) ==
				"45453c77-62f3-4c8a-a949-3de554409767";
	}
	const bool pickupActionUsesGAF =
		pickupAction.value("actionId", std::string{}) ==
			"Gameplay.DemoHall.Item.FrameStand4PickupWake" &&
		hasGraphDriver && !hasTimelineDriver && hasPickupScriptBridge;
	bool pickupSetGrantsAction = false;
	for (const auto& grant : pickupActionSet.value(
		"grants", nlohmann::ordered_json::array()))
	{
		bool hasInputBinding = false;
		for (const auto& extension : grant.value(
			"extensions", nlohmann::ordered_json::array()))
		{
			const auto inputs = extension.value("inputs", nlohmann::ordered_json::object());
			hasInputBinding = hasInputBinding ||
				extension.value("type", std::string{}) == "Gameplay.Input.Binding" &&
				inputs.value("binding", std::string{}) == "Input.Interact";
		}
		pickupSetGrantsAction = pickupSetGrantsAction ||
			grant.value("action", nlohmann::ordered_json::object())
				.value("assetGuid", std::string{}) ==
				"cba9cbd4-3a09-484b-aa11-ad3aa825eccb" && hasInputBinding;
	}

	bool timelineBindsFrameStand = false;
	bool timelineBindsWhisperAnimation = false;
	for (const auto& binding : pickupTimeline.value(
		"bindings", nlohmann::ordered_json::array()))
	{
		const std::string bindingId = binding.value("id", std::string{});
		timelineBindsFrameStand = timelineBindsFrameStand ||
			bindingId == "binding-pickup-item" &&
			binding.value("targetGuid", std::string{}) ==
				"a50146bf-af31-5bb8-bcb1-a1a331fc1932";
	}
	for (const auto& binding : wakeTimeline.value(
		"bindings", nlohmann::ordered_json::array()))
	{
		const std::string bindingId = binding.value("id", std::string{});
		timelineBindsWhisperAnimation = timelineBindsWhisperAnimation ||
			bindingId == "binding-whisper-animation" &&
			binding.value("targetGuid", std::string{}) ==
				"d21cfc31-dba5-44cb-a271-f0f2c20cded1" &&
			binding.value("componentGuid", std::string{}) ==
				"a524b6e3-7c08-4ac5-a116-77d44b6099c9" &&
			binding.value("required", false);
	}
	bool timelineFiresWakeTrigger = false;
	int timelineWakeTick = -1;
	int timelineCompletionTick = -1;
	bool timelineCompletesPickupAction = false;
	bool pickupPreviewDoesNotWake = true;
	for (const auto& track : wakeTimeline.value(
		"tracks", nlohmann::ordered_json::array()))
	{
		const std::string type = track.value("type", std::string{});
		const auto extensionData = track.value(
			"extensionData", nlohmann::ordered_json::object());
		if (type == "Timeline.AnimatorParameter")
		{
			bool hasPreviewCompletionKey = false;
			for (const auto& section : track.value(
				"sections", nlohmann::ordered_json::array()))
				for (const auto& channel : section.value(
					"channels", nlohmann::ordered_json::array()))
					for (const auto& key : channel.value(
						"keys", nlohmann::ordered_json::array()))
					{
						const int tick = key.value("tick", -1);
						const bool isWakeKey = tick == 1 && key.value("value", false);
						hasPreviewCompletionKey = hasPreviewCompletionKey || isWakeKey;
						if (isWakeKey) timelineWakeTick = tick;
					}
			timelineFiresWakeTrigger =
				track.value("bindingId", std::string{}) ==
					"binding-whisper-animation" &&
				extensionData.value("parameterName", std::string{}) == "WakeUp" &&
				extensionData.value("parameterType", std::string{}) == "Trigger" &&
				extensionData.value("firePolicy", std::string{}) == "Forward" &&
				extensionData.value("seekPolicy", std::string{}) == "Never" &&
				hasPreviewCompletionKey;
		}
	}
	for (const auto& track : pickupTimeline.value(
		"tracks", nlohmann::ordered_json::array()))
	{
		const std::string type = track.value("type", std::string{});
		pickupPreviewDoesNotWake = pickupPreviewDoesNotWake &&
			type != "Timeline.AnimatorParameter";
		if (type == "Action.Event")
		{
			const auto extensionData = track.value(
				"extensionData", nlohmann::ordered_json::object());
			for (const auto& section : track.value(
				"sections", nlohmann::ordered_json::array()))
				timelineCompletionTick = section.value("startTick", -1);
			timelineCompletesPickupAction =
				extensionData.value("action", std::string{}) ==
					"Gameplay.DemoHall.Item.FrameStand4PickupWake" &&
				extensionData.value("event", std::string{}) ==
					"Interaction.Pickup.Finished";
		}
	}

	bool frameStandPickupConfigured = false;
	bool frameStandTimelineConfigured = false;
	bool frameStandWakeTimelineConfigured = false;
	for (const auto& entity : scene.value("entities", nlohmann::ordered_json::array()))
	{
		const std::string entityName = entity.value("name", std::string{});
		if (entityName == "Frame_Stand_4")
		{
			bool hasTrigger = false;
			bool hasActionHost = false;
			bool hasPickupScript = false;
			for (const auto& component : entity.value(
				"components", nlohmann::ordered_json::array()))
			{
				const std::string type = component.value("type", std::string{});
				const auto data = component.value(
					"data", nlohmann::ordered_json::object());
				if (type == "Physics")
					hasTrigger = data.value("bodyType", std::string{}) == "static" &&
						data.value("layer", std::string{}) == "Trigger" &&
						data.value("isTrigger", false);
				else if (type == "ActionHost")
					for (const auto& actionSet : data.value(
						"actionSets", nlohmann::ordered_json::array()))
						hasActionHost = hasActionHost ||
							actionSet.value("guid", std::string{}) ==
							"e30100ce-50a7-4a44-95fe-d91fc3ad678d";
				else if (type == "Script" && data.value(
					"entry", std::string{}) == "InteractablePickup")
				{
					const auto fields = data.value(
						"fields", nlohmann::ordered_json::object());
					hasPickupScript =
						fields.value("itemId", std::string{}) ==
							"whisper_frame_stand_4" &&
						fields.value("aiTarget", nlohmann::ordered_json::object())
							.value("entityGuid", std::string{}) ==
							"d21cfc31-dba5-44cb-a271-f0f2c20cded1" &&
						fields.value("actionHostOwnerGuid", std::string{}) ==
							"a50146bf-af31-5bb8-bcb1-a1a331fc1932" &&
						fields.value("pickupActionId", std::string{}) ==
							"Gameplay.DemoHall.Item.FrameStand4PickupWake" &&
						fields.value("inspectTimelineComponentGuid", std::string{}) ==
							"296cfa68-af40-4509-b181-a57925cd6337" &&
						fields.value("wakeTimelineComponentGuid", std::string{}) ==
							"7796d4bf-538e-45b0-a6bb-0e85f8182397" &&
						std::abs(fields.value("inspectHoldSeconds", 0.0f) - 0.45f) < 0.001f;
				}
			}
			frameStandPickupConfigured = hasTrigger && hasActionHost && hasPickupScript;
		}
		else if (entityName == "FrameStand4WhisperWakeTimeline")
		{
			for (const auto& component : entity.value(
				"components", nlohmann::ordered_json::array()))
			{
				if (component.value("id", std::string{}) !=
					"7796d4bf-538e-45b0-a6bb-0e85f8182397" ||
					component.value("type", std::string{}) != "Timeline") continue;
				frameStandWakeTimelineConfigured = component.value(
					"data", nlohmann::ordered_json::object())
					.value("timeline", nlohmann::ordered_json::object())
					.value("guid", std::string{}) ==
					"ec7e1ea6-d801-43c5-b9b6-05f6f73df4ca";
			}
		}
		else if (entityName == "FrameStand4PickupTimeline")
		{
			for (const auto& component : entity.value(
				"components", nlohmann::ordered_json::array()))
			{
				if (component.value("id", std::string{}) !=
					"296cfa68-af40-4509-b181-a57925cd6337" ||
					component.value("type", std::string{}) != "Timeline") continue;
				frameStandTimelineConfigured = component.value(
					"data", nlohmann::ordered_json::object())
					.value("timeline", nlohmann::ordered_json::object())
					.value("guid", std::string{}) ==
					"45453c77-62f3-4c8a-a949-3de554409767";
			}
		}
	}
	bool registeredWhisperActionTag = false;
	bool registeredWhisperTargetTag = false;
	for (const auto& tag : demoHallTags.value("tags", nlohmann::ordered_json::array()))
	{
		registeredWhisperActionTag = registeredWhisperActionTag ||
			tag.value("name", std::string{}) == "Action.DemoHall.Whisper.Wake";
		registeredWhisperTargetTag = registeredWhisperTargetTag ||
			tag.value("name", std::string{}) == "Target.DemoHall.WhisperWake";
	}
	const std::size_t pickupScriptBegin = script.find("M.InteractablePickup");
	const std::size_t pickupScriptEnd = script.find("M.GlassBreakShotReceiver", pickupScriptBegin);
	const std::string pickupScript = pickupScriptBegin != std::string::npos
		? script.substr(pickupScriptBegin, pickupScriptEnd - pickupScriptBegin) : std::string{};
	const std::size_t pickupCommitBegin = pickupScript.find(
		"function M.InteractablePickup:commit_inventory()");
	const std::size_t pickupRotateBegin = pickupScript.find(
		"function M.InteractablePickup:rotate_preview()", pickupCommitBegin);
	const std::string pickupCommitScript =
		pickupCommitBegin != std::string::npos && pickupRotateBegin != std::string::npos
		? pickupScript.substr(pickupCommitBegin, pickupRotateBegin - pickupCommitBegin)
		: std::string{};
	const std::size_t pickupFinishBegin = pickupScript.find(
		"function M.InteractablePickup:finish_pickup_interaction()");
	const std::size_t pickupDisableBegin = pickupScript.find(
		"function M.InteractablePickup:on_disable()", pickupFinishBegin);
	const std::string pickupFinishScript =
		pickupFinishBegin != std::string::npos && pickupDisableBegin != std::string::npos
		? pickupScript.substr(pickupFinishBegin, pickupDisableBegin - pickupFinishBegin)
		: std::string{};
	const std::size_t pickupGameplayRestore = pickupFinishScript.find(
		"runtime.set_mode(runtime.Mode.Gameplay)");
	const std::size_t pickupCommittedGate = pickupFinishScript.find(
		"if self.committed then");
	const std::size_t pickupWakePlay = pickupFinishScript.find(
		"wakeTimeline.play(wakeTimelineGuid, true)");
	const std::size_t pickupActivation = pickupFinishScript.find(
		"vans.ai.request_activation(self.aiTarget)");
	const std::size_t pickupGameplayRelease = pickupFinishScript.find(
		"vans.ai.release_to_gameplay(self.aiTarget)");
	std::string inspectionView;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Assets/UI/Views/ItemInspection.xaml", inspectionView, error))
		return ExpectGAF(false, error.c_str());
	std::string inspectionScreen;
	if (!Vans::VansFileStorage::ReadAllBytes(
		projectRoot / "Assets/UI/Screens/ItemInspection.vui.json", inspectionScreen, error))
		return ExpectGAF(false, error.c_str());
	const bool pickupInspectionIsMousePreviewWithEscapeExit =
		pickupScript.find("keys.is_mouse_button_down(\"LEFT\")") != std::string::npos &&
		pickupScript.find("keys.get_mouse_delta()") != std::string::npos &&
		script.find("keys.is_key_pressed(\"ESCAPE\")") != std::string::npos &&
		script.find("ui.inspect.exit") == std::string::npos &&
		inspectionView.find("BtnExitInspection") == std::string::npos &&
		inspectionView.find("[Esc]") != std::string::npos &&
		inspectionScreen.find("\"events\": []") != std::string::npos;
	const bool pickupUsesExistingGafInventoryFlow =
		pickupScript.find("vans.action.try_activate") != std::string::npos &&
		pickupScript.find("inventory.add") != std::string::npos &&
		pickupScript.find("timeline.pause") != std::string::npos &&
		pickupScript.find("self:commit_inventory()") != std::string::npos &&
		pickupScript.find("timeline.resume(timelineGuid)") != std::string::npos &&
		pickupScript.find("session.timelineCommitPulse") == std::string::npos &&
		pickupCommitScript.find("vans.ai.request_activation") == std::string::npos &&
		pickupFinishScript.find("local completedOutro") != std::string::npos &&
		pickupFinishScript.find("wakeStarted = completedOutro") != std::string::npos &&
		pickupGameplayRestore != std::string::npos &&
		pickupCommittedGate != std::string::npos &&
		pickupWakePlay != std::string::npos &&
		pickupActivation != std::string::npos &&
		pickupGameplayRelease != std::string::npos &&
		pickupCommittedGate > pickupGameplayRestore &&
		pickupWakePlay > pickupCommittedGate &&
		pickupActivation > pickupWakePlay &&
		pickupGameplayRelease > pickupActivation &&
		pickupScript.find("set_trigger(\"WakeUp\")") == std::string::npos;

	if (!ExpectGAF(foundWhisper && behaviorIsPickupGatedChase && allPlayerSpawnsReachable &&
		pickupGafAssetsCompile && pickupTimelineCompiles && pickupRuntimeLinksResolve &&
		pickupWaitsForExternalCompletion && pickupActionUsesGAF && pickupSetGrantsAction &&
		pickupInspectionIsMousePreviewWithEscapeExit &&
		timelineBindsFrameStand && timelineBindsWhisperAnimation &&
		timelineFiresWakeTrigger && timelineCompletesPickupAction && pickupPreviewDoesNotWake &&
		timelineCompletionTick == 77999 && timelineWakeTick == 1 &&
		frameStandPickupConfigured && frameStandTimelineConfigured &&
		frameStandWakeTimelineConfigured &&
		registeredWhisperActionTag && registeredWhisperTargetTag &&
		pickupUsesExistingGafInventoryFlow &&
		fs::is_regular_file(whisperRoot /
			"Animations/Anim_WhisperDead_Unreal_Take.vclip") &&
		fs::is_regular_file(whisperRoot /
			"Animations/anima_whisper_sittoidle_Unreal_Take.vclip"),
		"Frame_Stand_4 pickup is not wired through Whisper wake, AI chase, navigation, CCT, and locomotion")) return false;
	VansGraphics::VansAnimationNode whisperRuntimeAnimation("Whisper");
	if (!whisperRuntimeAnimation.SetController(std::move(whisperController)))
		return ExpectGAF(false, "Whisper runtime Animator could not bind its skeleton");
	return RunDemoHallNavigationContractTests(projectRoot, &whisperRuntimeAnimation);
}

bool TestDemoHallWhisperAIContract()
{
    auto workspace=std::filesystem::current_path();
    for(int depth=0;depth<6 && !std::filesystem::is_regular_file(workspace/"DemoHallProject/ForestProject.json");++depth)
        workspace=workspace.parent_path();
    for(const auto& name:{"DemoHallProject","DemoHall2Project"})
    {
        std::cout<<"[DemoHallWhisperAI] project="<<name<<'\n';
        if(!RunDemoHallWhisperAIContractForProject(workspace/name))return false;
    }
    return true;
}

bool TestAnimationV2WhisperPreviewContract()
{
	namespace fs = std::filesystem;
	fs::path workspace = fs::current_path();
	for (int depth = 0; depth < 6 && !fs::exists(workspace / "AnimationV2Project"); ++depth)
		workspace = workspace.parent_path();
	std::string error;
	const fs::path animationV2Root = workspace / "AnimationV2Project";
	nlohmann::ordered_json animationV2Scene;
	if (!Vans::VansJsonFileStorage::Read(
		animationV2Root / "Scenes/WhisperPreview.json", animationV2Scene, error))
		return ExpectGAF(false, error.c_str());
	bool foundAnimationV2Preview = false;
	bool foundAnimationV2Camera = false;
	bool animationV2PreviewWakeConfigured = false;
	for (const auto& entity : animationV2Scene.value("entities", nlohmann::ordered_json::array()))
	{
		const std::string entityName = entity.value("name", std::string{});
		bool hasModel = false;
		bool hasAnimation = false;
		bool hasPreviewScript = false;
		bool hasCamera = false;
		bool hasCameraScript = false;
		bool hasCharacterController = false;
		for (const auto& component : entity.value("components", nlohmann::ordered_json::array()))
		{
			const std::string type = component.value("type", std::string{});
			const auto data = component.value("data", nlohmann::ordered_json::object());
			hasCharacterController = hasCharacterController || type == "CharacterController";
			hasCamera = hasCamera || type == "Camera";
			if (type == "ModelRenderer")
				hasModel = data.value("model", nlohmann::ordered_json::object())
					.value("guid", std::string{}) == "d08d594d-f68c-4497-8663-c85a4695f2d6";
			else if (type == "Animation")
				hasAnimation = data.value("mesh_group", std::string{}) == "Whisper" &&
					!data.value("root_motion", true) && data.value("auto_play", false) &&
					data.value("animator", nlohmann::ordered_json::object())
						.value("guid", std::string{}) == "ec68421a-fff2-4db4-82c4-00cbb052c84c" &&
					data.value("rig", nlohmann::ordered_json::object())
						.value("guid", std::string{}) == "873c655f-18a8-4aea-8632-ff095e6cc7cc";
			else if (type == "Script")
			{
				const std::string entry = data.value("entry", std::string{});
				hasPreviewScript = hasPreviewScript || entry == "WhisperAnimationPreview";
				hasCameraScript = hasCameraScript || entry == "WhisperPreviewCamera";
				if (entry == "WhisperAnimationPreview")
				{
					const auto fields = data.value("fields", nlohmann::ordered_json::object());
					animationV2PreviewWakeConfigured = fields.value("cycleAnimations", false) &&
						fields.value("autoWake", false) &&
						std::abs(fields.value("wakeDelay", 0.0f) - 2.0f) < 0.001f;
				}
			}
		}
		if (entityName == "Whisper_Preview")
			foundAnimationV2Preview = hasModel && hasAnimation && hasPreviewScript &&
				!hasCharacterController;
		else if (entityName == "WhisperPreviewCamera")
			foundAnimationV2Camera = hasCamera && hasCameraScript;
	}
	const auto animationV2GI = animationV2Scene.value("settings", nlohmann::ordered_json::object())
		.value("globalIllumination", nlohmann::ordered_json::object());
	const auto animationV2GIRegions = animationV2GI.value(
		"regions", nlohmann::ordered_json::array());
	const bool animationV2GIDisabled = animationV2GIRegions.size() == 1 &&
		!animationV2GIRegions[0].value("enabled", true);
	std::string animationV2Script;
	if (!Vans::VansFileStorage::ReadAllBytes(
		animationV2Root / "Scripts/forest_lua_behaviors.lua", animationV2Script, error))
		return ExpectGAF(false, error.c_str());
	const fs::path animationV2WhisperRoot = animationV2Root / "Assets/Characters/Whisper";

	VansGraphics::Skeleton animationV2Skeleton;
	if (!LoadContractSkeletonFromModel(
		animationV2WhisperRoot / "Models/SK_Whisper.glb", animationV2Skeleton, error))
		return ExpectGAF(false, error.c_str());
	VansGraphics::VansAnimationClip deadClip;
	VansGraphics::VansAnimationClip sitToIdleClip;
	VansGraphics::Skeleton deadSkeleton;
	VansGraphics::Skeleton sitToIdleSkeleton;
	if (!VansGraphics::VansAnimationClipIO::Load(
		(animationV2WhisperRoot / "Animations/Anim_WhisperDead_Unreal_Take.vclip").string(),
		deadClip, deadSkeleton) ||
		!VansGraphics::VansAnimationClipIO::Load(
			(animationV2WhisperRoot / "Animations/anima_whisper_sittoidle_Unreal_Take.vclip").string(),
			sitToIdleClip, sitToIdleSkeleton))
		return ExpectGAF(false, "AnimationV2 Whisper startup clips could not be loaded");
	if (!ExpectGAF(std::abs(deadClip.duration - 0.1f) < 0.002f &&
		std::abs(sitToIdleClip.duration - 3.0f) < 0.002f &&
		deadSkeleton.bones.size() == animationV2Skeleton.bones.size() &&
		sitToIdleSkeleton.bones.size() == animationV2Skeleton.bones.size(),
		"AnimationV2 Whisper startup clips lost their duration or 68-bone binding")) return false;
	for (std::size_t bone = 0; bone < animationV2Skeleton.bones.size(); ++bone)
		if (!ExpectGAF(deadSkeleton.bones[bone].name == animationV2Skeleton.bones[bone].name &&
			sitToIdleSkeleton.bones[bone].name == animationV2Skeleton.bones[bone].name,
			"AnimationV2 Whisper startup clip bone order does not match the model")) return false;

	VansGraphics::AnimatorAssetData animationV2AnimatorAsset;
	if (!VansGraphics::VansAnimatorIO::Load(
		(animationV2WhisperRoot / "Animation/Whisper.vanimator").string(),
		animationV2AnimatorAsset))
		return ExpectGAF(false, "AnimationV2 Whisper startup Animator could not be loaded");
	VansGraphics::VansAnimatorRuntimeCompileOptions animationV2CompileOptions;
	animationV2CompileOptions.enableTargetPostProcess = false;
	animationV2CompileOptions.enableRootMotion = false;
	animationV2CompileOptions.rigResolver = [&animationV2WhisperRoot](
		const std::string&, std::string& resolveError)
	{
		return LoadRigForContract(
			animationV2WhisperRoot / "Animation/Whisper.vanimrig", resolveError);
	};
	auto animationV2Controller = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
		animationV2AnimatorAsset, animationV2Skeleton,
		[&animationV2Root](const VansGraphics::AnimatorClipRef& ref,
			std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			std::string& resolveError)
		{
			return LoadAnimationClipAssetForContract(
				animationV2Root / ref.pathHint, clip, resolveError);
		},
		[](const VansGraphics::VansAnimationLayerDefinition&,
			std::shared_ptr<const VansGraphics::VansBoneMaskAsset>&,
			std::string& resolveError)
		{
			resolveError = "AnimationV2 Whisper base layer unexpectedly requested a Bone Mask";
			return false;
		},
		animationV2CompileOptions, error);
	if (!ExpectGAF(animationV2Controller != nullptr, error.c_str())) return false;
	const auto& animationV2Parameters = animationV2Controller->GetParameters();
	const auto wakeParameter = animationV2Parameters.find("WakeUp");
	const bool hasExposedWakeTrigger = wakeParameter != animationV2Parameters.end() &&
		wakeParameter->second.type == VansGraphics::AnimatorParamType::Trigger;
	animationV2Controller->Play();
	animationV2Controller->Update(0.0f, animationV2Skeleton);
	const bool beganDead = animationV2Controller->GetCurrentStateName() == "Dead";
	animationV2Controller->Update(deadClip.duration * 25.0f + 0.017f, animationV2Skeleton);
	const bool loopedDeadUntilWake = animationV2Controller->GetCurrentStateName() == "Dead";
	const bool wakeInitiallyClear = !animationV2Controller->IsTriggerSet("WakeUp");
	animationV2Controller->SetTrigger("WakeUp");
	const bool wakeSignalRaised = animationV2Controller->IsTriggerSet("WakeUp");
	animationV2Controller->Update(0.0f, animationV2Skeleton);
	const bool enteredSitToIdle = animationV2Controller->GetCurrentStateName() == "SitToIdle";
	const bool wakeSignalConsumed = !animationV2Controller->IsTriggerSet("WakeUp");
	animationV2Controller->Update(sitToIdleClip.duration + 0.001f, animationV2Skeleton);
	const bool enteredIdle1 = animationV2Controller->GetCurrentStateName() == "Idle1";
	animationV2Controller->SetInt("PreviewState", 1);
	animationV2Controller->Update(0.13f, animationV2Skeleton);
	const bool switchedToIdle2 = animationV2Controller->GetCurrentStateName() == "Idle2";
	animationV2Controller->SetInt("PreviewState", 15);
	animationV2Controller->Update(0.13f, animationV2Skeleton);
	const bool switchedToOriginalDeath = animationV2Controller->GetCurrentStateName() == "Death";
	animationV2Controller->SetInt("PreviewState", 0);
	animationV2Controller->Update(0.13f, animationV2Skeleton);
	const bool returnedToIdle1 = animationV2Controller->GetCurrentStateName() == "Idle1";
	Vans::VansAssetMeta previewMeta;
	VansGraphics::VansAnimationPreviewRenderer deformationPreview;
	if (!Vans::VansAssetMetaStorage::Load(animationV2WhisperRoot / "Models/SK_Whisper.glb.meta", previewMeta, error) ||
		!deformationPreview.PrepareCpu(animationV2WhisperRoot / "Models/SK_Whisper.glb", 1.0f,
			Vans::ReadSkeletalMeshImportSettings(previewMeta), error)) return ExpectGAF(false, error.c_str());
	if (!deformationPreview.RasterizeFrame(
		animationV2Controller->GetBoneMatricesSSBO(), {}, glm::vec3(0.0f), {}, error))
		return ExpectGAF(false, error.c_str());
	const auto& startupStats = deformationPreview.GetStats();
	if (!ExpectGAF(hasExposedWakeTrigger && beganDead && loopedDeadUntilWake &&
		wakeInitiallyClear && wakeSignalRaised && enteredSitToIdle && wakeSignalConsumed &&
		enteredIdle1 && switchedToIdle2 && switchedToOriginalDeath && returnedToIdle1 &&
		startupStats.invalidDeformedVertexCount == 0 &&
		startupStats.deformedRadiusRatio > 0.8f &&
		startupStats.deformedRadiusRatio < 1.25f,
		"AnimationV2 Whisper wake gate or post-wake 16-clip preview routing is invalid")) return false;

	return ExpectGAF(foundAnimationV2Preview && foundAnimationV2Camera && animationV2GIDisabled &&
		animationV2PreviewWakeConfigured &&
		animationV2Script.find("M.WhisperAnimationPreview") != std::string::npos &&
		animationV2Script.find("set_trigger(\"WakeUp\")") != std::string::npos &&
		animationV2Script.find("WHISPER_WAKE_TRANSITION_DURATION") != std::string::npos &&
		animationV2Script.find("M.WhisperPreviewCamera") != std::string::npos &&
		fs::is_regular_file(animationV2WhisperRoot / "Models/SK_Whisper.glb") &&
		fs::is_regular_file(animationV2WhisperRoot / "Animation/Whisper.vanimator") &&
		fs::is_regular_file(animationV2WhisperRoot / "Animation/Whisper.vanimrig"),
		"AnimationV2 Whisper preview configuration is invalid");
}

bool TestGAFPistolAudioRuntimeContract()
{
	namespace fs = std::filesystem;
	using namespace Vans;
	fs::path workspace = fs::current_path();
	for (int i = 0; i < 6 && !fs::exists(workspace / "DemoHallProject"); ++i) workspace = workspace.parent_path();
	auto& system = VansEngine::VansAudioSystem::GetInstance();
	if (!ExpectGAF(system.Initialize(VansEngine::VansAudioDeviceConfig{}),
		"Pistol audio could not initialize OpenAL")) return false;
	struct AudioCleanup { ~AudioCleanup() { VansEngine::VansAudioSystem::GetInstance().Shutdown(); } } audioCleanup;
	const std::string sound = "1df96c75-8ca2-4d25-b247-59eff5c0a703";
	for (const char* name : { "DemoHallProject", "DustV3Project" })
	{
		const bool demo = std::string(name) == "DemoHallProject";
		const fs::path project = workspace / name;
		const fs::path gaf = project / (demo ? "Assets/GAF" : "Assets/Survival/GAF");
		const fs::path temp = fs::temp_directory_path() / (std::string("ForestPistolAudio_") + name + "_"
			+ std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::create_directories(temp / "Assets");
		struct FilesCleanup { fs::path path; ~FilesCleanup() { std::error_code ec; fs::remove_all(path, ec); } } filesCleanup{temp};
		fs::copy(gaf / "PlayerPistol", temp / "Assets/PlayerPistol", fs::copy_options::recursive);
		for (const char* file : { "PlayerOwner.vtargeting", "PlayerOwner.vtargeting.meta" })
			fs::copy_file(gaf / "PlayerAttack" / file, temp / "Assets" / file);
		for (const char* suffix : { "", ".meta" })
		{
			const auto tags = gaf / (demo ? "WindowBreak/DemoHallTags.vtagtree" : "SurvivalTags.vtagtree");
			fs::copy_file(tags.string() + suffix, temp / "Assets" / ("Tags.vtagtree" + std::string(suffix)));
		}
		for (const char* file : { "usp_03_spatial.wav", "usp_03_spatial.wav.meta" })
			fs::copy_file(project / "Assets/Audio/Weapons" / file, temp / "Assets" / file);
		VansAssetDatabase database(temp / "Assets", temp / "Library");
		if (!ExpectGAF(static_cast<bool>(database.Scan(VansAssetOperationPolicy::Authoring())), "Audio fixture scan failed")) return false;
		std::string error;
		VansGAFProjectConfiguration configuration;
		if (!VansGAFProjectConfiguration::LoadForProject(project, workspace / "ForestEngine/ForestEngine", configuration, error))
			return ExpectGAF(false, error.c_str());
		VansSerializedValue graph;
		if (!VansGameplayAssetStorage::LoadSource(gaf / "PlayerPistol/PistolShot.vactiongraph", graph, error)) return false;
		const auto refs = VansGameplayAssetSchemaRegistry::BuiltIns().CollectDependencies(VansAssetType::ActionGraph, graph);
		if (!ExpectGAF(std::find(refs.begin(), refs.end(), sound) != refs.end(), "Cook closure lost the literal sound GUID")) return false;
		VansEngine::VansAudioManager audio;
		VansSceneAudioResourceRequest request;
		request.assetGuid = sound; request.name = "USP_PistolShot";
		request.path = (project / "Assets/Audio/Weapons/usp_03_spatial.wav").string();
		request.volume = .9f; request.spatial = true; request.referenceDistance = 3.0f; request.maxDistance = 80.0f;
		audio.Load({request});
		if (!ExpectGAF(audio.Get(sound) && !audio.Get(sound)->IsPlaying(), "Pistol asset failed to decode or auto-played")) return false;
		const auto baseLeases = system.GetActiveSourceLeaseCount();
		VansRuntimeWorld world;
		const auto owner = world.CreateEntity({"audio-shooter", "Audio Shooter"});
		const auto emitter = world.CreateEntity({"e132c11e-1ed8-4c25-b8c7-7ffcf8c23901", "Pistol Audio Emitter", owner});
		int positionReads = 0;
		auto service = std::make_shared<VansAudioActionService>(world, audio,
			[&](VansEntityHandle entity, glm::vec3& position) { ++positionReads; position = glm::vec3(1, 2, 3); return entity == emitter; });
		VansGameplayRuntime runtime;
		VansGameplayRuntimeDependencies deps;
		deps.contributors.push_back(VansMakeGameplayPrimitivesGAFContributor());
		deps.contributors.push_back(MakeProjectSchemaContributor(configuration));
		deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Audio", {service}));
		deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.AnimationEvents",
			{std::make_shared<VansFakeActionService>(VansAnimationEventActionCapability())}));
		auto shotQuery = std::make_shared<VansActionServiceAdapter>(VansCombatActionCapability());
		shotQuery->Bind("Combat.FireHitscan", [](const VansActionCommand&) {
			return VansActionCommandResult{VansActionError::None, {}, VansSerializedValue::Object({
				{"surfaceImpact", VansEncodeSurfaceImpact({})}}), {}};
		}, error);
		deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Combat", {shotQuery}));
        deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.VFX",
            {std::make_shared<VansFakeActionService>(VansVFXActionCapability())}));
		deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Decal",
			{std::make_shared<VansDecalActionService>(VansDecalSceneBackend{})}));
		VansAssetObjectRepository objects;
		if (!BootstrapGameplayMemory(database.All(), objects, error)
			|| !runtime.Initialize(database.All(), objects, configuration.settings, deps, error)) return ExpectGAF(false, error.c_str());
		VansGameplayActionHostSetup setup;
		setup.actionSets = {"8ffba417-35f5-5961-a151-789cb8e1d107"};
		const auto unarmed = runtime.CreateHost(world.CreateEntity({"unarmed", "Unarmed"}), setup, error);
		AddHostTagInitializer(setup, "State.Weapon.Pistol.Equipped");
		AddHostTagInitializer(setup, "State.Weapon.Pistol.Aiming");
		const auto host = runtime.CreateHost(owner, setup, error);
		const auto shot = runtime.Assets().ResolveAction("Gameplay.DemoHall.Player.Pistol.Shot");
		if (!ExpectGAF(host && unarmed && shot, "Pistol audio action or host is unavailable")) return false;
		VansActionContext context; context.SetEntity(VansActionContextSlots::Owner, owner);
		if (!ExpectGAF(!unarmed->ActivateAction(shot->id, context) && system.GetActiveSourceLeaseCount() == baseLeases,
			"Rejected shot played audio")) return false;
		for (int i = 1; i <= 3; ++i)
		{
			const auto active = host->ActivateAction(shot->id, context);
			if (!ExpectGAF(static_cast<bool>(active), active.message.c_str())) return false;
			runtime.TickEarly(0.0);
			if (!ExpectGAF(positionReads == i && system.GetActiveSourceLeaseCount() == baseLeases + i,
				"Shot did not create exactly one independent OpenAL voice at the emitter")) return false;
			if (!ExpectGAF(!host->ActivateAction(shot->id, context), "Duplicate shot was accepted")) return false;
			runtime.TickEarly(0.0);
			VansActionEvent finished; finished.stableName = "Pistol_Shot.Finished";
			finished.type = VansMakeStableId<VansActionFieldIdTag>(finished.stableName);
			finished.source = finished.target = owner;
			if (!host->EnqueueEvent(active.action, std::move(finished), error)) return false;
			runtime.TickEarly(0.0);
			if (!ExpectGAF(host->ActiveActions().empty() && positionReads == i
				&& system.GetActiveSourceLeaseCount() == baseLeases + i, "Animation completion duplicated or cut off the shot tail")) return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1750));
		audio.TickAll(1.75, 0,0,0, 0,0,-1, 0,1,0);
		if (!ExpectGAF(system.GetActiveSourceLeaseCount() == baseLeases, "Finished shot voices were not reclaimed")) return false;
		VansActionServiceRegistry registry;
		if (!registry.Register(service, error) || !registry.Seal(error)) return ExpectGAF(false, error.c_str());
		const auto invoke = [&](const char* operation, VansSerializedValue payload)
		{
			VansActionCommand command;
			command.service = service->Capability().service;
			command.command = VansMakeStableId<VansActionFieldIdTag>(operation);
			command.stableName = operation; command.payload = std::move(payload);
			return registry.Execute(command);
		};
		const auto loop = invoke("Audio.Loop", VansSerializedValue::Object({{"sound", VansSerializedValue::String(sound)}}));
		if (!ExpectGAF(loop && loop.resource.IsValid() && system.GetActiveSourceLeaseCount() == baseLeases + 1,
			"Audio loop did not allocate an owned independent voice")) return false;
		const auto resource = VansSerializedValue::Object({{"resource", VansSerializedValue::Object({
			{"index", VansSerializedValue::Int(loop.resource.index)}, {"generation", VansSerializedValue::Int(loop.resource.generation)}})}});
		auto update = resource;
		SetSerializedObjectField(update, "volume", VansSerializedValue::Float(.4));
		if (!ExpectGAF(static_cast<bool>(invoke("Audio.Update", update)), "Audio loop update failed")) return false;
		auto stop = resource;
		SetSerializedObjectField(stop, "fadeOut", VansSerializedValue::Float(.1));
		if (!ExpectGAF(static_cast<bool>(invoke("Audio.Stop", stop)), "Audio fade-out failed")) return false;
		service->Tick(.05);
		if (!ExpectGAF(!invoke("Audio.Update", update) && system.GetActiveSourceLeaseCount() == baseLeases + 1,
			"Stopped handle remained usable or fade ended early")) return false;
		service->Tick(.06);
		if (!ExpectGAF(system.GetActiveSourceLeaseCount() == baseLeases, "Audio fade did not release its voice")) return false;
        auto spatialPayload=VansSerializedValue::Object({{"sound",VansSerializedValue::String(sound)},
            {"spatial",VansSerializedValue::Bool(true)}});
        if (!ExpectGAF(!invoke("Audio.Loop",spatialPayload) && system.GetActiveSourceLeaseCount()==baseLeases,
            "Spatial loop without a position must reject without leasing a source")) return false;
        SetSerializedObjectField(spatialPayload,"position",VansSerializedValue::Object({
            {"x",VansSerializedValue::Float(2)},{"y",VansSerializedValue::Float(1)},{"z",VansSerializedValue::Float(-3)}}));
        const auto spatialLoop=invoke("Audio.Loop",spatialPayload);
        if (!ExpectGAF(spatialLoop && system.GetActiveSourceLeaseCount()==baseLeases+1
            && service->Release(spatialLoop.resource,error) && system.GetActiveSourceLeaseCount()==baseLeases,
            "Spatial world-position loop failed to play or release its independent source")) return false;
		const auto owned = invoke("Audio.Loop", VansSerializedValue::Object({{"sound", VansSerializedValue::String(sound)}}));
		if (!ExpectGAF(owned && service->Release(owned.resource, error) && !service->Release(owned.resource, error)
			&& system.GetActiveSourceLeaseCount() == baseLeases, "Audio action resource cleanup or stale-handle rejection failed")) return false;
		// 音频资源失效仍让正式 Shot 图继续等待动画，不把已射击的动作卡住。
		audio.Clear();
		const auto silent = host->ActivateAction(shot->id, context);
		runtime.TickEarly(0.0);
		if (!ExpectGAF(silent && host->ActiveActions().size() == 1, "Missing audio interrupted the shot animation wait")) return false;
		runtime.Shutdown();
		std::cout << "[GAF] Pistol audio passed project=" << name
			<< " shots=3 overlap=3 rejectedSilent=1 emitter=1 completionKeepsTail=1 naturalCleanup=1 missingAudioContinues=1 cookedReference=1\n";
	}
	return true;
}

bool TestDemoHallPlayerThrowContract()
{
	using namespace VansGraphics;
	namespace fs = std::filesystem;
	fs::path workspace = fs::current_path();
	for (int i = 0; i < 6 && !fs::exists(workspace / "DemoHallProject"); ++i)
		workspace = workspace.parent_path();
	const fs::path project = workspace / "DemoHallProject";
	std::string error;
	Vans::VansGAFProjectConfiguration config;
	if (!Vans::VansGAFProjectConfiguration::LoadForProject(project,
		workspace / "ForestEngine/ForestEngine", config, error)) return ExpectGAF(false, error.c_str());
	const fs::path temporary = fs::temp_directory_path() / "ForestDemoHallThrowContract";
	fs::remove_all(temporary);
	struct Cleanup { fs::path path; ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); } } cleanup{temporary};
	fs::create_directories(temporary / "Assets");
	for (const char* folder : {"PlayerAttack", "PlayerThrow", "WhisperCombat"})
		fs::copy(project / "Assets/GAF" / folder, temporary / "Assets" / folder, fs::copy_options::recursive);
	for (const char* file : {"DemoHallTags.vtagtree", "DemoHallTags.vtagtree.meta"})
		fs::copy_file(project / "Assets/GAF/WindowBreak" / file, temporary / "Assets" / file);
	Vans::VansAssetDatabase db(temporary / "Assets", temporary / "Library");
	if (!ExpectGAF(static_cast<bool>(db.Scan(Vans::VansAssetOperationPolicy::Authoring())), "Throw assets did not scan")) return false;
	Vans::VansAssetObjectRepository objects;
	if (!BootstrapGameplayMemory(db.All(), objects, error)) return ExpectGAF(false, error.c_str());
	Vans::VansGameplayRuntimeDependencies deps;
	deps.contributors.push_back(Vans::VansMakeGameplayPrimitivesGAFContributor());
	deps.contributors.push_back(MakeProjectSchemaContributor(config));
	deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Navigation", {std::make_shared<Vans::VansFakeActionService>(Vans::VansNavigationActionCapability())}));
	deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Combat", {std::make_shared<Vans::VansFakeActionService>(Vans::VansCombatActionCapability())}));
	deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Animation", {std::make_shared<Vans::VansFakeActionService>(Vans::VansAnimationActionCapability())}));
	deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.AnimationEvents", {std::make_shared<Vans::VansFakeActionService>(Vans::VansAnimationEventActionCapability())}));
	deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Projectile", {std::make_shared<Vans::VansFakeActionService>(Vans::VansProjectileActionCapability())}));
	deps.contributors.push_back(MakeTestRuntimeContributor("Gameplay.Attachment", {std::make_shared<Vans::VansFakeActionService>(Vans::VansAttachmentActionCapability())}));
	Vans::VansGameplayRuntime runtime;
	if (!runtime.Initialize(db.All(), objects, config.settings, deps, error)) return ExpectGAF(false, error.c_str());
	Vans::VansGameplayActionHostSetup setup;
	setup.actionSets = {"4534ddf1-e858-468e-a1ab-9e8b98cf6129", "274440c3-2aa8-567f-b0e2-630bed9a15a4"};
	AddHostTagInitializer(setup, "Target.Character.Player");
	const Vans::VansEntityHandle entity{901, 1};
	auto host = runtime.CreateHost(entity, setup, error);
	auto action = runtime.Assets().ResolveAction("Gameplay.DemoHall.Player.Throw.Smoke");
	auto attack = runtime.Assets().ResolveAction("Gameplay.DemoHall.Player.Attack.Crowbar");
	if (!ExpectGAF(host && action && attack && host->GrantedActions().size() == 3, "Throw grant or action missing")) return false;
	Vans::VansActionContext context;
	context.SetEntity(Vans::VansActionContextSlots::Owner, entity);
	context.SetEntity(Vans::VansActionContextSlots::Instigator, entity);
	context.SetEntity(Vans::VansActionContextSlots::Source, entity);
	context.SetEntity(Vans::VansActionContextSlots::PrimaryTarget, entity);
	context.SetSerialized(Vans::VansActionContextSlots::Payload,
		Vans::VansSerializedValue::Object({{"hasProjectile", Vans::VansSerializedValue::Bool(false)}}));
	auto started = host->ActivateAction(action->id, context);
	if (!ExpectGAF(started && !host->ActivateAction(attack->id, context)
		&& !host->ActivateAction(action->id, context), "GAF throw did not block attack or re-entry")) return false;
	auto signal = [&](Vans::VansActionHandle handle, const char* name)
	{
		Vans::VansActionEvent event;
		event.stableName = name;
		event.type = Vans::VansMakeStableId<Vans::VansActionFieldIdTag>(name);
		if (!host->EnqueueEvent(handle, std::move(event), error)) return false;
		runtime.TickEarly(0.01);
		return true;
	};
	runtime.TickEarly(5.0);
	if (!ExpectGAF(host->ActiveActions().size() == 1, "Throw must wait for Clip release, not elapsed time")) return false;
	if (!signal(started.action, "Throw.Release")) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(host->ActiveActions().size() == 1, "Release must leave the remainder of Throw active")) return false;
	if (!signal(started.action, "Throw.Finished")) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(host->ActiveActions().empty() && host->ActivateAction(attack->id, context)
		&& !host->ActivateAction(action->id, context), "Throw completion or reverse attack exclusion failed")) return false;
	runtime.TickEarly(2.6);
	started = host->ActivateAction(action->id, context);
	if (!ExpectGAF(static_cast<bool>(started), "Throw could not repeat")) return false;
	if (!signal(started.action, "Throw.Release") || !signal(started.action, "Throw.Finished")
		|| !ExpectGAF(host->ActiveActions().empty(), "Repeated Throw did not finish")) return false;

	// 真实 clip 和重定向器提供手掌、腰部及模型挂接的检查数据。
	VansAnimationClip clip;
	Skeleton source, target;
	if (!ExpectGAF(VansAnimationClipIO::Load((project / "Assets/Animations/Interaction/Throw/AS_throw_Unreal_Take.vclip").string(), clip, source)
		&& std::abs(clip.duration - 4.533333f) < 0.001f, "Throw clip duration is invalid")) return false;
	// These are sampler/codec contracts, independent of the DemoHall Lua controller.
	if (!ExpectGAF(clip.events.size() == 2 && clip.events[0].name == "Throw.Release"
		&& std::abs(clip.events[0].time - 38.0f / 30.0f) < 0.0001f
		&& clip.events[1].name == "Throw.Finished", "Throw Clip markers are missing")) return false;
	std::string encoded;
	VansAnimationClip decoded;
	Skeleton decodedSkeleton;
	if (!VansAnimationClipBinaryCodec::Encode(clip, source, encoded, error)
		|| !VansAnimationClipBinaryCodec::Decode(encoded, decoded, decodedSkeleton, error)) return ExpectGAF(false, error.c_str());
	if (!ExpectGAF(decoded.events.size() == clip.events.size() && decoded.events[0].id == clip.events[0].id
		&& decoded.boneKeyframes.size() == clip.boneKeyframes.size(), "Clip event round trip changed animation data")) return false;
	auto sampledEvents = [&](float previous, float current, bool loop)
	{
		VansAnimationSampleRequest request;
		request.previousTime = previous; request.currentTime = current;
		request.endTime = decoded.duration; request.loop = loop;
		VansPosePayload payload;
		VansAnimationSampler::Sample(decoded, decodedSkeleton, request, payload);
		return payload.events;
	};
	const auto crossed = sampledEvents(1.0f, 1.5f, false);
	if (!ExpectGAF(crossed.size() == 1 && crossed[0].name == "Throw.Release" && crossed[0].forward,
		"A coarse animation frame missed or duplicated the release")) return false;
	if (!ExpectGAF(sampledEvents(1.5f, 1.5f, false).empty() && sampledEvents(1.5f, 1.6f, false).empty(),
		"Paused or later animation frames replayed an event")) return false;
	const auto reversed = sampledEvents(1.5f, 1.0f, false);
	if (!ExpectGAF(reversed.size() == 1 && !reversed[0].forward, "Reverse event direction was lost")) return false;
	decoded.events.resize(1);
	const auto looped = sampledEvents(0, decoded.duration * 2 + 1.5f, true);
	if (!ExpectGAF(looped.size() == 3 && looped[0].loopIndex == 0 && looped[2].loopIndex == 2,
		"Multi-loop traversal lost release events")) return false;
	decoded.events[0].time = 0;
	if (!ExpectGAF(sampledEvents(0, 0.1f, false).size() == 1 && sampledEvents(0.1f, 0.2f, false).empty(),
		"Start-of-clip event did not fire exactly once")) return false;
	decoded.events[0].time = decoded.duration + 1;
	if (!ExpectGAF(!VansAnimationClipBinaryCodec::Encode(decoded, decodedSkeleton, encoded, error),
		"Clip codec accepted an out-of-range event")) return false;
	VansAnimationController aliases;
	aliases.AddClip("Throw", clip); aliases.AddClip("OtherTake", clip);
	if (!ExpectGAF(aliases.GetClip("Throw")->stableId != aliases.GetClip("OtherTake")->stableId,
		"Controller aliases collided for imported clips sharing a take name")) return false;
	const auto modelPath = project / "Assets/Characters/Survival/Models/survival_character.fbx";
	Vans::VansAssetMeta modelMeta;
	if (!Vans::VansAssetMetaStorage::Load(Vans::VansAssetMeta::MetaPathFor(modelPath), modelMeta, error)) return ExpectGAF(false, error.c_str());
	Assimp::Importer importer;
	const aiScene* scene = importer.ReadFile(modelPath.string(), aiProcess_Triangulate | aiProcess_FlipUVs | aiProcess_GenNormals);
	if (!ExpectGAF(scene != nullptr, "Survival model failed to load")) return false;
	VansSkinnedMeshLoader::ExtractSkeleton(scene, target, 1.0f, Vans::ReadSkeletalMeshImportSettings(modelMeta));
	VansAnimationRigAsset rig;
	VansCompiledAnimationRig compiled;
	VansRetargetProfileAsset profile;
	if (!VansAnimationRigStorage::Load(project / "Assets/AnimationRigs/Survival.vanimrig", rig, error)
		|| !VansAnimationRigCompiler::Compile(rig, target, compiled, error)
		|| !VansRetargetProfileStorage::Load(project / "Assets/Retarget/RTG_UEFN_To_Survival.vretarget", profile, error)) return ExpectGAF(false, error.c_str());
	VansRetargetRuntimeDesc desc;
	desc.translationScaleMode = profile.translationScaleMode;
	desc.translationScale = profile.explicitTranslationScale;
	desc.rootAlignment = profile.rootAlignment;
	desc.targetModelSpaceAlignment = profile.targetModelSpaceAlignment;
	desc.limbChains = profile.limbChains;
	VansRetargetProcessor processor;
	if (!ExpectGAF(processor.Build(source, target, compiled, desc), "Throw retarget failed")) return false;
	const auto handSocket = std::find_if(rig.sockets.begin(), rig.sockets.end(), [](const auto& s) { return s.name == "LeftHand_Smoke"; });
	const auto waistSocket = std::find_if(rig.sockets.begin(), rig.sockets.end(), [](const auto& s) { return s.name == "Waist_Smoke"; });
	if (!ExpectGAF(handSocket != rig.sockets.end() && waistSocket != rig.sockets.end(), "Smoke sockets missing")) return false;
	const int hand = target.boneNameToIndex.at("hand_l");
	const int pelvis = target.boneNameToIndex.at("pelvis");
	if (!ExpectGAF(compiled.sockets[compiled.FindSocketByGuid(handSocket->guid)].boneIndex == hand
		&& compiled.sockets[compiled.FindSocketByGuid(waistSocket->guid)].boneIndex == pelvis, "Smoke attached to wrong bone")) return false;
	glm::vec3 grip(0), axis(0);
	nlohmann::ordered_json poses = nlohmann::ordered_json::array();
	for (int sample = 0; sample <= 16; ++sample)
	{
		VansAnimationSampleRequest request;
		request.currentTime = clip.duration * sample / 16.0f;
		request.endTime = clip.duration;
		request.loop = false;
		VansPosePayload payload;
		if (!ExpectGAF(VansAnimationSampler::Sample(clip, source, request, payload), "Throw pose sampling failed")) return false;
		std::vector<glm::mat4> sourceModels, targetModels;
		VansPoseMath::ToMatrices(payload.localPose, sourceModels);
		for (int i : source.topologicalOrder) if (source.bones[i].parentIndex >= 0) sourceModels[i] = sourceModels[source.bones[i].parentIndex] * sourceModels[i];
		if (!ExpectGAF(processor.Process(sourceModels, source, target, targetModels), "Throw pose retarget failed")) return false;
		const glm::mat4 inverseHand = glm::inverse(targetModels[hand]);
		auto localBone = [&](const char* name) { return glm::vec3(inverseHand * targetModels[target.boneNameToIndex.at(name)][3]); };
		const glm::vec3 knuckles = (localBone("index_01_l") + localBone("middle_01_l") + localBone("ring_01_l") + localBone("pinky_01_l")) * 0.25f;
		const glm::vec3 width = glm::normalize(localBone("index_01_l") - localBone("pinky_01_l"));
		const glm::vec3 normal = glm::normalize(glm::cross(glm::normalize(knuckles), width));
		grip += knuckles * 0.5f + normal * 2.0f;
		axis += width;
		nlohmann::ordered_json frame;
		frame["time"] = request.currentTime;
		for (const char* name : {"root", "pelvis", "spine_01", "spine_05", "head", "upperarm_l", "lowerarm_l", "hand_l", "index_01_l", "pinky_01_l", "upperarm_r", "lowerarm_r", "hand_r", "thigh_l", "calf_l", "foot_l", "thigh_r", "calf_r", "foot_r"})
		{
			const auto p = targetModels[target.boneNameToIndex.at(name)][3];
			if (!ExpectGAF(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z), "Throw retarget produced invalid positions")) return false;
			frame[name] = {p.x,p.y,p.z};
		}
		auto socketMatrix = [](const auto& s) { return glm::translate(glm::mat4(1),s.positionLocal) * glm::mat4_cast(s.rotationLocal); };
		for (const auto* socket : {&*handSocket, &*waistSocket})
		{
			const auto matrix = targetModels[socket == &*handSocket ? hand : pelvis] * socketMatrix(*socket);
			const auto* attachment = compiled.FindAttachmentProfile(
				"f9c8f428-5388-5466-9c5d-a5dbeb564cd5", VansRigAttachmentParentKind::Socket, socket->guid);
			if (!ExpectGAF(attachment != nullptr, "Smoke attachment profile missing")) return false;
			Vans::VansLocalTransform local;
			local.position = attachment->positionLocal;
			local.rotation = attachment->rotationLocal;
			local.scale = attachment->scaleLocal;
			Vans::VansLocalTransform resolved;
			if (!ExpectGAF(Vans::VansLocalTransform::TryFromMatrix(
				glm::scale(glm::mat4(1), glm::vec3(0.01f)) * matrix * local.ToMatrix(), resolved),
				"Smoke world scale cannot be represented by the production TransformGraph")) return false;
			frame[socket->name] = {{matrix[0].x,matrix[1].x,matrix[2].x,matrix[3].x},{matrix[0].y,matrix[1].y,matrix[2].y,matrix[3].y},{matrix[0].z,matrix[1].z,matrix[2].z,matrix[3].z},{0,0,0,1}};
		}
		poses.push_back(frame);
	}
	grip /= 17.0f;
	const glm::quat rotation = glm::rotation(glm::vec3(0,1,0), glm::normalize(axis));
	std::cout << "THROW_GRIP=" << nlohmann::ordered_json({{"position",{grip.x,grip.y,grip.z}}, {"rotation",{rotation.x,rotation.y,rotation.z,rotation.w}}}).dump() << '\n';
	std::ofstream(fs::temp_directory_path() / "ForestDemoHallThrowPoses.json") << poses.dump(2);
	if (!ExpectGAF(glm::length(handSocket->positionLocal - grip) < 0.1f && std::abs(glm::dot(handSocket->rotationLocal,rotation)) > 0.999f, "Smoke grip does not match sampled left palm")) return false;
	lua_State* lua = luaL_newstate();
	if (!ExpectGAF(lua != nullptr, "Throw Lua state unavailable")) return false;
	luaL_openlibs(lua);
	lua_pushstring(lua, project.generic_string().c_str()); lua_setglobal(lua, "throw_project");
	const bool luaOk = luaL_loadfile(lua, (project / "Migration/Throw/throw_lifecycle_test.lua").string().c_str()) == LUA_OK && lua_pcall(lua, 0, 1, 0) == LUA_OK;
	if (!luaOk) error = lua_tostring(lua,-1);
	lua_close(lua);
	return ExpectGAF(luaOk, error.c_str());
}

bool TestHitFeedbackScriptContract()
{
	const auto workspace = VansTests::FixtureWorkspace("DemoHall2Project");
	if (!ExpectGAF(!workspace.empty(), "Missing DemoHall2Project hit feedback fixtures")) return false;
	const auto project = workspace / "DemoHall2Project";
	lua_State* state = luaL_newstate();
	if (!state) return false;
	luaL_openlibs(state);
	lua_pushstring(state, project.generic_string().c_str()); lua_setglobal(state, "feedback_project");
	const auto path = project / "Tests/hit_feedback_contract.lua";
	const bool ok = luaL_loadfile(state, path.string().c_str()) == LUA_OK && lua_pcall(state, 0, 0, 0) == LUA_OK;
	const std::string error = ok ? "" : lua_tostring(state, -1);
	lua_close(state);
	return ExpectGAF(ok, error.c_str());
}

bool TestDeathHitReactionScriptContract()
{
	std::filesystem::path workspace = std::filesystem::current_path();
	for (int i=0; i<6 && !std::filesystem::exists(workspace / "DustV3Project"); ++i) workspace = workspace.parent_path();
	lua_State* state = luaL_newstate();
	if (!state) return false;
	luaL_openlibs(state);
	const auto project = (workspace / "DustV3Project").generic_string();
	lua_pushstring(state, project.c_str()); lua_setglobal(state, "reaction_project");
	const auto path = workspace / "DustV3Project/Tests/death_hit_reaction_contract.lua";
	const bool ok = luaL_loadfile(state, path.string().c_str()) == LUA_OK && lua_pcall(state, 0, 0, 0) == LUA_OK;
	const std::string error = ok ? "" : lua_tostring(state, -1);
	lua_close(state);
	return ExpectGAF(ok, error.c_str());
}

bool TestWeaponDeathDropContract()
{
	std::filesystem::path workspace = std::filesystem::current_path();
	for (int i=0; i<6 && !std::filesystem::exists(workspace / "DustV3Project"); ++i) workspace = workspace.parent_path();
	lua_State* state = luaL_newstate();
	if (!state) return false;
	luaL_openlibs(state);
	const auto project = (workspace / "DustV3Project").generic_string();
	lua_pushstring(state, project.c_str()); lua_setglobal(state, "reaction_project");
	const auto path = workspace / "DustV3Project/Tests/weapon_death_drop_contract.lua";
	const bool luaOk = luaL_loadfile(state, path.string().c_str()) == LUA_OK && lua_pcall(state, 0, 0, 0) == LUA_OK;
	const std::string error = luaOk ? "" : lua_tostring(state, -1);
	lua_close(state);
	if (!ExpectGAF(luaOk, error.c_str())) return false;

	auto& physics = VansEngine::VansPhysicsSystem::GetInstance();
	if (!ExpectGAF(physics.Initialize(), "Deferred rigid body physics initialization failed")) return false;
	const auto id = Vans::VansTransformStore::Allocate();
	const auto floorId = Vans::VansTransformStore::Allocate();
	Vans::VansTransform transform = Vans::VansTransformStore::Read(id);
	transform.m_Position = glm::vec3(0); transform.m_Rotation = glm::vec3(0); transform.m_Scale = glm::vec3(1);
	Vans::VansTransformStore::Write(id, transform);
	Vans::VansTransform ground = Vans::VansTransformStore::Read(floorId);
	ground.m_Position = glm::vec3(0); ground.m_Rotation = glm::vec3(0); ground.m_Scale = glm::vec3(1);
	Vans::VansTransformStore::Write(floorId, ground);
	VansEngine::PhysicsNodeProperties properties;
	properties.enabled = false; properties.bodyType = VansEngine::PhysicsBodyType::Dynamic;
	properties.mass = 3.3f; properties.boxExtents = glm::vec3(.474f,.036f,.136f);
	properties.material.restitution = 0;
	VansEngine::VansPhysicsNode body, floor;
	body.Initialize(properties, id);
	bool ok = ExpectGAF(!body.IsEnabled() && !body.HasActor(), "Disabled body created a physics actor");
	transform.m_Position = glm::vec3(2,4,1);
	Vans::VansTransformStore::Write(id, transform);
	body.SetEnabled(true);
	const auto* actor = static_cast<const physx::PxRigidActor*>(body.GetActorIdentity());
	const auto* dynamic = actor ? actor->is<physx::PxRigidDynamic>() : nullptr;
	ok &= ExpectGAF(dynamic && dynamic->getGlobalPose().p == physx::PxVec3(2,4,1), "Activation did not use current world pose");
	if (dynamic)
	{
		ok &= ExpectGAF(std::abs(dynamic->getMass()-3.3f)<1e-5f, "Rigid body configured mass was lost");
		const auto inertia = dynamic->getMassSpaceInertiaTensor();
		ok &= ExpectGAF(std::abs(inertia.x - 3.3f/3.0f*(.036f*.036f+.136f*.136f))<1e-5f,
			"Rigid body inertia was calculated before its shape existed");
		body.SetEnabled(true);
		ok &= ExpectGAF(body.GetActorIdentity()==static_cast<const void*>(dynamic), "Repeated activation recreated the actor");
		properties.enabled = true; properties.bodyType = VansEngine::PhysicsBodyType::Static;
		properties.boxExtents = glm::vec3(10,.1f,10); floor.Initialize(properties,floorId);
		for (int frame=0;frame<240;++frame)
		{
			auto* scene = VansEngine::VansPhysicsNativeAccess::Scene(physics);
			scene->simulate(1.0f/120.0f); scene->fetchResults(true);
		}
		ok &= ExpectGAF(dynamic->getGlobalPose().p.y>.1f && dynamic->getGlobalPose().p.y<.2f,
			"Dropped body did not land on the floor");
		const auto point = dynamic->getGlobalPose().p;
		const auto velocity = body.GetLinearVelocity();
		ok &= ExpectGAF(body.ApplyImpulseAtPosition(glm::vec3(0,0,-6), glm::vec3(point.x+.3f,point.y,point.z),4), "Dropped body rejected impulse");
		ok &= ExpectGAF(std::abs(body.GetLinearVelocity().z-velocity.z+6.0f/3.3f)<1e-5f, "Impulse ignored body mass");
		ok &= ExpectGAF(glm::length(body.GetAngularVelocity())>.1f && glm::length(body.GetAngularVelocity())<4.01f, "Off-center impulse did not produce bounded rotation");
		ok &= ExpectGAF(!floor.ApplyImpulseAtPosition(glm::vec3(1),glm::vec3(0),4), "Static body accepted impulse");
		ok &= ExpectGAF(!body.ApplyImpulseAtPosition(glm::vec3(1),glm::vec3(0),-1), "Negative angular limit accepted");
		body.SetEnabled(false);
		ok &= ExpectGAF(!body.ApplyImpulseAtPosition(glm::vec3(1),glm::vec3(0),4), "Disabled body accepted impulse");
		ok &= ExpectGAF(!dynamic->getScene(), "Disabling body did not remove it from physics");
		ok &= ExpectGAF(body.ResetMotion(glm::vec3(9,4,1),glm::vec3(0,45,0),glm::vec3(1,2,3),glm::vec3(4,5,6)), "Disabled pool body failed to reset");
		ok &= ExpectGAF(dynamic->getGlobalPose().p==physx::PxVec3(9,4,1) && body.GetLinearVelocity()==glm::vec3(1,2,3)
			&& !dynamic->getScene(), "Pool reset changed activation or lost motion");
		body.SetEnabled(true);
		ok &= ExpectGAF(body.GetAngularVelocity()==glm::vec3(4,5,6), "Pool activation lost reset velocity");
		body.SetEnabled(false);
	}
	body.Shutdown(); floor.Shutdown(); physics.Shutdown();
	Vans::VansTransformStore::Release(id); Vans::VansTransformStore::Release(floorId);
	if (ok) std::cout << "WEAPON_DEATH_DROP_PHYSICS_PASS deferred=1 currentPose=1 mass=3.3 inertia=1 gravity=1 floor=1\n";
	return ok;
}

bool TestGAFLuaBridgeContract()
{
	lua_State* state = luaL_newstate();
	if (!ExpectGAF(state != nullptr, "GAF Lua contract could not create a Lua state")) return false;
	struct CloseLua
	{
		lua_State* state = nullptr;
		~CloseLua()
		{
			if (!state) return;
			VansRuntime::VansLuaGameplayActionBridge::Shutdown(state);
			lua_close(state);
		}
	} close{ state };
	luaL_openlibs(state);
	lua_newtable(state);
	VansRuntime::VansLuaGameplayActionBridge::Register(state);
	lua_setglobal(state, "vans");
	static constexpr const char* Contract = R"(
		assert(type(vans.action.give_action) == "function")
		assert(type(vans.action.revoke_action) == "function")
		assert(type(vans.action.apply_action_set) == "function")
		assert(type(vans.action.can_activate) == "function")
		assert(type(vans.action.try_activate) == "function")
		assert(type(vans.action.request_cancel) == "function")
		assert(type(vans.action.interrupt) == "function")
		assert(type(vans.action.query_actions) == "function")
		assert(type(vans.action.inspect_action) == "function")
		assert(type(vans.action.subscribe_action_event) == "function")
		assert(type(vans.action.unsubscribe_action_event) == "function")
		local entity = vans.target.entity("entity-guid")
		local location = vans.target.location(1, 2, 3)
		local ray = vans.target.ray(1, 2, 3, 0, 0, 1, 250)
		local set = vans.target.set({entity, location, ray})
		assert(#entity.values == 1 and entity.values[1].kind == "Entity" and
			entity.values[1].guid == "entity-guid")
		assert(#location.values == 1 and location.values[1].kind == "Location" and
			location.values[1].value.x == 1 and location.values[1].value.z == 3)
		assert(#ray.values == 1 and ray.values[1].kind == "Ray" and
			ray.values[1].origin.z == 3 and ray.values[1].direction.z == 1 and
			ray.values[1].length == 250)
		assert(#set.values == 3)
		return set
	)";
	if (luaL_loadstring(state, Contract) != LUA_OK || lua_pcall(state, 0, 1, 0) != LUA_OK)
	{
		const char* message = lua_tostring(state, -1);
		return ExpectGAF(false, message ? message : "GAF Lua contract failed");
	}
	Vans::VansTargetData targetData;
	std::string error;
	const bool decoded = VansRuntime::VansDecodeLuaTargetData(state, -1,
		[](std::string_view guid)
		{
			return guid == "entity-guid" ? Vans::VansEntityHandle{ 77, 3 }
				: Vans::VansEntityHandle{};
		}, targetData, error);
	const auto* entity = decoded && targetData.values.size() == 3
		? std::get_if<Vans::VansEntityHandle>(&targetData.values[0]) : nullptr;
	const auto* location = decoded && targetData.values.size() == 3
		? std::get_if<Vans::VansTargetLocation>(&targetData.values[1]) : nullptr;
	const auto* ray = decoded && targetData.values.size() == 3
		? std::get_if<Vans::VansTargetRay>(&targetData.values[2]) : nullptr;
	if (!ExpectGAF(decoded && entity && entity->index == 77 && entity->generation == 3 &&
		location && location->value == std::array<double, 3>{ 1.0, 2.0, 3.0 } &&
		ray && ray->origin == std::array<double, 3>{ 1.0, 2.0, 3.0 } &&
		ray->direction == std::array<double, 3>{ 0.0, 0.0, 1.0 } && ray->length == 250.0,
		error.empty() ? "GAF Lua TargetData builders were not consumed by the runtime codec"
			: error.c_str())) return false;
	std::string rejectedError;
	const bool acceptedUnresolvedEntity = VansRuntime::VansDecodeLuaTargetData(state, -1,
		[](std::string_view) { return Vans::VansEntityHandle{}; }, targetData, rejectedError);
	const auto* preservedEntity = targetData.values.size() == 3
		? std::get_if<Vans::VansEntityHandle>(&targetData.values[0]) : nullptr;
	return ExpectGAF(!acceptedUnresolvedEntity &&
		rejectedError == "Lua TargetData Entity GUID could not be resolved" &&
		preservedEntity && preservedEntity->index == 77 && preservedEntity->generation == 3,
		"Lua TargetData accepted an unresolved Entity or overwrote the last valid value");
}
