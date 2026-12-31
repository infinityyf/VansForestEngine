#include "../../SceneCore/VansSceneEnvironmentAuthoring.h"
#include "../../../EditorBackend/VansGUIBackEnd.h"
#include "../../SceneCore/VansSceneRainAuthoring.h"
#include "../../SceneCore/VansSceneWindAuthoring.h"
#include "../../SceneCore/VansSceneLightComponentConfig.h"
#include "../../AICore/VansAIWorld.h"
#include "../../RenderCore/VansCameraControlArbiter.h"
#include "../../ParticleCore/Authoring/VansParticleAuthoringSchema.h"
#include "EngineAPIImpl.h"
#include "VansEditorRuntimeComponentAccess.h"
#include "VansEditorValueConversions.h"
#include "../../Util/VansProfiler.h"
#include "VansRenderTexturePreviewSession.h"
#include "../../RenderCore/VulkanCore/VansVKUIDocumentPreview.h"
#include "VansEditorPreviewRegistry.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../AssetCore/Importers/Shader/VansShaderCompiler.h"
#include "../../RenderCore/WaterCore/VansWaterGeometryClipmap.h"

#include "AnimationAuthoringBridge.h"
#include "AnimationPreviewAttachmentAuthoringService.h"
#include "AnimationPreviewRigAuthoringService.h"
#include "AnimationPreviewParameterEditing.h"
#include "../../AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../../AnimationCore/Serialization/VansRetargetProfileJsonCodec.h"
#include "EngineCommandContext.h"
#include "ModelAssetPlacementPreparationService.h"
#include "RuntimeGeneratedMaterialAssetService.h"
#include "VansMaterialLiveEditService.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../MaterialCore/VansClothMaterialParameters.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../AuthoringCore/Terrain/VansTerrainAuthoringSession.h"
#include "../../AuthoringCore/Navigation/VansNavigationAuthoringSession.h"
#include "../../AuthoringCore/Pcg/VansPcgSplineAuthoringSession.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../RenderCore/PcgCore/VansPcgSplinePreviewSession.h"
#include "../../RenderCore/VansCamera.h"
#include "../../RenderCore/VansRenderSystem.h"
#include "../../RenderCore/VansAnimationPreviewRenderer.h"
#include "../../RenderCore/VansMaterial.h"
#include "../../PostProcessCore/Serialization/VansPostProcessProfileJsonCodec.h"
#include "../../RenderCore/ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/VansSceneRuntimeFramePort.h"
#include "../../RenderCore/VansRenderNode.h"
#include "../../RenderCore/VansShaderManager.h"
#include "../../RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../../RenderCore/SceneBuild/VansSceneAssembly.h"
#include "../../RenderCore/TerrainCore/VansTerrain.h"
#include "../../RenderCore/TerrainCore/VansTerrainRvtDiagnostics.h"
#include "../../RenderCore/WaterCore/VansWaterFFT.h"
#include "../../RenderCore/WaterCore/VansWaterSystem.h"
#include "../../RenderCore/WeatherCore/VansRainRenderSystem.h"
#include "../../RenderCore/VulkanCore/VansMesh.h"
#include "../../RenderCore/VansRenderSettings.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../../RenderCore/VulkanCore/VansVKImage.h"
#include "../../RenderCore/VulkanCore/VansVKMemoryManager.h"
#include "../../RenderCore/VulkanCore/VansPipelineRegistry.h"
#include "../../RenderCore/VulkanCore/VansRenderDocCapture.h"
#include "../../RenderCore/VulkanCore/VansRenderPass.h"
#include "../../RenderCore/VulkanCore/VansTexture.h"
#include "../../PhysicsCore/VansCollisionLayerManager.h"
#include "../../PhysicsCore/VansPhysics.h"
#include "../../PhysicsCore/VansPhysicsVehicle.h"

#include "../../VansTimer.h"
#include "../../SceneCore/VansSceneDocument.h"
#include "../../SceneCore/VansSceneAnimationComponentReader.h"
#include "../../SceneCore/Storage/VansSceneFileStorage.h"
#include "../../SceneCore/VansSceneEntityFactory.h"
#include "../../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../../SceneCore/VansSceneRuntimeProjection.h"
#include "../../SceneCore/VansSceneSchema.h"
#include "../../SceneCore/Serialization/VansVegetationConfigCodec.h"
#include "../../SceneCore/VansSceneParentReference.h"
#include "../../SceneCore/VansSceneContentBuildPlan.h"
#include "../../SceneCore/VansSceneResourceLoadContext.h"
#include "../../TimelineCore/VansTimelineTypes.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../RuntimeUI/Public/VansUIComponent.h"
#include "../../RuntimeUI/Public/VansUIComponentRegistry.h"
#include "../../RuntimeUI/Public/VansUIDocument.h"
#include "../../RuntimeUI/Public/VansUIScreen.h"
#include "../../RuntimeUI/Public/VansUISystem.h"
#include "../../RuntimeUI/Serialization/VansUIDocumentLoader.h"
#include "../../RuntimeUI/Serialization/VansUIDocumentValidator.h"
#include "../../RuntimeUI/Serialization/VansUIScreenConfigReader.h"
#include "../../AnimationCore/VansAnimationNode.h"
#include "../../AnimationCore/VansAnimationController.h"
#include "../../AnimationCore/VansSkinnedMeshLoader.h"
#include "../../AnimationCore/VansAnimatorIO.h"
#include "../../AnimationCore/VansAnimatorRuntimeCompiler.h"
#include "../../AnimationCore/MotionMatching/VansMotionMatching.h"
#include "../../ScriptCore/VansScriptContext.h"
#include "../../SceneRuntime/Transform/VansTransformStore.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"

#include "../../Util/VansInputManager.h"
#include "../../Util/VansLog.h"
#include "../../RuntimeCore/VansThreadContract.h"

#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/gtc/quaternion.hpp>
#include <../../GLM/gtx/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <mutex>
#include <array>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include <functional>
#include <thread>

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <sstream>

using namespace physx;
using namespace physx::vehicle2;


namespace Vans::EditorAPI
{

	namespace
	{
		using Detail::ToEditorVec3;
		using Detail::ToRuntimeVec3;
		using Detail::Vec3SerializedValue;

		void ApplyRuntimeUIOutputExtent(std::uint32_t width, std::uint32_t height)
		{
			VANS_ASSERT_MAIN_THREAD();
			auto& uiSystem = VansRuntime::VansUISystem::Get();
			if (width > 0 && height > 0 && uiSystem.IsInitialized())
				uiSystem.SetScreenSize(width, height);
		}

		bool TryToSceneParentReference(
			const RuntimeParentReference& source,
			std::optional<Vans::VansSceneParentReference>& output,
			std::string& error)
		{
			output.reset();
			if (source.kind == RuntimeParentKind::None)
				return source.entityGuid.empty()
					&& source.animationComponentGuid.empty() && source.anchorGuid.empty() && source.poseCheckpoint.empty();

			Vans::VansSceneParentReference parent;
			parent.poseCheckpoint = source.poseCheckpoint;
			if (!Vans::VansAssetGuid::TryParse(source.entityGuid, parent.entityGuid))
			{
				error = "Parent entity GUID is invalid";
				return false;
			}
			switch (source.kind)
			{
			case RuntimeParentKind::Entity:
				parent.kind = Vans::VansSceneParentKind::Entity;
				if (!source.animationComponentGuid.empty() || !source.anchorGuid.empty() || !source.poseCheckpoint.empty())
				{
					error = "Entity parent must not contain animation or anchor GUIDs";
					return false;
				}
				break;
			case RuntimeParentKind::Bone:
			case RuntimeParentKind::Socket:
				parent.kind = source.kind == RuntimeParentKind::Bone
					? Vans::VansSceneParentKind::Bone : Vans::VansSceneParentKind::Socket;
				if (!Vans::VansAssetGuid::TryParse(
					source.animationComponentGuid, parent.animationComponentGuid)
					|| !Vans::VansAssetGuid::TryParse(source.anchorGuid, parent.anchorGuid))
				{
					error = "Bone or socket parent contains an invalid component or anchor GUID";
					return false;
				}
				break;
			default:
				error = "Parent kind is invalid";
				return false;
			}
			output = std::move(parent);
			return true;
		}

		Vans::VansTransformReparentMode ToRuntimeReparentMode(
			RuntimeReparentTransformPolicy policy)
		{
			switch (policy)
			{
			case RuntimeReparentTransformPolicy::KeepLocal:
				return Vans::VansTransformReparentMode::KeepLocal;
			case RuntimeReparentTransformPolicy::Snap:
				return Vans::VansTransformReparentMode::Snap;
			case RuntimeReparentTransformPolicy::KeepWorld:
			default:
				return Vans::VansTransformReparentMode::KeepWorld;
			}
		}

		using Backend = VansGraphics::VansUpscalerBackend;
		using Quality = VansGraphics::VansUpscaleQualityMode;
		static_assert(unsigned(Backend::Off) == unsigned(UpscalerBackend::Off) &&
			unsigned(Backend::FSR) == unsigned(UpscalerBackend::FSR) &&
			unsigned(Backend::DLSS) == unsigned(UpscalerBackend::DLSS));
		static_assert(unsigned(Quality::NativeAA) == unsigned(UpscaleQualityMode::NativeAA) &&
			unsigned(Quality::Quality) == unsigned(UpscaleQualityMode::Quality) &&
			unsigned(Quality::Balanced) == unsigned(UpscaleQualityMode::Balanced) &&
			unsigned(Quality::Performance) == unsigned(UpscaleQualityMode::Performance) &&
			unsigned(Quality::UltraPerformance) == unsigned(UpscaleQualityMode::UltraPerformance));

		UpscalerBackend ToEditorBackend(Backend backend)
		{
			return backend <= Backend::DLSS ? static_cast<UpscalerBackend>(backend) : UpscalerBackend::Off;
		}

		UpscaleQualityMode ToEditorQuality(Quality quality)
		{
			return quality <= Quality::UltraPerformance ? static_cast<UpscaleQualityMode>(quality) : UpscaleQualityMode::NativeAA;
		}

		UpscalerCapabilitiesSnapshot ToEditorCapabilities(
			const VansGraphics::VansUpscalerCapabilities& capabilities)
		{
			UpscalerCapabilitiesSnapshot output;
			output.backend = ToEditorBackend(capabilities.backend);
			output.compiledIn = capabilities.compiledIn;
			output.runtimeAvailable = capabilities.runtimeAvailable;
			output.deviceSupported = capabilities.deviceSupported;
			output.supportedQualityMask = capabilities.supportedQualityMask;
			output.featureVersion = capabilities.featureVersion;
			output.unavailableReason = capabilities.unavailableReason;
			return output;
		}

		using PreviewTextureCache = VansEditorPreviewRegistry::PreviewTextureCache;

		void RetireImageView(VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device, VkDevice logicalDevice, VkImageView view)
		{
			if (view == VK_NULL_HANDLE || logicalDevice == VK_NULL_HANDLE) return;
			previewState.RetireResource([logicalDevice, view]() mutable
				{ VansGraphics::VansVKImage::DestroyImageView(logicalDevice, view); }, device);
		}

		std::filesystem::path ResolveEditorUIAssetPath(const std::string& path)
		{
			const auto candidate = std::filesystem::u8path(path);
			if (candidate.is_absolute())
				return candidate;

			auto& projectManager = Vans::VansProjectManager::Get();
			if (projectManager.IsProjectLoaded())
				return std::filesystem::u8path(projectManager.ResolveAssetPath(path));

			const std::string& engineRoot = projectManager.GetPathResolver().GetEngineRoot();
			return engineRoot.empty() ? candidate : std::filesystem::u8path(engineRoot) / candidate;
		}

		const char* UIScreenLayerToString(VansRuntime::VansUIScreenLayer layer)
		{
			switch (layer)
			{
			case VansRuntime::VansUIScreenLayer::WorldSpaceUI: return "WorldSpaceUI";
			case VansRuntime::VansUIScreenLayer::HUD: return "HUD";
			case VansRuntime::VansUIScreenLayer::Screen: return "Screen";
			case VansRuntime::VansUIScreenLayer::ModalDim: return "ModalDim";
			case VansRuntime::VansUIScreenLayer::Modal: return "Modal";
			case VansRuntime::VansUIScreenLayer::Tooltip: return "Tooltip";
			case VansRuntime::VansUIScreenLayer::Toast: return "Toast";
			case VansRuntime::VansUIScreenLayer::DebugUI: return "DebugUI";
			default: return "Screen";
			}
		}

		bool ReadEditorUIScreenConfig(const std::string& path,
		                              VansRuntime::VansUIScreenConfig& config,
		                              std::vector<std::string>& diagnostics)
		{
			VansRuntime::VansUIAssetDocument document;
			std::string error;
			if (!VansRuntime::VansUIDocumentLoader::Load(ResolveEditorUIAssetPath(path), document, error))
			{
				diagnostics.push_back("Config: failed to read " + path + " (" + error + ")");
				return false;
			}

			return VansRuntime::VansUIScreenConfigReader::Read(
				document.root,
				config,
				diagnostics) &&
				VansRuntime::VansUIDocumentValidator::ValidateScreenConfig(config, diagnostics);
		}

		void ClearEditorRenderTexturePreviewCaches(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device)
		{
			const VkDevice logicalDevice = device ? device->GetLogicDevice() : VK_NULL_HANDLE;
			for (auto& cache : previewState.imageCaches)
			{
				previewState.RetireTexture(cache.registration, device);
				RetireImageView(previewState, device, logicalDevice, cache.opaqueView);
				cache = {};
			}
			previewState.imageCaches.clear();
			auto& viewportCache = previewState.viewportCache;
			previewState.RetireTexture(viewportCache.registration, device);
			viewportCache = {};

			auto& reflection = previewState.reflectionProbeBinding;
			if (reflection && m_GUIBackEnd) m_GUIBackEnd->UnregisterFrameTextureBinding(reflection.get());
			reflection.reset();
		}

		RenderTexturePreview BuildImagePreviewInCache(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device,
			PreviewTextureCache& cache,
			RenderTextureId id,
			const char* name,
			VansGraphics::VansVKImage& image,
			VkImageLayout layout,
			VkSampler samplerOverride,
			bool opaque)
		{
			RenderTexturePreview preview;
			preview.id = id;
			preview.name = name ? name : "";

			VkImageView imageView = image.GetImageView();
			VkSampler sampler = samplerOverride != VK_NULL_HANDLE ? samplerOverride : image.GetSampler();
			if (imageView == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
				return preview;

			if (!cache.texture || cache.image != image.GetImage() || cache.imageView != imageView ||
				cache.sampler != sampler || cache.layout != layout ||
				opaque != (cache.opaqueView != VK_NULL_HANDLE))
			{
				previewState.RetireTexture(cache.registration, device);
				cache.texture = nullptr;
				RetireImageView(previewState, device, device ? device->GetLogicDevice() : VK_NULL_HANDLE, cache.opaqueView);
				cache.opaqueView = VK_NULL_HANDLE;
				if (opaque)
				{
					if (!device) return preview;
					// GI 的 alpha 存放置信度/历史长度；预览 RGB 时不能把它当透明度。
					cache.opaqueView = image.CreateLayerMipView(device->GetLogicDevice(), 0, 0,
						{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
						 VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ONE});
					if (cache.opaqueView == VK_NULL_HANDLE) return preview;
				}
				cache.image = image.GetImage();
				cache.imageView = imageView;
				cache.sampler = sampler;
				cache.layout = layout;
				cache.registration = previewState.RegisterTextureFromMain(
					"render-texture:" + std::to_string(id),
					image,
					sampler,
					opaque ? cache.opaqueView : imageView,
					layout,
					cache.texture);
			}

			VkExtent3D extent = image.GetImageDimension();
			preview.texture = cache.texture;
			preview.width = extent.width;
			preview.height = extent.height;
			return preview;
		}

		RenderTexturePreview BuildImagePreview(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device,
			RenderTextureId id,
			const char* name,
			VansGraphics::VansVKImage& image,
			VkImageLayout layout,
			VkSampler samplerOverride = VK_NULL_HANDLE,
			bool opaque = false)
		{
			auto& caches = previewState.imageCaches;
			auto it = std::find_if(caches.begin(), caches.end(),
				[id](const PreviewTextureCache& cache) { return cache.id == id; });
			if (it == caches.end())
				it = caches.insert(caches.end(), PreviewTextureCache{ id });
			return BuildImagePreviewInCache(previewState, device, *it, id, name,
				image, layout, samplerOverride, opaque);
		}

		VansGraphics::VansTerrain* GetRuntimeTerrain(VansGraphics::VansScene* scene)
		{
			if (!scene)
				return nullptr;

			auto* renderNode = scene->GetTerrainRenderNode();
			auto* terrainNode = dynamic_cast<VansGraphics::VansTerrainRenderNode*>(renderNode);
			return terrainNode ? terrainNode->GetTerrain() : nullptr;
		}

		VansScriptContext& GetDefaultScriptContext()
		{
			static VansScriptContext scriptContext;
			return scriptContext;
		}

		const char* ToAIValueTypeLabel(Vans::VansAIValueType type)
		{
			switch (type)
			{
			case Vans::VansAIValueType::Bool: return "Bool";
			case Vans::VansAIValueType::Int: return "Int";
			case Vans::VansAIValueType::Float: return "Float";
			case Vans::VansAIValueType::Vector3: return "Vector3";
			case Vans::VansAIValueType::Entity: return "Entity";
			}
			return "Unknown";
		}

		std::string FormatAIValue(const Vans::VansAIValue& value)
		{
			return std::visit([](const auto& typedValue)
			{
				using ValueType = std::decay_t<decltype(typedValue)>;
				std::ostringstream stream;
				if constexpr (std::is_same_v<ValueType, bool>)
					stream << (typedValue ? "true" : "false");
				else if constexpr (std::is_same_v<ValueType, glm::vec3>)
					stream << typedValue.x << ", " << typedValue.y << ", " << typedValue.z;
				else if constexpr (std::is_same_v<ValueType, Vans::VansEntityHandle>)
				{
					if (typedValue.IsValid())
						stream << typedValue.index << ':' << typedValue.generation;
					else
						stream << "<none>";
				}
				else
					stream << typedValue;
				return stream.str();
			}, value);
		}

		const char* ToNavigationPathStatusLabel(Vans::VansNavigationPathStatus status)
		{
			switch (status)
			{
			case Vans::VansNavigationPathStatus::None: return "None";
			case Vans::VansNavigationPathStatus::Complete: return "Complete";
			case Vans::VansNavigationPathStatus::Partial: return "Partial";
			case Vans::VansNavigationPathStatus::Failed: return "Failed";
			}
			return "Unknown";
		}

		const char* ToAIPathRequestReasonLabel(Vans::VansNavigationRequestReason reason)
		{
			switch (reason)
			{
			case Vans::VansNavigationRequestReason::None: return "None";
			case Vans::VansNavigationRequestReason::InitialTarget: return "InitialTarget";
			case Vans::VansNavigationRequestReason::TargetMoved: return "TargetMoved";
			case Vans::VansNavigationRequestReason::ForceTargetMoved: return "ForceTargetMoved";
			case Vans::VansNavigationRequestReason::PathRecovery: return "PathRecovery";
			case Vans::VansNavigationRequestReason::Patrol: return "Patrol";
			}
			return "Unknown";
		}

		Vec3 ToEditorVec3(const physx::PxVec3& value)
		{
			return { value.x, value.y, value.z };
		}

		Vec2 ToEditorVec2(const glm::vec2& value)
		{
			return { value.x, value.y };
		}

		Vec4 ToEditorVec4(const glm::vec4& value)
		{
			return { value.x, value.y, value.z, value.w };
		}

		const char* ToMainCameraCullClassLabel(VansGraphics::VansMainCameraCullClass cullClass)
		{
			switch (cullClass)
			{
			case VansGraphics::VansMainCameraCullClass::Opaque:
				return "Opaque";
			case VansGraphics::VansMainCameraCullClass::Hair:
				return "Hair";
			case VansGraphics::VansMainCameraCullClass::Transparent:
				return "Transparent";
			case VansGraphics::VansMainCameraCullClass::ForwardOpaquePreAtmosphere:
				return "Forward Opaque";
			case VansGraphics::VansMainCameraCullClass::Decal:
				return "Decal";
			default:
				return "Unknown";
			}
		}

		glm::vec2 ToRuntimeVec2(const Vec2& value)
		{
			return glm::vec2(value.x, value.y);
		}

		glm::vec4 ToRuntimeVec4(const Vec4& value)
		{
			return glm::vec4(value.x, value.y, value.z, value.w);
		}

		bool ResolveProjectAnimationAsset(
			const std::string& guidText,
			Vans::VansAssetType expectedType,
			const std::string& pathHint,
			std::filesystem::path& path,
			std::string& error)
		{
			path.clear();
			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(guidText, guid))
			{
				error = "Invalid animation dependency GUID '" + guidText + "'";
				return false;
			}
			const auto record = Vans::VansProjectManager::Get().FindAssetRecord(guid);
			if (!record || record->state == Vans::VansAssetState::Missing)
			{
				error = "Animation dependency cannot resolve GUID '" + guidText
					+ "' in the current project (hint: '" + pathHint + "')";
				return false;
			}
			if (record->type != expectedType)
			{
				error = "Animation dependency GUID '" + guidText + "' has the wrong asset type";
				return false;
			}
			path = expectedType == Vans::VansAssetType::Model
				? record->sourcePath
				: (!record->artifactPath.empty() ? record->artifactPath : record->sourcePath);
			if (path.is_relative() && Vans::VansProjectManager::Get().IsProjectLoaded())
				path = std::filesystem::path(Vans::VansProjectManager::Get().GetProjectRootPath()) / path;
			path = path.lexically_normal();
			if (path.empty() || !std::filesystem::exists(path))
			{
				error = "Animation dependency has no readable project/engine asset";
				return false;
			}
			return true;
		}

		template <typename Asset>
		std::shared_ptr<const Asset> ResolveProjectAnimationObject(
			const std::string& guidText,
			Vans::VansAssetType expectedType,
			std::string& error)
		{
			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(guidText, guid))
			{
				error = "Invalid animation configuration GUID '" + guidText + "'";
				return {};
			}
			Vans::VansAssetObjectSnapshotInfo info;
			const auto& repository =
				Vans::VansProjectManager::Get().GetAssetObjectRepository();
			if (!repository.FindInfo(guid, info) || info.assetType != expectedType)
			{
				error = "Animation configuration is not loaded in memory: " + guidText;
				return {};
			}
			auto object = repository.ResolveLatest<Asset>(guid);
			if (!object)
				error = "Animation configuration repository object type mismatch: " + guidText;
			return object;
		}

		bool ResolveAnimationPreviewMask(
			const VansGraphics::VansAnimationLayerDefinition& layer,
			std::shared_ptr<const VansGraphics::VansBoneMaskAsset>& mask,
			std::string& error)
		{
			mask.reset();
			// 空引用沿用运行时的全身 Overlay；显式引用仍必须解析成功。
			if (layer.maskGuid.empty()) return true;
			mask = ResolveProjectAnimationObject<VansGraphics::VansBoneMaskAsset>(
				layer.maskGuid, Vans::VansAssetType::BoneMask, error);
			return mask != nullptr;
		}

		bool LoadAnimationPreviewSkeleton(
			const std::string& modelGuid,
			VansGraphics::Skeleton& skeleton,
			std::string& sourcePath,
			std::string& error)
		{
			std::filesystem::path path;
			if (!ResolveProjectAnimationAsset(modelGuid, Vans::VansAssetType::Model, {}, path, error))
				return false;
			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(modelGuid, guid))
			{
				error = "Invalid animation preview model GUID";
				return false;
			}
			const auto meta = Vans::VansProjectManager::Get().GetAssetObjectRepository()
				.ResolveLatest<Vans::VansAssetMeta>(guid);
			if (!meta)
			{
				error = "Animation preview model metadata is unavailable in memory";
				return false;
			}
			sourcePath = path.string();
			return VansGraphics::VansSkinnedMeshLoader::LoadSkeletonFromModelAsset(
				sourcePath, Vans::ReadSkeletalMeshImportSettings(*meta), skeleton, error);
		}

		bool ResolveAnimationPreviewModel(
			const std::string& modelGuid,
			std::filesystem::path& path,
			float& scaleFactor,
			Vans::VansSkeletalMeshImportSettings& importSettings,
			std::string& error)
		{
			if (!ResolveProjectAnimationAsset(
				modelGuid, Vans::VansAssetType::Model, {}, path, error))
				return false;
			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(modelGuid, guid))
			{
				error = "Invalid animation preview model GUID";
				return false;
			}
			const auto record = Vans::VansProjectManager::Get().FindAssetRecord(guid);
			if (!record)
			{
				error = "Animation preview model metadata record does not exist";
				return false;
			}
			const auto meta = Vans::VansProjectManager::Get().GetAssetObjectRepository()
				.ResolveLatest<Vans::VansAssetMeta>(guid);
			if (!meta)
			{
				error = "Animation preview model metadata is unavailable in memory";
				return false;
			}
			scaleFactor = meta->ReadFloatSetting("scaleFactor", 1.0f);
			if (!std::isfinite(scaleFactor) || scaleFactor <= 0.0f)
			{
				error = "Animation preview model has an invalid scaleFactor";
				return false;
			}
			importSettings = Vans::ReadSkeletalMeshImportSettings(*meta);
			return true;
		}

		std::unique_ptr<VansGraphics::VansAnimationController> CompileProjectAnimator(
			const std::string& animatorGuid,
			const VansGraphics::Skeleton& skeleton,
			VansGraphics::VansAnimatorRuntimeCompileMode mode,
			bool enableRootMotion,
			const std::string& animationRigGuidOverride,
			std::string& error)
		{
			const auto asset = ResolveProjectAnimationObject<VansGraphics::AnimatorAssetData>(
				animatorGuid, Vans::VansAssetType::AnimatorController, error);
			if (!asset)
			{
				return nullptr;
			}
			VansGraphics::VansAnimatorRuntimeCompileOptions options;
			options.mode = mode;
			options.enableRootMotion = enableRootMotion &&
				mode != VansGraphics::VansAnimatorRuntimeCompileMode::ExternalPoseTarget;
			options.animationRigGuidOverride = animationRigGuidOverride;
			options.rigResolver = [](const std::string& guid, std::string& resolveError)
			{
				return ResolveProjectAnimationObject<VansGraphics::VansAnimationRigAsset>(
					guid, Vans::VansAssetType::AnimationRig, resolveError);
			};
			options.queryProfileResolver = [](const std::string& profile, std::uint32_t& mask, std::string& resolveError)
			{
				return Vans::VansProjectManager::Get().GetProjectSettings()
					.ResolvePhysicsQueryProfile(profile, mask, resolveError);
			};
			return VansGraphics::VansAnimatorRuntimeCompiler::Compile(
				*asset,
				skeleton,
				[](const VansGraphics::AnimatorClipRef& reference,
				   std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
				   std::string& resolveError)
				{
					clip = ResolveProjectAnimationObject<VansGraphics::VansAnimationClipAsset>(
						reference.assetGuid, Vans::VansAssetType::AnimationClip, resolveError);
					return clip != nullptr;
				},
				ResolveAnimationPreviewMask,
				options,
				error);
		}


		struct RuntimeLightBinding
		{
			VansGraphics::VansLightManager* manager = nullptr;
			int index = -1;
		};
	}

	struct AnimationPreviewSessionState
	{
			AnimationPreviewSessionId id = 0;
			AnimationPreviewTargetKind targetKind =
				AnimationPreviewTargetKind::IsolatedModel;
			std::string modelGuid;
			std::string modelPath;
			std::string animatorAssetGuid;
			std::string animatorAssetPath;
			std::string entityGuid;
			std::string animationComponentGuid;
			std::uint64_t sceneContentRevision = 0;
			VansGraphics::AnimationState originalPlaybackState =
				VansGraphics::AnimationState::Stopped;
			float originalSpeed = 1.0f;
			bool originalSceneStateCaptured = false;
			bool replacedRetargetSourceController = false;
			bool reloadAnimationOnStop = false;
			std::unique_ptr<VansGraphics::VansAnimGraph> originalTargetPostProcess;
			std::unique_ptr<VansGraphics::VansAnimGraph> originalFinalComposition;
			bool originalFinalCompositionAfterProcedural = false;
			std::unordered_map<std::string, VansGraphics::AnimatorParameter> originalTargetParameters;
			std::vector<VansGraphics::VansAnimationTargetBinding> originalTargetBindings;
			std::uint64_t bindingRevision = 0;
			std::unique_ptr<VansGraphics::VansAnimationController>
				originalSceneController;
			std::vector<std::pair<Vans::VansComponentHandle, bool>>
				previewRenderComponents;
			VansGraphics::Skeleton skeleton;
			std::unique_ptr<VansGraphics::VansAnimationPreviewRenderer> renderer;
			EditorTextureHandle texture = nullptr;
			VansEditorPreviewRegistry::RegistrationId textureRegistration = 0;
			std::unique_ptr<VansGraphics::VansAnimationController> controller;
			std::uint64_t requestedRevision = 0;
			std::uint64_t displayedRevision = 0;
			bool playing = true;
			float speed = 1.0f;
			AnimationPreviewPlaybackRequest::RootMotionMode rootMotionMode =
				AnimationPreviewPlaybackRequest::RootMotionMode::InPlace;
			glm::vec3 rootMotionPosition = glm::vec3(0.0f);
			std::vector<glm::vec3> rootMotionTrail = { glm::vec3(0.0f) };
			std::vector<VansGraphics::VansSlotPlaybackHandle> slotHandles;
			VansGraphics::VansAnimationPreviewView view;
			std::vector<glm::vec4> visualizationColors;
			float renderAccumulator = 0.0f;
			bool renderDirty = true;
			bool renderLogged = false;
			std::uint64_t lastScenePoseRevision = 0;
			float lastUpdateMilliseconds = 0.0f;
			std::string diagnostic;
		};

	static void ApplyRetargetPreviewParameters(const AnimationPreviewSessionState& session,
		VansGraphics::VansAnimationController& target, const VansGraphics::VansAnimationController& source)
	{
		auto parameters = source.GetParameters();
		for (const auto& [name, parameter] : session.originalTargetParameters)
			parameters.insert_or_assign(name, parameter);
		for (auto& [name, parameter] : parameters)
		{
			const auto current = target.GetParameters().find(name);
			if (current != target.GetParameters().end() && current->second.type == parameter.type)
				parameter = current->second;
		}
		target.ReplaceParameters(std::move(parameters));
	}

	class VansAnimationPreviewSessionOwner final
	{
	public:
		AnimationPreviewRigAuthoringService rigAuthoring;
		AnimationPreviewAttachmentAuthoringService attachmentAuthoring;
		std::unordered_map<AnimationPreviewSessionId,
			std::unique_ptr<AnimationPreviewSessionState>> sessions;
		AnimationPreviewSessionId nextId = 1;
	};

	namespace
	{

		struct AnimationPreviewGpuTransactionState
		{
			enum class Operation
			{
				Initialize,
				Upload,
				Destroy
			};

			Operation operation = Operation::Initialize;
			VansGraphics::VansAnimationPreviewRenderer* renderer = nullptr;
			std::unique_ptr<VansGraphics::VansAnimationPreviewRenderer> ownedRenderer;
			VansEditorPreviewRegistry* previewState = nullptr;
			EditorTextureHandle texture = nullptr;
			VansEditorPreviewRegistry::RegistrationId textureRegistration = 0;
			AnimationPreviewSessionId sessionId = 0;
			std::string error;
		};

		class AnimationPreviewGpuTransaction final
			: public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			explicit AnimationPreviewGpuTransaction(
				std::shared_ptr<AnimationPreviewGpuTransactionState> state)
				: m_State(std::move(state)) {}

			bool Execute(VansGraphics::VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
				if (!m_State || !device)
					return false;

				if (m_State->operation ==
					AnimationPreviewGpuTransactionState::Operation::Destroy)
				{
					const bool idle = backend.WaitForIdle();
					if (m_State->previewState)
						m_State->previewState->ReleaseTextureNow(
							m_State->textureRegistration);
					m_State->texture = nullptr;
					if (m_State->ownedRenderer)
					{
						m_State->ownedRenderer->Shutdown();
						m_State->ownedRenderer.reset();
					}
					return idle;
				}

				if (!m_State->renderer)
					return false;
				if (m_State->operation ==
					AnimationPreviewGpuTransactionState::Operation::Upload)
				{
					return m_State->renderer->UploadRenderThread(m_State->error);
				}

				if (!m_State->renderer->InitializeGpuRenderThread(
					*device, m_State->error))
				{
					return false;
				}
				if (!m_State->previewState)
				{
					m_State->error = "Editor preview registry is unavailable";
					m_State->renderer->Shutdown();
					return false;
				}
				m_State->textureRegistration = m_State->previewState->RegisterTexture(
					"animation:" + std::to_string(m_State->sessionId),
					m_State->renderer->GetColorImage(),
					m_State->renderer->GetColorImage().GetSampler(),
					m_State->renderer->GetColorImage().GetImageView(),
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					m_State->texture);
				if (!m_State->texture)
				{
					m_State->error =
						"Failed to register isolated animation preview texture";
					m_State->renderer->Shutdown();
					return false;
				}
				return true;
			}

		private:
			std::shared_ptr<AnimationPreviewGpuTransactionState> m_State;
		};

		const char* AnimationPreviewSlotStateName(VansGraphics::VansSlotPlaybackState state)
		{
			switch (state)
			{
			case VansGraphics::VansSlotPlaybackState::Queued: return "Queued";
			case VansGraphics::VansSlotPlaybackState::BlendingIn: return "Blending In";
			case VansGraphics::VansSlotPlaybackState::Playing: return "Playing";
			case VansGraphics::VansSlotPlaybackState::BlendingOut: return "Blending Out";
			case VansGraphics::VansSlotPlaybackState::Completed: return "Completed";
			case VansGraphics::VansSlotPlaybackState::Interrupted: return "Interrupted";
			case VansGraphics::VansSlotPlaybackState::Rejected: return "Rejected";
			case VansGraphics::VansSlotPlaybackState::Invalid: break;
			}
			return "Invalid";
		}

		const char* AnimationPreviewSlotEventName(VansGraphics::VansSlotLifecycleEventType type)
		{
			switch (type)
			{
			case VansGraphics::VansSlotLifecycleEventType::Started: return "Started";
			case VansGraphics::VansSlotLifecycleEventType::BlendingOut: return "Blending Out";
			case VansGraphics::VansSlotLifecycleEventType::Completed: return "Completed";
			case VansGraphics::VansSlotLifecycleEventType::Interrupted: return "Interrupted";
			case VansGraphics::VansSlotLifecycleEventType::InterruptedByReload: return "Interrupted By Reload";
			case VansGraphics::VansSlotLifecycleEventType::Rejected: return "Rejected";
			}
			return "Unknown";
		}

		VansGraphics::VansAnimationNode* ResolveSceneAnimationPreviewNode(
			VansGraphics::VansScene* scene,
			const std::string& entityGuid,
			const std::string& animationComponentGuid)
		{
			if (!scene || entityGuid.empty() || animationComponentGuid.empty())
				return nullptr;
			Vans::VansRuntimeWorld* world = scene->GetRuntimeWorld();
			if (!world)
				return nullptr;
			auto* storage = world->FindStorage<Vans::VansRuntimeAnimationComponent>(
				Vans::VansRuntimeComponentType_Animation);
			if (!storage)
				return nullptr;
			const auto& components = storage->DenseData();
			const auto& headers = storage->Headers();
			for (std::size_t index = 0;
				index < components.size() && index < headers.size(); ++index)
			{
				const Vans::VansEntityRecord* owner =
					world->Entities().Get(headers[index].owner);
				if (owner && owner->stableGuid == entityGuid &&
					headers[index].stableGuid == animationComponentGuid)
				{
					return components[index].animationNode;
				}
			}
			return nullptr;
		}

		VansGraphics::VansAnimationController* ResolveAnimationPreviewController(
			AnimationPreviewSessionState& session,
			VansGraphics::VansScene* scene)
		{
			if (session.targetKind == AnimationPreviewTargetKind::IsolatedModel)
				return session.controller.get();
			VansGraphics::VansAnimationNode* node = ResolveSceneAnimationPreviewNode(
				scene, session.entityGuid, session.animationComponentGuid);
			return node ? node->GetCharacterMotionController() : nullptr;
		}

		VansGraphics::VansAnimationController* ResolveAnimationPreviewPoseController(
			AnimationPreviewSessionState& session,
			VansGraphics::VansScene* scene)
		{
			if (session.targetKind == AnimationPreviewTargetKind::IsolatedModel)
				return session.controller.get();
			VansGraphics::VansAnimationNode* node = ResolveSceneAnimationPreviewNode(
				scene, session.entityGuid, session.animationComponentGuid);
			return node ? node->GetController() : nullptr;
		}

		AnimationPreviewWriteToken MakeAnimationPreviewWriteToken(
			const AnimationPreviewSessionState& session)
		{
			return { session.id, session.sceneContentRevision };
		}

		bool ResolveAnimationPreviewRigContext(
			AnimationPreviewSessionState& session,
			VansGraphics::VansScene* scene,
			AnimationPreviewRigContext& context,
			VansGraphics::VansAnimationController*& controller,
			const VansGraphics::Skeleton*& skeleton)
		{
			context = {};
			context.writeToken = MakeAnimationPreviewWriteToken(session);
			context.entityGuid = session.entityGuid;
			context.animationComponentGuid = session.animationComponentGuid;
			controller = ResolveAnimationPreviewPoseController(session, scene);
			skeleton = nullptr;
			if (session.targetKind == AnimationPreviewTargetKind::IsolatedModel)
			{
				skeleton = &session.skeleton;
				return controller != nullptr && !skeleton->bones.empty();
			}
			auto* node = ResolveSceneAnimationPreviewNode(
				scene, session.entityGuid, session.animationComponentGuid);
			if (!node)
				return false;
			skeleton = &node->GetSkeleton();
			if (Vans::VansTransformStore::IsAllocated(node->GetTransformID()))
				context.ownerWorld = Vans::VansTransformStore::Read(
					node->GetTransformID()).GetModelMatrix();
			context.retargetEnabled = node->IsRetargetEnabled();
			if (context.retargetEnabled)
			{
				const auto& desc = node->GetRetargetRuntimeDesc();
				const auto resolveAuthoringPath = [](const std::string& guidText)
				{
					Vans::VansAssetGuid guid;
					if (!Vans::VansAssetGuid::TryParse(guidText, guid))
						return std::string{};
					const auto record = Vans::VansProjectManager::Get().FindAssetRecord(guid);
					if (!record)
						return std::string{};
					return (record->authoringPath.empty()
						? record->sourcePath : record->authoringPath).string();
				};
				context.retargetProfilePath = resolveAuthoringPath(desc.profileAssetGuid);
				context.retargetSourceModelPath = resolveAuthoringPath(desc.sourceModelAssetGuid);
				context.retargetSourceAnimatorPath = resolveAuthoringPath(desc.sourceAnimatorAssetGuid);
			}
			return controller != nullptr && !skeleton->bones.empty();
		}

		void SetSceneAnimationPreviewSpeed(
			VansGraphics::VansAnimationNode& node, float speed)
		{
			if (VansGraphics::VansAnimationController* target = node.GetController())
				target->SetSpeed(speed);
			if (node.IsRetargetEnabled())
				if (VansGraphics::VansAnimationController* source =
					node.GetRetargetSourceController())
					source->SetSpeed(speed);
		}

		void AccumulateAnimationPreviewRootMotion(
			const glm::vec3& delta,
			glm::vec3& position,
			std::vector<glm::vec3>& trail)
		{
			position += delta;
			const glm::vec3 trailDelta = trail.empty()
				? position : position - trail.back();
			if (trail.empty() || glm::dot(trailDelta, trailDelta) > 1.0e-8f)
			{
				trail.push_back(position);
				if (trail.size() > 512)
					trail.erase(trail.begin(), trail.begin() + 128);
			}
		}

		bool SeekSceneAnimationPreview(
			VansGraphics::VansScene& scene,
			VansGraphics::VansAnimationNode& node,
			float targetSeconds,
			float previewSpeed,
			AnimationPreviewPlaybackRequest::RootMotionMode rootMotionMode,
			glm::vec3& rootMotionPosition,
			std::vector<glm::vec3>& rootMotionTrail,
			std::string& diagnostic)
		{
			VansGraphics::VansAnimationController* controller =
				node.GetCharacterMotionController();
			if (!controller)
			{
				diagnostic = "Scene preview controller is no longer available";
				return false;
			}
			if (node.IsGraphSetTransitioning())
			{
				diagnostic =
					"Finish the active Graph Set transition before seeking the preview timeline";
				return false;
			}
			if (const VansGraphics::MotionMatchingDebugData* motionMatching =
				controller->GetMotionMatchingDebugData();
				motionMatching && motionMatching->usedThisFrame)
			{
				diagnostic =
					"Motion Matching and Turn-in-Place Warping require forward playback with a trajectory; arbitrary seek is disabled for the active graph";
				return false;
			}

			const float duration = controller->GetCurrentDuration();
			if (!(duration > 0.0f))
			{
				diagnostic = "The active Graph Set has no finite preview range";
				return false;
			}
			const float clampedTarget = std::clamp(targetSeconds, 0.0f, duration);
			SetSceneAnimationPreviewSpeed(node, 1.0f);
			node.Play(scene.CreateAnimationFrameContext(node, VansGraphics::VansAnimationEvaluationPurpose::EditorPreview));
			constexpr float fixedStep = 1.0f / 60.0f;
			float elapsed = 0.0f;
			while (elapsed + 0.00001f < clampedTarget)
			{
				const float step = (std::min)(fixedStep, clampedTarget - elapsed);
				if (!scene.EvaluateExternalAnimationStep(&node, step))
				{
					diagnostic = "Scene rejected the Editor animation preview step";
					return false;
				}
				if (rootMotionMode !=
					AnimationPreviewPlaybackRequest::RootMotionMode::InPlace)
				{
					AccumulateAnimationPreviewRootMotion(
						node.GetRootMotionDelta(), rootMotionPosition,
						rootMotionTrail);
				}
				elapsed += step;
			}
			node.Pause();
			SetSceneAnimationPreviewSpeed(node, previewSpeed);
			diagnostic.clear();
			return true;
		}

		bool SeekIsolatedAnimationPreview(
			AnimationPreviewSessionState& session,
			float targetSeconds)
		{
			if (!session.controller)
				return false;
			if (session.controller->IsGraphSetTransitioning())
			{
				session.diagnostic =
					"Finish the active Graph Set transition before seeking the preview timeline";
				return false;
			}
			if (const VansGraphics::MotionMatchingDebugData* motionMatching =
				session.controller->GetMotionMatchingDebugData();
				motionMatching && motionMatching->usedThisFrame)
			{
				session.diagnostic =
					"Motion Matching requires forward playback with trajectory history; arbitrary seek is disabled for the active graph";
				return false;
			}
			const float duration = session.controller->GetCurrentDuration();
			if (!(duration > 0.0f))
			{
				session.diagnostic = "The active Graph Set has no finite preview range";
				return false;
			}
			const float clampedTarget = std::clamp(targetSeconds, 0.0f, duration);
			session.controller->SetSpeed(1.0f);
			session.controller->Play();
			constexpr float fixedStep = 1.0f / 60.0f;
			float elapsed = 0.0f;
			while (elapsed + 0.00001f < clampedTarget)
			{
				const float step = (std::min)(fixedStep, clampedTarget - elapsed);
				session.controller->Update(step, session.skeleton);
				if (session.rootMotionMode !=
					AnimationPreviewPlaybackRequest::RootMotionMode::InPlace)
				{
					AccumulateAnimationPreviewRootMotion(
						session.controller->GetRootMotionDelta(),
						session.rootMotionPosition, session.rootMotionTrail);
				}
				elapsed += step;
			}
			session.controller->Pause();
			session.controller->SetSpeed(session.speed);
			session.diagnostic.clear();
			session.renderDirty = true;
			return true;
		}

		std::vector<AnimationPreviewSessionId> CollectSceneAnimationPreviewSessions(
			const std::unordered_map<AnimationPreviewSessionId,
				std::unique_ptr<AnimationPreviewSessionState>>& sessions)
		{
			std::vector<AnimationPreviewSessionId> ids;
			for (const auto& [id, session] : sessions)
				if (session && session->targetKind ==
					AnimationPreviewTargetKind::SceneAnimationComponent)
					ids.push_back(id);
			return ids;
		}

		std::uint16_t RuntimeLightComponentTypeForEdit(RuntimePreviewLightType type)
		{
			switch (type)
			{
			case RuntimePreviewLightType::Directional:
				return Vans::VansRuntimeComponentType_DirectionalLight;
			case RuntimePreviewLightType::Point:
				return Vans::VansRuntimeComponentType_PointLight;
			case RuntimePreviewLightType::Spot:
				return Vans::VansRuntimeComponentType_SpotLight;
			case RuntimePreviewLightType::Rect:
				return Vans::VansRuntimeComponentType_RectLight;
			}
			return Vans::VansInvalidComponentTypeId;
		}

		std::uint32_t ResolveRuntimeTransformId(
			VansGraphics::VansScene* scene,
			const std::string& entityGuid)
		{
			if (!scene || entityGuid.empty())
				return UINT32_MAX;

			if (const auto* runtimeWorld = scene->GetRuntimeWorld())
			{
				const Vans::VansEntityHandle entity = runtimeWorld->Entities().FindByGuid(entityGuid);
				const std::uint32_t transformId = Detail::ResolveRuntimeEntityTransformId(*runtimeWorld, entity);
				if (transformId != UINT32_MAX)
					return transformId;
			}
			return UINT32_MAX;
		}

		bool ReadRuntimeTransformById(
			VansGraphics::VansScene* scene,
			std::uint32_t transformId,
			const std::string& entityGuid,
			RuntimeTransformSpace space,
			RuntimeTransformSnapshot& snapshot)
		{
			if (!Vans::VansTransformStore::IsAllocated(transformId))
				return false;
			if (space == RuntimeTransformSpace::Model)
				return false;
			Vans::VansLocalTransform local;
			if (space == RuntimeTransformSpace::Local)
			{
				if (!scene || !scene->TryGetEntityLocalTransformByGuid(entityGuid, local))
					return false;
			}
			else
			{
				const auto& transform = Vans::VansTransformStore::Read(transformId);
				local.position = transform.m_Position;
				local.rotation = glm::quat(glm::radians(transform.m_Rotation));
				local.scale = transform.m_Scale;
			}
			snapshot.available = true;
			snapshot.entityGuid = entityGuid;
			snapshot.space = space;
			snapshot.position = ToEditorVec3(local.position);
            snapshot.rotation={local.rotation.x,local.rotation.y,local.rotation.z,local.rotation.w};
			snapshot.scale = ToEditorVec3(local.scale);
			return true;
		}

		bool ApplyRuntimeTransformById(
			VansGraphics::VansScene* scene,
			std::uint32_t transformId,
			const RuntimeTransformEdit& edit)
		{
			if (!Vans::VansTransformStore::IsAllocated(transformId))
				return false;
			if (edit.space == RuntimeTransformSpace::Model)
				return false;
            const glm::quat rotation(edit.rotation.w,edit.rotation.x,edit.rotation.y,edit.rotation.z);
            if(edit.writeRotation && !IsUnitQuaternion(edit.rotation))return false;
			if (edit.space == RuntimeTransformSpace::Local)
			{
				Vans::VansLocalTransform transform;
				if (!scene || !scene->TryGetEntityLocalTransformByGuid(edit.entityGuid, transform))
					return false;
				if (edit.writePosition)
					transform.position = ToRuntimeVec3(edit.position);
				if (edit.writeRotation)
                    transform.rotation=rotation;
				if (edit.writeScale)
					transform.scale = ToRuntimeVec3(edit.scale);
				return scene->SetEntityLocalTransformByGuid(edit.entityGuid, transform);
			}

            Vans::VansLocalTransform transform;
            if(!scene || !scene->TryGetEntityWorldTransformByGuid(edit.entityGuid,transform))return false;
			if (edit.writePosition)
                transform.position=ToRuntimeVec3(edit.position);
			if (edit.writeRotation)
                transform.rotation=rotation;
			if (edit.writeScale)
                transform.scale=ToRuntimeVec3(edit.scale);
            return scene->SetEntityWorldTransformByGuid(edit.entityGuid,transform);
		}

		RuntimeLightBinding ResolveRuntimeLightBinding(
			VansGraphics::VansScene* scene,
            RuntimePreviewLightType type, const std::string& entityGuid)
		{
			RuntimeLightBinding binding;
			if (!scene || entityGuid.empty())
				return binding;

			const Vans::VansRuntimeWorld* runtimeWorld = scene->GetRuntimeWorld();
			if (!runtimeWorld)
				return binding;

			const Vans::VansEntityHandle entity =
				runtimeWorld->Entities().FindByGuid(entityGuid);
			if (!entity.IsValid())
				return binding;

			const std::uint16_t runtimeType = RuntimeLightComponentTypeForEdit(type);
			for (Vans::VansComponentHandle component : runtimeWorld->CollectComponentsOwnedBy(entity))
			{
				if (const auto* runtimeLight = Detail::GetRuntimeComponentPayload<Vans::VansRuntimeLightComponent>(
					*runtimeWorld,
					component,
					runtimeType))
				{
					binding = { runtimeLight->lightManager, runtimeLight->lightIndex };
					break;
				}
			}

			return binding;
		}

        bool IsValidRectAuthorLight(const VansGraphics::VansRectLight& candidate)
        {
            VansGraphics::VansRectLightGPU prepared{};
            return VansGraphics::VansLightManager::BuildPreparedRectLight(candidate, prepared);
        }

		bool ApplyRuntimeLightEdit(
			const RuntimeLightEdit& patch,
			const RuntimeLightBinding& binding)
		{
			if (!binding.manager)
				return false;

            float sceneDirectScale = patch.sceneDirectScale;
            if (patch.writeSceneDirectScale &&
                (patch.type != RuntimePreviewLightType::Directional ||
                    !Vans::TryNormalizeSceneDirectScale(patch.sceneDirectScale, sceneDirectScale)))
                return false;

            if (patch.type != RuntimePreviewLightType::Rect && patch.writeCookie && binding.index >= 0 &&
                VansGraphics::VansLightCookieOffset(static_cast<unsigned>(patch.type)) + binding.index < VansGraphics::VANS_LIGHT_COOKIE_COUNT)
                binding.manager->Cookie(static_cast<unsigned>(patch.type), binding.index) = VansGraphics::VansLightCookieSettings(patch.cookie);
			switch (patch.type)
			{
			case RuntimePreviewLightType::Directional:
			{
				auto& lights = binding.manager->GetDirectionLights();
				if (binding.index < 0 || binding.index >= static_cast<int>(lights.size()))
					return false;
				auto& light = lights[static_cast<std::size_t>(binding.index)];
				if (patch.writeColor)
					light.m_Color = ToRuntimeVec3(patch.color);
				if (patch.writeIntensity)
					light.m_Intensity = patch.intensity;
				if (patch.writeSceneDirectScale)
					light.m_SceneDirectScale = sceneDirectScale;
				return true;
			}
			case RuntimePreviewLightType::Point:
			{
				auto& lights = binding.manager->GetPointLights();
				if (binding.index < 0 || binding.index >= static_cast<int>(lights.size()))
					return false;
				auto& light = lights[static_cast<std::size_t>(binding.index)];
				if (patch.writeColor)
					light.m_Color = ToRuntimeVec3(patch.color);
				if (patch.writeIntensity)
					light.m_Intensity = patch.intensity;
				if (patch.writeRadius)
					light.m_Radius = patch.radius;
				return true;
			}
			case RuntimePreviewLightType::Spot:
			{
				auto& lights = binding.manager->GetSpotLight();
				if (binding.index < 0 || binding.index >= static_cast<int>(lights.size()))
					return false;
				auto& light = lights[static_cast<std::size_t>(binding.index)];
				if (patch.writeColor)
					light.m_Color = ToRuntimeVec3(patch.color);
				if (patch.writeIntensity)
					light.m_Intensity = patch.intensity;
				if (patch.writeRadius)
					light.m_Radius = patch.radius;
				if (patch.writeInnerCutoff)
					light.m_InnerCutOff = patch.innerCutoffRadians;
				if (patch.writeOuterCutoff)
					light.m_OuterCutOff = patch.outerCutoffRadians;
				return true;
			}
			case RuntimePreviewLightType::Rect:
			{
				auto& lights = binding.manager->GetRectLights();
				if (binding.index < 0 || binding.index >= static_cast<int>(lights.size()))
					return false;
				auto candidate = lights[static_cast<std::size_t>(binding.index)];
				if (patch.writeColor)
					candidate.m_Color = ToRuntimeVec3(patch.color);
				if (patch.writeLuminousFluxLumens)
					candidate.m_LuminousFluxLumens = patch.luminousFluxLumens;
				if (patch.writeRectWidth)
					candidate.m_HalfWidth = patch.rectWidth * 0.5f;
				if (patch.writeRectHeight)
					candidate.m_HalfHeight = patch.rectHeight * 0.5f;
				if (patch.writeRectRange)
					candidate.m_Range = patch.rectRange;
				if (patch.writeRectTwoSided)
					candidate.m_TwoSided = patch.rectTwoSided;
                if (!IsValidRectAuthorLight(candidate)) return false;
                auto& registrations = binding.manager->GetRectShadowRegistrations();
                if (patch.writeRectShadow && static_cast<std::size_t>(binding.index) >= registrations.size()) return false;
                // 全部物理参数通过后再提交，拒绝时不能留下cookie或阴影的部分更新。
                if (patch.writeCookie)
                    binding.manager->Cookie(3, static_cast<unsigned>(binding.index)) = VansGraphics::VansLightCookieSettings(patch.cookie);
                if (patch.writeRectShadow)
                    registrations[static_cast<std::size_t>(binding.index)].settings.castShadows = patch.rectShadowIndex >= 0.0f;
                lights[static_cast<std::size_t>(binding.index)] = candidate;
                return true;
			}
			}
			return false;
		}

		LightingSettingsSnapshot CaptureLightingSettings(VansGraphics::VansLightManager* lightManager)
		{
			LightingSettingsSnapshot snapshot;
			if (!lightManager)
				return snapshot;
			snapshot.available = true;

			const auto& directionalLights = lightManager->GetDirectionLights();
			snapshot.directionalLights.reserve(directionalLights.size());
			for (const auto& source : directionalLights)
			{
				DirectionalLightSettings light;
                light.cookie = lightManager->Cookie(0, static_cast<unsigned>(snapshot.directionalLights.size()));
				light.direction = ToEditorVec3(source.m_Direction);
				light.color = ToEditorVec3(source.m_Color);
				light.intensity = source.m_Intensity;
				light.sceneDirectScale = source.m_SceneDirectScale;
				snapshot.directionalLights.push_back(light);
			}

			auto captureShadow = [](const VansGraphics::VansPunctualShadowSettings& source,
				PointLightSettings::PunctualShadowSettings& target)
			{
				target.castShadows = source.castShadows;
				target.policy = static_cast<int>(source.policy);
				target.priority = source.priority;
				target.resolution = static_cast<int>(source.resolution);
				target.updateMode = static_cast<int>(source.updateMode);
				target.fallback = static_cast<int>(source.fallback);
				target.maxDistance = source.maxShadowDistance;
				target.nearPlane = source.nearPlaneOverride;
				target.depthBiasTexels = source.depthBiasTexels;
				target.normalBiasTexels = source.normalBiasTexels;
				target.sourceRadius = source.sourceRadius;
				target.affectsFog = source.affectsVolumetricFog;
				target.affectsGI = source.affectsGI;
				target.shadowCasterMask = source.shadowCasterMask;
			};

			const auto& pointLights = lightManager->GetPointLights();
			const auto& pointRegistrations = lightManager->GetPointShadowRegistrations();
			snapshot.pointLights.reserve(pointLights.size());
			for (std::size_t index = 0; index < pointLights.size(); ++index)
			{
				const auto& source = pointLights[index];
				PointLightSettings light;
                light.cookie = lightManager->Cookie(1, static_cast<unsigned>(snapshot.pointLights.size()));
				light.position = ToEditorVec3(source.m_Position);
				light.color = ToEditorVec3(source.m_Color);
				light.intensity = source.m_Intensity;
				light.radius = source.m_Radius;
				if (index < pointRegistrations.size())
					captureShadow(pointRegistrations[index].settings, light.shadow);
				snapshot.pointLights.push_back(light);
			}

			const auto& spotLights = lightManager->GetSpotLight();
			const auto& spotRegistrations = lightManager->GetSpotShadowRegistrations();
			snapshot.spotLights.reserve(spotLights.size());
			for (std::size_t index = 0; index < spotLights.size(); ++index)
			{
				const auto& source = spotLights[index];
				SpotLightSettings light;
                light.cookie = lightManager->Cookie(2, static_cast<unsigned>(snapshot.spotLights.size()));
				light.position = ToEditorVec3(source.m_Position);
				light.direction = ToEditorVec3(source.m_Direction);
				light.color = ToEditorVec3(source.m_Color);
				light.intensity = source.m_Intensity;
				light.radius = source.m_Radius;
				light.innerCutoffRadians = source.m_InnerCutOff;
				light.outerCutoffRadians = source.m_OuterCutOff;
				if (index < spotRegistrations.size())
					captureShadow(spotRegistrations[index].settings, light.shadow);
				snapshot.spotLights.push_back(light);
			}

			const auto& rectLights = lightManager->GetRectLights();
			const auto& rectRegistrations = lightManager->GetRectShadowRegistrations();
			snapshot.rectLights.reserve(rectLights.size());
			for (std::size_t index = 0; index < rectLights.size(); ++index)
			{
				const auto& source = rectLights[index];
				RectLightSettings light;
                light.cookie = lightManager->Cookie(3, static_cast<unsigned>(snapshot.rectLights.size()));
				light.position = ToEditorVec3(source.m_Position);
				light.normal = ToEditorVec3(source.m_Normal);
				light.color = ToEditorVec3(source.m_Color);
				light.luminousFluxLumens = source.m_LuminousFluxLumens;
				light.width = source.m_HalfWidth * 2.0f;
				light.height = source.m_HalfHeight * 2.0f;
				light.range = source.m_Range;
				light.twoSided = source.m_TwoSided > 0.5f;
				if (index < rectRegistrations.size())
					captureShadow(rectRegistrations[index].settings, light.shadow);
				snapshot.rectLights.push_back(light);
			}

			return snapshot;
		}

        bool PrepareLightingSettings(VansGraphics::VansLightManager* manager,
            const LightingSettingsSnapshot& settings, std::vector<VansGraphics::VansRectLight>& candidates)
        {
            if (!manager) return false;
            for (const auto& light : settings.directionalLights)
            {
                float scale;
                if (!Vans::TryNormalizeSceneDirectScale(light.sceneDirectScale, scale)) return false;
            }
            const auto& lights = manager->GetRectLights();
            const auto count = std::min(lights.size(), settings.rectLights.size());
            candidates.clear(); candidates.reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto& source = settings.rectLights[i];
                auto candidate = lights[i];
                candidate.m_Position = ToRuntimeVec3(source.position);
                candidate.m_Normal = ToRuntimeVec3(source.normal);
                candidate.m_Color = ToRuntimeVec3(source.color);
                candidate.m_LuminousFluxLumens = source.luminousFluxLumens;
                candidate.m_HalfWidth = source.width * 0.5f;
                candidate.m_HalfHeight = source.height * 0.5f;
                candidate.m_Range = source.range;
                candidate.m_TwoSided = source.twoSided ? 1.0f : 0.0f;
                if (!IsValidRectAuthorLight(candidate)) return false;
                candidates.push_back(candidate);
            }
            return true;
        }

		bool ApplyLightingSettingsToManager(
			VansGraphics::VansLightManager* lightManager,
			const LightingSettingsSnapshot& settings)
		{
            std::vector<VansGraphics::VansRectLight> rectCandidates;
            if (!PrepareLightingSettings(lightManager, settings, rectCandidates)) return false;

			auto& directionalLights = lightManager->GetDirectionLights();
			const std::size_t directionalCount = std::min(directionalLights.size(), settings.directionalLights.size());
			for (std::size_t i = 0; i < directionalCount; ++i)
			{
                lightManager->Cookie(0, static_cast<unsigned>(i)) = VansGraphics::VansLightCookieSettings(settings.directionalLights[i].cookie);
				const DirectionalLightSettings& source = settings.directionalLights[i];
				directionalLights[i].m_Direction = ToRuntimeVec3(source.direction);
				directionalLights[i].m_Color = ToRuntimeVec3(source.color);
				directionalLights[i].m_Intensity = source.intensity;
				directionalLights[i].m_SceneDirectScale = source.sceneDirectScale == 0.0f ? 0.0f : source.sceneDirectScale;
			}

			auto applyShadow = [](const PointLightSettings::PunctualShadowSettings& source,
				VansGraphics::VansPunctualShadowSettings& target)
			{
				target.castShadows = source.castShadows;
				target.policy = static_cast<VansGraphics::VansShadowPolicy>(std::clamp(source.policy, 0, 3));
				target.priority = static_cast<uint8_t>(std::clamp(source.priority, 0, 255));
				switch (source.resolution)
				{
				case 128: target.resolution = VansGraphics::VansShadowResolution::R128; break;
				case 256: target.resolution = VansGraphics::VansShadowResolution::R256; break;
				case 512: target.resolution = VansGraphics::VansShadowResolution::R512; break;
				case 1024: target.resolution = VansGraphics::VansShadowResolution::R1024; break;
				default: target.resolution = VansGraphics::VansShadowResolution::Auto; break;
				}
				target.updateMode = static_cast<VansGraphics::VansShadowUpdateMode>(std::clamp(source.updateMode, 0, 2));
				target.fallback = static_cast<VansGraphics::VansShadowFallback>(std::clamp(source.fallback, 0, 1));
				target.maxShadowDistance = std::max(source.maxDistance, 0.01f);
				target.nearPlaneOverride = std::max(source.nearPlane, 0.0f);
				target.depthBiasTexels = std::max(source.depthBiasTexels, 0.0f);
				target.normalBiasTexels = std::max(source.normalBiasTexels, 0.0f);
				target.sourceRadius = std::max(source.sourceRadius, 0.0f);
				target.affectsVolumetricFog = source.affectsFog;
				target.affectsGI = source.affectsGI;
				target.shadowCasterMask = source.shadowCasterMask;
			};

			auto& pointLights = lightManager->GetPointLights();
			auto& pointRegistrations = lightManager->GetPointShadowRegistrations();
			const std::size_t pointCount = std::min(pointLights.size(), settings.pointLights.size());
			for (std::size_t i = 0; i < pointCount; ++i)
			{
                lightManager->Cookie(1, static_cast<unsigned>(i)) = VansGraphics::VansLightCookieSettings(settings.pointLights[i].cookie);
				const PointLightSettings& source = settings.pointLights[i];
				pointLights[i].m_Position = ToRuntimeVec3(source.position);
				pointLights[i].m_Color = ToRuntimeVec3(source.color);
				pointLights[i].m_Intensity = source.intensity;
				pointLights[i].m_Radius = source.radius;
				if (i < pointRegistrations.size())
					applyShadow(source.shadow, pointRegistrations[i].settings);
			}

			auto& spotLights = lightManager->GetSpotLight();
			auto& spotRegistrations = lightManager->GetSpotShadowRegistrations();
			const std::size_t spotCount = std::min(spotLights.size(), settings.spotLights.size());
			for (std::size_t i = 0; i < spotCount; ++i)
			{
                lightManager->Cookie(2, static_cast<unsigned>(i)) = VansGraphics::VansLightCookieSettings(settings.spotLights[i].cookie);
				const SpotLightSettings& source = settings.spotLights[i];
				spotLights[i].m_Position = ToRuntimeVec3(source.position);
				spotLights[i].m_Direction = ToRuntimeVec3(source.direction);
				spotLights[i].m_Color = ToRuntimeVec3(source.color);
				spotLights[i].m_Intensity = source.intensity;
				spotLights[i].m_Radius = source.radius;
				spotLights[i].m_InnerCutOff = source.innerCutoffRadians;
				spotLights[i].m_OuterCutOff = source.outerCutoffRadians;
				if (i < spotRegistrations.size())
					applyShadow(source.shadow, spotRegistrations[i].settings);
			}

			auto& rectLights = lightManager->GetRectLights();
			auto& rectRegistrations = lightManager->GetRectShadowRegistrations();
			const std::size_t rectCount = std::min(rectLights.size(), settings.rectLights.size());
			for (std::size_t i = 0; i < rectCount; ++i)
			{
                lightManager->Cookie(3, static_cast<unsigned>(i)) = VansGraphics::VansLightCookieSettings(settings.rectLights[i].cookie);
				const RectLightSettings& source = settings.rectLights[i];
				rectLights[i] = rectCandidates[i];
				if (i < rectRegistrations.size())
					applyShadow(source.shadow, rectRegistrations[i].settings);
			}
            return true;
		}

		RuntimeTransformEdit MakeFullTransformEdit(const RuntimeTransformSnapshot& snapshot)
		{
			RuntimeTransformEdit edit;
			edit.entityGuid = snapshot.entityGuid;
			edit.space = snapshot.space;
			edit.position = snapshot.position;
            edit.rotation=snapshot.rotation;
			edit.scale = snapshot.scale;
			edit.writePosition = true;
			edit.writeRotation = true;
			edit.writeScale = true;
			return edit;
		}

		class SetRuntimeTransformCommand final : public IVansEditorRuntimeCommand
		{
		public:
			explicit SetRuntimeTransformCommand(RuntimeTransformEdit edit)
				: m_Edit(std::move(edit))
			{
			}

			void Execute(EngineCommandContext& context) override
			{
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				const std::uint32_t transformId = ResolveRuntimeTransformId(scene, m_Edit.entityGuid);
				if (transformId == UINT32_MAX)
					return;

				if (!m_HasBefore)
				{
					m_HasBefore = ReadRuntimeTransformById(
						scene, transformId, m_Edit.entityGuid, m_Edit.space, m_Before);
					if (!m_HasBefore)
						return;
				}

				ApplyRuntimeTransformById(scene, transformId, m_Edit);
			}

			void Undo(EngineCommandContext& context) override
			{
				if (!m_HasBefore)
					return;

				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				const std::uint32_t transformId = ResolveRuntimeTransformId(scene, m_Before.entityGuid);
				ApplyRuntimeTransformById(scene, transformId, MakeFullTransformEdit(m_Before));
			}

			std::string GetDescription() const override
			{
				return "Set runtime transform";
			}

			bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
			{
				const auto* next = dynamic_cast<const SetRuntimeTransformCommand*>(&other);
				return next && next->m_Edit.entityGuid == m_Edit.entityGuid
					&& next->m_Edit.space == m_Edit.space;
			}

			bool MergeWith(const IVansEditorRuntimeCommand& other, EngineCommandContext& context) override
			{
				const auto* next = dynamic_cast<const SetRuntimeTransformCommand*>(&other);
				if (!next || next->m_Edit.entityGuid != m_Edit.entityGuid
					|| next->m_Edit.space != m_Edit.space)
					return false;

				m_Edit = next->m_Edit;
				Execute(context);
				return true;
			}

		private:
			RuntimeTransformEdit m_Edit;
			RuntimeTransformSnapshot m_Before;
			bool m_HasBefore = false;
		};

		class SetLightingSettingsCommand final : public IVansEditorRuntimeCommand
		{
		public:
			explicit SetLightingSettingsCommand(LightingSettingsSnapshot settings)
				: m_Settings(std::move(settings))
			{
			}

			void Execute(EngineCommandContext& context) override
			{
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				auto* lightManager = scene ? scene->GetLightManager() : nullptr;
				if (!lightManager)
					return;

                auto before = m_HasBefore ? LightingSettingsSnapshot{} : CaptureLightingSettings(lightManager);
                if (!ApplyLightingSettingsToManager(lightManager, m_Settings)) return;
                if (!m_HasBefore) { m_Before=std::move(before); m_HasBefore=true; }
			}

			void Undo(EngineCommandContext& context) override
			{
				if (!m_HasBefore)
					return;

				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				auto* lightManager = scene ? scene->GetLightManager() : nullptr;
				if (!lightManager)
					return;

				ApplyLightingSettingsToManager(lightManager, m_Before);
			}

			std::string GetDescription() const override
			{
				return "Set lighting settings";
			}

			bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
			{
				return m_HasBefore && dynamic_cast<const SetLightingSettingsCommand*>(&other) != nullptr;
			}

			bool MergeWith(const IVansEditorRuntimeCommand& other, EngineCommandContext& context) override
			{
				const auto* next = dynamic_cast<const SetLightingSettingsCommand*>(&other);
				if (!next)
					return false;

                auto* scene=static_cast<VansGraphics::VansScene*>(context.GetScene());
                auto* manager=scene ? scene->GetLightManager() : nullptr;
                if (!ApplyLightingSettingsToManager(manager,next->m_Settings)) return false;
                m_Settings=next->m_Settings;
                return true;
			}

		private:
			LightingSettingsSnapshot m_Settings;
			LightingSettingsSnapshot m_Before;
			bool m_HasBefore = false;
		};

		physx::PxVec3 VehicleAxisToPx(physx::vehicle2::PxVehicleAxes::Enum axis)
		{
			using physx::PxVec3;
			using physx::vehicle2::PxVehicleAxes;
			switch (axis)
			{
			case PxVehicleAxes::ePosX: return PxVec3(1.0f, 0.0f, 0.0f);
			case PxVehicleAxes::eNegX: return PxVec3(-1.0f, 0.0f, 0.0f);
			case PxVehicleAxes::ePosY: return PxVec3(0.0f, 1.0f, 0.0f);
			case PxVehicleAxes::eNegY: return PxVec3(0.0f, -1.0f, 0.0f);
			case PxVehicleAxes::ePosZ: return PxVec3(0.0f, 0.0f, 1.0f);
			case PxVehicleAxes::eNegZ: return PxVec3(0.0f, 0.0f, -1.0f);
			default: return PxVec3(0.0f, 1.0f, 0.0f);
			}
		}

		WaterSettingsSnapshot ToWaterSettings(const VansGraphics::VansWaterConfig& source)
		{
			WaterSettingsSnapshot settings;
			settings.available = true;
			settings.waterLevel = source.m_WaterLevel;
			settings.specularIntensity = source.m_SpecularIntensity;

			settings.medium.absorptionCoeff = ToEditorVec3(source.m_Medium.m_AbsorptionCoeff);
			settings.medium.scatteringCoeff = ToEditorVec3(source.m_Medium.m_ScatteringCoeff);
			settings.medium.ior = source.m_Medium.m_IOR;
			settings.medium.anisotropy = source.m_Medium.m_Anisotropy;
			settings.medium.waterRoughness = source.m_Medium.m_WaterRoughness;

			settings.geometry.lodCount = source.m_Geometry.m_LodCount;
			settings.geometry.basePatchSize = source.m_Geometry.m_BasePatchSize;
			settings.geometry.morphStartRatio = source.m_Geometry.m_MorphStartRatio;

			settings.spectrum.mode = static_cast<int>(source.m_Spectrum.m_Mode);
			settings.spectrum.cascadeCount = source.m_Spectrum.m_CascadeCount;
			settings.spectrum.baseCoverage = source.m_Spectrum.m_BaseCoverage;
			settings.spectrum.cascadeScale = source.m_Spectrum.m_CascadeScale;
			settings.spectrum.windDirection = ToEditorVec2(source.m_Spectrum.m_WindDirection);
			settings.spectrum.windSpeed = source.m_Spectrum.m_WindSpeed;
			settings.spectrum.swellAmplitude = source.m_Spectrum.m_SwellAmplitude;
			settings.spectrum.choppiness = source.m_Spectrum.m_Choppiness;
			settings.spectrum.gerstnerWaveCount = source.m_Spectrum.m_GerstnerWaveCount;
			settings.spectrum.spectrumAmplitude = source.m_Spectrum.m_SpectrumAmplitude;
			settings.spectrum.minWavelength = source.m_Spectrum.m_MinWavelength;
			settings.spectrum.smallWaveDamping = source.m_Spectrum.m_SmallWaveDamping;
			settings.spectrum.windDependency = source.m_Spectrum.m_WindDependency;
			settings.spectrum.depth = source.m_Spectrum.m_Depth;
			settings.spectrum.repeatPeriod = source.m_Spectrum.m_RepeatPeriod;
			settings.spectrum.randomSeed = source.m_Spectrum.m_RandomSeed;

			settings.river.maxHeight=source.m_River.m_MaxHeight;
            settings.river.wavelength=source.m_River.m_Wavelength;
            settings.river.lifetime=source.m_River.m_Lifetime;
            settings.river.flowGridSize=source.m_River.m_FlowGridSize;
            settings.river.fineDetailStrength=source.m_River.m_FineDetailStrength;
			settings.maxParticlesPerCascade = VansGraphics::VansWaterConfig::MAX_WAVE_PARTICLES_PER_CASCADE;
			settings.waveParticle.particlesPerCascade = source.m_WaveParticle.m_ParticlesPerCascade;
			settings.waveParticle.rmsAmplitude = source.m_WaveParticle.m_RmsAmplitude;
			settings.waveParticle.packetWidth = source.m_WaveParticle.m_PacketWidth;
			settings.waveParticle.dispersionScale = source.m_WaveParticle.m_DispersionScale;
			settings.waveParticle.directionSpread = source.m_WaveParticle.m_DirectionSpread;
			settings.waveParticle.cascadeAmplitudeFalloff = source.m_WaveParticle.m_CascadeAmplitudeFalloff;
			settings.waveParticle.foamThreshold = source.m_WaveParticle.m_FoamThreshold;
			settings.waveParticle.foamSoftness = source.m_WaveParticle.m_FoamSoftness;
			settings.waveParticle.randomSeed = source.m_WaveParticle.m_RandomSeed;

			settings.flowMap.enabled = source.m_FlowMap.m_Enabled;
			settings.flowMap.strength = source.m_FlowMap.m_Strength;
			settings.flowMap.speed = source.m_FlowMap.m_Speed;
			settings.flowMap.phaseLength = source.m_FlowMap.m_PhaseLength;
			settings.flowMap.noiseAmount = source.m_FlowMap.m_NoiseAmount;
			settings.flowMap.worldOrigin = ToEditorVec2(source.m_FlowMap.m_WorldOrigin);
			settings.flowMap.worldSize = ToEditorVec2(source.m_FlowMap.m_WorldSize);
			settings.flowMap.fallbackDirection = ToEditorVec2(source.m_FlowMap.m_FallbackDirection);

			settings.optics.maxCrossDistance = source.m_Optics.m_MaxCrossDistance;
			settings.optics.maxRefractionCrossDistance = source.m_Optics.m_MaxRefractionCrossDistance;
			settings.optics.multiScatterScale = source.m_Optics.m_MultiScatterScale;
			settings.optics.waterDispersionStrength = source.m_Optics.m_WaterDispersionStrength;
			settings.optics.sssPathScale = source.m_Optics.m_SSSPathScale;
			settings.optics.sssNonlinearStrength = source.m_Optics.m_SSSNonlinearStrength;
			settings.optics.sssScatterBoost = source.m_Optics.m_SSSScatterBoost;
			settings.optics.backlitPathScale = source.m_Optics.m_BacklitPathScale;
			settings.optics.backlitPhaseG = source.m_Optics.m_BacklitPhaseG;

			settings.volume.resolutionScale = source.m_Volume.m_ResolutionScale;
			settings.volume.sampleCount = source.m_Volume.m_SampleCount;
			settings.volume.spatialFilterIterations = source.m_Volume.m_SpatialFilterIterations;
			settings.volume.spatialDepthSensitivity = source.m_Volume.m_SpatialDepthSensitivity;

			settings.detailNormal.enabled = source.m_DetailNormal.m_Enabled;
			settings.detailNormal.decodeMode = static_cast<int>(source.m_DetailNormal.m_DecodeMode);
			settings.detailNormal.flipGreen = source.m_DetailNormal.m_FlipGreen;
			settings.detailNormal.globalStrength = source.m_DetailNormal.m_GlobalStrength;
			settings.detailNormal.maxSlope = source.m_DetailNormal.m_MaxSlope;
			settings.detailNormal.mipBias = source.m_DetailNormal.m_MipBias;
			settings.detailNormal.anisotropy = source.m_DetailNormal.m_Anisotropy;
			settings.detailNormal.layerCount = VansGraphics::VansWaterDetailNormalConfig::MAX_LAYER_COUNT;
			for (std::size_t layerIndex = 0; layerIndex < settings.detailNormal.layers.size(); ++layerIndex)
			{
				const auto& sourceLayer = source.m_DetailNormal.m_Layers[layerIndex];
				auto& destinationLayer = settings.detailNormal.layers[layerIndex];
				destinationLayer.enabled = sourceLayer.m_Enabled;
				destinationLayer.tileSizeMeters = sourceLayer.m_TileSizeMeters;
				destinationLayer.direction = ToEditorVec2(sourceLayer.m_Direction);
				destinationLayer.speedMetersPerSecond = sourceLayer.m_SpeedMetersPerSecond;
				destinationLayer.phase = sourceLayer.m_Phase;
				destinationLayer.strength = sourceLayer.m_Strength;
				destinationLayer.fadeStartMeters = sourceLayer.m_FadeStartMeters;
				destinationLayer.fadeEndMeters = sourceLayer.m_FadeEndMeters;
			}
			settings.effectiveRoughness.mode = static_cast<int>(source.m_EffectiveRoughness.m_Mode);
			settings.effectiveRoughness.distanceStartMeters = source.m_EffectiveRoughness.m_DistanceStartMeters;
			settings.effectiveRoughness.distanceEndMeters = source.m_EffectiveRoughness.m_DistanceEndMeters;
			settings.effectiveRoughness.distanceStrength = source.m_EffectiveRoughness.m_DistanceStrength;
			settings.colorMip.refractionScatterScale = source.m_ColorMip.m_RefractionScatterScale;
			settings.colorMip.refractionRoughnessScale = source.m_ColorMip.m_RefractionRoughnessScale;
			settings.colorMip.forwardScatterMipScale = source.m_ColorMip.m_ForwardScatterMipScale;
			settings.colorMip.backgroundScatterScale = source.m_ColorMip.m_BackgroundScatterScale;
			settings.colorMip.lodBias = source.m_ColorMip.m_LodBias;
			settings.shadow.enabled = source.m_Shadow.m_Enabled;
			settings.shadow.quality = source.m_Shadow.m_Quality;
			settings.shadow.depthBias = source.m_Shadow.m_DepthBias;
			settings.shadow.normalBias = source.m_Shadow.m_NormalBias;
			settings.shadow.volumeStepStride = source.m_Shadow.m_VolumeStepStride;

			settings.thinSSSEnabled = source.m_SSS.m_Enabled;
			settings.maxThicknessDistance = source.m_SSS.m_MaxThicknessDistance;
			settings.deepWaterThicknessFallback = source.m_SSS.m_DeepWaterThicknessFallback;
			settings.refractionEnabled = source.m_Refraction.m_Enabled;
			settings.refractionDistortionStrength = source.m_Refraction.m_DistortionStrength;
			settings.ssrEnabled = source.m_SSR.m_Enabled;
			settings.ssrMaxDistance = source.m_SSR.m_MaxDistance;
			settings.ssrMaxRoughness = source.m_SSR.m_MaxRoughness;
			settings.ssrRoughnessFadeStart = source.m_SSR.m_RoughnessFadeStart;
			settings.ssrColorMipConeScale = source.m_SSR.m_ColorMipConeScale;
			settings.ssrColorMipBias = source.m_SSR.m_ColorMipBias;
			settings.ssrEdgeFadePixels = source.m_SSR.m_EdgeFadePixels;
			return settings;
		}

		void ApplyWaterSettingsToConfig(const WaterSettingsSnapshot& settings, VansGraphics::VansWaterConfig& destination)
		{
			destination.m_WaterLevel = settings.waterLevel;
			destination.m_SpecularIntensity = settings.specularIntensity;

			destination.m_Medium.m_AbsorptionCoeff = ToRuntimeVec3(settings.medium.absorptionCoeff);
			destination.m_Medium.m_ScatteringCoeff = ToRuntimeVec3(settings.medium.scatteringCoeff);
			destination.m_Medium.m_IOR = settings.medium.ior;
			destination.m_Medium.m_Anisotropy = settings.medium.anisotropy;
			destination.m_Medium.m_WaterRoughness = settings.medium.waterRoughness;

			destination.m_Geometry.m_LodCount = settings.geometry.lodCount;
			destination.m_Geometry.m_BasePatchSize = settings.geometry.basePatchSize;
			destination.m_Geometry.m_MorphStartRatio = settings.geometry.morphStartRatio;

			destination.m_Spectrum.m_Mode = static_cast<VansGraphics::VansWaveMode>(std::clamp(settings.spectrum.mode, 0, 2));
			destination.m_Spectrum.m_CascadeCount = settings.spectrum.cascadeCount;
			destination.m_Spectrum.m_BaseCoverage = settings.spectrum.baseCoverage;
			destination.m_Spectrum.m_CascadeScale = settings.spectrum.cascadeScale;
			destination.m_Spectrum.m_WindDirection = ToRuntimeVec2(settings.spectrum.windDirection);
			destination.m_Spectrum.m_WindSpeed = settings.spectrum.windSpeed;
			destination.m_Spectrum.m_SwellAmplitude = settings.spectrum.swellAmplitude;
			destination.m_Spectrum.m_Choppiness = settings.spectrum.choppiness;
			destination.m_Spectrum.m_GerstnerWaveCount = settings.spectrum.gerstnerWaveCount;
			destination.m_Spectrum.m_SpectrumAmplitude = settings.spectrum.spectrumAmplitude;
			destination.m_Spectrum.m_MinWavelength = settings.spectrum.minWavelength;
			destination.m_Spectrum.m_SmallWaveDamping = settings.spectrum.smallWaveDamping;
			destination.m_Spectrum.m_WindDependency = settings.spectrum.windDependency;
			destination.m_Spectrum.m_Depth = settings.spectrum.depth;
			destination.m_Spectrum.m_RepeatPeriod = settings.spectrum.repeatPeriod;
			destination.m_Spectrum.m_RandomSeed = settings.spectrum.randomSeed;

			destination.m_River.m_MaxHeight=settings.river.maxHeight;
            destination.m_River.m_Wavelength=settings.river.wavelength;
            destination.m_River.m_Lifetime=settings.river.lifetime;
            destination.m_River.m_FlowGridSize=settings.river.flowGridSize;
            destination.m_River.m_FineDetailStrength=settings.river.fineDetailStrength;
            destination.m_WaveParticle.m_ParticlesPerCascade = settings.waveParticle.particlesPerCascade;
			destination.m_WaveParticle.m_RmsAmplitude = settings.waveParticle.rmsAmplitude;
			destination.m_WaveParticle.m_PacketWidth = settings.waveParticle.packetWidth;
			destination.m_WaveParticle.m_DispersionScale = settings.waveParticle.dispersionScale;
			destination.m_WaveParticle.m_DirectionSpread = settings.waveParticle.directionSpread;
			destination.m_WaveParticle.m_CascadeAmplitudeFalloff = settings.waveParticle.cascadeAmplitudeFalloff;
			destination.m_WaveParticle.m_FoamThreshold = settings.waveParticle.foamThreshold;
			destination.m_WaveParticle.m_FoamSoftness = settings.waveParticle.foamSoftness;
			destination.m_WaveParticle.m_RandomSeed = settings.waveParticle.randomSeed;

			destination.m_FlowMap.m_Enabled = settings.flowMap.enabled;
			destination.m_FlowMap.m_Strength = settings.flowMap.strength;
			destination.m_FlowMap.m_Speed = settings.flowMap.speed;
			destination.m_FlowMap.m_PhaseLength = settings.flowMap.phaseLength;
			destination.m_FlowMap.m_NoiseAmount = settings.flowMap.noiseAmount;
			destination.m_FlowMap.m_WorldOrigin = ToRuntimeVec2(settings.flowMap.worldOrigin);
			destination.m_FlowMap.m_WorldSize = ToRuntimeVec2(settings.flowMap.worldSize);
			destination.m_FlowMap.m_FallbackDirection = ToRuntimeVec2(settings.flowMap.fallbackDirection);

			destination.m_Optics.m_MaxCrossDistance = settings.optics.maxCrossDistance;
			destination.m_Optics.m_MaxRefractionCrossDistance = settings.optics.maxRefractionCrossDistance;
			destination.m_Optics.m_MultiScatterScale = settings.optics.multiScatterScale;
			destination.m_Optics.m_WaterDispersionStrength = settings.optics.waterDispersionStrength;
			destination.m_Optics.m_SSSPathScale = settings.optics.sssPathScale;
			destination.m_Optics.m_SSSNonlinearStrength = settings.optics.sssNonlinearStrength;
			destination.m_Optics.m_SSSScatterBoost = settings.optics.sssScatterBoost;
			destination.m_Optics.m_BacklitPathScale = settings.optics.backlitPathScale;
			destination.m_Optics.m_BacklitPhaseG = settings.optics.backlitPhaseG;

			destination.m_Volume.m_ResolutionScale = settings.volume.resolutionScale;
			destination.m_Volume.m_SampleCount = settings.volume.sampleCount;
			destination.m_Volume.m_SpatialFilterIterations = settings.volume.spatialFilterIterations;
			destination.m_Volume.m_SpatialDepthSensitivity = settings.volume.spatialDepthSensitivity;

			destination.m_DetailNormal.m_Enabled = settings.detailNormal.enabled;
			destination.m_DetailNormal.m_DecodeMode = VansGraphics::VansWaterNormalDecodeMode::RGReconstructZ;
			destination.m_DetailNormal.m_FlipGreen = settings.detailNormal.flipGreen;
			destination.m_DetailNormal.m_GlobalStrength = settings.detailNormal.globalStrength;
			destination.m_DetailNormal.m_MaxSlope = settings.detailNormal.maxSlope;
			destination.m_DetailNormal.m_MipBias = settings.detailNormal.mipBias;
			destination.m_DetailNormal.m_Anisotropy = settings.detailNormal.anisotropy;
			const std::size_t detailLayerCount = (std::min)(
				std::size_t(settings.detailNormal.layerCount), settings.detailNormal.layers.size());
			for (std::size_t layerIndex = 0; layerIndex < destination.m_DetailNormal.m_Layers.size(); ++layerIndex)
			{
				auto& destinationLayer = destination.m_DetailNormal.m_Layers[layerIndex];
				if (layerIndex >= detailLayerCount)
				{
					destinationLayer.m_Enabled = false;
					continue;
				}
				const auto& sourceLayer = settings.detailNormal.layers[layerIndex];
				destinationLayer.m_Enabled = sourceLayer.enabled;
				destinationLayer.m_TileSizeMeters = sourceLayer.tileSizeMeters;
				destinationLayer.m_Direction = ToRuntimeVec2(sourceLayer.direction);
				destinationLayer.m_SpeedMetersPerSecond = sourceLayer.speedMetersPerSecond;
				destinationLayer.m_Phase = sourceLayer.phase;
				destinationLayer.m_Strength = sourceLayer.strength;
				destinationLayer.m_FadeStartMeters = sourceLayer.fadeStartMeters;
				destinationLayer.m_FadeEndMeters = sourceLayer.fadeEndMeters;
			}
			destination.m_EffectiveRoughness.m_Mode = settings.effectiveRoughness.mode == 1
				? VansGraphics::VansWaterEffectiveRoughnessMode::DistanceHeuristic
				: VansGraphics::VansWaterEffectiveRoughnessMode::BaseOnly;
			destination.m_EffectiveRoughness.m_DistanceStartMeters = settings.effectiveRoughness.distanceStartMeters;
			destination.m_EffectiveRoughness.m_DistanceEndMeters = settings.effectiveRoughness.distanceEndMeters;
			destination.m_EffectiveRoughness.m_DistanceStrength = settings.effectiveRoughness.distanceStrength;
			destination.m_ColorMip.m_RefractionScatterScale = settings.colorMip.refractionScatterScale;
			destination.m_ColorMip.m_RefractionRoughnessScale = settings.colorMip.refractionRoughnessScale;
			destination.m_ColorMip.m_ForwardScatterMipScale = settings.colorMip.forwardScatterMipScale;
			destination.m_ColorMip.m_BackgroundScatterScale = settings.colorMip.backgroundScatterScale;
			destination.m_ColorMip.m_LodBias = settings.colorMip.lodBias;
			destination.m_Shadow.m_Enabled = settings.shadow.enabled;
			destination.m_Shadow.m_Quality = settings.shadow.quality;
			destination.m_Shadow.m_DepthBias = settings.shadow.depthBias;
			destination.m_Shadow.m_NormalBias = settings.shadow.normalBias;
			destination.m_Shadow.m_VolumeStepStride = settings.shadow.volumeStepStride;

			destination.m_SSS.m_Enabled = settings.thinSSSEnabled;
			destination.m_SSS.m_MaxThicknessDistance = settings.maxThicknessDistance;
			destination.m_SSS.m_DeepWaterThicknessFallback = settings.deepWaterThicknessFallback;
			destination.m_Refraction.m_Enabled = settings.refractionEnabled;
			destination.m_Refraction.m_DistortionStrength = settings.refractionDistortionStrength;
			destination.m_SSR.m_Enabled = settings.ssrEnabled;
			destination.m_SSR.m_MaxDistance = settings.ssrMaxDistance;
			destination.m_SSR.m_MaxRoughness = settings.ssrMaxRoughness;
			destination.m_SSR.m_RoughnessFadeStart = settings.ssrRoughnessFadeStart;
			destination.m_SSR.m_ColorMipConeScale = settings.ssrColorMipConeScale;
			destination.m_SSR.m_ColorMipBias = settings.ssrColorMipBias;
			destination.m_SSR.m_EdgeFadePixels = settings.ssrEdgeFadePixels;
			destination.Validate();
		}

		bool ShouldReinitializeWaterFFT(
			const VansGraphics::VansWaterConfig& previous,
			const VansGraphics::VansWaterConfig& current)
		{
			return previous.m_Spectrum.m_CascadeCount != current.m_Spectrum.m_CascadeCount
				|| previous.m_Spectrum.m_BaseCoverage != current.m_Spectrum.m_BaseCoverage
				|| previous.m_Spectrum.m_CascadeScale != current.m_Spectrum.m_CascadeScale
				|| previous.m_Spectrum.m_WindDirection != current.m_Spectrum.m_WindDirection
				|| previous.m_Spectrum.m_WindSpeed != current.m_Spectrum.m_WindSpeed
				|| previous.m_Spectrum.m_SpectrumAmplitude != current.m_Spectrum.m_SpectrumAmplitude
				|| previous.m_Spectrum.m_MinWavelength != current.m_Spectrum.m_MinWavelength
				|| previous.m_Spectrum.m_SmallWaveDamping != current.m_Spectrum.m_SmallWaveDamping
				|| previous.m_Spectrum.m_WindDependency != current.m_Spectrum.m_WindDependency
				|| previous.m_Spectrum.m_Depth != current.m_Spectrum.m_Depth
				|| previous.m_Spectrum.m_RandomSeed != current.m_Spectrum.m_RandomSeed;
		}

		bool ShouldReinitializeWaterResources(
			const VansGraphics::VansWaterConfig& previous,
			const VansGraphics::VansWaterConfig& current)
		{
			return previous.m_Volume.m_ResolutionScale != current.m_Volume.m_ResolutionScale
				|| previous.m_Geometry.m_MeshDim != current.m_Geometry.m_MeshDim
				|| previous.m_DetailNormal.m_Anisotropy != current.m_DetailNormal.m_Anisotropy;
		}

		bool ShouldRegenerateGerstnerSpectrum(
			const VansGraphics::VansWaterConfig& previous,
			const VansGraphics::VansWaterConfig& current)
		{
			return previous.m_Spectrum.m_GerstnerWaveCount != current.m_Spectrum.m_GerstnerWaveCount
				|| previous.m_Spectrum.m_WindDirection != current.m_Spectrum.m_WindDirection
				|| previous.m_Spectrum.m_WindSpeed != current.m_Spectrum.m_WindSpeed
				|| previous.m_Spectrum.m_SwellAmplitude != current.m_Spectrum.m_SwellAmplitude;
		}

		bool ShouldRegenerateWaveParticleSpectrum(
			const VansGraphics::VansWaterConfig& previous,
			const VansGraphics::VansWaterConfig& current)
		{
			return previous.m_Spectrum.m_WindDirection != current.m_Spectrum.m_WindDirection
				|| previous.m_Spectrum.m_CascadeCount != current.m_Spectrum.m_CascadeCount
				|| previous.m_Spectrum.m_BaseCoverage != current.m_Spectrum.m_BaseCoverage
				|| previous.m_Spectrum.m_CascadeScale != current.m_Spectrum.m_CascadeScale
				|| previous.m_Spectrum.m_MinWavelength != current.m_Spectrum.m_MinWavelength
				|| previous.m_WaveParticle.m_ParticlesPerCascade != current.m_WaveParticle.m_ParticlesPerCascade
				|| previous.m_WaveParticle.m_PacketWidth != current.m_WaveParticle.m_PacketWidth
				|| previous.m_Spectrum.m_Depth != current.m_Spectrum.m_Depth
				|| previous.m_WaveParticle.m_DirectionSpread != current.m_WaveParticle.m_DirectionSpread
				|| previous.m_WaveParticle.m_RandomSeed != current.m_WaveParticle.m_RandomSeed;
		}

		Vans::VansSerializedValue Vec2SerializedValue(const glm::vec2& value)
		{
			return Vans::VansSerializedValue::Array({
				Vans::VansSerializedValue::Float(value.x),
				Vans::VansSerializedValue::Float(value.y)
			});
		}

		Vans::VansSerializedValue WaterSerializedValue(const VansGraphics::VansWaterConfig& config)
		{
			std::vector<Vans::VansSerializedValue> detailLayers;
			detailLayers.reserve(config.m_DetailNormal.m_Layers.size());
			for (const VansGraphics::VansWaterDetailNormalLayerConfig& layer : config.m_DetailNormal.m_Layers)
			{
				detailLayers.push_back(Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(layer.m_Enabled) },
					{ "tileSizeMeters", Vans::VansSerializedValue::Float(layer.m_TileSizeMeters) },
					{ "direction", Vec2SerializedValue(layer.m_Direction) },
					{ "speedMetersPerSecond", Vans::VansSerializedValue::Float(layer.m_SpeedMetersPerSecond) },
					{ "phase", Vans::VansSerializedValue::Float(layer.m_Phase) },
					{ "strength", Vans::VansSerializedValue::Float(layer.m_Strength) },
					{ "fadeStartMeters", Vans::VansSerializedValue::Float(layer.m_FadeStartMeters) },
					{ "fadeEndMeters", Vans::VansSerializedValue::Float(layer.m_FadeEndMeters) }
				}));
			}

			const char* waveMode = config.m_Spectrum.m_Mode == VansGraphics::VansWaveMode::Gerstner
				? "gerstner"
				: config.m_Spectrum.m_Mode == VansGraphics::VansWaveMode::FFT ? "fft" : "waveParticle";
			const char* roughnessMode =
				config.m_EffectiveRoughness.m_Mode == VansGraphics::VansWaterEffectiveRoughnessMode::DistanceHeuristic
				? "distanceHeuristic" : "baseOnly";

			return Vans::VansSerializedValue::Object({
				{ "level", Vans::VansSerializedValue::Float(config.m_WaterLevel) },
				{ "specularIntensity", Vans::VansSerializedValue::Float(config.m_SpecularIntensity) },
				{ "medium", Vans::VansSerializedValue::Object({
					{ "absorption", Vec3SerializedValue(config.m_Medium.m_AbsorptionCoeff) },
					{ "scattering", Vec3SerializedValue(config.m_Medium.m_ScatteringCoeff) },
					{ "ior", Vans::VansSerializedValue::Float(config.m_Medium.m_IOR) },
					{ "anisotropy", Vans::VansSerializedValue::Float(config.m_Medium.m_Anisotropy) },
					{ "roughness", Vans::VansSerializedValue::Float(config.m_Medium.m_WaterRoughness) }
				}) },
				{ "geometry", Vans::VansSerializedValue::Object({
					{ "lodCount", Vans::VansSerializedValue::Int(config.m_Geometry.m_LodCount) },
					{ "basePatchSize", Vans::VansSerializedValue::Float(config.m_Geometry.m_BasePatchSize) },
					{ "meshDim", Vans::VansSerializedValue::Int(config.m_Geometry.m_MeshDim) },
					{ "morphStartRatio", Vans::VansSerializedValue::Float(config.m_Geometry.m_MorphStartRatio) }
				}) },
				{ "spectrum", Vans::VansSerializedValue::Object({
					{ "mode", Vans::VansSerializedValue::String(waveMode) },
					{ "cascadeCount", Vans::VansSerializedValue::Int(config.m_Spectrum.m_CascadeCount) },
					{ "baseCoverage", Vans::VansSerializedValue::Float(config.m_Spectrum.m_BaseCoverage) },
					{ "cascadeScale", Vans::VansSerializedValue::Float(config.m_Spectrum.m_CascadeScale) },
					{ "windDirection", Vec2SerializedValue(config.m_Spectrum.m_WindDirection) },
					{ "windSpeed", Vans::VansSerializedValue::Float(config.m_Spectrum.m_WindSpeed) },
					{ "swellAmplitude", Vans::VansSerializedValue::Float(config.m_Spectrum.m_SwellAmplitude) },
					{ "choppiness", Vans::VansSerializedValue::Float(config.m_Spectrum.m_Choppiness) },
					{ "gerstnerWaveCount", Vans::VansSerializedValue::Int(config.m_Spectrum.m_GerstnerWaveCount) },
					{ "spectrumAmplitude", Vans::VansSerializedValue::Float(config.m_Spectrum.m_SpectrumAmplitude) },
					{ "minWavelength", Vans::VansSerializedValue::Float(config.m_Spectrum.m_MinWavelength) },
					{ "smallWaveDamping", Vans::VansSerializedValue::Float(config.m_Spectrum.m_SmallWaveDamping) },
					{ "windDependency", Vans::VansSerializedValue::Float(config.m_Spectrum.m_WindDependency) },
					{ "depth", Vans::VansSerializedValue::Float(config.m_Spectrum.m_Depth) },
					{ "repeatPeriod", Vans::VansSerializedValue::Float(config.m_Spectrum.m_RepeatPeriod) },
					{ "randomSeed", Vans::VansSerializedValue::Int(config.m_Spectrum.m_RandomSeed) }
				}) },
				{ "river", Vans::VansSerializedValue::Object({
                    { "maxHeight", Vans::VansSerializedValue::Float(config.m_River.m_MaxHeight) },
                    { "wavelength", Vans::VansSerializedValue::Float(config.m_River.m_Wavelength) },
                    { "lifetime", Vans::VansSerializedValue::Float(config.m_River.m_Lifetime) },
                    { "flowGridSize", Vans::VansSerializedValue::Float(config.m_River.m_FlowGridSize) },
                    { "fineDetailStrength", Vans::VansSerializedValue::Float(config.m_River.m_FineDetailStrength) }
                }) },
                { "waveParticle", Vans::VansSerializedValue::Object({
					{ "particlesPerCascade", Vans::VansSerializedValue::Int(config.m_WaveParticle.m_ParticlesPerCascade) },
					{ "rmsAmplitude", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_RmsAmplitude) },
					{ "packetWidth", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_PacketWidth) },
					{ "dispersionScale", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_DispersionScale) },
					{ "directionSpread", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_DirectionSpread) },
					{ "cascadeAmplitudeFalloff", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_CascadeAmplitudeFalloff) },
					{ "foamThreshold", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_FoamThreshold) },
					{ "foamSoftness", Vans::VansSerializedValue::Float(config.m_WaveParticle.m_FoamSoftness) },
					{ "randomSeed", Vans::VansSerializedValue::Int(config.m_WaveParticle.m_RandomSeed) }
				}) },
				{ "flowMap", Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(config.m_FlowMap.m_Enabled) },
					{ "strength", Vans::VansSerializedValue::Float(config.m_FlowMap.m_Strength) },
					{ "speed", Vans::VansSerializedValue::Float(config.m_FlowMap.m_Speed) },
					{ "phaseLength", Vans::VansSerializedValue::Float(config.m_FlowMap.m_PhaseLength) },
					{ "noiseAmount", Vans::VansSerializedValue::Float(config.m_FlowMap.m_NoiseAmount) },
					{ "worldOrigin", Vec2SerializedValue(config.m_FlowMap.m_WorldOrigin) },
					{ "worldSize", Vec2SerializedValue(config.m_FlowMap.m_WorldSize) },
					{ "fallbackDirection", Vec2SerializedValue(config.m_FlowMap.m_FallbackDirection) }
				}) },
				{ "detailNormal", Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(config.m_DetailNormal.m_Enabled) },
					{ "decodeMode", Vans::VansSerializedValue::String("rgReconstructZ") },
					{ "flipGreen", Vans::VansSerializedValue::Bool(config.m_DetailNormal.m_FlipGreen) },
					{ "globalStrength", Vans::VansSerializedValue::Float(config.m_DetailNormal.m_GlobalStrength) },
					{ "maxSlope", Vans::VansSerializedValue::Float(config.m_DetailNormal.m_MaxSlope) },
					{ "mipBias", Vans::VansSerializedValue::Float(config.m_DetailNormal.m_MipBias) },
					{ "anisotropy", Vans::VansSerializedValue::Float(config.m_DetailNormal.m_Anisotropy) },
					{ "layers", Vans::VansSerializedValue::Array(std::move(detailLayers)) }
				}) },
				{ "effectiveRoughness", Vans::VansSerializedValue::Object({
					{ "mode", Vans::VansSerializedValue::String(roughnessMode) },
					{ "distanceStartMeters", Vans::VansSerializedValue::Float(config.m_EffectiveRoughness.m_DistanceStartMeters) },
					{ "distanceEndMeters", Vans::VansSerializedValue::Float(config.m_EffectiveRoughness.m_DistanceEndMeters) },
					{ "distanceStrength", Vans::VansSerializedValue::Float(config.m_EffectiveRoughness.m_DistanceStrength) }
				}) },
				{ "colorMip", Vans::VansSerializedValue::Object({
					{ "refractionScatterScale", Vans::VansSerializedValue::Float(config.m_ColorMip.m_RefractionScatterScale) },
					{ "refractionRoughnessScale", Vans::VansSerializedValue::Float(config.m_ColorMip.m_RefractionRoughnessScale) },
					{ "forwardScatterMipScale", Vans::VansSerializedValue::Float(config.m_ColorMip.m_ForwardScatterMipScale) },
					{ "backgroundScatterScale", Vans::VansSerializedValue::Float(config.m_ColorMip.m_BackgroundScatterScale) },
					{ "lodBias", Vans::VansSerializedValue::Float(config.m_ColorMip.m_LodBias) }
				}) },
				{ "shadow", Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(config.m_Shadow.m_Enabled) },
					{ "quality", Vans::VansSerializedValue::Int(config.m_Shadow.m_Quality) },
					{ "depthBias", Vans::VansSerializedValue::Float(config.m_Shadow.m_DepthBias) },
					{ "normalBias", Vans::VansSerializedValue::Float(config.m_Shadow.m_NormalBias) },
					{ "volumeStepStride", Vans::VansSerializedValue::Int(config.m_Shadow.m_VolumeStepStride) }
				}) },
				{ "optics", Vans::VansSerializedValue::Object({
					{ "maxCrossDistance", Vans::VansSerializedValue::Float(config.m_Optics.m_MaxCrossDistance) },
					{ "maxRefractionCrossDistance", Vans::VansSerializedValue::Float(config.m_Optics.m_MaxRefractionCrossDistance) },
					{ "multiScatterScale", Vans::VansSerializedValue::Float(config.m_Optics.m_MultiScatterScale) },
					{ "waterDispersionStrength", Vans::VansSerializedValue::Float(config.m_Optics.m_WaterDispersionStrength) },
					{ "sssPathScale", Vans::VansSerializedValue::Float(config.m_Optics.m_SSSPathScale) },
					{ "sssNonlinearStrength", Vans::VansSerializedValue::Float(config.m_Optics.m_SSSNonlinearStrength) },
					{ "sssScatterBoost", Vans::VansSerializedValue::Float(config.m_Optics.m_SSSScatterBoost) },
					{ "backlitPathScale", Vans::VansSerializedValue::Float(config.m_Optics.m_BacklitPathScale) },
					{ "backlitPhaseG", Vans::VansSerializedValue::Float(config.m_Optics.m_BacklitPhaseG) }
				}) },
				{ "volume", Vans::VansSerializedValue::Object({
					{ "resolutionScale", Vans::VansSerializedValue::Float(config.m_Volume.m_ResolutionScale) },
					{ "sampleCount", Vans::VansSerializedValue::Int(config.m_Volume.m_SampleCount) },
					{ "spatialFilterIterations", Vans::VansSerializedValue::Int(config.m_Volume.m_SpatialFilterIterations) },
					{ "spatialDepthSensitivity", Vans::VansSerializedValue::Float(config.m_Volume.m_SpatialDepthSensitivity) }
				}) },
				{ "sss", Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(config.m_SSS.m_Enabled) },
					{ "maxThickness", Vans::VansSerializedValue::Float(config.m_SSS.m_MaxThicknessDistance) },
					{ "deepFallback", Vans::VansSerializedValue::Float(config.m_SSS.m_DeepWaterThicknessFallback) }
				}) },
				{ "refraction", Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(config.m_Refraction.m_Enabled) },
					{ "distortionStrength", Vans::VansSerializedValue::Float(config.m_Refraction.m_DistortionStrength) }
				}) },
				{ "ssr", Vans::VansSerializedValue::Object({
					{ "enabled", Vans::VansSerializedValue::Bool(config.m_SSR.m_Enabled) },
					{ "maxDistance", Vans::VansSerializedValue::Float(config.m_SSR.m_MaxDistance) },
					{ "maxRoughness", Vans::VansSerializedValue::Float(config.m_SSR.m_MaxRoughness) },
					{ "roughnessFadeStart", Vans::VansSerializedValue::Float(config.m_SSR.m_RoughnessFadeStart) },
					{ "colorMipConeScale", Vans::VansSerializedValue::Float(config.m_SSR.m_ColorMipConeScale) },
					{ "colorMipBias", Vans::VansSerializedValue::Float(config.m_SSR.m_ColorMipBias) },
					{ "edgeFadePixels", Vans::VansSerializedValue::Float(config.m_SSR.m_EdgeFadePixels) }
				}) }
			});
		}

		RainWeatherSettingsSnapshot ToAPIRainWeatherSettings(
			const Vans::VansRainSettings& settings,
			const Vans::VansRainState& state)
		{
			RainWeatherSettingsSnapshot snapshot;
			snapshot.available = true;
			snapshot.enabled = settings.enabled;
			snapshot.rainRateMmPerHour = settings.rainRateMmPerHour;
			snapshot.fullIntensityRateMmPerHour = settings.fullIntensityRateMmPerHour;
			snapshot.wettingHalfLifeSeconds = settings.wettingHalfLifeSeconds;
			snapshot.dryingHalfLifeSeconds = settings.dryingHalfLifeSeconds;
			snapshot.puddleFillHalfLifeSeconds = settings.puddleFillHalfLifeSeconds;
			snapshot.puddleDrainHalfLifeSeconds = settings.puddleDrainHalfLifeSeconds;
			snapshot.fallSpeedMetersPerSecond = settings.fallSpeedMetersPerSecond;
			snapshot.maximumVisibleDistanceMeters = settings.maximumVisibleDistanceMeters;
			snapshot.splashLifetimeSeconds = settings.splashLifetimeSeconds;
			snapshot.splashRadiusMeters = settings.splashRadiusMeters;
			snapshot.rippleScaleMeters = settings.rippleScaleMeters;
			snapshot.rippleStrength = settings.rippleStrength;
			snapshot.normalizedIntensity = state.normalizedIntensity;
			snapshot.filmWetness = state.filmWetness;
			snapshot.puddleFill = state.puddleFill;
			snapshot.rainLayerCount =
				VansGraphics::VansRainRenderSystem::RainLayerCount;
			snapshot.maximumSplashCount =
				VansGraphics::VansRainRenderSystem::MaximumSplashCount;
			return snapshot;
		}

		Vans::VansRainSettings ToRuntimeRainWeatherSettings(
			const RainWeatherSettingsSnapshot& snapshot)
		{
			Vans::VansRainSettings settings;
			settings.enabled = snapshot.enabled;
			settings.rainRateMmPerHour = snapshot.rainRateMmPerHour;
			settings.fullIntensityRateMmPerHour = snapshot.fullIntensityRateMmPerHour;
			settings.wettingHalfLifeSeconds = snapshot.wettingHalfLifeSeconds;
			settings.dryingHalfLifeSeconds = snapshot.dryingHalfLifeSeconds;
			settings.puddleFillHalfLifeSeconds = snapshot.puddleFillHalfLifeSeconds;
			settings.puddleDrainHalfLifeSeconds = snapshot.puddleDrainHalfLifeSeconds;
			settings.fallSpeedMetersPerSecond = snapshot.fallSpeedMetersPerSecond;
			settings.maximumVisibleDistanceMeters = snapshot.maximumVisibleDistanceMeters;
			settings.splashLifetimeSeconds = snapshot.splashLifetimeSeconds;
			settings.splashRadiusMeters = snapshot.splashRadiusMeters;
			settings.rippleScaleMeters = snapshot.rippleScaleMeters;
			settings.rippleStrength = snapshot.rippleStrength;
			return settings;
		}
        PostProcessSettingsSnapshot ToAPIPostProcessSettings(const VansGraphics::VansPostProcessProfile& source)
        {
            PostProcessSettingsSnapshot settings;
            settings.available=true;
            settings.fields.reserve(VansGraphics::VansPostProcessFields().size());
            for(const auto& definition:VansGraphics::VansPostProcessFields())
            {
                PostProcessField field;
                field.id=std::string(definition.section)+"."+definition.key;
                field.section=definition.section;
                field.label=definition.label;
                field.enableField=definition.enableField;
                field.minimum=definition.minimum;field.maximum=definition.maximum;field.step=definition.step;
                field.value=definition.Read(source);
                const std::string choices=definition.choices;
                for(std::size_t start=0;start<choices.size();)
                {
                    const auto end=choices.find('|',start);
                    field.choices.push_back(choices.substr(start,end==std::string::npos?end:end-start));
                    if(end==std::string::npos)break;
                    start=end+1;
                }
                settings.fields.push_back(std::move(field));
            }
            return settings;
        }
        bool AdoptPostProcessSettings(const PostProcessSettingsSnapshot& settings,
            VansGraphics::VansPostProcessProfile& destination,std::string& error)
        {
            const auto& definitions=VansGraphics::VansPostProcessFields();
            if(settings.fields.size()!=definitions.size())
            {error="Post-process settings must contain the current complete field set";return false;}
            auto candidate=destination;
            for(const auto& definition:definitions)
            {
                const std::string id=std::string(definition.section)+"."+definition.key;
                const auto* field=FindPostProcessField(settings,id);
                if(!field || !definition.Write(candidate,field->value))
                {error="Post-process field is missing or has an invalid type: "+id;return false;}
            }
            if(!VansGraphics::VansValidatePostProcessProfile(candidate,error))return false;
            destination=std::move(candidate);
            return true;
        }
        void CopyPostProcessValues(const VansGraphics::VansPostProcessProfile& source,
            VansGraphics::VansPostProcessProfile& destination)
        {
            // 只复制持久字段；不触碰 Timeline 当前 Fade。
            for(const auto& field:VansGraphics::VansPostProcessFields())
                std::visit([&](auto member){destination.*member=source.*member;},field.member);
        }

		class SetPostProcessSettingsCommand final : public IVansEditorRuntimeCommand
		{
		public:
			explicit SetPostProcessSettingsCommand(VansGraphics::VansPostProcessProfile settings)
				: m_Settings(settings)
			{
			}

			void Execute(EngineCommandContext& context) override
			{
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				if (!scene)
					return;

				auto& profile = scene->GetPostProcessProfile();
				if (!m_HasBefore)
				{
					m_Before = profile;
					m_HasBefore = true;
				}
				CopyPostProcessValues(m_Settings, profile);
			}

			void Undo(EngineCommandContext& context) override
			{
				if (!m_HasBefore)
					return;

				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				if (scene)
					CopyPostProcessValues(m_Before, scene->GetPostProcessProfile());
			}

			std::string GetDescription() const override
			{
				return "Set post-process settings";
			}

			bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
			{
				return dynamic_cast<const SetPostProcessSettingsCommand*>(&other) != nullptr;
			}

			bool MergeWith(const IVansEditorRuntimeCommand& other, EngineCommandContext& context) override
			{
				const auto* next = dynamic_cast<const SetPostProcessSettingsCommand*>(&other);
				if (!next)
					return false;

				m_Settings = next->m_Settings;
				Execute(context);
				return true;
			}

		private:
			VansGraphics::VansPostProcessProfile m_Settings;
			VansGraphics::VansPostProcessProfile m_Before;
			bool m_HasBefore = false;
		};

		class SetEnvironmentSettingsCommand final : public IVansEditorRuntimeCommand
		{
		public:
			explicit SetEnvironmentSettingsCommand(
				Vans::VansSceneEnvironmentSettingsConfig settings)
				: m_Settings(std::move(settings))
			{
			}

			void Execute(EngineCommandContext& context) override
			{
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				if (!scene)
					return;
				if (!m_HasBefore)
				{
					m_Before = scene->GetEnvironmentSettings();
					m_HasBefore = true;
				}
				scene->SetEnvironmentSettings(m_Settings);
			}

			void Undo(EngineCommandContext& context) override
			{
				if (!m_HasBefore)
					return;
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				if (scene)
					scene->SetEnvironmentSettings(m_Before);
			}

			std::string GetDescription() const override
			{
				return "Set environment settings";
			}

			bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
			{
				return dynamic_cast<const SetEnvironmentSettingsCommand*>(&other) != nullptr;
			}

			bool MergeWith(const IVansEditorRuntimeCommand& other, EngineCommandContext& context) override
			{
				const auto* next = dynamic_cast<const SetEnvironmentSettingsCommand*>(&other);
				if (!next)
					return false;
				m_Settings = next->m_Settings;
				Execute(context);
				return true;
			}

		private:
			Vans::VansSceneEnvironmentSettingsConfig m_Settings;
			Vans::VansSceneEnvironmentSettingsConfig m_Before;
			bool m_HasBefore = false;
		};

        class SetWindWeatherSettingsCommand final : public IVansEditorRuntimeCommand
        {
        public:
            explicit SetWindWeatherSettingsCommand(Vans::VansWindSettings settings) : m_Settings(settings) {}
            void Execute(EngineCommandContext& context) override
            {
                auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
                if (!scene) return;
                if (!m_Before) m_Before = scene->GetWindSettings();
                std::string error;
                if (!scene->ApplyWindSettings(m_Settings, error)) VANS_LOG_ERROR("[WeatherEditor] " << error);
            }
            void Undo(EngineCommandContext& context) override
            {
                auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
                if (!scene || !m_Before) return;
                std::string error;
                if (!scene->ApplyWindSettings(*m_Before, error)) VANS_LOG_ERROR("[WeatherEditor] Wind undo: " << error);
            }
            std::string GetDescription() const override { return "Set wind weather settings"; }
            bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
            { return dynamic_cast<const SetWindWeatherSettingsCommand*>(&other) != nullptr; }
            bool MergeWith(const IVansEditorRuntimeCommand& other, EngineCommandContext& context) override
            {
                const auto* next = dynamic_cast<const SetWindWeatherSettingsCommand*>(&other);
                if (!next) return false;
                m_Settings = next->m_Settings; Execute(context); return true;
            }
        private:
            Vans::VansWindSettings m_Settings;
            std::optional<Vans::VansWindSettings> m_Before;
        };
		class SetRainWeatherSettingsCommand final : public IVansEditorRuntimeCommand
		{
		public:
			SetRainWeatherSettingsCommand(
				Vans::VansRainSettings settings,
				std::optional<float> puddleFillPreview)
				: m_Settings(std::move(settings))
				, m_PuddleFillPreview(puddleFillPreview)
			{
			}

			void Execute(EngineCommandContext& context) override
			{
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				if (!scene)
					return;
				if (!m_HasBefore)
				{
					m_Before = scene->GetRainSettings();
					m_HasBefore = true;
				}
				if (m_PuddleFillPreview.has_value() && !m_HasBeforePuddleFill)
				{
					m_BeforePuddleFill = scene->GetRainState().puddleFill;
					m_HasBeforePuddleFill = true;
				}
				std::string error;
				if (!scene->ApplyRainSettings(m_Settings, error))
					VANS_LOG_ERROR("[WeatherEditor] " << error);
				if (m_PuddleFillPreview.has_value() &&
					!scene->ApplyRainPuddleFill(*m_PuddleFillPreview, error))
				{
					VANS_LOG_ERROR("[WeatherEditor] " << error);
				}
			}

			void Undo(EngineCommandContext& context) override
			{
				if (!m_HasBefore)
					return;
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				if (!scene)
					return;
				std::string error;
				if (!scene->ApplyRainSettings(m_Before, error))
					VANS_LOG_ERROR("[WeatherEditor] Undo failed: " << error);
				if (m_HasBeforePuddleFill &&
					!scene->ApplyRainPuddleFill(m_BeforePuddleFill, error))
				{
					VANS_LOG_ERROR("[WeatherEditor] Undo puddle fill failed: " << error);
				}
			}

			std::string GetDescription() const override
			{
				return "Set rain weather settings";
			}

			bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
			{
				return dynamic_cast<const SetRainWeatherSettingsCommand*>(&other) != nullptr;
			}

			bool MergeWith(
				const IVansEditorRuntimeCommand& other,
				EngineCommandContext& context) override
			{
				const auto* next =
					dynamic_cast<const SetRainWeatherSettingsCommand*>(&other);
				if (!next)
					return false;
				m_Settings = next->m_Settings;
				m_PuddleFillPreview = next->m_PuddleFillPreview;
				Execute(context);
				return true;
			}

		private:
			Vans::VansRainSettings m_Settings;
			Vans::VansRainSettings m_Before;
			std::optional<float> m_PuddleFillPreview;
			float m_BeforePuddleFill = 0.0f;
			bool m_HasBefore = false;
			bool m_HasBeforePuddleFill = false;
		};
	}

	EngineAPIImpl::EngineAPIImpl()
		: m_EditorPreviewRegistry(std::make_shared<VansEditorPreviewRegistry>())
		, m_AnimationPreviewSessionOwner(std::make_unique<VansAnimationPreviewSessionOwner>())
	{
	}

	EngineAPIImpl::EngineAPIImpl(RuntimeSceneHandle scene, RuntimeRenderDeviceHandle device)
		: m_EditorPreviewRegistry(std::make_shared<VansEditorPreviewRegistry>())
		, m_AnimationPreviewSessionOwner(std::make_unique<VansAnimationPreviewSessionOwner>())
		, m_Scene(scene)
		, m_Device(device)
		, m_ScriptContext(&GetDefaultScriptContext())
	{
		m_ScriptContext->SetScene(static_cast<VansGraphics::VansScene*>(m_Scene));
	}

	EngineAPIImpl::~EngineAPIImpl() = default;

	void EngineAPIImpl::BindRuntime(RuntimeSceneHandle scene, RuntimeRenderDeviceHandle device)
	{
		const bool runtimeChanged = m_Scene != scene || m_Device != device;
		if (runtimeChanged) m_RenderTexturePreviewSession.reset();
		if (runtimeChanged && m_EditorPreviewRegistry)
		{
			auto* oldDevice = static_cast<VansGraphics::VansVKDevice*>(m_Device);
			ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, oldDevice);
			// UI/Animation sessions normally release their registration in their own
			// render-thread destruction transaction. Runtime detach is the final
			// containment boundary for any registration left by an interrupted owner.
			m_EditorPreviewRegistry->RetireAll(oldDevice);
		}
		m_Scene = scene;
		m_Device = device;
		if (runtimeChanged)
		{
			m_NavigationAuthoringSession.reset();
			m_NavigationPreviewDocument=nullptr;
			m_EditorSceneQueryCache.reset();
			SelectPcgBrushTarget({}, false);
			m_PcgSceneRecipeGuid.clear();
			m_PcgPreviewError.clear();
			m_PcgSplineAuthoring.reset();
			m_PcgSplinePreview.reset();
			m_PcgSplineSnapshot.reset();
			m_PcgSplineSnapshotField.reset();
			m_TerrainAuthoringSession.reset();
			m_TerrainRuntimeSnapshot.reset();
			m_TerrainStrokeActive = false;
			m_UndoStack.clear();
			m_RedoStack.clear();
			m_RedoRevision = 0;
			m_AllowNextCommandMerge = true;
		}
		if (!m_ScriptContext)
			m_ScriptContext = &GetDefaultScriptContext();
		m_ScriptContext->SetScene(static_cast<VansGraphics::VansScene*>(m_Scene));
	}

	void EngineAPIImpl::BindGlobalRuntime(RuntimeRenderDeviceHandle device)
	{
		BindRuntime(::m_Scene, device);
	}

	void EngineAPIImpl::BindRenderSystem(VansGraphics::VansRenderSystem* renderSystem)
	{
		if (m_RenderSystem != renderSystem) m_RenderTexturePreviewSession.reset();
		m_RenderSystem = renderSystem;
		m_EditorPreviewRegistry->BindRenderSystem(renderSystem);
	}

	void EngineAPIImpl::BindScriptContext(VansScriptContext* scriptContext)
	{
		m_ScriptContext = scriptContext ? scriptContext : &GetDefaultScriptContext();
		if (m_ScriptContext)
			m_ScriptContext->SetScene(static_cast<VansGraphics::VansScene*>(m_Scene));
	}

	void EngineAPIImpl::BindAuthoringSaveHost(Vans::IVansAuthoringSaveHost* host)
	{
		m_AuthoringSaveHost = host;
	}

	void EngineAPIImpl::ReleaseRuntimePreviewResources()
	{
		m_NavigationAuthoringSession.reset();
		m_NavigationPreviewDocument=nullptr;
		m_RenderTexturePreviewSession.reset();
		CloseAllUIDocuments();
		while (!m_AnimationPreviewSessionOwner->sessions.empty())
			DestroyAnimationPreview(m_AnimationPreviewSessionOwner->sessions.begin()->first);
		if (m_EditorPreviewRegistry)
		{
			auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
			ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, device);
			m_EditorPreviewRegistry->RetireAll(device);
		}
	}

	Vans::VansAuthoringSaveResult EngineAPIImpl::SaveAuthoringDocument(
		const std::shared_ptr<Vans::VansOpenAssetDocument>& document) const
	{
		if (!m_AuthoringSaveHost)
			return { false, "Editor authoring save host is not bound." };
		return m_AuthoringSaveHost->SaveAssetDocument(document);
	}

	bool EngineAPIImpl::CommitScenePropertyValue(
		std::string propertyPointer,
		Vans::VansSerializedValue value) const
	{
		if (!m_SceneAuthoringHost)
		{
			VANS_LOG_ERROR("[SceneSettings] Editor scene authoring host is not bound");
			return false;
		}
		const Vans::VansSceneAuthoringResult result =
			m_SceneAuthoringHost->SetSceneValue(
				{ Vans::DocumentPropertySpace::Scene, std::move(propertyPointer) },
				std::move(value));
		if (!result && result.message != "Scene property is unchanged")
			VANS_LOG_ERROR("[SceneSettings] " << result.message);
		return result.success || result.message == "Scene property is unchanged";
	}

	void EngineAPIImpl::SubmitCommand(std::unique_ptr<IVansEditorRuntimeCommand> command)
	{
		if (!command)
			return;

		EngineCommandContext context(m_Scene, m_Device);
		if (m_AllowNextCommandMerge && !m_UndoStack.empty() &&
			m_UndoStack.back().command->CanMergeWith(*command))
		{
			if (m_UndoStack.back().command->MergeWith(*command, context))
			{
				m_UndoStack.back().sequence = Vans::VansAuthoringHistory::IssueEditSequence();
				m_RedoStack.clear();
				m_RedoRevision = 0;
				m_AllowNextCommandMerge = true;
				return;
			}
		}

		command->Execute(context);
		m_UndoStack.push_back({ std::move(command), Vans::VansAuthoringHistory::IssueEditSequence() });
		m_RedoStack.clear();
		m_RedoRevision = 0;
		m_AllowNextCommandMerge = true;
	}

	void EngineAPIImpl::BreakCommandMergeGroup()
	{
		m_AllowNextCommandMerge = false;
	}

    ParticleAuthoringSchemaSnapshot EngineAPIImpl::GetParticleAuthoringSchema() const
    {
        ParticleAuthoringSchemaSnapshot result;
        for (const auto& field : VansGraphics::VansParticleAuthoringSchema::Fields())
            result.fields.push_back({field.pathPattern, field.choices, field.hasLimits,
                field.minimum, field.maximum, field.step, field.textureReference});
        result.defaults = VansGraphics::VansParticleAuthoringSchema::Defaults();
        return result;
    }

    EditorViewportCameraState EngineAPIImpl::CaptureEditorViewportCamera() const
    {
        EditorViewportCameraState result;
        const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
        if (!scene || !scene->GetCamera()) return result;
        const auto view = scene->GetCamera()->CaptureView();
        result.available = true;
        result.position = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
        result.rotationDegrees = {view.pose.rotationDegrees.x, view.pose.rotationDegrees.y,
            view.pose.rotationDegrees.z};
        result.fieldOfView = view.lens.fieldOfView;
        result.nearClip = view.lens.nearClip;
        result.farClip = view.lens.farClip;
        return result;
    }

    void EngineAPIImpl::RestoreEditorViewportCamera(const EditorViewportCameraState& state)
    {
        auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
        if (!state.available || !scene || !scene->GetCamera() || m_PlayState != EnginePlayState::Edit) return;
		if (!scene->CameraControlArbiter().IsBaseCameraWriteWindowOpen())
		{
			VANS_LOG_ERROR("[Camera] Editor viewport restore attempted inside the contribution window.");
			return;
		}
        if (m_RenderSystem && !m_RenderSystem->WaitForIdle()) return;
        Vans::VansCameraViewSnapshot view;
        view.pose.position = {state.position.x, state.position.y, state.position.z};
        view.pose.rotationDegrees = {
            state.rotationDegrees.x, state.rotationDegrees.y, state.rotationDegrees.z};
        view.lens.fieldOfView = state.fieldOfView;
        view.lens.nearClip = state.nearClip;
        view.lens.farClip = state.farClip;
        scene->GetCamera()->ApplyView(view);
    }

	bool EngineAPIImpl::ReloadSceneAnimationDefinitions(std::string& error,
		VansGraphics::VansAnimationNode* onlyNode, const std::vector<VansAssetGuid>& changedAssets)
	{
		error.clear();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return true;

		const auto& repository = VansProjectManager::Get().GetAssetObjectRepository();
		auto isAffected = [&](const std::string& guidText)
		{
			if (changedAssets.empty()) return true;
			VansAssetGuid guid;
			if (!VansAssetGuid::TryParse(guidText, guid)) return false;
			std::vector<VansAssetGuid> pending{ guid };
			std::unordered_set<VansAssetGuid> visited;
			while (!pending.empty())
			{
				const auto current = pending.back(); pending.pop_back();
				if (!visited.insert(current).second) continue;
				if (std::find(changedAssets.begin(), changedAssets.end(), current) != changedAssets.end()) return true;
				VansAssetObjectSnapshotInfo info;
				if (repository.FindInfo(current, info))
					pending.insert(pending.end(), info.dependencies.begin(), info.dependencies.end());
			}
			return false;
		};

		struct PendingReload
		{
			VansGraphics::VansAnimationNode* node = nullptr;
			bool retargetSource = false;
			std::unique_ptr<VansGraphics::VansAnimationController> controller;
			std::string stateDiagnostic;
		};
		std::unordered_map<VansGraphics::VansAnimationNode*, AnimationPreviewSessionState*> previewNodes;
		for (const auto& [id, session] : m_AnimationPreviewSessionOwner->sessions)
		{
			if (session && session->targetKind == AnimationPreviewTargetKind::SceneAnimationComponent &&
				session->sceneContentRevision == m_SceneContentRevision && session->originalSceneController)
			{
				if (auto* node = ResolveSceneAnimationPreviewNode(scene, session->entityGuid, session->animationComponentGuid))
					previewNodes.emplace(node, session.get());
			}
		}

		struct PendingLocalReload
		{
			VansGraphics::VansAnimationNode* node;
			std::vector<VansGraphics::VansLocalAnimatorSetup> setups;
		};
		std::vector<PendingLocalReload> localPending;
		std::vector<PendingReload> pending;
		for (VansGraphics::VansAnimationNode* node : scene->GetAnimationNodes())
		{
			if (!node || (onlyNode && onlyNode != node))
				continue;
			if (const auto preview = previewNodes.find(node); preview != previewNodes.end())
			{
				preview->second->reloadAnimationOnStop = true;
				continue;
			}
			PendingLocalReload localReload{ node, {} };
			for (const auto& definition : node->GetLocalAnimators().GetDefinitions())
			{
				VansGraphics::VansLocalAnimatorSetup setup;
				setup.definition = definition;
				setup.controller = CompileProjectAnimator(definition.animatorGuid, node->GetSkeleton(),
					VansGraphics::VansAnimatorRuntimeCompileMode::LocalPose, false,
					node->GetController()->GetAnimationRigAssetGuid(), error);
				const auto mask = ResolveProjectAnimationObject<VansGraphics::VansBoneMaskAsset>(
					definition.maskGuid, Vans::VansAssetType::BoneMask, error);
				if (!setup.controller || !mask) return false;
				setup.mask = *mask;
				localReload.setups.push_back(std::move(setup));
			}
			if (!localReload.setups.empty()) localPending.push_back(std::move(localReload));
			if (VansGraphics::VansAnimationController* previous = node->GetController())
			{
				if (!node->GetAnimatorAssetGuid().empty() && (isAffected(node->GetAnimatorAssetGuid()) || isAffected(previous->GetAnimationRigAssetGuid())))
				{
					std::string compileError;
					const auto mode = node->IsRetargetEnabled()
						? VansGraphics::VansAnimatorRuntimeCompileMode::ExternalPoseTarget
						: VansGraphics::VansAnimatorRuntimeCompileMode::FullGraph;
					auto compiled = CompileProjectAnimator(node->GetAnimatorAssetGuid(), node->GetSkeleton(), mode,
						previous->IsRootMotionEnabled(),
						previous->GetAnimationRigAssetGuid(), compileError);
					if (!compiled)
					{
						error = "Animator hot reload kept the last-good target definition for '"
							+ node->GetName() + "': " + compileError;
						return false;
					}
					PendingReload reload;
					reload.node = node;
					reload.controller = std::move(compiled);
					reload.controller->TransferRuntimeStateFrom(
						*previous, node->GetSkeleton(), reload.stateDiagnostic);
					reload.controller->Update(0.0f, node->GetSkeleton());
					pending.push_back(std::move(reload));
				}
			}

			if (node->IsRetargetEnabled() && node->GetRetargetSourceController())
			{
				const std::string& sourceAnimatorGuid =
					node->GetRetargetRuntimeDesc().sourceAnimatorAssetGuid;
				if (!sourceAnimatorGuid.empty() && (isAffected(sourceAnimatorGuid) || isAffected(node->GetRetargetSourceController()->GetAnimationRigAssetGuid())))
				{
					VansGraphics::VansAnimationController* previous = node->GetRetargetSourceController();
					std::string compileError;
					auto compiled = CompileProjectAnimator(sourceAnimatorGuid,
						node->GetRetargetSourceSkeleton(), VansGraphics::VansAnimatorRuntimeCompileMode::RetargetSource,
						previous->IsRootMotionEnabled(),
						previous->GetAnimationRigAssetGuid(), compileError);
					if (!compiled)
					{
						error = "Animator hot reload kept the last-good retarget source definition for '"
							+ node->GetName() + "': " + compileError;
						return false;
					}
					PendingReload reload;
					reload.node = node;
					reload.retargetSource = true;
					reload.controller = std::move(compiled);
					reload.controller->TransferRuntimeStateFrom(
						*previous, node->GetRetargetSourceSkeleton(), reload.stateDiagnostic);
					reload.controller->Update(0.0f, node->GetRetargetSourceSkeleton());
					pending.push_back(std::move(reload));
				}
			}
		}

		for (PendingReload& reload : pending)
		{
			if (!reload.stateDiagnostic.empty())
				VANS_LOG_WARN("[AnimationHotReload] " << reload.node->GetName()
					<< ": " << reload.stateDiagnostic);
			const bool replaced = reload.retargetSource
				? reload.node->ReplaceRetargetSourceController(std::move(reload.controller))
				: scene->ReplaceAnimationRuntimeController(reload.node, std::move(reload.controller));
			if (!replaced)
			{
				error = "Animator hot reload could not replace the runtime controller for '"
					+ reload.node->GetName() + "'";
				return false;
			}
		}
		for (auto& reload : localPending)
			if (!reload.node->ConfigureLocalAnimators(std::move(reload.setups), error))
				return false;
		return true;
	}

	std::vector<RecentProjectEntry> EngineAPIImpl::GetRecentProjects() const
	{
		std::vector<RecentProjectEntry> entries;
		for (const auto& project : Vans::VansProjectManager::Get().GetRecentProjects())
		{
			RecentProjectEntry entry;
			entry.name = project.name;
			entry.path = project.path;
			entry.lastOpened = project.lastOpened;
			entries.push_back(std::move(entry));
		}
		return entries;
	}

	namespace
	{
		ProjectConfigDiagnosticSeverity ToEditorProjectConfigSeverity(
			VansProjectConfigDiagnosticSeverity severity)
		{
			switch (severity)
			{
			case VansProjectConfigDiagnosticSeverity::Warning:
				return ProjectConfigDiagnosticSeverity::Warning;
			case VansProjectConfigDiagnosticSeverity::Error:
				return ProjectConfigDiagnosticSeverity::Error;
			case VansProjectConfigDiagnosticSeverity::Info:
			default:
				return ProjectConfigDiagnosticSeverity::Info;
			}
		}

		std::vector<ProjectConfigDiagnostic> ToEditorProjectConfigDiagnostics(
			const VansProjectConfigDiagnostics& diagnostics)
		{
			std::vector<ProjectConfigDiagnostic> result;
			result.reserve(diagnostics.size());
			for (const VansProjectConfigDiagnostic& diagnostic : diagnostics)
			{
				ProjectConfigDiagnostic converted;
				converted.severity = ToEditorProjectConfigSeverity(diagnostic.severity);
				converted.propertyPointer = diagnostic.propertyPointer;
				converted.message = diagnostic.message;
				result.push_back(std::move(converted));
			}
			return result;
		}

		VansProjectConfigPathField ToProjectConfigPathField(ProjectPathField field)
		{
			switch (field)
			{
			case ProjectPathField::AssetsRoot:
				return VansProjectConfigPathField::AssetsRoot;
			case ProjectPathField::ImportedArtifactRoot:
				return VansProjectConfigPathField::ImportedArtifactRoot;
			case ProjectPathField::RenderSettings:
				return VansProjectConfigPathField::RenderSettings;
			case ProjectPathField::PhysicsSettings:
				return VansProjectConfigPathField::PhysicsSettings;
			case ProjectPathField::CollisionLayerSettings:
				return VansProjectConfigPathField::CollisionLayerSettings;
			case ProjectPathField::DefaultScene:
			default:
				return VansProjectConfigPathField::DefaultScene;
			}
		}

		ProjectConfigEditResult BuildProjectConfigEditResult(bool success, std::string message)
		{
			ProjectConfigEditResult result;
			result.success = success;
			result.message = std::move(message);
			result.diagnostics = ToEditorProjectConfigDiagnostics(
				VansProjectManager::Get().GetProjectConfigDiagnostics());
			return result;
		}
	}

	ProjectOpenResult EngineAPIImpl::OpenProject(const ProjectOpenRequest& request)
	{
		ProjectOpenResult result;
		ReleaseRuntimePreviewResources();
		m_LocalFogFieldPreviewService.Clear();

		auto& projectManager = Vans::VansProjectManager::Get();
		if (request.createNew)
		{
			result.success = projectManager.CreateProject(request.projectPath, request.projectName);
		}
		else
		{
			VansProjectOpenRequest openRequest;
			openRequest.m_ProjectRootPath = request.projectPath;
			openRequest.m_Options.m_UseFingerprintCache = true;
            const auto opened=projectManager.OpenProject(openRequest);
            result.success=opened.m_Opened;
            if(!opened.m_Opened) result.message=opened.m_Message;
		}

		if (!result.success)
		{
            if(result.message.empty()) result.message=request.createNew ? "CreateProject failed" : "OpenProject failed";
			return result;
		}

		const VansEngine::VansPhysicsTiming& physicsTiming =
			projectManager.GetProjectSettings().GetPhysicsTiming();
		if (!VansEngine::VansPhysicsSystem::GetInstance().SetTiming(physicsTiming))
		{
			projectManager.CloseProject();
			result.success = false;
			result.message = "Project physics timing application failed";
			return result;
		}
		VansGraphics::VansTimer::SetPhysicsDeltaTime(
			static_cast<double>(physicsTiming.fixedTimeStep));

		result.projectRootPath = projectManager.GetProjectRootPath();
		result.defaultSceneRelativePath = projectManager.GetConfig().defaultScene;
		if (!result.defaultSceneRelativePath.empty())
			result.defaultScenePath =
				(std::filesystem::path(result.projectRootPath) / result.defaultSceneRelativePath).string();

		auto& uiSystem = VansRuntime::VansUISystem::Get();
		if (uiSystem.IsInitialized())
		{
			std::string themeError;
			if (!uiSystem.ApplyGlobalThemeFromMemory(themeError))
			{
				result.success = false;
				result.message = "Runtime UI global theme application failed: " + themeError;
				return result;
			}
		}

		if (auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device))
		{
			// Applying project render settings may recreate FinalDisplayColor.
			// Invalidate editor-owned descriptors at the mutation boundary so the
			// next viewport frame always registers the replacement image view.
			ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, device);

			const auto applied = ApplyRenderSettings(*device, m_RenderSystem,
				projectManager.GetProjectSettings().GetRenderRuntimeConfig());
			if (!applied.accepted)
			{
				result.success = false;
				result.message = applied.error;
				return result;
			}
			ApplyRuntimeUIOutputExtent(applied.outputExtent.width, applied.outputExtent.height);
		}
		return result;
	}

	void EngineAPIImpl::CloseProject()
	{
		m_ProjectDirectoryCatalog.reset();
		ReleaseRuntimePreviewResources();
		m_LocalFogFieldPreviewService.Clear();

		auto& projectManager = Vans::VansProjectManager::Get();
		if (projectManager.IsProjectLoaded())
		{
			projectManager.CloseProject();
			const VansEngine::VansPhysicsTiming& physicsTiming =
				projectManager.GetProjectSettings().GetPhysicsTiming();
			VansEngine::VansPhysicsSystem::GetInstance().SetTiming(physicsTiming);
			VansGraphics::VansTimer::SetPhysicsDeltaTime(
				static_cast<double>(physicsTiming.fixedTimeStep));
			if (auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device))
			{
				const auto refreshed = ApplyRenderSettings(*device, m_RenderSystem,
					VansGraphics::VansRefreshPipelineCachePath{});
				if (!refreshed.accepted)
					VANS_LOG_ERROR("[EngineAPI] Pipeline-cache path refresh failed: " << refreshed.error);
			}
		}
	}

	ProjectConfigSnapshot EngineAPIImpl::GetProjectConfigSnapshot() const
	{
		ProjectConfigSnapshot snapshot;
		const auto& projectManager = Vans::VansProjectManager::Get();
		snapshot.projectLoaded = projectManager.IsProjectLoaded();
		if (!snapshot.projectLoaded)
			return snapshot;
		snapshot.dirty = projectManager.HasDirtyProjectDocuments();
		snapshot.stateId = projectManager.GetProjectDocumentStateId();
		snapshot.savedStateId = projectManager.GetProjectDocumentSavedStateId();

		const VansProjectConfig& config = projectManager.GetConfig();
		snapshot.projectRootPath = projectManager.GetProjectRootPath();
		snapshot.projectName = config.projectName;
		snapshot.engineVersion = config.engineVersion;
		snapshot.createdAt = config.createdAt;
		snapshot.defaultScene = config.defaultScene;
		snapshot.assetsRoot = config.assetsRoot;
		snapshot.importedArtifactRoot = config.importedArtifactRoot;
		snapshot.renderSettingsPath = config.renderSettings;
		snapshot.physicsSettingsPath = config.physicsSettings;
		snapshot.collisionLayerSettingsPath = config.collisionLayerSettings;

		snapshot.runtimeAssetBindings.reserve(config.runtimeAssetBindings.size());
		for (const auto& item : config.runtimeAssetBindings)
			snapshot.runtimeAssetBindings.push_back({ item.first, item.second });

		snapshot.assetDirectories.reserve(config.assetDirectories.size());
		for (const auto& item : config.assetDirectories)
			snapshot.assetDirectories.push_back({ item.first, item.second });

		snapshot.scriptSearchPaths = config.scriptSearchPaths;
		snapshot.diagnostics = ToEditorProjectConfigDiagnostics(
			projectManager.GetProjectConfigDiagnostics());
		return snapshot;
	}

	ProjectConfigEditResult EngineAPIImpl::SetProjectDefaultScene(const std::string& sceneRelativePath)
	{
		std::string error;
		const bool success =
			Vans::VansProjectManager::Get().SetProjectDefaultScene(sceneRelativePath, error);
		return BuildProjectConfigEditResult(success, success ? "Default scene updated" : error);
	}

	ProjectConfigEditResult EngineAPIImpl::SetProjectPathField(
		ProjectPathField field,
		const std::string& relativePath)
	{
		std::string error;
		const bool success = Vans::VansProjectManager::Get().SetProjectPathField(
			ToProjectConfigPathField(field),
			relativePath,
			error);
		return BuildProjectConfigEditResult(success, success ? "Project path updated" : error);
	}

	ProjectConfigEditResult EngineAPIImpl::SetProjectScriptSearchPaths(
		const std::vector<std::string>& paths)
	{
		std::string error;
		const bool success =
			Vans::VansProjectManager::Get().SetProjectScriptSearchPaths(paths, error);
		return BuildProjectConfigEditResult(success, success ? "Script search paths updated" : error);
	}

	ProjectConfigEditResult EngineAPIImpl::SetProjectAssetDirectory(
		const std::string& key,
		const std::string& relativePath)
	{
		std::string error;
		const bool success = Vans::VansProjectManager::Get().SetProjectAssetDirectory(
			key,
			relativePath,
			error);
		return BuildProjectConfigEditResult(success, success ? "Asset directory updated" : error);
	}

	ProjectConfigEditResult EngineAPIImpl::SaveProjectDocuments()
	{
		std::string error;
		const bool success = Vans::VansProjectManager::Get().SaveProjectDocuments(error);
		return BuildProjectConfigEditResult(success, success ? "Project documents saved" : error);
	}

	VansEngine::VansPhysicsTiming EngineAPIImpl::GetProjectPhysicsTiming() const
	{
		auto& projectManager = Vans::VansProjectManager::Get();
		if (!projectManager.IsProjectLoaded())
			return {};
		return projectManager.GetProjectSettings().GetPhysicsTiming();
	}

	ProjectConfigEditResult EngineAPIImpl::SetProjectPhysicsTiming(
		const VansEngine::VansPhysicsTiming& timing)
	{
		auto& projectManager = Vans::VansProjectManager::Get();
		if (!projectManager.IsProjectLoaded())
			return BuildProjectConfigEditResult(false, "No project loaded");

		const VansEngine::VansPhysicsTiming runtimeTiming = timing;
		std::string error;
		if (!projectManager.SetProjectPhysicsTiming(runtimeTiming, error))
			return BuildProjectConfigEditResult(false, error);
		if (!VansEngine::VansPhysicsSystem::GetInstance().SetTiming(runtimeTiming))
			return BuildProjectConfigEditResult(false, "Runtime physics timing rejected the project settings");
		VansGraphics::VansTimer::SetPhysicsDeltaTime(
			static_cast<double>(runtimeTiming.fixedTimeStep));
		return BuildProjectConfigEditResult(true, "Project physics timing applied in memory");
	}

	bool EngineAPIImpl::SetCurrentProjectScenePath(const std::string& scenePath)
	{
		auto& projectManager = Vans::VansProjectManager::Get();
		if (!projectManager.IsProjectLoaded())
			return false;

		const std::string relativePath = projectManager.MakeRelativePath(scenePath);
		if (relativePath.empty())
			return false;

		projectManager.GetSceneManager().SetCurrentScene(relativePath);
		return true;
	}

	RenderTexturePreview EngineAPIImpl::GetViewportPreview(ViewportId) const
	{
		RenderTexturePreview preview;
		preview.id = 0;
		preview.name = "Scene Viewport";

		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
			return preview;

		VansGraphics::VansVKImage& image = device->GetFinalDisplayImage();
		const VkImageView imageView = image.GetImageView();
		const VkSampler sampler = image.GetSampler();
		if (imageView == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
			return preview;

		auto& cache = m_EditorPreviewRegistry->viewportCache;

		if (!cache.texture || cache.image != image.GetImage() ||
			cache.imageView != imageView || cache.sampler != sampler)
		{
			m_EditorPreviewRegistry->RetireTexture(cache.registration, device);
			cache.image = image.GetImage();
			cache.imageView = imageView;
			cache.sampler = sampler;
			cache.registration = m_EditorPreviewRegistry->RegisterTextureFromMain(
				"viewport:final-display",
				image,
				sampler,
				imageView,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				cache.texture);
		}

		VkExtent3D extent = image.GetImageDimension();
		preview.texture = cache.texture;
		preview.width = extent.width;
		preview.height = extent.height;
		return preview;
	}

	UpscalerSettingsSnapshot EngineAPIImpl::GetUpscalerSettings() const
	{
		UpscalerSettingsSnapshot settings;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
			return settings;

		const VansGraphics::VansUpscalerRuntimeDiagnostics diagnostics =
			device->GetUpscalerDiagnostics();
		settings.desiredBackend = ToEditorBackend(diagnostics.desired.backend);
		settings.desiredQuality = ToEditorQuality(diagnostics.desired.quality);
		settings.effectiveBackend = ToEditorBackend(diagnostics.effective.backend);
		settings.effectiveQuality = ToEditorQuality(diagnostics.effective.quality);
		settings.fsrSharpness = diagnostics.desired.fsrSharpness;
		settings.fsrDebugView = diagnostics.desired.fsrDebugView;
		settings.fallbackReason = VansGraphics::ToString(diagnostics.fallbackReason);
		settings.fallbackMessage = diagnostics.fallbackMessage;
		settings.mipBias = diagnostics.mipBias;
		settings.renderWidth = diagnostics.renderExtent.width;
		settings.renderHeight = diagnostics.renderExtent.height;
		settings.outputWidth = diagnostics.outputExtent.width;
		settings.outputHeight = diagnostics.outputExtent.height;
		settings.contextReady = diagnostics.contextReady;
		settings.lastDispatchSucceeded = diagnostics.lastDispatchSucceeded;
		settings.lastDispatchReset = diagnostics.lastDispatchReset;
		settings.pendingResetReasons =
			static_cast<std::uint32_t>(diagnostics.pendingResetReasons);
		settings.lastConsumedResetReasons =
			static_cast<std::uint32_t>(diagnostics.lastConsumedResetReasons);
		settings.backendCreateCode = diagnostics.backendCreateCode;
		settings.backendQueryCode = diagnostics.backendQueryCode;
		settings.backendDispatchCode = diagnostics.backendDispatchCode;
		settings.backendAuxiliaryCode = diagnostics.backendAuxiliaryCode;
		settings.successfulDispatchCount = diagnostics.successfulDispatchCount;
		settings.failedDispatchCount = diagnostics.failedDispatchCount;
		settings.auxiliaryDispatchCount = diagnostics.auxiliaryDispatchCount;
		settings.gpuMemoryUsageBytes = diagnostics.gpuMemoryUsageBytes;
		settings.gpuMemoryAliasableBytes = diagnostics.gpuMemoryAliasableBytes;
		settings.jitterPhaseCount = diagnostics.jitterPhaseCount;
		settings.lastError = diagnostics.lastError;
		return settings;
	}

	std::vector<UpscalerCapabilitiesSnapshot> EngineAPIImpl::GetUpscalerCapabilities() const
	{
		std::vector<UpscalerCapabilitiesSnapshot> capabilities;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
			return capabilities;

		capabilities.reserve(3);
		capabilities.push_back(ToEditorCapabilities(
			device->GetUpscalerCapabilities(VansGraphics::VansUpscalerBackend::Off)));
		capabilities.push_back(ToEditorCapabilities(
			device->GetUpscalerCapabilities(VansGraphics::VansUpscalerBackend::FSR)));
		capabilities.push_back(ToEditorCapabilities(
			device->GetUpscalerCapabilities(VansGraphics::VansUpscalerBackend::DLSS)));
		return capabilities;
	}

	ApplyUpscalerSettingsResult EngineAPIImpl::ApplyUpscalerSettings(
		const UpscalerSettingsSnapshot& settings)
	{
		ApplyUpscalerSettingsResult result;
		VansGraphics::VansUpscalerConfig config;
		if (settings.desiredBackend > UpscalerBackend::DLSS ||
			settings.desiredQuality > UpscaleQualityMode::UltraPerformance)
		{
			result.message = "Unknown upscaler backend or quality";
			return result;
		}
		config.backend = static_cast<Backend>(settings.desiredBackend);
		config.quality = static_cast<Quality>(settings.desiredQuality);
		Vans::VansProjectRenderOutputSettings outputSettings{settings.outputWidth, settings.outputHeight};
		if (!VansGraphics::VansUpscaleResolutionPolicy::ValidateOutputExtent(
			{outputSettings.width, outputSettings.height}, false, 0u, result.message))
			return result;
		config.fsrSharpness = settings.fsrSharpness;
		config.fsrDebugView = settings.fsrDebugView;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
		{
			result.message = "Render device is unavailable";
			return result;
		}
		auto& projectManager = Vans::VansProjectManager::Get();
		if (projectManager.IsProjectLoaded())
		{
			std::string validationError;
			if (!projectManager.ValidateProjectRenderSettings(
				config, outputSettings, validationError))
			{
				result.message = validationError;
				return result;
			}
		}

		ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, device);
		const auto applied = ApplyRenderSettings(*device, m_RenderSystem,
			VansGraphics::VansUpscalerSettingsChange{config, outputSettings});
		if (!applied.accepted)
		{
			result.message = applied.error;
			return result;
		}
		if (projectManager.IsProjectLoaded())
		{
			std::string projectSettingsError;
			if (!projectManager.SetProjectRenderSettings(
				config, outputSettings, projectSettingsError))
			{
				result.message = projectSettingsError;
				return result;
			}
		}
		ApplyRuntimeUIOutputExtent(applied.outputExtent.width, applied.outputExtent.height);
		result.accepted = true;
		if (applied.fallbackReason != VansGraphics::VansUpscalerFallbackReason::None)
		{
			result.message = applied.fallbackMessage;
			result.message += " (active backend: ";
			result.message += VansGraphics::ToString(applied.effective.backend);
			result.message += ")";
		}
		else
			result.message = "Upscaler settings applied in memory";
		return result;
	}

    VansGraphics::VansSparseVolumeQuality EngineAPIImpl::GetVolumeQuality() const
    {
        const auto& projects = Vans::VansProjectManager::Get();
        return projects.IsProjectLoaded() ? projects.GetProjectSettings().GetVolumeQuality() :
            VansGraphics::VansSparseVolumeQuality{};
    }

    bool EngineAPIImpl::ApplyVolumeQuality(const VansGraphics::VansSparseVolumeQuality& quality, std::string& message)
    {
        VANS_ASSERT_MAIN_THREAD();
        auto& projects = Vans::VansProjectManager::Get();
        if (!projects.IsProjectLoaded()) { message = "No project is loaded"; return false; }
        if (!quality.Valid()) { message = "Invalid SVT settings"; return false; }
        if (auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device))
        {
            const auto applied = VansGraphics::ApplyRenderSettings(*device, m_RenderSystem, quality);
            if (!applied.accepted) { message = applied.error; return false; }
        }
        if (!projects.SetProjectVolumeQuality(quality)) { message = "Project settings unavailable"; return false; }
        message = u8"已应用。保存项目后生效于下次启动。";
        return true;
    }

	TransparencySettingsSnapshot EngineAPIImpl::GetTransparencySettings() const
	{
		TransparencySettingsSnapshot snapshot;
		const auto& projects = Vans::VansProjectManager::Get();
		if (!projects.IsProjectLoaded()) return snapshot;
		const auto& settings = projects.GetProjectSettings().GetTransparencySettings();
		snapshot.available = true;
		snapshot.enabled = settings.enabled;
		snapshot.captureBudgetMiB = settings.captureBudgetMiB;
		return snapshot;
	}

	ApplyTransparencySettingsResult EngineAPIImpl::ApplyTransparencySettings(const TransparencySettingsSnapshot& settings)
	{
		ApplyTransparencySettingsResult result;
		auto& projects = Vans::VansProjectManager::Get();
		if (!projects.IsProjectLoaded()) { result.message = "No project is loaded"; return result; }
		const Vans::VansProjectTransparencySettings requested{settings.enabled, settings.captureBudgetMiB};
		auto candidate = projects.GetProjectSettings();
		if (!candidate.SetTransparencySettings(requested, result.message)) return result;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (device)
		{
			const auto applied = ApplyRenderSettings(*device, m_RenderSystem, requested);
			if (!applied.accepted)
			{
				result.message = applied.error;
				return result;
			}
		}
		if (!projects.SetProjectTransparencySettings(requested, result.message)) return result;
		result.accepted = true;
		result.message = "Transparency settings applied in memory. Save project documents to persist.";
		return result;
	}

	CommandRecordingSettingsSnapshot EngineAPIImpl::GetCommandRecordingSettings() const
	{
		CommandRecordingSettingsSnapshot settings;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
			return settings;

		settings.parallelEnabled = device->IsParallelCommandRecordingEnabled();
		settings.framesInFlight = device->GetConfiguredFramesInFlight();
		settings.effectiveFramesInFlight = device->GetEffectiveFramesInFlight();
		settings.observedSubmittedFramePeak = device->GetObservedSubmittedFramePeak();
		settings.asyncComputeRequested = device->IsAsyncComputeRequested();
		settings.asyncComputeEnabled = device->IsAsyncComputeEnabled();
		settings.hasDedicatedAsyncComputeQueue =
			device->GetQueueCapabilities().hasDedicatedAsyncComputeQueue;
		return settings;
	}

	ApplyCommandRecordingSettingsResult EngineAPIImpl::SetCommandRecordingSettings(
		const CommandRecordingSettingsSnapshot& settings)
	{
		ApplyCommandRecordingSettingsResult result;
		if (!VansGraphics::VansCommandRecordingConfig::ValidFramesInFlight(settings.framesInFlight))
		{
			result.message = "Invalid frames-in-flight setting";
			return result;
		}
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (device)
		{
			const auto applied = ApplyRenderSettings(*device, m_RenderSystem,
				VansGraphics::VansCommandRecordingConfig{
					settings.parallelEnabled, settings.framesInFlight, settings.asyncComputeRequested});
			if (!applied.accepted)
			{
				result.message = applied.error;
				VANS_LOG_ERROR("[EngineAPI] " << result.message);
				return result;
			}
		}

		auto& projectManager = Vans::VansProjectManager::Get();
		if (projectManager.IsProjectLoaded())
		{
			if (!projectManager.SetProjectCommandRecordingSettings(
				settings.parallelEnabled,
				settings.framesInFlight,
				settings.asyncComputeRequested))
			{
				result.message = "Project command-recording settings rejected";
				VANS_LOG_ERROR("[EngineAPI] " << result.message);
				return result;
			}
		}
		result.accepted = true;
		result.message = "Command-recording settings applied in memory";
		return result;
	}

	void EngineAPIImpl::EnsureRenderTexturePreviewSession() const
	{
		if (m_RenderTexturePreviewSession || !m_Device || !m_RenderSystem || !m_GUIBackEnd) return;
		const std::filesystem::path engineRoot=VansProjectManager::Get().GetPathResolver().GetEngineRoot();
		if (engineRoot.empty()) return;
		m_RenderTexturePreviewSession=std::make_unique<VansRenderTexturePreviewSession>(
			*static_cast<VansGraphics::VansVKDevice*>(m_Device),*m_RenderSystem,m_EditorPreviewRegistry,
			engineRoot/"EngineAssets"/"Editor"/"Shaders"/"RenderTexturePreview",VansDerivedArtifactLayout::EngineShaderCache(engineRoot).path);
	}
	std::vector<RenderTextureSourceInfo> EngineAPIImpl::QueryAvailableRenderTextures(RenderTextureSearch search) const
	{
		EnsureRenderTexturePreviewSession();
		return m_RenderTexturePreviewSession ? m_RenderTexturePreviewSession->Sources(search) : std::vector<RenderTextureSourceInfo>{};
	}
	RenderTexturePreviewRegistrationResult EngineAPIImpl::RegisterRenderTexturePreview(const std::string& key,const RenderTexturePreviewViewSpec& view)
	{
		EnsureRenderTexturePreviewSession();
		return m_RenderTexturePreviewSession ? m_RenderTexturePreviewSession->Register(key,view) : RenderTexturePreviewRegistrationResult{false,0,"Editor preview backend unavailable"};
	}
	void EngineAPIImpl::UnregisterRenderTexturePreview(std::uint64_t registration)
	{ if (m_RenderTexturePreviewSession) m_RenderTexturePreviewSession->Unregister(registration); }
	std::vector<RenderTexturePreview> EngineAPIImpl::QueryRegisteredRenderTexturePreviews() const
	{ return m_RenderTexturePreviewSession ? m_RenderTexturePreviewSession->Previews() : std::vector<RenderTexturePreview>{}; }
    std::vector<RenderTexturePreview> EngineAPIImpl::QueryRenderTextureDiagnostics(RenderTextureDiagnosticGroup group,
        std::string_view resourceKey, std::uint32_t layer, std::uint32_t mip) const
    {
        EnsureRenderTexturePreviewSession();
        return m_RenderTexturePreviewSession
            ? m_RenderTexturePreviewSession->DiagnosticPreviews(group, resourceKey, layer, mip)
            : std::vector<RenderTexturePreview>{};
    }
    void EngineAPIImpl::FinishRenderTextureDiagnostics()
    {
        if (m_RenderTexturePreviewSession)
            m_RenderTexturePreviewSession->FinishDiagnostics();
    }

	std::uint32_t EngineAPIImpl::GetAmbientSkyCacheDebugMode() const
	{
		const auto* device = static_cast<const VansGraphics::VansVKDevice*>(m_Device);
		return device ? device->GetAmbientSkyCacheDebugMode() : 0u;
	}

	void EngineAPIImpl::SetAmbientSkyCacheDebugMode(std::uint32_t mode)
	{
		if (auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device))
			device->SetAmbientSkyCacheDebugMode(mode);
	}

	void EngineAPIImpl::RequestPunctualShadowDebugPreview()
	{
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (device != nullptr)
			device->RequestPunctualShadowDebugPreview();
	}

	PunctualShadowDebugSnapshot EngineAPIImpl::GetPunctualShadowDebugSnapshot() const
	{
		PunctualShadowDebugSnapshot snapshot;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!device || !scene)
			return snapshot;

        const auto publication=device->RequestPunctualShadowDebugSnapshot();
        if(!publication)return snapshot;
        const auto& runtime=*publication;
		snapshot.available = true;
		snapshot.frameIndex = runtime.frameIndex;
		snapshot.atlasSize = runtime.atlasSize;
		snapshot.atlasCount = runtime.atlasCount;
		snapshot.basePageSize = runtime.basePageSize;
		snapshot.gutter = runtime.gutter;
		snapshot.totalPages = runtime.totalPages;
		snapshot.usedPages = runtime.statistics.usedAtlasPages;
		snapshot.residentLights = runtime.statistics.residentLights;
		snapshot.residentViews = runtime.statistics.residentViews;
		snapshot.renderedViewsThisFrame = runtime.statistics.renderedViews;
		snapshot.fallbackLights = runtime.statistics.fallbackLights;
		snapshot.allocationFailures = runtime.statistics.allocationFailures;
		snapshot.dirtyTexelsThisFrame = runtime.statistics.dirtyTexels;

		const auto& screenSettings = scene->GetScreenSpacePunctualShadowSettings();
		snapshot.screenSpaceSettings.maxTraceDistance = screenSettings.maxTraceDistance;
		snapshot.screenSpaceSettings.thickness = screenSettings.thickness;
		snapshot.screenSpaceSettings.normalBias = screenSettings.normalBias;
		snapshot.screenSpaceSettings.maxSteps = screenSettings.maxSteps;
		snapshot.screenSpaceSettings.strength = screenSettings.strength;

		auto runtimeStateName = [](VansGraphics::VansShadowRuntimeState state) -> const char*
		{
			switch (state)
			{
			case VansGraphics::VansShadowRuntimeState::Disabled: return "Disabled";
			case VansGraphics::VansShadowRuntimeState::Candidate: return "Candidate";
			case VansGraphics::VansShadowRuntimeState::PendingAllocation: return "PendingAllocation";
			case VansGraphics::VansShadowRuntimeState::PendingRender: return "PendingRender";
			case VansGraphics::VansShadowRuntimeState::ResidentDirty: return "ResidentDirty";
			case VansGraphics::VansShadowRuntimeState::ResidentClean: return "ResidentClean";
			case VansGraphics::VansShadowRuntimeState::FallbackScreenSpace: return "FallbackScreenSpace";
			case VansGraphics::VansShadowRuntimeState::FallbackNone: return "FallbackNone";
			case VansGraphics::VansShadowRuntimeState::Evicting: return "Evicting";
			default: return "Unknown";
			}
		};

		auto policyName = [](VansGraphics::VansShadowPolicy policy) -> const char*
		{
			switch (policy)
			{
			case VansGraphics::VansShadowPolicy::Disabled: return "Disabled";
			case VansGraphics::VansShadowPolicy::Auto: return "Auto";
			case VansGraphics::VansShadowPolicy::Hero: return "Hero";
			case VansGraphics::VansShadowPolicy::DistanceDynamic: return "DistanceDynamic";
			default: return "Unknown";
			}
		};

		snapshot.lights.reserve(runtime.lights.size());
		for (const VansGraphics::VansPunctualShadowRuntimeDebug& source : runtime.lights)
		{
			PunctualShadowLightDebugSnapshot destination;
			destination.stableLightId = source.stableLightId;
			destination.gpuLightIndex = source.gpuLightIndex;
			destination.lightKind = source.lightType == VansGraphics::VansPunctualShadowLightType::Point
				? PunctualShadowLightKind::Point
				: (source.lightType == VansGraphics::VansPunctualShadowLightType::Spot
					? PunctualShadowLightKind::Spot
					: PunctualShadowLightKind::Rect);
			destination.runtimeState = runtimeStateName(source.runtimeState);
			destination.policy = policyName(source.policy);
			destination.priority = source.priority;
			destination.activeResolution = source.activeResolution;
			destination.targetResolution = source.targetResolution;
			destination.dirtyFaceMask = source.dirtyFaceMask;
			destination.validFaceMask = source.validFaceMask;
			destination.importance = source.importance;
			destination.coverage = source.coverage;
			destination.cameraDistance = source.cameraDistance;
			destination.distancePriority = source.distancePriority;
			destination.atlasWeight = source.atlasWeight;
			destination.residencyFrames = source.residencyFrames;
			destination.staleFrames = source.staleFrames;
			destination.lastRenderedFrame = source.lastRenderedFrame;
			destination.affectsFog = source.affectsVolumetricFog;
			destination.affectsGI = source.affectsGI;

			const bool hasValidAtlas = source.activeResolution != 0 &&
				source.validFaceMask != 0 && source.atlasWeight > 0.0f;
			if (!source.castShadows || source.policy == VansGraphics::VansShadowPolicy::Disabled)
				destination.displayMode = PunctualShadowDisplayMode::Disabled;
			else if (hasValidAtlas && source.atlasWeight < 0.999f)
				destination.displayMode = PunctualShadowDisplayMode::AtlasTransition;
			else if (hasValidAtlas && source.policy == VansGraphics::VansShadowPolicy::Hero)
				destination.displayMode = PunctualShadowDisplayMode::HeroAtlas;
			else if (hasValidAtlas)
				destination.displayMode = PunctualShadowDisplayMode::CachedAtlas;
			else if (source.runtimeState == VansGraphics::VansShadowRuntimeState::FallbackScreenSpace ||
				source.fallback == VansGraphics::VansShadowFallback::ScreenSpace)
				destination.displayMode = PunctualShadowDisplayMode::ScreenSpaceFallback;
			else
				destination.displayMode = PunctualShadowDisplayMode::Unshadowed;

			for (uint32_t face = 0; face < source.activeBlocks.size(); ++face)
			{
				const VansGraphics::VansShadowAtlasBlock& block = source.activeBlocks[face];
				if (!block.IsValid())
					continue;
				PunctualShadowAtlasViewSnapshot view;
				view.faceIndex = face;
				view.atlasIndex = block.atlasIndex;
				view.x = block.x;
				view.y = block.y;
				view.resolution = block.resolution;
				view.gutter = block.gutter;
				view.generation = block.generation;
				destination.atlasViews.push_back(view);
			}
			snapshot.lights.push_back(std::move(destination));
		}

		if (auto* image = device->GetPunctualShadowDebugImage())
		{
			snapshot.atlasPreview = BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				190,
				"Punctual Shadow Atlas",
				*image,
				VK_IMAGE_LAYOUT_GENERAL);
		}

		if (auto* image = device->GetScreenSpaceShadowResult())
		{
			snapshot.screenSpacePreview = BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				191,
				"Screen-space Shadow Result",
				*image,
				VK_IMAGE_LAYOUT_GENERAL);
		}
		return snapshot;
	}

	void EngineAPIImpl::ApplyPunctualScreenSpaceShadowSettings(
		const PunctualScreenSpaceShadowSettingsSnapshot& settings)
	{
		if (m_RenderSystem && !m_RenderSystem->WaitForIdle())
			return;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return;

		VansGraphics::VansScreenSpacePunctualShadowSettings runtime;
		runtime.maxTraceDistance = settings.maxTraceDistance;
		runtime.thickness = settings.thickness;
		runtime.normalBias = settings.normalBias;
		runtime.maxSteps = settings.maxSteps;
		runtime.strength = settings.strength;
		scene->ApplyScreenSpacePunctualShadowSettingsAtIdle(runtime,
			static_cast<VansGraphics::VansVKDevice*>(m_Device));
	}

	std::vector<ShaderProgramSourceSnapshot> EngineAPIImpl::QueryShaderProgramSources() const
	{
		std::vector<ShaderProgramSourceSnapshot> snapshots;
		VansGraphics::VansShaderManager::Get().ForEachShader(
			[&snapshots](const VansGraphics::VansShaderRecord& record)
			{
				if (!record.shader)
					return;

				ShaderProgramSourceSnapshot snapshot;
				snapshot.programId = record.entry.name;
				snapshot.sourceFolder = record.shader->GetShaderFolder();
				snapshot.artifactRoot = record.shader->GetArtifactRoot().string();
				snapshot.rayTracing = record.entry.kind == VansGraphics::VansManagedShaderKind::RayTracing;
				for (const auto& [stage, moduleData] : record.shader->m_ShaderModuleDataMap)
				{
					(void)stage;
					if (moduleData.m_ShaderTextResourceFileName.empty() || moduleData.m_ShaderType.empty())
						continue;

					ShaderStageSourceSnapshot stageSnapshot;
					stageSnapshot.stage = moduleData.m_ShaderType;
					stageSnapshot.sourcePath = moduleData.m_ShaderTextResourceFileName;
					snapshot.stages.emplace_back(std::move(stageSnapshot));
				}

				if (!snapshot.programId.empty() && !snapshot.stages.empty())
					snapshots.emplace_back(std::move(snapshot));
			});

		std::sort(snapshots.begin(), snapshots.end(), [](const auto& lhs, const auto& rhs)
		{
			return lhs.programId < rhs.programId;
		});
		return snapshots;
	}

	std::uint64_t EngineAPIImpl::GetShaderProgramSourceRevision() const
	{
		return VansGraphics::VansShaderManager::Get().GetSourceRegistryRevision();
	}

	ShaderCandidateApplyResult EngineAPIImpl::ApplyShaderCandidateAtRenderSafePoint(
		const ShaderCandidatePackage& package)
	{
		ShaderCandidateApplyResult result;
		result.programId = package.programId;
		result.sourceRevision = package.sourceRevision;
		if (!m_RenderSystem)
		{
			result.error = "render system is unavailable";
			return result;
		}

		std::vector<VansCompiledShaderStage> stages;
		stages.reserve(package.stages.size());
		for (const auto& stage : package.stages)
			stages.push_back({ stage.stage, stage.entryPoint, stage.spirv });
		result.applied = VansGraphics::VansVKDevice::SubmitShaderCandidate(
			*m_RenderSystem, package.programId, std::move(stages), result.error);
		return result;
	}

	RenderBackendDiagnostics EngineAPIImpl::GetRenderBackendDiagnostics(bool includeRenderGraphSummary) const
	{
		RenderBackendDiagnostics diagnostics{};

		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
			return diagnostics;

		const VansGraphics::VansFrameContext& frameContext = device->GetCurrentFrameContext();
		diagnostics.frameSubmitSucceeded = frameContext.frameSubmitSucceeded;
		diagnostics.shadowMapsSubmitted =
			frameContext.frameSubmitSucceeded && frameContext.shadowMapsRecorded;
		diagnostics.gbufferSubmitted =
			frameContext.frameSubmitSucceeded && frameContext.gbufferRecorded;
		diagnostics.vegetationSubmitted =
			frameContext.frameSubmitSucceeded && frameContext.vegetationRecorded;
		diagnostics.frameNumber = frameContext.frameNumber;
		diagnostics.swapchainImageIndex = frameContext.swapchainImageIndex;
		diagnostics.deferredDeleteLastFlushCount = frameContext.lastDeferredDeleteFlushCount;
		diagnostics.deferredDeletePendingCount = frameContext.pendingDeferredDeleteCount;

		const VansGraphics::VansDescriptorPoolDiagnostics descriptorDiagnostics =
			VansGraphics::VansVKDescriptorManager::GetInstance()->GetDiagnostics();
		diagnostics.descriptorStandardPoolCount = descriptorDiagnostics.standardPoolCount;
		diagnostics.descriptorUpdateAfterBindPoolCount = descriptorDiagnostics.updateAfterBindPoolCount;
		diagnostics.descriptorTrackedSetCount = descriptorDiagnostics.trackedDescriptorSetCount;
		diagnostics.descriptorUpdateAfterBindLayoutCount = descriptorDiagnostics.updateAfterBindLayoutCount;
		diagnostics.descriptorGlobalPersistentSetCount = descriptorDiagnostics.globalPersistentSetCount;
		diagnostics.descriptorScenePersistentSetCount = descriptorDiagnostics.scenePersistentSetCount;
		diagnostics.descriptorFrameTransientSetCount = descriptorDiagnostics.frameTransientSetCount;
		diagnostics.descriptorPassPersistentSetCount = descriptorDiagnostics.passPersistentSetCount;
		diagnostics.descriptorUploadScratchSetCount = descriptorDiagnostics.uploadScratchSetCount;
		diagnostics.descriptorRayTracingPersistentSetCount = descriptorDiagnostics.rayTracingPersistentSetCount;
		diagnostics.renderNodeDescriptorValidationFailureCount =
			VansGraphics::VansRenderNode::GetDescriptorValidationFailureCount();
		diagnostics.textureUploadFailureCount =
			VansGraphics::VansTexture::GetUploadFailureCount();

		const VansGraphics::VansRenderGraphDiagnosticsSnapshot& graphDiagnostics =
			device->GetCurrentRenderGraphDiagnostics();
		diagnostics.available = graphDiagnostics.available;
		diagnostics.compiledGraphValid = graphDiagnostics.compiledGraphValid;
		diagnostics.featureAuditPassed = graphDiagnostics.featureAuditPassed;
		diagnostics.framePlanPassCount = graphDiagnostics.framePlanPassCount;
		diagnostics.compiledResourceCount = graphDiagnostics.compiledResourceCount;
		diagnostics.barrierDependencyCount = graphDiagnostics.barrierDependencyCount;
		diagnostics.renderGraphTopologyRevision = graphDiagnostics.topologyRevision;
		diagnostics.renderGraphTopologyHash = graphDiagnostics.topologyHash;
		diagnostics.renderGraphCompiledFrameNumber = graphDiagnostics.compiledFrameNumber;
		if (includeRenderGraphSummary && diagnostics.available)
		{
			diagnostics.renderGraphSummary = device->GetCurrentRenderGraphDebugSummary();
		}
		return diagnostics;
	}

	PipelineRegistryStatsSnapshot EngineAPIImpl::GetPipelineRegistryStats() const
	{
		const VansGraphics::VansPipelineRegistryStats runtimeStats =
			VansGraphics::VansPipelineRegistry::Get().GetStats();

		auto convertMap = [](const VansGraphics::VansPipelineRegistryMapStats& stats)
		{
			PipelineRegistryMapStatsSnapshot snapshot{};
			snapshot.bucketCount = static_cast<std::uint64_t>(stats.bucketCount);
			snapshot.activeCount = static_cast<std::uint64_t>(stats.activeCount);
			snapshot.expiredCount = static_cast<std::uint64_t>(stats.expiredCount);
			return snapshot;
		};

		PipelineRegistryStatsSnapshot snapshot{};
		snapshot.graphics = convertMap(runtimeStats.graphics);
		snapshot.compute = convertMap(runtimeStats.compute);
		snapshot.rayTracing = convertMap(runtimeStats.rayTracing);
		snapshot.totalActiveCount = static_cast<std::uint64_t>(runtimeStats.GetTotalActiveCount());
		snapshot.totalExpiredCount = static_cast<std::uint64_t>(runtimeStats.GetTotalExpiredCount());
		return snapshot;
	}

	RenderDocStatusSnapshot EngineAPIImpl::GetRenderDocStatus() const
	{
		const VansGraphics::VansRenderDocStatus runtimeStatus =
			VansGraphics::VansRenderDocCapture::Get().QueryStatus();

		RenderDocStatusSnapshot snapshot{};
		snapshot.available = runtimeStatus.available;
		snapshot.targetControlConnected = runtimeStatus.targetControlConnected;
		snapshot.frameCapturing = runtimeStatus.frameCapturing;
		snapshot.apiValidationEnabled = runtimeStatus.apiValidationEnabled;
		snapshot.referenceAllResources = runtimeStatus.referenceAllResources;
		snapshot.apiMajor = runtimeStatus.apiMajor;
		snapshot.apiMinor = runtimeStatus.apiMinor;
		snapshot.apiPatch = runtimeStatus.apiPatch;
		snapshot.captureCount = runtimeStatus.captureCount;
		snapshot.capturePathTemplate = runtimeStatus.capturePathTemplate;
		snapshot.lastCapturePath = runtimeStatus.lastCapturePath;
		snapshot.message = runtimeStatus.message;
		return snapshot;
	}

	void EngineAPIImpl::SetRenderDocAPIValidationEnabled(bool enabled)
	{
		VansGraphics::VansRenderDocCapture::Get().SetAPIValidationEnabled(enabled);
	}

	void EngineAPIImpl::SetRenderDocReferenceAllResources(bool enabled)
	{
		VansGraphics::VansRenderDocCapture::Get().SetReferenceAllResources(enabled);
	}

	void EngineAPIImpl::CaptureNextRenderDocFrame()
	{
		VansGraphics::VansRenderDocCapture::Get().CaptureNextFrame();
	}

	void EngineAPIImpl::OpenRenderDocUI()
	{
		VansGraphics::VansRenderDocCapture::Get().OpenReplayUI();
	}

	UIDocumentOpenResult EngineAPIImpl::OpenUIDocument(const std::string& path)
	{
		UIDocumentOpenResult result{};
		result.sourcePath = path;
		if (path.empty())
		{
			result.error = "UI document path is empty.";
			return result;
		}
		if (!VansRuntime::VansUISystem::Get().IsInitialized())
		{
			result.error = "Runtime UI system is not initialized.";
			return result;
		}

		const std::optional<Vans::VansAssetRecord> assetRecord =
			Vans::VansProjectManager::Get().FindAssetRecordByPath(ResolveEditorUIAssetPath(path));
		if (!assetRecord)
		{
			result.error = "UI document is not indexed as an asset: " + path;
			return result;
		}
		const std::string assetGuid = assetRecord->guid.ToString();
		auto& ui = VansRuntime::VansUISystem::Get();
		LoadedUIDocument loaded;
		auto& snapshot = loaded.metadata;
		if (assetRecord->type == Vans::VansAssetType::UIScreen)
		{
			const auto screen = ui.LoadScreenPreview(assetGuid);
			if (screen)
			{
				loaded.document = screen->GetDocument();
				const auto& config = screen->GetConfig();
				snapshot.assetKind = "Screen";
				snapshot.name = config.name;
				snapshot.xamlAssetGuid = config.xamlAssetGuid;
				snapshot.layer = UIScreenLayerToString(config.layer);
				snapshot.zOrder = config.zOrder;
				snapshot.themeAssetGuids = config.themeAssetGuids;
				snapshot.tokenAssetGuids = config.tokenAssetGuids;
				snapshot.localizationAssetGuids = config.localizationAssetGuids;
				snapshot.dependencies = config.dependencies;
				snapshot.performanceBudget = {
					config.performanceBudget.maxDrawCalls,
					config.performanceBudget.maxTextureMemoryMB,
					config.performanceBudget.maxLayoutMs,
					config.performanceBudget.maxBindingUpdatesPerFrame,
					config.performanceBudget.maxAnimations
				};
				for (const auto& event : config.events)
					snapshot.events.push_back({event.source, event.eventName, event.action});
			}
			else
			{
				VansRuntime::VansUIScreenConfig config;
				std::vector<std::string> diagnostics;
				if (!ReadEditorUIScreenConfig(path, config, diagnostics) && !diagnostics.empty())
					result.error = diagnostics.front();
			}
		}
		else if (assetRecord->type == Vans::VansAssetType::UIComponent)
		{
			const auto component = VansRuntime::VansUIComponentRegistry::Get().LoadComponentPreview(
				assetGuid, result.error);
			if (component)
			{
				loaded.document = component->GetDocument();
				const auto& config = component->GetConfig();
				snapshot.assetKind = "Component";
				snapshot.name = config.name;
				snapshot.xamlAssetGuid = config.xamlAssetGuid;
				snapshot.defaultState = component->GetState();
				for (const auto& property : config.publicProperties)
					snapshot.componentProperties.push_back({property.name, property.type, property.binding});
				for (const auto& event : config.events)
					snapshot.events.push_back({event.source, event.name, event.action});
			}
		}
		else if (assetRecord->type == Vans::VansAssetType::UIXaml)
		{
			loaded.document = ui.LoadDocument(assetGuid, VansRuntime::VansUIDocumentUsage::Offscreen);
			snapshot.assetKind = "XAML";
			snapshot.name = std::filesystem::u8path(path).filename().u8string();
			snapshot.xamlAssetGuid = assetGuid;
		}
		else
		{
			result.error = "Select a UI screen, component or XAML asset: " + path;
			return result;
		}

		if (!loaded.document)
		{
			if (result.error.empty() && assetRecord->type != Vans::VansAssetType::UIComponent)
				result.error = ui.LastDocumentError();
			if (result.error.empty())
				result.error = "Failed to load UI document: " + path;
			return result;
		}

		loaded.document->Show();
		result.documentId = m_NextUIDocumentId++;
		result.success = true;
		snapshot.valid = true;
		snapshot.documentId = result.documentId;
		snapshot.sourcePath = path;
		m_UIDocuments.emplace(result.documentId, std::move(loaded));
		return result;
	}

	void EngineAPIImpl::CloseUIDocument(UIDocumentId documentId)
	{
		const auto it = m_UIDocuments.find(documentId);
		if (it == m_UIDocuments.end())
			return;

		DestroyUIPreviewsForDocument(documentId);
		const auto& loaded = it->second;
		VansRuntime::VansUISystem::Get().UnloadDocument(loaded.document);
		m_UIDocuments.erase(it);
	}

	void EngineAPIImpl::SetUIDocumentVisible(UIDocumentId documentId, bool visible)
	{
		const auto it = m_UIDocuments.find(documentId);
		if (it != m_UIDocuments.end())
			it->second.document->SetVisible(visible);
	}

	UIDocumentSnapshot EngineAPIImpl::GetUIDocumentSnapshot(UIDocumentId documentId) const
	{
		const auto it = m_UIDocuments.find(documentId);
		if (it == m_UIDocuments.end())
			return {};

		UIDocumentSnapshot snapshot = it->second.metadata;
		snapshot.visible = it->second.document->IsVisible();
		return snapshot;
	}

	UIDiagnosticsSnapshot EngineAPIImpl::GetUIDiagnostics(UIDocumentId documentId) const
	{
		UIDiagnosticsSnapshot diagnostics{};
		diagnostics.available = true;

		const UIDocumentSnapshot snapshot = GetUIDocumentSnapshot(documentId);
		if (!snapshot.valid)
		{
			diagnostics.messages.push_back("No UI document is loaded.");
			return diagnostics;
		}

		diagnostics.messages.push_back("Document: " + snapshot.sourcePath);
		diagnostics.messages.push_back(snapshot.visible ? "Visibility: visible" : "Visibility: hidden");
		if (snapshot.assetKind == "Screen" || snapshot.assetKind == "Component")
			diagnostics.messages.push_back(snapshot.assetKind + " configuration validated at load.");
		const bool hasTexture = std::any_of(m_UIPreviewResources.begin(), m_UIPreviewResources.end(),
			[documentId](const auto& entry)
			{
				return entry.second.documentId == documentId && entry.second.preview->Texture();
			});
		diagnostics.messages.push_back(hasTexture ? "Offscreen preview rendered." : "No preview texture available.");
		return diagnostics;
	}

	void EngineAPIImpl::DestroyUIPreviewResource(UIPreviewResource& resource)
	{
		if (resource.preview)
			VansGraphics::VansVKUIDocumentPreview::Retire(*m_RenderSystem, std::move(resource.preview));
	}

	void EngineAPIImpl::DestroyUIPreviewsForDocument(UIDocumentId documentId)
	{
		for (auto it = m_UIPreviewResources.begin(); it != m_UIPreviewResources.end();)
		{
			if (it->second.documentId == documentId)
			{
				DestroyUIPreviewResource(it->second);
				it = m_UIPreviewResources.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void EngineAPIImpl::DestroyAllUIPreviewResources()
	{
		for (auto& preview : m_UIPreviewResources)
			DestroyUIPreviewResource(preview.second);
		m_UIPreviewResources.clear();
	}

	void EngineAPIImpl::CloseAllUIDocuments()
	{
		std::vector<UIDocumentId> documentIds;
		documentIds.reserve(m_UIDocuments.size());
		for (const auto& document : m_UIDocuments)
			documentIds.push_back(document.first);

		for (UIDocumentId documentId : documentIds)
			CloseUIDocument(documentId);

		DestroyAllUIPreviewResources();
	}

	UIPreviewResult EngineAPIImpl::RequestUIPreview(const UIPreviewRequest& request)
	{
		UIPreviewResult result{};
		const auto docIt = m_UIDocuments.find(request.documentId);
		if (docIt == m_UIDocuments.end())
		{
			result.message = "No valid UI document for preview request.";
			return result;
		}

		if (!m_RenderSystem)
		{
			result.message = "Render-system frame execution is not available.";
			return result;
		}

		const std::uint32_t width = std::max<std::uint32_t>(1, request.width);
		const std::uint32_t height = std::max<std::uint32_t>(1, request.height);
		auto& loaded = docIt->second;

		auto preview = VansGraphics::VansVKUIDocumentPreview::Render(*m_RenderSystem, m_EditorPreviewRegistry,
			loaded.document, "ui-document:" + std::to_string(request.documentId), width, height, result.message);
		if (!preview)
			return result;

		result.previewId = m_NextUIPreviewId++;
		result.texture = preview->Texture();
		result.success = true;
		result.message = "Offscreen UI preview rendered.";
		m_UIPreviewResources.emplace(result.previewId, UIPreviewResource{ request.documentId, std::move(preview) });
		return result;
	}

	EditorTextureHandle EngineAPIImpl::GetUIPreviewTexture(UIPreviewId id) const
	{
		const auto it = m_UIPreviewResources.find(id);
		return it != m_UIPreviewResources.end() ? it->second.preview->Texture() : nullptr;
	}

	VansGraphics::GIFrameCostSnapshot EngineAPIImpl::GetGIFrameCost() const
	{
		const auto& profiler = Vans::VansProfiler::Get();
		return VansGraphics::BuildGIFrameCostSnapshot(
			profiler.GetLatestGpuTimeline(), profiler.IsCaptureEnabled() && !profiler.IsPaused());
	}

	VansGraphics::VansGIFrameWork EngineAPIImpl::GetGIFrameWork() const
	{
		auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(static_cast<VansGraphics::VansGraphicsDevice*>(m_Device));
		return device ? device->GetGIFrameWork() : VansGraphics::VansGIFrameWork{};
	}

	VansGraphics::VansGIMemorySnapshot EngineAPIImpl::GetGIMemorySnapshot() const
	{
		auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(static_cast<VansGraphics::VansGraphicsDevice*>(m_Device));
		return device ? device->GetGIMemorySnapshot() : VansGraphics::VansGIMemorySnapshot{};
	}

	GIInspectorSettingsSnapshot EngineAPIImpl::GetGISettings() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return {};

		const VansGraphics::VansGISettings& gi = scene->GetGISettings();

		GIInspectorSettingsSnapshot settings;
		settings.mode = gi.mode;
		settings.fixedWorld = gi.fixedWorld;
		settings.available = true;
		settings.maximumRegionCount = VansGraphics::kGIMaximumRegionCount;
		settings.maximumAmbientSkyCellUpdatesPerFrame = VansGraphics::GIAmbientSkyCacheSettings::MaxCellUpdatesPerFrame;
		settings.placement.minProbeSpacing = gi.placement.minProbeSpacing;
		settings.placement.maxProbeSpacing = gi.placement.maxProbeSpacing;
		settings.placement.parentProbeMaxSize = gi.placement.parentProbeMaxSize;
		settings.placement.residentAtlasMiB = gi.placement.residentAtlasMiB;
		settings.placement.maxProbeUpdatesPerFrame = gi.placement.maxProbeUpdatesPerFrame;
		settings.placement.maxRaysPerFrame = gi.placement.maxRaysPerFrame;
		settings.world = {gi.world.enabled, gi.world.voxelSize, gi.world.coverageDistance, gi.world.extinctionScale,
			gi.world.levelCount, gi.world.maxBricks, gi.world.bricksPerFrame, gi.world.maxTraceSteps};
		settings.ambientSkyCache = {gi.ambientSkyCache.enabled, gi.ambientSkyCache.gridSpacing, gi.ambientSkyCache.cellUpdatesPerFrame};

		settings.maxIndirectRadiance = gi.maxIndirectRadiance;
		settings.maxProbeRadiance = gi.maxProbeRadiance;
		settings.screenProbeHardwareTraceDistance = gi.screenProbeHardwareTraceDistance;
		settings.distanceSharpness = gi.distanceSharpness;
		settings.showProbeGizmos = gi.showProbeGizmos;
		settings.showProbeVolume = gi.showProbeVolume;
		settings.debugView = static_cast<int>(gi.debugView);
		settings.debugExposure = gi.debugExposure;
		settings.probeOnlyDeferredOutput = gi.probeOnlyDeferredOutput;
        settings.fullAngularWorldFallbackReference=gi.fullAngularWorldFallbackReference;
        settings.fullAngularScreenReference=gi.fullAngularScreenReference;
		settings.probeOnlyDeferredExposure = gi.probeOnlyDeferredExposure;
		settings.gizmoStride = gi.gizmoStride;
		settings.selectedRegionIndex = gi.selectedRegionIndex;
		settings.totalProbeCount = 0;
		settings.totalRayCacheEntries = 0;
		settings.regions.reserve(gi.regions.size());
		for (const VansGraphics::GIProbeRegionDesc& regionDesc : gi.regions)
		{
			const VansGraphics::GIResolvedRegion region = VansGraphics::ResolveGIRegion(regionDesc);
			GIRegionSettingsSnapshot regionSnapshot;
			regionSnapshot.stableId = region.stableId;
			regionSnapshot.name = region.name;
			regionSnapshot.enabled = region.enabled;
            regionSnapshot.mode = IsAdaptiveGIRegion(region) ? GIRegionPlacementMode::Adaptive : GIRegionPlacementMode::Uniform;
			regionSnapshot.worldOnly = region.worldOnly;
            regionSnapshot.followView = region.scrolling;
			regionSnapshot.regionCenter = ToEditorVec3(region.center);
			regionSnapshot.size = ToEditorVec3(regionDesc.size);
			regionSnapshot.volumeMin = ToEditorVec3(region.volumeMin);
			regionSnapshot.volumeMax = ToEditorVec3(region.volumeMin + region.volumeSize);
			regionSnapshot.gridDimensions = {
				static_cast<float>(region.gridDimensions.x),
				static_cast<float>(region.gridDimensions.y),
				static_cast<float>(region.gridDimensions.z) };
			regionSnapshot.probeSpacing = region.probeSpacing;
			regionSnapshot.overrideGridDimensions = regionDesc.overrideGridDimensions;
			regionSnapshot.normalBias = region.normalBias;
			regionSnapshot.trace = { region.trace.maxDistance, region.trace.minVoxelSize, region.trace.scatterMinVoxelSize };
			regionSnapshot.volumeFadeDistance = region.volumeFadeDistance;
			regionSnapshot.priority = region.priority;
			regionSnapshot.raysPerProbe = region.raysPerProbe;
			regionSnapshot.totalProbeCount = static_cast<std::uint32_t>(std::min<std::uint64_t>(
				region.probeCount,
				std::numeric_limits<std::uint32_t>::max()));
			regionSnapshot.rayCacheEntries = VansGraphics::GIProbeRayCapacity(region.probeCount, region.raysPerProbe, gi.placement);
			if (region.enabled && (!region.worldOnly || gi.world.enabled))
			{
				settings.totalProbeCount += regionSnapshot.totalProbeCount;
				settings.totalRayCacheEntries += regionSnapshot.rayCacheEntries;
			}
			settings.regions.push_back(regionSnapshot);
		}
		return settings;
	}

	bool EngineAPIImpl::ApplyGISettings(const GIInspectorSettingsSnapshot& settings)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !settings.available)
			return false;

		for (const auto& region : settings.regions)
            if ((region.mode != GIRegionPlacementMode::Uniform && region.mode != GIRegionPlacementMode::Adaptive) ||
                (region.mode == GIRegionPlacementMode::Adaptive && region.followView)) return false;
        VansGraphics::VansGISettings gi = scene->GetGISettings();
		if (settings.mode != VansGraphics::VansGIMode::ClipmapDDGI &&
			settings.mode != VansGraphics::VansGIMode::FixedWorldDDGI) return false;
		gi.mode = settings.mode;
		if (!settings.fixedWorld.IsValid()) return false;
		gi.fixedWorld = settings.fixedWorld;
		gi.placement.minProbeSpacing = settings.placement.minProbeSpacing;
		gi.placement.maxProbeSpacing = settings.placement.maxProbeSpacing;
		gi.placement.parentProbeMaxSize = settings.placement.parentProbeMaxSize;
		gi.placement.residentAtlasMiB = settings.placement.residentAtlasMiB;
		gi.placement.maxProbeUpdatesPerFrame = settings.placement.maxProbeUpdatesPerFrame;
		gi.placement.maxRaysPerFrame = settings.placement.maxRaysPerFrame;
		gi.world = {settings.world.enabled, settings.world.voxelSize, settings.world.coverageDistance, settings.world.extinctionScale,
			settings.world.levelCount, settings.world.maxBricks, settings.world.bricksPerFrame, settings.world.maxTraceSteps};
		gi.ambientSkyCache.enabled = settings.ambientSkyCache.enabled;
		gi.ambientSkyCache.gridSpacing = settings.ambientSkyCache.gridSpacing;
		gi.ambientSkyCache.cellUpdatesPerFrame = settings.ambientSkyCache.cellUpdatesPerFrame;
		auto clampDimension = [](float value, std::uint32_t fallback) {
			if (!std::isfinite(value) || value < 1.0f)
				return fallback;
			return std::clamp(static_cast<std::uint32_t>(std::lround(value)), 1u, 256u);
		};
		auto clampSpacing = [](float value, float fallback) {
			return std::isfinite(value) && value > 0.0f
				? std::max(value, 0.001f)
				: std::max(fallback, 0.001f);
		};
		auto buildRegion = [&](const GIRegionSettingsSnapshot& snapshot, const VansGraphics::GIProbeRegionDesc& fallback) {
			VansGraphics::GIProbeRegionDesc region = fallback;
			region.stableId = snapshot.stableId != 0 ? snapshot.stableId : fallback.stableId;
			region.name = snapshot.name.empty() ? fallback.name : snapshot.name;
			region.enabled = snapshot.enabled;
            region.mode = snapshot.mode == GIRegionPlacementMode::Adaptive ? VansGraphics::GIProbeRegionMode::Adaptive : VansGraphics::GIProbeRegionMode::RegularGrid;
			region.worldOnly = snapshot.worldOnly;
            region.followView = snapshot.followView;
			region.center = glm::vec3(snapshot.regionCenter.x, snapshot.regionCenter.y, snapshot.regionCenter.z);
			region.size = glm::vec3(
				clampSpacing(snapshot.size.x, fallback.size.x),
				clampSpacing(snapshot.size.y, fallback.size.y),
				clampSpacing(snapshot.size.z, fallback.size.z));
			region.probeSpacing = clampSpacing(snapshot.probeSpacing, fallback.probeSpacing);
			region.gridDimensions = glm::uvec3(
				clampDimension(snapshot.gridDimensions.x, fallback.gridDimensions.x),
				clampDimension(snapshot.gridDimensions.y, fallback.gridDimensions.y),
				clampDimension(snapshot.gridDimensions.z, fallback.gridDimensions.z));
			region.overrideGridDimensions = snapshot.overrideGridDimensions;
			region.raysPerProbe = VansGraphics::NormalizeGIProbeRayCount(snapshot.raysPerProbe);
			region.trace = { snapshot.trace.maxDistance, snapshot.trace.minVoxelSize, snapshot.trace.scatterMinVoxelSize };
			region.normalBias = std::max(snapshot.normalBias, 0.0f);
			region.volumeFadeDistance = std::max(snapshot.volumeFadeDistance, 0.0f);
			region.priority = snapshot.priority;
			return region;
		};

		const auto oldRegions = std::move(gi.regions);
		gi.regions.clear();
		gi.regions.reserve(settings.regions.size());
		for (size_t index = 0; index < settings.regions.size(); ++index)
		{
			const VansGraphics::GIProbeRegionDesc fallback =
				index < oldRegions.size() ? oldRegions[index] : VansGraphics::GIProbeRegionDesc{};
			gi.regions.push_back(buildRegion(settings.regions[index], fallback));
		}
		gi.selectedRegionIndex = settings.selectedRegionIndex;
		gi.maxIndirectRadiance = std::max(settings.maxIndirectRadiance, 0.0f);
		gi.maxProbeRadiance = std::max(settings.maxProbeRadiance, 0.0f);
		if (!VansGraphics::ScreenProbeHardwareTraceDistanceValid(settings.screenProbeHardwareTraceDistance))
			return false;
		gi.screenProbeHardwareTraceDistance = settings.screenProbeHardwareTraceDistance;
		gi.distanceSharpness = settings.distanceSharpness;
		gi.showProbeGizmos = settings.showProbeGizmos;
		gi.showProbeVolume = settings.showProbeVolume;
		gi.debugView = static_cast<std::uint32_t>(std::max(settings.debugView, 0));
		gi.debugExposure = std::max(settings.debugExposure, 0.001f);
		gi.probeOnlyDeferredOutput = settings.probeOnlyDeferredOutput;
        gi.fullAngularWorldFallbackReference=settings.fullAngularWorldFallbackReference;
        gi.fullAngularScreenReference=settings.fullAngularScreenReference;
		gi.probeOnlyDeferredExposure = std::max(settings.probeOnlyDeferredExposure, 0.001f);
		VansGraphics::NormalizeGISettings(gi);
		const VansGraphics::GIResolvedRegion primaryRegion =
			VansGraphics::ResolveGIRegion(VansGraphics::GetSelectedGIRegionDesc(gi));
		gi.gizmoStride = std::clamp(settings.gizmoStride, 1u,
			std::max({ 1u, primaryRegion.gridDimensions.x, primaryRegion.gridDimensions.y, primaryRegion.gridDimensions.z }));
		const bool applyResources = scene->IsSceneReady() && m_Device != nullptr;
		if (applyResources)
		{
			if (!m_RenderSystem) return false;
			class ApplyGITransaction final : public VansGraphics::IVansRenderThreadTransaction
			{
			public:
				explicit ApplyGITransaction(VansGraphics::VansGISettings settings,
                    std::shared_ptr<const VansGraphics::VansGIVoxelMaterialInputs> materials)
                    : m_Settings(std::move(settings)),m_Materials(std::move(materials)) {}
				bool Execute(VansGraphics::VansGraphicsDevice& backend) override
				{
					VANS_ASSERT_RENDER_THREAD();
					auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
					return device && backend.WaitForIdle() && device->ApplyGISettingsAtSafePoint(m_Settings,m_Materials);
				}
			private:
				VansGraphics::VansGISettings m_Settings;
				std::shared_ptr<const VansGraphics::VansGIVoxelMaterialInputs> m_Materials;
			};
			if (!m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<ApplyGITransaction>(gi,
                scene->GetMaterialManager()->GetGIVoxelMaterialInputs())))
			{
				VANS_LOG_ERROR("[GI] Runtime settings were not applied; previous settings retained.");
				return false;
			}
		}
		scene->SetGISettings(gi);
		if (applyResources)
		{
			scene->ClearGIProbeResourcesDirty();
			scene->ClearGIParametersDirty();
		}
		// 未准备渲染资源的场景只编辑内存；实时应用成功后才提交作者设置。
		// SSGI 参数仍由 Vulkan 后端的唯一上传路径处理。
		return true;
	}

	void EngineAPIImpl::SaveGIConfiguration()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene) return;
		const auto& gi = scene->GetGISettings();
		const auto& placement = gi.placement;
		std::vector<Vans::VansSerializedValue> regions;
		for (const auto& region : gi.regions)
		{
			auto value = Vans::VansSerializedValue::Object({
				{ "stableId", Vans::VansSerializedValue::Int(region.stableId) },
				{ "name", Vans::VansSerializedValue::String(region.name) },
                { "mode", Vans::VansSerializedValue::String(region.mode == VansGraphics::GIProbeRegionMode::Adaptive ? "adaptive" : "uniform") },
				{ "enabled", Vans::VansSerializedValue::Bool(region.enabled) },
				{ "center", Vec3SerializedValue(region.center) },
				{ "probeSpacing", Vans::VansSerializedValue::Float(region.probeSpacing) },
				{ "raysPerProbe", Vans::VansSerializedValue::Int(region.raysPerProbe) },
				{ "trace", Vans::VansSerializedValue::Object({
                    { "maxDistance", Vans::VansSerializedValue::Float(region.trace.maxDistance) },
                    { "minVoxelSize", Vans::VansSerializedValue::Float(region.trace.minVoxelSize) },
                    { "scatterMinVoxelSize", Vans::VansSerializedValue::Float(region.trace.scatterMinVoxelSize) }
                }) },
				{ "normalBias", Vans::VansSerializedValue::Float(region.normalBias) },
				{ "worldOnly", Vans::VansSerializedValue::Bool(region.worldOnly) },
                { "followView", Vans::VansSerializedValue::Bool(region.followView) },
				{ "volumeFadeDistance", Vans::VansSerializedValue::Float(region.volumeFadeDistance) },
				{ "priority", Vans::VansSerializedValue::Float(region.priority) }
			});
			// 保存作者定义的区域，派生工作列表和细分节点不进入场景文档。
			if (region.overrideGridDimensions)
				value.objectFields.emplace_back("gridDimensions", Vans::VansSerializedValue::Array({
					Vans::VansSerializedValue::Int(region.gridDimensions.x), Vans::VansSerializedValue::Int(region.gridDimensions.y),
					Vans::VansSerializedValue::Int(region.gridDimensions.z) }));
			else value.objectFields.emplace_back("size", Vec3SerializedValue(region.size));
			regions.push_back(std::move(value));
		}
		CommitScenePropertyValue(
			"/settings/globalIllumination",
			Vans::VansSerializedValue::Object({
			{ "mode", Vans::VansSerializedValue::String(VansGraphics::VansGIModeName(gi.mode)) },
			{ "fixedWorld", Vans::VansSerializedValue::Object({
				{ "minProbeSpacing", Vans::VansSerializedValue::Float(gi.fixedWorld.minProbeSpacing) },
				{ "levelCount", Vans::VansSerializedValue::Int(gi.fixedWorld.levelCount) },
				{ "residentPoolMiB", Vans::VansSerializedValue::Int(gi.fixedWorld.residentPoolMiB) },
                { "normalBias", Vans::VansSerializedValue::Float(gi.fixedWorld.normalBias) },
                { "skyTraceMaxDistance", Vans::VansSerializedValue::Float(gi.fixedWorld.skyTraceMaxDistance) },
                { "trace", Vans::VansSerializedValue::Object({
                    { "maxDistance", Vans::VansSerializedValue::Float(gi.fixedWorld.trace.maxDistance) },
                    { "minVoxelSize", Vans::VansSerializedValue::Float(gi.fixedWorld.trace.minVoxelSize) },
                    { "scatterMinVoxelSize", Vans::VansSerializedValue::Float(gi.fixedWorld.trace.scatterMinVoxelSize) }
                }) }
			}) },
			{ "placement", Vans::VansSerializedValue::Object({
				{ "minProbeSpacing", Vans::VansSerializedValue::Float(placement.minProbeSpacing) },
				{ "maxProbeSpacing", Vans::VansSerializedValue::Float(placement.maxProbeSpacing) },
				{ "parentProbeMaxSize", Vans::VansSerializedValue::Float(placement.parentProbeMaxSize) },
				{ "residentAtlasMiB", Vans::VansSerializedValue::Int(placement.residentAtlasMiB) },
				{ "maxProbeUpdatesPerFrame", Vans::VansSerializedValue::Int(placement.maxProbeUpdatesPerFrame) },
				{ "maxRaysPerFrame", Vans::VansSerializedValue::Int(placement.maxRaysPerFrame) }
			}) },
			{ "regions", Vans::VansSerializedValue::Array(std::move(regions)) },

			{ "maxIndirectRadiance", Vans::VansSerializedValue::Float(gi.maxIndirectRadiance) },
			{ "maxProbeRadiance", Vans::VansSerializedValue::Float(gi.maxProbeRadiance) },
			{ "screenProbeHardwareTraceDistance", Vans::VansSerializedValue::Float(gi.screenProbeHardwareTraceDistance) },
			{ "world", Vans::VansSerializedValue::Object({
				{ "enabled", Vans::VansSerializedValue::Bool(gi.world.enabled) },
				{ "voxelSize", Vans::VansSerializedValue::Float(gi.world.voxelSize) },
				{ "coverageDistance", Vans::VansSerializedValue::Float(gi.world.coverageDistance) },
				{ "extinctionScale", Vans::VansSerializedValue::Float(gi.world.extinctionScale) },
				{ "levelCount", Vans::VansSerializedValue::Int(gi.world.levelCount) },
				{ "maxBricks", Vans::VansSerializedValue::Int(gi.world.maxBricks) },
				{ "bricksPerFrame", Vans::VansSerializedValue::Int(gi.world.bricksPerFrame) },
				{ "maxTraceSteps", Vans::VansSerializedValue::Int(gi.world.maxTraceSteps) }
			}) },
			{ "ambientSkyCache", Vans::VansSerializedValue::Object({
				{ "enabled", Vans::VansSerializedValue::Bool(gi.ambientSkyCache.enabled) },
				{ "gridSpacing", Vans::VansSerializedValue::Float(gi.ambientSkyCache.gridSpacing) },
				{ "cellUpdatesPerFrame", Vans::VansSerializedValue::Int(gi.ambientSkyCache.cellUpdatesPerFrame) }
			}) },
			{ "distanceSharpness", Vans::VansSerializedValue::Float(gi.distanceSharpness) },
			{ "showProbeGizmos", Vans::VansSerializedValue::Bool(gi.showProbeGizmos) },
			{ "showProbeVolume", Vans::VansSerializedValue::Bool(gi.showProbeVolume) },
			{ "gizmoStride", Vans::VansSerializedValue::Int(gi.gizmoStride) }
		}));
	}

	void EngineAPIImpl::SetGIProbeVisualization(bool showPositions, bool showVolume, std::uint32_t stride)
	{
		VANS_ASSERT_MAIN_THREAD();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene) return;
		auto settings = scene->GetGISettings();
		settings.showProbeGizmos = showPositions;
		settings.showProbeVolume = showVolume;
		settings.gizmoStride = std::max(stride, 1u);
		// 只提交显示参数，沿用正常帧参数更新，不应用窗口中尚未确认的布局草稿。
		scene->SetGISettings(settings);
	}

	std::shared_ptr<const GIProbeDebugSnapshot> EngineAPIImpl::GetGIProbeDebugSnapshot() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(static_cast<VansGraphics::VansGraphicsDevice*>(m_Device));
		if (!scene || !scene->IsSceneReady() || !device || !scene->GetGISettings().showProbeGizmos ||
			(scene->GetGISettings().mode != VansGraphics::VansGIMode::FixedWorldDDGI &&
			VansGraphics::GetSelectedGIRegionDesc(scene->GetGISettings()).mode != VansGraphics::GIProbeRegionMode::Adaptive))
		{
			m_GIProbeDebugLayout.reset();
			m_GIProbeDebugSnapshot.reset();
			return {};
		}
		const auto layout = device->GetRayTracingContext().GetGIProbeLayoutSnapshot();
		if (!layout)
		{
			m_GIProbeDebugLayout.reset();
			m_GIProbeDebugSnapshot.reset();
			return {};
		}
		const auto& settings = scene->GetGISettings();
		const auto regionId = settings.mode == VansGraphics::VansGIMode::FixedWorldDDGI ? 1u : VansGraphics::GetSelectedGIRegionDesc(settings).stableId;
		const auto stride = std::max(settings.gizmoStride, 1u);
		if (m_GIProbeDebugLayout == layout && m_GIProbeDebugSnapshot &&
			m_GIProbeDebugSnapshot->regionStableId == regionId && m_GIProbeDebugSnapshot->stride == stride)
			return m_GIProbeDebugSnapshot;

		auto result = std::make_shared<GIProbeDebugSnapshot>();
		result->regionStableId = regionId;
		result->stride = stride;
		const auto region = std::find_if(layout->regions.begin(), layout->regions.end(),
			[regionId](const auto& entry) { return entry.metadata.y == regionId; });
		if (region != layout->regions.end())
		{
			result->available = true;
			result->physicalProbeCount = region->metadata.w;
			result->probes.reserve((size_t(region->metadata.w) + stride - 1u) / stride);
			for (size_t local = 0; local < region->metadata.w; local += stride)
			{
				const auto& position = layout->positions[region->metadata.z + local].positionAndSpacing;
				result->probes.push_back({ {position.x, position.y, position.z} });
			}
		}
		m_GIProbeDebugLayout = layout;
		m_GIProbeDebugSnapshot = std::move(result);
		return m_GIProbeDebugSnapshot;
	}

	MainCameraHiZCullDebugSnapshot EngineAPIImpl::GetMainCameraHiZCullDebugSnapshot() const
	{
		MainCameraHiZCullDebugSnapshot snapshot;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (device == nullptr)
			return snapshot;

		const VansGraphics::VansMainCameraVisibilityDebugSnapshot backendSnapshot =
			device->CaptureMainCameraVisibilityDebugSnapshot();
		const VansGraphics::VansMainCameraVisibilityStats& stats = backendSnapshot.stats;
		snapshot.available = true;
		snapshot.enabled = stats.enabled;
		snapshot.historyValid = stats.historyValid;
		snapshot.periodicRefreshResult = stats.periodicRefreshResult;
		snapshot.candidateCount = stats.candidateCount;
		snapshot.frustumVisibleCount = stats.frustumVisibleCount;
		snapshot.hizCulledCount = stats.hizCulledCount;
		snapshot.forcedVisibleCount = stats.forcedVisibleCount;
		snapshot.preCullDrawCallCount = stats.preCullDrawCallCount;
		snapshot.culledDrawCallCount = stats.culledDrawCallCount;
		snapshot.drawnDrawCallCount = stats.drawnDrawCallCount;

		const auto& culledNodes = backendSnapshot.culledNodes;
		snapshot.culledNodes.reserve(culledNodes.size());
		for (const VansGraphics::VansMainCameraHiZCulledNodeDebug& source : culledNodes)
		{
			if (!source.bounds.IsValid())
				continue;

			MainCameraHiZCulledNodeSnapshot node;
			node.name = source.nodeName.empty() ? std::string("<unnamed>") : source.nodeName;
			node.cullClass = ToMainCameraCullClassLabel(source.cullClass);
			node.center = ToEditorVec3(source.bounds.obb.center);
			node.axisXHalf = ToEditorVec3(source.bounds.obb.axisX * source.bounds.obb.halfExtent.x);
			node.axisYHalf = ToEditorVec3(source.bounds.obb.axisY * source.bounds.obb.halfExtent.y);
			node.axisZHalf = ToEditorVec3(source.bounds.obb.axisZ * source.bounds.obb.halfExtent.z);
			snapshot.culledNodes.push_back(std::move(node));
		}

		return snapshot;
	}

	std::vector<RenderTexturePreview> EngineAPIImpl::RequestGIRTPreviews(
		std::uint32_t zSlice,
		std::uint32_t rayIndex,
		float exposure,
		float positionScale)
	{
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (device == nullptr)
			return {};

		auto& rayTracing = device->GetRayTracingContext();
		rayTracing.RequestGIRTPreviews(zSlice, rayIndex, exposure, positionScale);

		static constexpr const char* kPreviewNames[] = {
			"RT Miss Ratio",
			"RT Hit Mask",
			"RT Hit Position",
			"RT Hit Normal",
			"RT Hit Albedo",
			"RT Hit Roughness",
			"GI Ray Radiance",
			"DDGI Irradiance (Up)",
			"DDGI Distance Mean (Up)",
			"DDGI Distance StdDev (Up)",
			"DDGI Probe Confidence",
			"DDGI Probe Publication"
		};
		std::vector<RenderTexturePreview> previews;
		previews.reserve(VansGraphics::GIRTPreviewModeCount + 2u);
		for (std::uint32_t mode = 0u; mode < VansGraphics::GIRTPreviewModeCount; ++mode)
		{
			auto* texture = rayTracing.GetGIRTPreviewTexture(mode);
			if (texture == nullptr)
				continue;
			previews.push_back(BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				static_cast<RenderTextureId>(180u + mode),
				kPreviewNames[mode],
				texture->GetImage(),
				VK_IMAGE_LAYOUT_GENERAL));
		}

		const auto& ssgi = device->GetSSGI();
		using Image = VansGraphics::VansVKSSGI::Image;
		const bool partitioned = ssgi.partitioned;
		if (auto* cacheRadiance = ssgi.GetImage(partitioned ? Image::PartitionRadiance : Image::ProbeCacheRadiance))
		{
			previews.push_back(BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				static_cast<RenderTextureId>(198u),
				partitioned?"SSGI Screen Probe Radiance (First Angular Leaf)":"SSGI Screen Probe Cache Radiance (1/4)",
				*cacheRadiance,
				VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, true));
		}
		if (auto* cacheSurface = ssgi.GetImage(Image::ProbeCacheSurface))
		{
			previews.push_back(BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				static_cast<RenderTextureId>(199u),
				"SSGI Probe Cache Surface (Normal.xyz + LinearDepth.a)",
				*cacheSurface,
				VK_IMAGE_LAYOUT_GENERAL));
		}
		return previews;
	}

	WaterSettingsSnapshot EngineAPIImpl::GetWaterSettings() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->HasWaterNodes())
			return {};

		return ToWaterSettings(scene->GetWaterConfig());
	}

	void EngineAPIImpl::ApplyWaterSettings(const WaterSettingsSnapshot& settings)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->HasWaterNodes() || !settings.available)
			return;

		VansGraphics::VansWaterConfig& destinationConfig = scene->EditWaterConfig();
		const VansGraphics::VansWaterConfig previousConfig = destinationConfig;
		VansGraphics::VansWaterConfig nextConfig = previousConfig;
		ApplyWaterSettingsToConfig(settings, nextConfig);
		if (const auto field=scene->GetSplineFieldSnapshot())
		{
			std::string error;
			if (!VansGraphics::VansWaterGeometryClipmap::ValidateRiverFieldBudget(*field,nextConfig.m_Geometry,error))
			{ VANS_LOG_ERROR("[Water] " << error); return; }
		}

		auto* waterSystem = scene->GetWaterSystem();

		class WaterGpuSettingsTransaction final
			: public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			WaterGpuSettingsTransaction(
				VansGraphics::VansWaterSystem& waterSystem,
				VansGraphics::VansWaterConfig& destinationConfig,
				const VansGraphics::VansWaterConfig& previousConfig,
				const VansGraphics::VansWaterConfig& config)
				: m_WaterSystem(waterSystem)
				, m_DestinationConfig(destinationConfig)
				, m_PreviousConfig(previousConfig)
				, m_Config(config)
			{
			}

			bool Execute(VansGraphics::VansGraphicsDevice&) override
			{
				VANS_ASSERT_RENDER_THREAD();
				m_DestinationConfig = m_Config;
				if (ShouldReinitializeWaterResources(m_PreviousConfig, m_Config))
				{
					m_WaterSystem.ReinitializeConfiguredResources();
					return true;
				}
				m_WaterSystem.SetWaterLevel(m_Config.m_WaterLevel);
				if (ShouldRegenerateGerstnerSpectrum(m_PreviousConfig, m_Config))
					m_WaterSystem.UpdateWaveSSBO();
				if (ShouldRegenerateWaveParticleSpectrum(m_PreviousConfig, m_Config))
					m_WaterSystem.UpdateWaveParticleSSBO();
				if (ShouldReinitializeWaterFFT(m_PreviousConfig, m_Config))
				{
					if (auto* fft = m_WaterSystem.GetFFT())
						fft->MarkReinit();
				}
				return true;
			}

		private:
			VansGraphics::VansWaterSystem& m_WaterSystem;
			VansGraphics::VansWaterConfig& m_DestinationConfig;
			VansGraphics::VansWaterConfig m_PreviousConfig;
			VansGraphics::VansWaterConfig m_Config;
		};

		if (waterSystem)
		{
			if (m_RenderSystem)
			{
				if (!m_RenderSystem->ExecuteRenderThreadTransaction(
					std::make_unique<WaterGpuSettingsTransaction>(
						*waterSystem, destinationConfig, previousConfig, nextConfig)))
				{
					VANS_LOG_ERROR("[EngineAPI] Render-thread water resource update failed.");
					return;
				}
			}
			else
			{
				destinationConfig = nextConfig;
				if (ShouldReinitializeWaterResources(previousConfig, nextConfig))
				{
					waterSystem->ReinitializeConfiguredResources();
				}
				else
				{
				waterSystem->SetWaterLevel(nextConfig.m_WaterLevel);
				if (ShouldRegenerateGerstnerSpectrum(previousConfig, nextConfig))
					waterSystem->UpdateWaveSSBO();
				if (ShouldRegenerateWaveParticleSpectrum(previousConfig, nextConfig))
					waterSystem->UpdateWaveParticleSSBO();
				if (ShouldReinitializeWaterFFT(previousConfig, nextConfig))
					if (auto* fft = waterSystem->GetFFT())
						fft->MarkReinit();
				}
			}
		}
		else
		{
			destinationConfig = nextConfig;
		}

		if (VansGraphics::VansRenderNode* waterNode = scene->GetWaterRenderNode())
		{
			glm::vec3 position = waterNode->GetTransformPosition();
			position.y = nextConfig.m_WaterLevel;
			waterNode->SetTransformData(
				position,
				waterNode->GetTransformRotation(),
				waterNode->GetTransformScale());
		}

		if (m_PlayState == EnginePlayState::Edit)
			CommitScenePropertyValue("/settings/water", WaterSerializedValue(nextConfig));
	}

	WaterRuntimeStats EngineAPIImpl::GetWaterRuntimeStats() const
	{
		WaterRuntimeStats stats;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->HasWaterNodes())
			return stats;

		stats.available = true;
		stats.maxSpectrumCascade = std::max(scene->GetWaterConfig().m_Spectrum.m_CascadeCount - 1, 0);
		stats.fftFieldCount = int(VansGraphics::VansWaterFFT::FIELD_COUNT);

		auto* waterSystem = scene->GetWaterSystem();
		if (!waterSystem)
			return stats;

		stats.systemInitialized = true;
		stats.fftAvailable = waterSystem->GetFFT() != nullptr;
		stats.detailNormalAssetAvailable = waterSystem->IsDetailNormalAssetAvailable();
		stats.detailNormalAnisotropyActive = waterSystem->GetDetailNormalAnisotropy();
		stats.effectiveRoughnessMode = static_cast<int>(
			scene->GetWaterConfig().m_EffectiveRoughness.m_Mode);
		if (auto* detailNormal = waterSystem->GetDetailNormalTexture())
		{
			stats.detailNormalMipCount =
				detailNormal->GetImage().GetImageCreateInfo().mipLevels;
		}
		if (auto* renderPassManager = VansGraphics::VansRenderPassManager::GetInstance())
		{
			VansGraphics::VansVKImage& background =
				renderPassManager->GetWaterBackgroundPyramid();
			stats.waterBackgroundPyramidMipCount = background.GetImageCreateInfo().mipLevels;
			const VkExtent3D extent = background.GetImageDimension();
			stats.waterBackgroundPyramidWidth = extent.width;
			stats.waterBackgroundPyramidHeight = extent.height;
			stats.shadowCascadeAvailable =
				renderPassManager->GetCascadeShadowArrayView() != VK_NULL_HANDLE &&
				renderPassManager->GetCascadeShadowCompareSampler() != VK_NULL_HANDLE;
		}
		auto* geometry = waterSystem->GetGeometryClipmap();
		if (geometry)
		{
			stats.patchCount = static_cast<std::uint32_t>(geometry->GetPatchCount());
			stats.meshDim = geometry->GetMeshDim();
			stats.basePatchSize = geometry->GetBasePatchSize();
			stats.indexCount = geometry->GetIndexCount();
			stats.lodLevels = geometry->GetLodLevels();
			stats.geometryLodRatio = VansGraphics::VansWaterConfig::GEOMETRY_LOD_RATIO;
		}
		return stats;
	}

	ProjectMeshLoadResult EngineAPIImpl::EnsureProjectMeshLoaded(
		const ProjectMeshLoadRequest& request)
	{
		ProjectMeshLoadResult result;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!scene || !device || request.meshName.empty() || request.sourcePath.empty())
			return result;

		const auto* existing = dynamic_cast<VansGraphics::VansMesh*>(scene->FindMeshAsset(request.meshName));
		if (existing && existing->HasGpuGeometry())
		{
			result.available = true;
			return result;
		}

		struct MeshUploadState
		{
			std::unique_ptr<VansGraphics::VansMesh> mesh =
				std::make_unique<VansGraphics::VansMesh>(false, false);
			std::string meshName;
			std::string sourcePath;
			bool uploaded = false;
		};
		class MeshUploadTransaction final
			: public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			explicit MeshUploadTransaction(std::shared_ptr<MeshUploadState> state)
				: m_State(std::move(state)) {}

			bool Execute(VansGraphics::VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				auto* vkDevice = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
				if (!m_State || !m_State->mesh || !vkDevice || !backend.WaitForIdle())
					return false;

				m_State->mesh->LoadMesh(
					vkDevice->GetLogicDevice(),
					vkDevice->GetGraphicsQueue(),
					&vkDevice->GetCommandBuffer(),
					m_State->sourcePath,
					false);
				m_State->mesh->SetName(m_State->meshName);
				m_State->uploaded = m_State->mesh->HasGpuGeometry();
				return m_State->uploaded;
			}

		private:
			std::shared_ptr<MeshUploadState> m_State;
		};

		auto state = std::make_shared<MeshUploadState>();
		state->meshName = request.meshName;
		state->sourcePath = request.sourcePath;
		if (!m_RenderSystem ||
			!m_RenderSystem->ExecuteRenderThreadTransaction(
				std::make_unique<MeshUploadTransaction>(state)) ||
			!state->uploaded)
		{
			VANS_LOG_ERROR("[EngineAPI] Render-thread mesh upload failed for '"
				<< request.sourcePath << "'.");
			return result;
		}

		VansGraphics::VansMesh* mesh = state->mesh.release();
		scene->AddMeshAsset(mesh);
		scene->SetProjectMeshAlias(request.meshName, mesh);

		result.loaded = true;
		result.available = true;
		return result;
	}

	ProjectMeshSnapshot EngineAPIImpl::GetProjectMeshInfo(const std::string& meshName) const
	{
		ProjectMeshSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || meshName.empty())
			return snapshot;

		auto* mesh = static_cast<VansGraphics::VansMesh*>(scene->FindMeshAsset(meshName));
		if (!mesh)
			return snapshot;

		snapshot.available = true;
		snapshot.isMultiMesh = mesh->m_IsMultiMesh;

		const auto& materialInfos = mesh->m_SubmeshMaterialInfos;
		snapshot.submeshes.reserve(mesh->m_SubMeshes.size());
		for (std::size_t i = 0; i < mesh->m_SubMeshes.size(); ++i)
		{
			VansGraphics::VansMesh* submesh = mesh->m_SubMeshes[i];
			ProjectSubmeshSnapshot info;
			if (submesh)
			{
				info.sourceNodeName = submesh->m_SourceNodeName;
				info.vertexCount = static_cast<std::uint32_t>(submesh->GetMeshVertexCount());
				info.indexCount = submesh->GetIndexCount();
			}

			if (!materialInfos.empty())
			{
				const auto& materialInfo = i < materialInfos.size() ? materialInfos[i] : materialInfos[0];
				info.materialName = materialInfo.materialName;
				info.diffuseTexturePath = materialInfo.diffuseTexPath;
			}
			snapshot.submeshes.push_back(info);
		}

		return snapshot;
	}

	std::string EngineAPIImpl::GetDefaultMaterialAssetName() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return {};

		const auto& materials = scene->GetMaterialAssets();
		if (materials.empty() || !materials[0])
			return {};

		return materials[0]->m_AssetName;
	}

	RuntimeSceneEntitiesCreateResult EngineAPIImpl::CreateRuntimeSceneEntities(
		const RuntimeSceneEntitiesCreateRequest& request)
	{
		RuntimeSceneEntitiesCreateResult result;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!scene || !device)
		{
			result.message = "Runtime scene or render device is not available";
			return result;
		}
		if (request.sceneEntities.empty())
		{
			result.message = "No runtime scene entities requested";
			return result;
		}

		std::vector<Vans::VansSerializedValue> entities;
		entities.reserve(request.sceneEntities.size());
		for (const Vans::VansSerializedValue& value : request.sceneEntities)
		{
			Vans::VansSerializedValue entity = value;
			if (entity.kind != Vans::VansSerializedValue::Kind::Object)
			{
				result.message = "Runtime scene entity payload must contain objects";
				return result;
			}
			const std::string entityGuid = Vans::ReadSerializedStringField(entity, "id");
			if (entityGuid.empty())
			{
				result.message = "Runtime scene entity payload is missing an id";
				return result;
			}
			result.entityGuids.push_back(entityGuid);
			entities.push_back(std::move(entity));
		}

		Vans::VansSerializedValue entityArray =
			Vans::VansSerializedValue::Array(std::move(entities));

        if (m_RenderSystem && !m_RenderSystem->WaitForIdle())
        { result.message = "Could not synchronize runtime entity creation with RenderThread"; return result; }
		const auto sceneProject = Vans::VansProjectManager::Get().CaptureSceneProjectContext();
		Vans::VansSceneContentBuildPlan buildPlan;
		if (!Vans::VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(
			entityArray, sceneProject.findAssetRecord, buildPlan, result.message))
		{
			return result;
        }
        VkDevice logicalDevice = device->GetLogicDevice();
		auto batchResult = VansSceneAssembly::CreateEntityBatch(
			*scene, logicalDevice, buildPlan.objects, sceneProject);
		result.created = batchResult.success;
		result.entityGuids = std::move(batchResult.entityGuids);
		result.message = std::move(batchResult.error);
		return result;
	}

	ModelAssetPlacementPayload EngineAPIImpl::PrepareModelAssetPlacement(const ModelAssetPlacementRequest& request)
	{
		return ModelAssetPlacementPreparationService::Prepare(request, *this, m_Scene);
	}

	RuntimeEntityDestroyResult EngineAPIImpl::DestroyRuntimeEntity(const RuntimeEntityDestroyRequest& request)
	{
		return {DestroyRuntimeSceneEntities({request.entityGuid})};
	}

	bool EngineAPIImpl::DestroyRuntimeSceneEntities(const std::vector<std::string>& entityGuids)
	{
		VANS_ASSERT_MAIN_THREAD();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || entityGuids.empty())
			return false;
		std::vector<VansScriptObject*> entities;
		entities.reserve(entityGuids.size());
		for (const auto& guid : entityGuids)
		{
			auto* entity = guid.empty() ? nullptr : scene->FindObjectByGuid(guid);
			if (!entity)
				return false;
			entities.push_back(entity);
		}
		return (!m_RenderSystem || m_RenderSystem->WaitForIdle()) && scene->DestroyEntities(entities);
	}

	RuntimeEntityReparentResult EngineAPIImpl::ReparentRuntimeEntity(const RuntimeEntityReparentRequest& request)
	{
		RuntimeEntityReparentResult result;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
		{
			result.message = "Runtime scene is not available";
			return result;
		}
		if (request.childEntityGuid.empty())
		{
			result.message = "Child entity id is empty";
			return result;
		}
		if (request.childEntityGuid == request.newParent.entityGuid)
		{
			result.message = "An entity cannot be parented to itself";
			return result;
		}
		std::optional<Vans::VansSceneParentReference> parent;
		if (!TryToSceneParentReference(request.newParent, parent, result.message))
		{
			if (result.message.empty())
				result.message = "Runtime parent reference is invalid";
			return result;
		}

		result.applied = scene->SetEntityParentReferenceByGuid(
			request.childEntityGuid,
			parent ? &*parent : nullptr,
			ToRuntimeReparentMode(request.transformPolicy));
		result.message = result.applied
			? (request.newParent.kind == RuntimeParentKind::None
				? "Runtime entity parent cleared" : "Runtime entity reparented")
			: "Runtime entity parent edit failed";
		if (result.applied)
		{
			const std::uint32_t transformId = ResolveRuntimeTransformId(scene, request.childEntityGuid);
			ReadRuntimeTransformById(
				scene,
				transformId,
				request.childEntityGuid,
				RuntimeTransformSpace::Local,
				result.localTransform);
		}
		return result;
	}

	std::string EngineAPIImpl::GetProjectRootPath() const
	{
		return Vans::VansProjectManager::Get().GetProjectRootPath();
	}

	const std::vector<std::string>& EngineAPIImpl::GetProjectScriptSearchPaths() const
	{
		return Vans::VansProjectManager::Get().GetConfig().scriptSearchPaths;
	}

	bool EngineAPIImpl::IsRuntimeSceneReady() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		return scene && scene->IsSceneReady();
	}

	bool EngineAPIImpl::IsRuntimeSceneSwitching() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		return scene && scene->IsSceneSwitching();
	}

	std::string EngineAPIImpl::PendingPlaySceneName() const
    {
        if (m_PlayState != EnginePlayState::Play || !m_ScriptContext) return {};
        return m_ScriptContext->m_PlayScene.pendingScene;
    }

    void EngineAPIImpl::FinishPlaySceneRequest(bool loaded)
    {
        if (m_ScriptContext) m_ScriptContext->m_PlayScene.Finish(loaded);
    }

    RuntimeSceneLoadResult EngineAPIImpl::LoadRuntimeScene(const RuntimeSceneLoadRequest& request)
	{
		RuntimeSceneLoadResult result;
		const auto splineFinished=FinishPcgSplineEdit();
		if (!splineFinished.success)
		{
			result.diagnostics.push_back({"pcg_spline_edit_incomplete",splineFinished.message});
			return result;
		}
		result.requestedMode = request.mode;
		result.contentRevision = m_SceneContentRevision;

		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!scene)
		{
			result.diagnostics.push_back({ "runtime_scene_unbound", "Runtime scene is not bound" });
			return result;
		}
		if (!device)
		{
			result.diagnostics.push_back({ "runtime_device_unbound", "Runtime render device is not bound" });
			return result;
		}
		if (request.document.Empty())
		{
			result.diagnostics.push_back({ "scene_document_empty", "Scene document snapshot is empty" });
			return result;
		}

		auto& project = Vans::VansProjectManager::Get();
		const auto sceneProject = project.CaptureSceneProjectContext();
		Vans::SceneDiagnostics diagnostics;
		const auto document = request.document.ValidateForProject(sceneProject, diagnostics);
		for (const auto& diagnostic : diagnostics)
		{
			result.diagnostics.push_back({
				diagnostic.severity == Vans::SceneDiagnosticSeverity::Error
					? "scene_document_invalid" : "scene_document_warning",
				diagnostic.propertyPointer.empty()
					? diagnostic.message : diagnostic.propertyPointer + ": " + diagnostic.message });
		}
		if (!document)
			return result;

		const auto& sceneDocument = document->Root();
		const auto& sceneSourcePath = document->SourcePath();
        std::vector<Vans::VansSceneTextureResourceRequest> textureReadmissions;
        std::vector<VansGraphics::VansPreparedProjectShaderReplacement> shaderReplacements;
        if (!m_RenderSystem || !m_RenderSystem->WaitForIdle())
        {
            result.diagnostics.push_back({"render_thread_idle_failed", "Render thread could not reach idle before scene load"});
            return result;
        }
		if (!scene->AreResourcesLoaded())
		{
			Vans::VansAssetDatabase* database = project.GetAssetDatabase();
			if (!database)
			{
				result.diagnostics.push_back({ "project_asset_database_unbound", "Project asset database is not available" });
				return result;
			}
			if (!scene->LoadProjectAssets(project, sceneDocument, sceneSourcePath, device))
			{
				result.diagnostics.push_back({ "project_resource_load_failed", "Project resources could not be loaded from the scene snapshot" });
				return result;
			}
		}
        else
        {
            if (!scene->EnsureProjectAssetDependencies(project, sceneDocument, sceneSourcePath,
                textureReadmissions, shaderReplacements))
            {
                result.diagnostics.push_back({"project_resource_load_failed", "Scene resource dependencies could not be loaded"});
                return result;
            }
        }

        VansGraphics::VansPreparedSceneContent prepared;
        std::string preparationError;
        if (!scene->PrepareSceneForRendering(*document, sceneProject, prepared, preparationError))
        {
            result.diagnostics.push_back({"scene_projection_failed",preparationError});
            return result;
        }

		// Scene preview sessions borrow Editor-scene animation nodes. End those
		// sessions before replacing the scene so a session cannot outlive its
		// target or restore state across the load boundary.
		if (scene->IsSceneReady() || scene->IsSceneSwitching())
		{
			ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, device);
		}
		for (AnimationPreviewSessionId previewId :
			CollectSceneAnimationPreviewSessions(m_AnimationPreviewSessionOwner->sessions))
		{
			DestroyAnimationPreview(previewId);
		}

		const VansGraphics::VansSceneLoadMode runtimeMode =
			request.mode == RuntimeSceneLoadMode::Runtime
				? VansGraphics::VansSceneLoadMode::Runtime
				: VansGraphics::VansSceneLoadMode::Editor;
		const auto pcgFinished = SelectPcgBrushTarget({}, false);
		if (!pcgFinished.success)
		{
			result.diagnostics.push_back({ "pcg_stroke_failed", pcgFinished.message });
			return result;
		}
		m_PcgSceneRecipeGuid.clear();
		m_PcgPreviewError.clear();
		m_EditorSceneQueryCache.reset();
		// All fallible preparation above runs with the old world intact. At
        // the replacement boundary pause is insufficient: join the last physics substep.
        if (request.playTransition)
        {
            VansEngine::VansPhysicsSystem::GetInstance().StopSimulation();
            ClearRuntimePhysicsStepCallback();
        }
        const VansGraphics::VansSceneLoadResult sceneLoad =
            scene->LoadSceneForRendering(prepared, sceneProject, device, runtimeMode, &shaderReplacements, true);
		if (!sceneLoad.m_Loaded || !scene->IsSceneReady())
		{
			result.finalState = scene->IsSceneReady()
				? RuntimeSceneLoadFinalState::Ready
				: RuntimeSceneLoadFinalState::Empty;
			result.diagnostics.push_back({
				"scene_build_failed",
				sceneLoad.m_Error.empty()
					? "Scene content could not be built and prepared for rendering"
					: sceneLoad.m_Error });
			return result;
		}

		result.success = true;
		result.finalState = RuntimeSceneLoadFinalState::Ready;
		scene->AdmitResidentTextureStreamsAtIdle(project, textureReadmissions);
		result.contentRevision = ++m_SceneContentRevision;
		if (const auto* settings = Vans::FindObjectField(sceneDocument, "settings"))
			if (const auto* vegetation = Vans::FindObjectField(*settings, "vegetation"))
				m_PcgSceneRecipeGuid = Vans::VansVegetationConfigCodec::ReadReferenceGuid(*vegetation);
		return result;
	}

	void EngineAPIImpl::UnloadRuntimeScene()
	{
		m_EditorSceneQueryCache.reset();
		const auto pcgFinished = SelectPcgBrushTarget({}, false);
		if (!pcgFinished.success) { VANS_LOG_ERROR("[PCG] " << pcgFinished.message); return; }
		m_PcgSceneRecipeGuid.clear();
		m_PcgPreviewError.clear();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return;

		if (auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device))
		{
			if (!m_RenderSystem || !m_RenderSystem->WaitForIdle())
			{
				VANS_LOG_ERROR("[RuntimeScene] Render thread failed to idle before unload.");
				return;
			}
			ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, device);
		}
		for (AnimationPreviewSessionId previewId :
			CollectSceneAnimationPreviewSessions(m_AnimationPreviewSessionOwner->sessions))
		{
			DestroyAnimationPreview(previewId);
		}

		if (scene->IsSceneReady() || scene->IsSceneSwitching())
			scene->UnloadScene(static_cast<VansGraphics::VansVKDevice*>(m_Device));
	}

	void EngineAPIImpl::UnloadRuntimeProjectResources()
	{
		m_EditorSceneQueryCache.reset();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!scene)
			return;

		if (!scene->AreResourcesLoaded() && !VansGraphics::VansShaderManager::Get().HasProjectShaderPrograms())
			return;
		if (m_RenderSystem)
		{
			if (!m_RenderSystem->WaitForIdle())
			{
				VANS_LOG_ERROR(
					"[RuntimeScene] Render thread failed to idle before project-resource unload.");
				return;
			}
		}
		else if (device && !device->WaitForDevice())
		{
			VANS_LOG_ERROR(
				"[RuntimeScene] Render device failed to idle before project-resource unload.");
			return;
		}
		scene->UnloadProjectResources(device);
	}

	VehicleDebugSnapshot EngineAPIImpl::GetVehicleDebugSnapshot() const
	{
		VehicleDebugSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* vehicle = scene ? scene->GetVehicle() : nullptr;
		if (!vehicle)
			return snapshot;

		snapshot.available = true;
		const physx::PxTransform bodyPose = vehicle->GetTransform();
		const physx::PxTransform chassisPose = bodyPose * vehicle->GetBodyBoxLocalPose();
		snapshot.chassis.center = ToEditorVec3(chassisPose.p);
		snapshot.chassis.axisX = ToEditorVec3(chassisPose.q.rotate(physx::PxVec3(1.0f, 0.0f, 0.0f)));
		snapshot.chassis.axisY = ToEditorVec3(chassisPose.q.rotate(physx::PxVec3(0.0f, 1.0f, 0.0f)));
		snapshot.chassis.axisZ = ToEditorVec3(chassisPose.q.rotate(physx::PxVec3(0.0f, 0.0f, 1.0f)));
		snapshot.chassis.halfExtents = ToEditorVec3(vehicle->GetBodyBoxHalfExtents());

		const VansEngine::VansVehicleTuning& tuning = vehicle->GetTuning();
		const physx::PxVec3 localLateral = VehicleAxisToPx(tuning.lateralAxis);
		const physx::PxVec3 localVertical = VehicleAxisToPx(tuning.verticalAxis);
		const physx::PxVec3 localLongitudinal = VehicleAxisToPx(tuning.longitudinalAxis);

		const std::uint32_t wheelCount = std::min<std::uint32_t>(vehicle->GetNumWheels(), 4u);
		snapshot.wheels.reserve(wheelCount);
		for (std::uint32_t wheelIndex = 0; wheelIndex < wheelCount; ++wheelIndex)
		{
			const physx::PxTransform wheelPose = vehicle->GetWheelWorldPose(wheelIndex);
			const float radius = vehicle->GetWheelRadius(wheelIndex);
			const physx::PxVec3 attachLocal = vehicle->GetSuspensionAttachmentLocal(wheelIndex);
			const physx::PxVec3 travelDir = vehicle->GetSuspensionTravelDir(wheelIndex);
			const float travel = vehicle->GetSuspensionTravelDist(wheelIndex);

			VehicleWheelDebugSnapshot wheel;
			wheel.center = ToEditorVec3(wheelPose.p);
			wheel.lateralAxis = ToEditorVec3(wheelPose.q.rotate(localLateral));
			wheel.verticalAxis = ToEditorVec3(wheelPose.q.rotate(localVertical));
			wheel.longitudinalAxis = ToEditorVec3(wheelPose.q.rotate(localLongitudinal));
			wheel.suspensionAttach = ToEditorVec3(bodyPose.transform(attachLocal));
			wheel.suspensionRayEnd = ToEditorVec3(bodyPose.transform(attachLocal + travelDir * (travel + radius)));
			wheel.radius = radius;
			wheel.halfWidth = vehicle->GetWheelHalfWidth(wheelIndex);
			snapshot.wheels.push_back(wheel);
		}

		return snapshot;
	}

	AnimationAssetBindingSnapshot EngineAPIImpl::GetAnimationAssetBinding(
		const std::string& entityGuid) const
	{
		AnimationAssetBindingSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || entityGuid.empty())
			return snapshot;

		for (auto* animNode : scene->GetAnimationNodes())
		{
			if (!animNode)
				continue;

			for (auto* renderNode : scene->GetAnimationRenderNodes(animNode))
			{
				if (!renderNode)
					continue;
				if (renderNode->m_EntityGuid == entityGuid ||
				    renderNode->m_ParentEntityGuid == entityGuid)
				{
					snapshot.available = true;
					Vans::VansAssetGuid animatorGuid;
					if (Vans::VansAssetGuid::TryParse(animNode->GetAnimatorAssetGuid(), animatorGuid))
					{
						if (const auto record = Vans::VansProjectManager::Get().FindAssetRecord(animatorGuid))
							snapshot.animatorAssetPath = (record->authoringPath.empty()
								? record->sourcePath : record->authoringPath).string();
					}
					snapshot.runtimeNodeName = animNode->GetName();
					return snapshot;
				}
			}
		}

		return snapshot;
	}

	VansAIDiagnosticsSnapshot EngineAPIImpl::GetAIDiagnosticsSnapshot() const
	{
		VansAIDiagnosticsSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		const Vans::VansAIWorld* aiWorld = scene ? scene->GetAIWorld() : nullptr;
		if (!aiWorld) return snapshot;

		const Vans::VansAIDiagnostics diagnostics = aiWorld->CaptureDiagnostics();
		snapshot.available = true;
		snapshot.totalAgents = diagnostics.totalAgents;
		snapshot.truncated = diagnostics.truncated;
		snapshot.agents.reserve(diagnostics.agents.size());
		for (const Vans::VansAIAgentDiagnostics& source : diagnostics.agents)
		{
			VansAIAgentDebugState agent;
			agent.entityGuid = source.entityGuid;
			agent.entityName = source.entityName;
			agent.initialized = source.initialized;
			agent.behaviorName = source.behaviorName;
			agent.currentState = source.currentState;
			agent.targetGuid = source.targetGuid;
			agent.targetName = source.targetName;
			agent.rawTargetVisible = source.rawTargetVisible;
			agent.targetVisible = source.targetVisible;
			agent.movementBlocked = source.movementBlocked;
			agent.commandedSpeed = source.commandedSpeed;
			agent.pathStatus = ToNavigationPathStatusLabel(source.pathStatus);
			agent.pathFailure = Vans::NavigationPathFailureName(source.pathFailure);
			agent.pathDiagnostic = source.pathDiagnostic;
			agent.lastPathRequestReason = ToAIPathRequestReasonLabel(
				source.lastPathRequestReason);
			agent.waypointCount = source.waypointCount;
			agent.waypointIndex = source.waypointIndex;
			agent.hasPatrolDestination = source.hasPatrolDestination;
			agent.patrolDestination = ToEditorVec3(source.patrolDestination);
			agent.lineOfSightTested = source.lineOfSight.tested;
			agent.lineOfSightBlocked = source.lineOfSight.blocked;
			agent.lineOfSightOrigin = ToEditorVec3(source.lineOfSight.origin);
			agent.lineOfSightTarget = ToEditorVec3(source.lineOfSight.target);
			agent.lineOfSightHit = source.lineOfSight.hitObject;
			agent.totalBlackboardEntries = source.blackboard.totalEntries;
			agent.blackboardTruncated = source.blackboard.truncated;
			agent.blackboard.reserve(source.blackboard.entries.size());
			for (const Vans::VansAIBlackboardDebugEntry& entry : source.blackboard.entries)
			{
				agent.blackboard.push_back(VansAIBlackboardDebugEntry{
					entry.name,
					ToAIValueTypeLabel(entry.type),
					FormatAIValue(entry.value),
					entry.lastWriter });
			}
			agent.diagnostic = source.diagnostic;
			snapshot.agents.push_back(std::move(agent));
		}
		return snapshot;
	}

	MotionMatchingDebugSnapshot EngineAPIImpl::GetMotionMatchingDebugSnapshot() const
	{
		MotionMatchingDebugSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return snapshot;

		for (auto* animNode : scene->GetAnimationNodes())
		{
			// 停用角色不会继续更新 Motion Matching，但其 Controller 仍保留最后一帧
			// 调试缓存。调试快照必须遵循 AnimationNode 的有效启用状态，否则角色
			// 切换后会继续在旧角色最后的位置绘制冻结的轨迹。
			if (!animNode || !animNode->IsEnabled())
				continue;

			auto* controller = animNode->IsRetargetEnabled()
				? animNode->GetRetargetSourceController()
				: animNode->GetController();
			if (!controller || !controller->IsMotionMatchingConfigured())
				continue;

			const auto* motionMatching = controller->GetMotionMatchingDebugData();
			if (!motionMatching || !motionMatching->enabled)
				continue;

			MotionMatchingDebugVisual visual;
			visual.runtimeNodeName = animNode->GetName();
			visual.retargetSource = animNode->IsRetargetEnabled();
			const auto& renderNodes = scene->GetAnimationRenderNodes(animNode);
			if (const auto* renderNode = renderNodes.empty() ? nullptr : renderNodes.front())
			{
				visual.entityGuid = renderNode->m_ParentEntityGuid.empty()
					? renderNode->m_EntityGuid
					: renderNode->m_ParentEntityGuid;
			}
			visual.rootPosition = ToEditorVec3(motionMatching->trajectoryOriginWorld);
			visual.actualVelocity = ToEditorVec3(motionMatching->actualVelocityWorld);
			visual.plannedVelocity = ToEditorVec3(motionMatching->plannedVelocityWorld);
			visual.desiredVelocity = ToEditorVec3(motionMatching->desiredVelocityWorld);
			visual.activeClipVelocity = ToEditorVec3(motionMatching->activeClipVelocityWorld);
			visual.selectedCandidateVelocity = ToEditorVec3(
				motionMatching->selectedCandidateVelocityWorld);
			visual.appliedRootMotionVelocity = ToEditorVec3(
				motionMatching->appliedRootMotionVelocityWorld);
			visual.rootMotionTargetVelocity = ToEditorVec3(
				motionMatching->rootMotionTargetVelocityWorld);
			visual.rootMotionReconciledVelocity = ToEditorVec3(
				motionMatching->rootMotionReconciledVelocityWorld);
			visual.moveInputLocal = ToEditorVec3(glm::vec3(
				motionMatching->moveInputLocal.x, 0.0f, motionMatching->moveInputLocal.y));
			visual.predictedPivotPosition = ToEditorVec3(motionMatching->predictedPivotPositionWorld);
			for (const auto& sample : motionMatching->trajectoryHistory)
				visual.historyPositions.push_back(ToEditorVec3(sample.positionWorld));
			for (const auto& sample : motionMatching->trajectoryFuture)
			{
				visual.futurePositions.push_back(ToEditorVec3(sample.positionWorld));
				visual.futureVelocities.push_back(ToEditorVec3(sample.velocityWorld));
			}
			visual.activeClip = motionMatching->activeClip;
			visual.selectedClip = motionMatching->selectedClip;
			visual.playbackRate = motionMatching->playbackRate;
			visual.querySpeed = motionMatching->querySpeed * 0.01f;
			visual.queryDirectionDegrees = glm::degrees(motionMatching->queryDirection);
			visual.directionChangeDegrees = motionMatching->directionChangeDegrees;
			visual.inputDirectionChangeDegrees = motionMatching->inputDirectionChangeDegrees;
			visual.facingDeltaDegrees = motionMatching->queryFacingDeltaDegrees;
			visual.currentFacingYawDegrees = motionMatching->currentFacingYawDegrees;
			visual.desiredFacingYawDegrees = motionMatching->desiredFacingYawDegrees;
			visual.desiredFacingYawRateDegreesPerSecond =
				motionMatching->desiredFacingYawRateDegreesPerSecond;
			visual.facingTurnState = motionMatching->facingTurnState;
			visual.facingTurnGateReason = motionMatching->facingTurnGateReason;
			visual.movementReferenceYaw = motionMatching->movementReferenceYaw;
			visual.movementReferenceYawRate = motionMatching->movementReferenceYawRate;
			visual.plannedFacingYaw = motionMatching->plannedFacingYaw;
			visual.steeringTargetFacingDeltaDegrees =
				motionMatching->steeringTargetFacingDeltaDegrees;
			visual.steeringAuthoredFacingDeltaDegrees =
				motionMatching->steeringAuthoredFacingDeltaDegrees;
			visual.steeringRequestedCorrectionDegrees =
				motionMatching->steeringRequestedCorrectionDegrees;
			visual.steeringAppliedCorrectionDegrees =
				motionMatching->steeringAppliedCorrectionDegrees;
			visual.steeringAppliedYawRateDegreesPerSecond =
				motionMatching->steeringAppliedYawRateDegreesPerSecond;
			visual.rootMotionTargetYawRateDegreesPerSecond =
				motionMatching->rootMotionTargetYawRateDegreesPerSecond;
			visual.rootMotionReconciledYawRateDegreesPerSecond =
				motionMatching->rootMotionReconciledYawRateDegreesPerSecond;
			visual.authoredRootYawDeltaDegrees = motionMatching->authoredRootYawDeltaDegrees;
			visual.appliedRootYawDeltaDegrees = motionMatching->appliedRootYawDeltaDegrees;
			visual.steeringActive = motionMatching->steeringActive;
			visual.steeringLimited = motionMatching->steeringLimited;
			visual.turnWarpActive = motionMatching->turnWarpActive;
			visual.turnWarpLimited = motionMatching->turnWarpLimited;
			visual.turnWarpNeedsReplan = motionMatching->turnWarpNeedsReplan;
			visual.turnWarpDisableReason = motionMatching->turnWarpDisableReason;
			visual.turnWarpReplanReason = motionMatching->turnWarpReplanReason;
			visual.turnWarpTargetDeltaDegrees =
				motionMatching->turnWarpTargetDeltaDegrees;
			visual.turnWarpAuthoredRemainingYawDegrees =
				motionMatching->turnWarpAuthoredRemainingYawDegrees;
			visual.turnWarpScaleRatio = motionMatching->turnWarpScaleRatio;
			visual.turnWarpResidualDegrees = motionMatching->turnWarpResidualDegrees;
			visual.turnWarpAppliedFrameCorrectionDegrees =
				motionMatching->turnWarpAppliedFrameCorrectionDegrees;
			visual.turnWarpAccumulatedAdditiveDegrees =
				motionMatching->turnWarpAccumulatedAdditiveDegrees;
			visual.turnWarpEndpointCost = motionMatching->turnWarpEndpointCost;
			visual.turnWarpMotionEndTimeSeconds =
				motionMatching->turnWarpMotionEndTimeSeconds;
			visual.turnWarpProfileIndex = motionMatching->turnWarpProfileIndex;
			visual.rootMotionReconciliationActive =
				motionMatching->rootMotionReconciliationActive;
			visual.currentCost = motionMatching->currentCost;
			visual.trajectoryCost = motionMatching->trajectoryCost;
			visual.poseCost = motionMatching->poseCost;
			visual.contactCost = motionMatching->contactCost;
			visual.pivotRequested = motionMatching->pivotRequested;
			visual.pivotDatabaseAvailable = motionMatching->pivotDatabaseAvailable;
			visual.hasPredictedPivot = motionMatching->hasPredictedPivot;
			visual.predictedPivotTime = motionMatching->predictedPivotTime;
			visual.motionConsumptionRatio = motionMatching->motionConsumptionRatio;
			visual.movementBlocked = motionMatching->movementBlocked;
			visual.urgentDirectionChange = motionMatching->urgentDirectionChange;
			visual.requestedMoveState = motionMatching->requestedMoveState;
			visual.effectiveMoveState = motionMatching->effectiveMoveState;
			visual.directionalStateFallback = motionMatching->directionalStateFallback;
			visual.facingTurnRequested = motionMatching->facingTurnRequested;
			visual.switches = motionMatching->switches;
			visual.activeDatabases = motionMatching->activeDatabases;
			for (const auto& candidate : motionMatching->topCandidates)
			{
				MotionMatchingDebugVisual::Candidate candidateDto;
				candidateDto.clipName = candidate.clipName;
				candidateDto.time = candidate.time;
				candidateDto.totalCost = candidate.totalCost;
				candidateDto.trajectoryCost = candidate.trajectoryCost;
				candidateDto.poseCost = candidate.poseCost;
				candidateDto.contactCost = candidate.contactCost;
				candidateDto.biasCost = candidate.biasCost;
				candidateDto.turnEndpointCost = candidate.turnEndpointCost;
				visual.topCandidates.push_back(std::move(candidateDto));
			}
			snapshot.visuals.push_back(visual);
		}

		snapshot.available = !snapshot.visuals.empty();
		return snapshot;
	}

	SceneSkeletonHierarchySnapshot EngineAPIImpl::GetSceneSkeletonHierarchy(
		const std::string& entityGuidFilter) const
	{
		SceneSkeletonHierarchySnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return snapshot;
		const Vans::VansRuntimeWorld* world = scene->GetRuntimeWorld();
		if (!world)
			return snapshot;
		const auto* storage = world->FindStorage<Vans::VansRuntimeAnimationComponent>(
			Vans::VansRuntimeComponentType_Animation);
		if (!storage)
			return snapshot;

		const auto& animations = storage->DenseData();
		const auto& headers = storage->Headers();
		for (std::size_t index = 0; index < animations.size() && index < headers.size(); ++index)
		{
			VansGraphics::VansAnimationNode* animationNode = animations[index].animationNode;
			const Vans::VansEntityRecord* owner = world->Entities().Get(headers[index].owner);
			if (!animationNode || !owner || (!entityGuidFilter.empty()
				&& owner->stableGuid != entityGuidFilter))
			{
				continue;
			}
			const VansGraphics::Skeleton& skeleton = animationNode->GetSkeleton();
			if (skeleton.bones.empty())
				continue;

			SceneSkeletonHierarchyRig rig;
			rig.entityGuid = owner->stableGuid;
			rig.animationComponentGuid = headers[index].stableGuid;
			rig.nodeName = animationNode->GetName();
			rig.skeletonGuid = skeleton.sourceSkeletonGuid;
			rig.skeletonSignature = skeleton.signature;
			rig.bones.reserve(skeleton.bones.size());
			for (const VansGraphics::BoneInfo& sourceBone : skeleton.bones)
			{
				SceneSkeletonHierarchyBone bone;
				bone.guid = sourceBone.guid;
				bone.name = sourceBone.name;
				bone.canonicalPath = sourceBone.canonicalPath;
				bone.parentIndex = sourceBone.parentIndex;
				rig.bones.push_back(std::move(bone));
			}
			if (const VansGraphics::VansAnimationController* controller =
				animationNode->GetController())
			{
				if (const VansGraphics::VansCompiledAnimationRig* animationRig =
					controller->GetAnimationRig())
				{
					rig.sockets.reserve(animationRig->sockets.size());
					for (const VansGraphics::VansCompiledRigSocket& sourceSocket :
						animationRig->sockets)
					{
						if (sourceSocket.boneIndex < 0 || sourceSocket.boneIndex >=
							static_cast<int>(skeleton.bones.size()))
						{
							continue;
						}
						SceneSkeletonHierarchySocket socket;
						socket.guid = sourceSocket.guid;
						socket.name = sourceSocket.name;
						socket.parentBoneIndex = sourceSocket.boneIndex;
						socket.boneGuid = skeleton.bones[
							static_cast<std::size_t>(sourceSocket.boneIndex)].guid;
						rig.sockets.push_back(std::move(socket));
					}
				}
			}
			snapshot.rigs.push_back(std::move(rig));
		}
		snapshot.available = !snapshot.rigs.empty();
		return snapshot;
	}

	SceneSkeletonNodePoseSnapshot EngineAPIImpl::GetSceneSkeletonNodePose(
		const SceneSkeletonNodePoseRequest& request) const
	{
		SceneSkeletonNodePoseSnapshot snapshot;
		snapshot.kind = request.kind;
		snapshot.entityGuid = request.entityGuid;
		snapshot.animationComponentGuid = request.animationComponentGuid;
		snapshot.anchorGuid = request.anchorGuid;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return snapshot;
		const Vans::VansRuntimeWorld* world = scene->GetRuntimeWorld();
		if (!world)
			return snapshot;
		const auto* storage = world->FindStorage<Vans::VansRuntimeAnimationComponent>(
			Vans::VansRuntimeComponentType_Animation);
		if (!storage)
			return snapshot;

		VansGraphics::VansAnimationNode* animationNode = nullptr;
		const auto& animations = storage->DenseData();
		const auto& headers = storage->Headers();
		for (std::size_t index = 0; index < animations.size() && index < headers.size(); ++index)
		{
			const Vans::VansEntityRecord* owner = world->Entities().Get(headers[index].owner);
			if (owner && owner->stableGuid == request.entityGuid
				&& headers[index].stableGuid == request.animationComponentGuid)
			{
				animationNode = animations[index].animationNode;
				break;
			}
		}
		if (!animationNode)
			return snapshot;

		const VansGraphics::Skeleton& skeleton = animationNode->GetSkeleton();
		const VansGraphics::VansAnimationController* controller = animationNode->GetController();
		if (skeleton.bones.empty())
			return snapshot;
		snapshot.skeletonGuid = skeleton.sourceSkeletonGuid;
		snapshot.skeletonSignature = skeleton.signature;

		std::vector<glm::mat4> fallbackGlobals;
		const std::vector<glm::mat4>* globals = nullptr;
		if (controller && controller->GetCachedGlobalTransforms().size() == skeleton.bones.size())
			globals = &controller->GetCachedGlobalTransforms();
		else
		{
			fallbackGlobals.assign(skeleton.bones.size(), glm::mat4(1.0f));
			auto accumulate = [&](int boneIndex)
			{
				if (boneIndex < 0 || boneIndex >= static_cast<int>(skeleton.bones.size()))
					return;
				const auto& bone = skeleton.bones[static_cast<std::size_t>(boneIndex)];
				fallbackGlobals[static_cast<std::size_t>(boneIndex)] = bone.parentIndex >= 0
					? fallbackGlobals[static_cast<std::size_t>(bone.parentIndex)] * bone.localTransform
					: bone.localTransform;
			};
			if (!skeleton.topologicalOrder.empty())
				for (const int boneIndex : skeleton.topologicalOrder) accumulate(boneIndex);
			else
				for (int boneIndex = 0; boneIndex < static_cast<int>(skeleton.bones.size()); ++boneIndex)
					accumulate(boneIndex);
			globals = &fallbackGlobals;
		}

		glm::mat4 ownerWorld(1.0f);
		const std::uint32_t transformId = animationNode->GetTransformID();
		if (Vans::VansTransformStore::IsAllocated(transformId))
			ownerWorld = Vans::VansTransformStore::Read(transformId).GetModelMatrix();
		const VansGraphics::VansSkeletonPoseView pose = controller
			? controller->GetFinalPoseView(skeleton) : VansGraphics::VansSkeletonPoseView{};
		if (pose.IsValid())
			snapshot.poseRevision = pose.revision;
		auto transformSnapshot = [](const glm::mat4& matrix, RuntimeTransformSpace space)
		{
			RuntimeTransformSnapshot result;
			Vans::VansLocalTransform transform;
			if (!Vans::VansLocalTransform::TryFromMatrix(matrix, transform))
				return result;
			result.available = true;
			result.space = space;
			result.position = ToEditorVec3(transform.position);
            result.rotation={transform.rotation.x,transform.rotation.y,transform.rotation.z,transform.rotation.w};
			result.scale = ToEditorVec3(transform.scale);
			return result;
		};

		if (request.kind == SceneSkeletonNodeKind::Bone)
		{
			const auto found = skeleton.boneGuidToIndex.find(request.anchorGuid);
			if (found == skeleton.boneGuidToIndex.end())
				return snapshot;
			const std::size_t boneIndex = static_cast<std::size_t>(found->second);
			const VansGraphics::BoneInfo& bone = skeleton.bones[boneIndex];
			const glm::mat4 local = pose.IsValid()
				? (*pose.localTransforms)[boneIndex] : bone.localTransform;
			const glm::mat4 model = (*globals)[boneIndex];
			snapshot.name = bone.name;
			snapshot.canonicalPath = bone.canonicalPath;
			snapshot.boneGuid = bone.guid;
			snapshot.localTransform = transformSnapshot(local, RuntimeTransformSpace::Local);
			snapshot.modelTransform = transformSnapshot(model, RuntimeTransformSpace::Model);
			snapshot.worldTransform = transformSnapshot(ownerWorld * model, RuntimeTransformSpace::World);
			snapshot.available = true;
		return snapshot;
		}

		if (!controller)
			return snapshot;
		const VansGraphics::VansCompiledAnimationRig* animationRig = controller->GetAnimationRig();
		if (!animationRig)
			return snapshot;
		for (const VansGraphics::VansCompiledRigSocket& socket : animationRig->sockets)
		{
			if (socket.guid != request.anchorGuid || socket.boneIndex < 0
				|| socket.boneIndex >= static_cast<int>(skeleton.bones.size()))
			{
				continue;
			}
			const std::size_t boneIndex = static_cast<std::size_t>(socket.boneIndex);
			const glm::mat4 model = (*globals)[boneIndex] * socket.localTransform;
			snapshot.name = socket.name;
			snapshot.boneGuid = skeleton.bones[boneIndex].guid;
			snapshot.localTransform = transformSnapshot(
				socket.localTransform, RuntimeTransformSpace::Local);
			snapshot.modelTransform = transformSnapshot(model, RuntimeTransformSpace::Model);
			snapshot.worldTransform = transformSnapshot(ownerWorld * model, RuntimeTransformSpace::World);
			snapshot.available = true;
			return snapshot;
		}
		return snapshot;
	}

    void EngineAPIImpl::SetParticleLightingView(std::uint32_t view)
    {
        auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
        if (scene && IsRuntimeSceneReady() && !IsRuntimeSceneSwitching())
            scene->GetPreparedParticles().RequestLightingView(view);
    }

	ParticleDebugSnapshot EngineAPIImpl::GetParticleDebugSnapshot() const
	{
		ParticleDebugSnapshot result;
		const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
		if (!scene || !IsRuntimeSceneReady() || IsRuntimeSceneSwitching()) return result;
        const auto draws=scene->GetPreparedParticles().Diagnostics();
        result.drawCount=draws.drawCount;
        result.droppedDraws=draws.droppedDraws;
        result.gpuBatches=draws.gpuBatches;
        result.poolSlots=draws.poolSlots;
        result.sortedPoints=draws.sortedPoints;
        result.indirectDraws=draws.indirectDraws;
        result.programPoints=draws.programPoints;
        result.gpuPoints=draws.gpuPoints;
        result.cpuExpandedPoints=draws.cpuExpandedPoints;
        result.unsupportedOutputs=draws.unsupportedOutputs;
        result.uploadBytes=draws.uploadBytes;
        result.allocatedBytes=draws.allocatedBytes;
        result.birthUploadBytes=draws.birthUploadBytes;
        result.prepareUs=draws.prepareMilliseconds*1000;
        result.usesProbeLighting=draws.probes;
        const auto& profiler=Vans::VansProfiler::Get();
        if (draws.gpuBatches && profiler.IsCaptureEnabled())
        {
            const auto& timeline=profiler.GetLatestGpuTimeline();
            if (timeline.gpuStatus==Vans::VansProfileGpuStatus::Complete)
                for (unsigned i=0;i<timeline.eventCount;++i)
                {
                    const auto& e=timeline.events[i];
                    if ((e.flags & Vans::ProfileEventFlagGpu) && std::string_view(e.name)=="Particle Batch")
                        result.gpuBatchUs=std::max(0.0,result.gpuBatchUs)+(e.endUs-e.startUs);
                }
        }
		const auto native = scene->CaptureParticleDebugSnapshot();
		result.available = true;
		result.sceneGeneration = scene->GetSceneObjectCollectionGeneration();
		result.totalPoints = native.totalPoints;
		result.capturedPoints = native.capturedPoints;
		result.totalEmitters = native.totalEmitters;
		result.truncated = native.truncated;
		for (const auto& source : native.emitters)
		{
			ParticleDebugEmitter emitter;
			emitter.instanceIndex = source.instance.index;
			emitter.instanceGeneration = source.instance.generation;
			emitter.emitterIndex = source.emitterIndex;
			emitter.effectName = source.effectName;
			emitter.emitterName = source.emitterName;
			for (const auto& sourceRibbon : source.ribbons)
			{
				ParticleRibbonSnapshot ribbon;
				ribbon.id = sourceRibbon.ribbonId;
				ribbon.hasSourceRoot = sourceRibbon.hasSourceRoot;
				for (const auto& point : sourceRibbon.points)
					ribbon.points.push_back({{point.position.x, point.position.y, point.position.z}, point.width, point.color.a, point.u, point.sequence});
				emitter.ribbons.push_back(std::move(ribbon));
			}
			result.emitters.push_back(std::move(emitter));
		}
		return result;
	}

	SkeletonDebugSnapshot EngineAPIImpl::GetSkeletonDebugSnapshot(const std::string& entityGuidFilter) const
	{
		SkeletonDebugSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return snapshot;

		struct RuntimeAnimationIdentity
		{
			std::string entityGuid;
			std::string componentGuid;
		};
		std::unordered_map<VansGraphics::VansAnimationNode*, RuntimeAnimationIdentity> runtimeIdentities;
		if (const Vans::VansRuntimeWorld* world = scene->GetRuntimeWorld())
		{
			const auto* storage = world->FindStorage<Vans::VansRuntimeAnimationComponent>(
				Vans::VansRuntimeComponentType_Animation);
			if (storage)
			{
				const auto& animations = storage->DenseData();
				const auto& headers = storage->Headers();
				for (std::size_t index = 0; index < animations.size() && index < headers.size(); ++index)
				{
					const Vans::VansEntityRecord* owner = world->Entities().Get(headers[index].owner);
					if (animations[index].animationNode && owner)
						runtimeIdentities[animations[index].animationNode] = {
							owner->stableGuid, headers[index].stableGuid };
				}
			}
		}

		auto matchesFilter = [&](VansGraphics::VansAnimationNode* animNode) -> bool
		{
			if (entityGuidFilter.empty())
				return true;
			if (!animNode)
				return false;
			for (auto* renderNode : scene->GetAnimationRenderNodes(animNode))
			{
				if (!renderNode)
					continue;
				if (renderNode->m_EntityGuid == entityGuidFilter ||
				    renderNode->m_ParentEntityGuid == entityGuidFilter)
				{
					return true;
				}
			}
			return false;
		};

		auto buildFallbackGlobals = [](const VansGraphics::Skeleton& skeleton)
		{
			std::vector<glm::mat4> globals(skeleton.bones.size(), glm::mat4(1.0f));
			auto applyBone = [&](int index)
			{
				if (index < 0 || index >= static_cast<int>(skeleton.bones.size()))
					return;
				const auto& bone = skeleton.bones[index];
				if (bone.parentIndex >= 0 && bone.parentIndex < static_cast<int>(globals.size()))
					globals[index] = globals[bone.parentIndex] * bone.localTransform;
				else
					globals[index] = bone.localTransform;
			};

			if (!skeleton.topologicalOrder.empty())
			{
				for (int index : skeleton.topologicalOrder)
					applyBone(index);
			}
			else
			{
				for (int index = 0; index < static_cast<int>(skeleton.bones.size()); ++index)
					applyBone(index);
			}
			return globals;
		};

		auto transformSnapshot = [](const glm::mat4& matrix, RuntimeTransformSpace space)
		{
			RuntimeTransformSnapshot result;
			Vans::VansLocalTransform transform;
			if (!Vans::VansLocalTransform::TryFromMatrix(matrix, transform))
				return result;
			result.available = true;
			result.space = space;
			result.position = ToEditorVec3(transform.position);
            result.rotation={transform.rotation.x,transform.rotation.y,transform.rotation.z,transform.rotation.w};
			result.scale = ToEditorVec3(transform.scale);
			return result;
		};

		auto appendRig = [&](
			VansGraphics::VansAnimationNode* animNode,
			const VansGraphics::Skeleton& skeleton,
			const VansGraphics::VansAnimationController* controller,
			const glm::mat4& ownerWorld,
			const std::string& role,
			bool retargetSource)
		{
			if (!animNode || skeleton.bones.empty())
				return;

			std::vector<glm::mat4> fallbackGlobals;
			const std::vector<glm::mat4>* globals = nullptr;
			if (controller && controller->GetCachedGlobalTransforms().size() == skeleton.bones.size())
				globals = &controller->GetCachedGlobalTransforms();
			else
			{
				fallbackGlobals = buildFallbackGlobals(skeleton);
				globals = &fallbackGlobals;
			}

			SkeletonDebugRigSnapshot rig;
			rig.nodeName = retargetSource ? animNode->GetName() + " Source" : animNode->GetName();
			rig.role = role;
			rig.retargetSource = retargetSource;
			rig.skeletonGuid = skeleton.sourceSkeletonGuid;
			rig.skeletonSignature = skeleton.signature;
			if (!retargetSource)
			{
				const auto identity = runtimeIdentities.find(animNode);
				if (identity != runtimeIdentities.end())
				{
					rig.entityGuid = identity->second.entityGuid;
					rig.animationComponentGuid = identity->second.componentGuid;
				}
			}
			const VansGraphics::VansSkeletonPoseView pose = controller
				? controller->GetFinalPoseView(skeleton) : VansGraphics::VansSkeletonPoseView{};
			if (pose.IsValid())
				rig.poseRevision = pose.revision;
			if (controller)
			{
				rig.currentState = controller->GetCurrentStateName();
				rig.currentTime = controller->GetCurrentPlayTime();
				rig.normalizedTime = controller->GetNormalizedTime();
				rig.playing = controller->GetPlaybackState() == VansGraphics::AnimationState::Playing;
				if (const auto* motionMatching = controller->GetMotionMatchingDebugData())
				{
					rig.activeClip = motionMatching->activeClip;
					rig.selectedClip = motionMatching->selectedClip;
				}
			}
			if (rig.entityGuid.empty())
			{
				const auto& renderNodes = scene->GetAnimationRenderNodes(animNode);
				if (auto* renderNode = renderNodes.empty() ? nullptr : renderNodes.front())
					rig.entityGuid = renderNode->m_ParentEntityGuid.empty()
						? renderNode->m_EntityGuid : renderNode->m_ParentEntityGuid;
			}
			rig.bones.reserve(skeleton.bones.size());

			for (size_t i = 0; i < skeleton.bones.size(); ++i)
			{
				const glm::mat4 boneWorld = ownerWorld * (*globals)[i];
				SkeletonDebugBoneSnapshot bone;
				bone.guid = skeleton.bones[i].guid;
				bone.name = skeleton.bones[i].name;
				bone.canonicalPath = skeleton.bones[i].canonicalPath;
				bone.parentIndex = skeleton.bones[i].parentIndex;
				const glm::mat4 localTransform = pose.IsValid()
					? (*pose.localTransforms)[i] : skeleton.bones[i].localTransform;
				bone.localTransform = transformSnapshot(localTransform, RuntimeTransformSpace::Local);
				bone.worldTransform = transformSnapshot(boneWorld, RuntimeTransformSpace::World);
				bone.worldPosition = ToEditorVec3(glm::vec3(boneWorld[3]));
				rig.bones.push_back(std::move(bone));
			}

			if (!retargetSource && controller)
			{
				if (const VansGraphics::VansCompiledAnimationRig* animationRig = controller->GetAnimationRig())
				{
					rig.sockets.reserve(animationRig->sockets.size());
					for (const VansGraphics::VansCompiledRigSocket& compiledSocket : animationRig->sockets)
					{
						if (compiledSocket.boneIndex < 0
							|| compiledSocket.boneIndex >= static_cast<int>(globals->size()))
							continue;
						SkeletonDebugSocketSnapshot socket;
						socket.guid = compiledSocket.guid;
						socket.name = compiledSocket.name;
						socket.parentBoneIndex = compiledSocket.boneIndex;
						socket.boneGuid = skeleton.bones[
							static_cast<std::size_t>(compiledSocket.boneIndex)].guid;
						socket.localTransform = transformSnapshot(
							compiledSocket.localTransform, RuntimeTransformSpace::Local);
						const glm::mat4 socketWorld = ownerWorld
							* (*globals)[static_cast<std::size_t>(compiledSocket.boneIndex)]
							* compiledSocket.localTransform;
						socket.worldTransform = transformSnapshot(
							socketWorld, RuntimeTransformSpace::World);
						rig.sockets.push_back(std::move(socket));
					}
				}
			}

			snapshot.rigs.push_back(std::move(rig));
		};

		for (auto* animNode : scene->GetAnimationNodes())
		{
			if (!animNode || !matchesFilter(animNode))
				continue;

			const VansGraphics::Skeleton& targetSkeleton = animNode->GetSkeleton();
			if (targetSkeleton.bones.empty())
				continue;

			glm::mat4 ownerWorld(1.0f);
			const uint32_t transformId = animNode->GetTransformID();
			if (Vans::VansTransformStore::IsAllocated(transformId))
				ownerWorld = Vans::VansTransformStore::Read(transformId).GetModelMatrix();

			appendRig(animNode, targetSkeleton, animNode->GetController(), ownerWorld, "Target", false);
			if (animNode->IsRetargetEnabled() && animNode->GetRetargetSourceController())
			{
				appendRig(animNode,
					animNode->GetRetargetSourceSkeleton(),
					animNode->GetRetargetSourceController(),
					animNode->GetRetargetSourceWorldTransform(ownerWorld),
					"Retarget Source",
					true);
			}
		}

		snapshot.available = !snapshot.rigs.empty();
		return snapshot;
	}

	AssetSkeletonSnapshot EngineAPIImpl::GetAssetSkeletonSnapshot(const std::string& assetGuid) const
	{
		AssetSkeletonSnapshot snapshot;
		snapshot.assetGuid = assetGuid;
		VansGraphics::Skeleton skeleton;
		if (!LoadAnimationPreviewSkeleton(
			assetGuid, skeleton, snapshot.sourcePath, snapshot.error))
			return snapshot;

		std::vector<glm::mat4> bindGlobals(skeleton.bones.size(), glm::mat4(1.0f));
		auto accumulate = [&](int index)
		{
			if (index < 0 || index >= static_cast<int>(skeleton.bones.size()))
				return;
			const auto& bone = skeleton.bones[index];
			if (bone.parentIndex >= 0 && bone.parentIndex < static_cast<int>(skeleton.bones.size()))
				bindGlobals[index] = bindGlobals[bone.parentIndex] * bone.localTransform;
			else
				bindGlobals[index] = bone.localTransform;
		};
		if (!skeleton.topologicalOrder.empty())
			for (int index : skeleton.topologicalOrder) accumulate(index);
		else
			for (int index = 0; index < static_cast<int>(skeleton.bones.size()); ++index) accumulate(index);

		snapshot.bones.reserve(skeleton.bones.size());
		for (std::size_t index = 0; index < skeleton.bones.size(); ++index)
		{
			const auto& source = skeleton.bones[index];
			AssetSkeletonBoneSnapshot bone;
			bone.name = source.name;
			bone.guid = source.guid;
			bone.canonicalPath = source.canonicalPath;
			for (const auto* key : { &source.name, &source.canonicalPath, &source.guid })
			{
				if (skeleton.FindBoneIndex(*key) == static_cast<int>(index))
				{
					bone.authoringKey = *key;
					break;
				}
			}
			bone.parentIndex = source.parentIndex;
			bone.bindPosition = ToEditorVec3(glm::vec3(bindGlobals[index][3]));
			snapshot.bones.push_back(std::move(bone));
		}
		snapshot.available = true;
		return snapshot;
	}

	AnimatorDocumentDecodeResult EngineAPIImpl::DecodeAnimatorDocument(
		const std::string& canonicalJson) const
	{
		return AnimationAuthoringBridge::DecodeAnimator(canonicalJson);
	}

	AnimatorDocumentEncodeResult EngineAPIImpl::EncodeAnimatorDocument(
		const AnimatorDocumentDTO& document) const
	{
		return AnimationAuthoringBridge::EncodeAnimator(document);
	}

	BoneMaskDocumentDecodeResult EngineAPIImpl::DecodeBoneMaskDocument(
		const std::string& canonicalJson) const
	{
		return AnimationAuthoringBridge::DecodeBoneMask(canonicalJson);
	}

	BoneMaskDocumentEncodeResult EngineAPIImpl::EncodeBoneMaskDocument(
		const VansBoneMaskDocumentDTO& document) const
	{
		return AnimationAuthoringBridge::EncodeBoneMask(document);
	}

	AnimationRigDocumentDecodeResult EngineAPIImpl::DecodeAnimationRigDocument(
		const std::string& canonicalJson) const
	{
		return AnimationAuthoringBridge::DecodeAnimationRig(canonicalJson);
	}

	AnimationRigDocumentEncodeResult EngineAPIImpl::EncodeAnimationRigDocument(
		const AnimationRigDocumentDTO& document) const
	{
		return AnimationAuthoringBridge::EncodeAnimationRig(document);
	}

	AnimationRigCompileResult EngineAPIImpl::CompileAnimationRigDocument(
		const std::string& canonicalJson) const
	{
		AnimationRigCompileResult result;
		VansGraphics::VansAnimationRigAsset asset;
		try
		{
			if (!VansGraphics::VansAnimationRigStorage::DeserializeFromJsonObject(
				nlohmann::json::parse(canonicalJson), asset, result.message))
				return result;
		}
		catch (const nlohmann::json::exception& error)
		{
			result.message = error.what();
			return result;
		}

		VansGraphics::Skeleton importedSkeleton;
		std::string sourcePath;
		if (!LoadAnimationPreviewSkeleton(asset.skeletonGuid, importedSkeleton, sourcePath, result.message))
			return result;
		VansGraphics::Skeleton skeleton;
		VansGraphics::VansCompiledAnimationRig rig;
		if (!VansGraphics::VansAnimationRigCompiler::BuildRuntimeSkeleton(asset, importedSkeleton, skeleton, result.message) ||
			!VansGraphics::VansAnimationRigCompiler::Compile(asset, skeleton, rig, result.message))
			return result;
		result.success = true;
		result.bones = skeleton.bones.size();
		result.virtualBones = skeleton.virtualBoneLinks.size();
		result.chains = rig.chains.size() + rig.splineChains.size();
		result.sockets = rig.sockets.size();
		result.skeletonName = std::filesystem::path(sourcePath).filename().u8string();
		return result;
	}

	RetargetProfileCompileResult EngineAPIImpl::CompileRetargetProfileDocument(
		const std::string& sourcePath, const std::string& canonicalJson,
		const VansSerializedValue* resolvedSceneDraft, const std::string& sceneDraftPath) const
	{
		using namespace VansGraphics;
		namespace fs = std::filesystem;
		RetargetProfileCompileResult result;
		VansRetargetProfileAsset profile;
		try
		{
			if (!VansRetargetProfileJsonCodec::Decode(
				nlohmann::json::parse(canonicalJson), profile, result.message))
				return result;
		}
		catch (const nlohmann::json::exception& error)
		{
			result.message = error.what();
			return result;
		}

		auto& project = VansProjectManager::Get();
		const auto asset = project.FindAssetRecordByPath(fs::u8path(sourcePath));
		if (!asset || asset->type != VansAssetType::RetargetProfile)
		{
			result.message = "Retarget Profile does not resolve in the current project";
			return result;
		}
		VansRetargetRuntimeDesc desc;
		desc.profileAssetGuid = asset->guid.ToString();
		desc.ApplyProfile(profile);
		std::set<std::tuple<std::string, std::string, std::string>> checked;
		const auto compileScene = [&](const VansSerializedValue& root, const std::string& label)
		{
			const auto* entities = FindObjectField(root, "entities");
			if (!entities || entities->kind != VansSerializedValue::Kind::Array)
				return true;
			for (const auto& entity : entities->arrayItems)
			{
				const auto animation = VansSceneAnimationComponentReader::ReadFromAuthoringEntity(entity);
				if (!animation || !animation->valid || !animation->enabled || !animation->retarget ||
					!animation->retarget->enabled || animation->retarget->profileGuid != desc.profileAssetGuid)
					continue;

				const auto& binding = *animation->retarget;
				const auto fail = [&](std::string reason)
				{
					result.message = label + " / " + ReadSerializedStringField(entity, "name") + ": " + reason;
					return false;
				};
				std::string error;
				const auto sourceAnimator = ResolveProjectAnimationObject<AnimatorAssetData>(
					binding.sourceAnimatorGuid, VansAssetType::AnimatorController, error);
				if (!sourceAnimator) return fail(std::move(error));
				std::string targetRigGuid = animation->rigGuid;
				if (targetRigGuid.empty())
				{
					const auto targetAnimator = ResolveProjectAnimationObject<AnimatorAssetData>(
						animation->animatorGuid, VansAssetType::AnimatorController, error);
					if (!targetAnimator) return fail(std::move(error));
					targetRigGuid = targetAnimator->animationRigGuid;
				}
				const auto& sourceRigGuid = sourceAnimator->animationRigGuid;
				if (!checked.emplace(binding.sourceModelGuid, sourceRigGuid, targetRigGuid).second)
					continue;

				const auto sourceRigAsset = ResolveProjectAnimationObject<VansAnimationRigAsset>(
					sourceRigGuid, VansAssetType::AnimationRig, error);
				if (!sourceRigAsset) return fail(std::move(error));
				const auto targetRigAsset = ResolveProjectAnimationObject<VansAnimationRigAsset>(
					targetRigGuid, VansAssetType::AnimationRig, error);
				if (!targetRigAsset) return fail(std::move(error));

				const auto buildSkeleton = [&](const std::string& modelGuid,
					const VansAnimationRigAsset& rig, Skeleton& skeleton)
				{
					Skeleton physical;
					std::string modelPath;
					return LoadAnimationPreviewSkeleton(modelGuid, physical, modelPath, error) &&
						VansAnimationRigCompiler::BuildRuntimeSkeleton(rig, physical, skeleton, error);
				};
				Skeleton sourceSkeleton, targetSkeleton;
				if (!buildSkeleton(binding.sourceModelGuid, *sourceRigAsset, sourceSkeleton))
					return fail("Source skeleton: " + error);
				if (!buildSkeleton(targetRigAsset->skeletonGuid, *targetRigAsset, targetSkeleton))
					return fail("Target skeleton: " + error);
				VansCompiledAnimationRig targetRig;
				if (!VansAnimationRigCompiler::Compile(*targetRigAsset, targetSkeleton, targetRig, error))
					return fail("Target Rig: " + error);
				VansRetargetProcessor processor;
				if (!processor.Build(sourceSkeleton, targetSkeleton, targetRig, desc, &error))
					return fail(error.empty() ? "Could not compile the Source -> Target map" : std::move(error));
				++result.bindings;
			}
			return true;
		};

		const auto rootPath = fs::u8path(project.GetProjectRootPath());
		const auto absoluteScene = [&](const std::string& path)
		{
			const auto scene = fs::u8path(path);
			return (scene.is_absolute() ? scene : rootPath / scene).lexically_normal();
		};
		const auto draftPath = sceneDraftPath.empty() ? fs::path{} : absoluteScene(sceneDraftPath);
		if (resolvedSceneDraft && !compileScene(*resolvedSceneDraft,
			draftPath.empty() ? "Scene draft" : draftPath.filename().u8string()))
			return result;

		std::set<fs::path> scenePaths;
		const auto& defaultScene = project.GetSceneManager().GetDefaultScenePath();
		if (!defaultScene.empty()) scenePaths.insert(absoluteScene(defaultScene));
		std::error_code scanError;
		fs::recursive_directory_iterator scan(rootPath / "Scenes", fs::directory_options::skip_permission_denied, scanError);
		for (const fs::recursive_directory_iterator end; scan != end && !scanError; scan.increment(scanError))
		{
			std::error_code entryError;
			auto ext = scan->path().extension().u8string();
			std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return std::tolower(ch); });
			if (ext == ".json" && scan->is_regular_file(entryError))
				scenePaths.insert(scan->path().lexically_normal());
		}

		const auto prefabLookup = VansPrefabResolver::FromRepository(project.GetAssetObjectRepository());
		for (const auto& scenePath : scenePaths)
		{
			if (resolvedSceneDraft && scenePath == draftPath) continue;
			SceneJson json;
			std::string error;
			if (!VansSceneFileStorage::ReadSceneDocument(scenePath, json, error)) continue;
			auto root = DecodeSerializedValueJson(json);
			if (FindObjectField(root, "prefabInstances"))
			{
				VansSerializedValue resolved;
				if (VansPrefabResolver::ResolveScene(root, prefabLookup, resolved, error))
					root = std::move(resolved);
			}
			if (!compileScene(root, scenePath.lexically_relative(rootPath).generic_u8string()))
				return result;
		}
		result.success = true;
		return result;
	}

	BoneMaskCompileResult EngineAPIImpl::CompileBoneMaskDocument(
		const VansBoneMaskDocumentDTO& document, const AssetSkeletonSnapshot& skeleton) const
	{
		return AnimationAuthoringBridge::CompileBoneMask(document, skeleton);
	}

	AnimationPreviewCreateResult EngineAPIImpl::CreateAnimationPreview(
		const AnimationPreviewCreateRequest& request)
	{
		AnimationPreviewCreateResult result;
		auto session = std::make_unique<AnimationPreviewSessionState>();
		session->id = m_AnimationPreviewSessionOwner->nextId++;
		session->targetKind = request.targetKind;
		if (request.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			if (!scene || !scene->IsSceneReady())
			{
				result.message = "Scene animation preview requires a loaded scene";
				return result;
			}
			if (scene->GetLoadMode() != VansGraphics::VansSceneLoadMode::Editor)
			{
				result.message = "Scene animation preview is only available outside Play mode";
				return result;
			}
			for (const auto& [id, existing] : m_AnimationPreviewSessionOwner->sessions)
			{
				if (existing && existing->targetKind ==
						AnimationPreviewTargetKind::SceneAnimationComponent &&
					existing->entityGuid == request.entityGuid &&
					existing->animationComponentGuid == request.animationComponentGuid)
				{
					result.message =
						"This Animation Component already has an active preview session";
					return result;
				}
			}
			VansGraphics::VansAnimationNode* node = ResolveSceneAnimationPreviewNode(
				scene, request.entityGuid, request.animationComponentGuid);
			if (!node || !node->GetCharacterMotionController())
			{
				result.message = "Scene Animation Component could not be resolved";
				return result;
			}
			if (request.animatorAssetGuid.empty())
			{
				result.message = "Scene animation preview requires an Animator asset";
				return result;
			}
			// Retarget is a property of the selected Scene Animation Component. A
			// retargeted target compiles the chosen Animator against its Source
			// Skeleton; a direct target compiles against its own Skeleton.
			const bool useRetarget = node->IsRetargetEnabled();
			const VansGraphics::Skeleton& compileSkeleton = useRetarget
				? node->GetRetargetSourceSkeleton() : node->GetSkeleton();
			auto previewController = CompileProjectAnimator(
				request.animatorAssetGuid, compileSkeleton,
				useRetarget ? VansGraphics::VansAnimatorRuntimeCompileMode::RetargetSource :
					VansGraphics::VansAnimatorRuntimeCompileMode::FullGraph, true,
				std::string{}, result.message);
			if (!previewController)
			{
				result.message = (useRetarget
					? "Selected Animator is incompatible with the Scene target's Retarget Source Skeleton: "
					: "Selected Animator is incompatible with the Scene target Skeleton: ")
					+ result.message;
				return result;
			}
			std::unique_ptr<VansGraphics::VansAnimGraph> selectedFinalComposition;
			bool compositionOnSource = false;
			bool selectedFinalCompositionAfterProcedural = false;
			if (useRetarget)
			{
				std::string selectedAssetError;
				const auto selectedAsset = ResolveProjectAnimationObject<VansGraphics::AnimatorAssetData>(
					request.animatorAssetGuid, Vans::VansAssetType::AnimatorController, selectedAssetError);
				if (!selectedAsset)
				{
					result.message = selectedAssetError;
					return result;
				}
				compositionOnSource = selectedAsset->composeBeforeRetarget;
				selectedFinalCompositionAfterProcedural = selectedAsset->finalCompositionAfterProcedural;
				if (const auto* finalGraph = !compositionOnSource ? selectedAsset->FindFinalCompositionGraph() : nullptr)
				{
					VansGraphics::VansAnimationController validation;
					if (!validation.SetFinalCompositionGraph(finalGraph->Clone(), selectedAssetError,
						selectedFinalCompositionAfterProcedural))
					{
						result.message = selectedAssetError;
						return result;
					}
					selectedFinalComposition = validation.CloneFinalCompositionGraph();
				}
			}
			if (!useRetarget)
			{
				// Direct preview still authors the selected Scene component's Rig,
				// not whichever compatible Rig happens to be referenced by the
				// selected Animator asset.
				VansGraphics::VansAnimationController* targetController =
					node->GetController();
				const VansGraphics::VansCompiledAnimationRig* targetRig =
					targetController ? targetController->GetAnimationRig() : nullptr;
				if (!targetController || !targetRig
					|| targetController->GetAnimationRigAssetGuid().empty())
				{
					result.message =
						"Scene Animation Component has no authorable target Animation Rig";
					return result;
				}
				std::string rigError;
				if (!previewController->ReplaceAnimationRig(*targetRig, rigError))
				{
					result.message =
						"Selected Animator cannot use the Scene target Animation Rig: "
						+ rigError;
					return result;
				}
				previewController->SetAnimationRigAssetGuid(
					targetController->GetAnimationRigAssetGuid());
			}
			if (!scene->BeginExternalAnimationEvaluation(node))
			{
				result.message =
					"Scene Animation Component is already owned by another Editor preview session";
				return result;
			}
			session->entityGuid = request.entityGuid;
			session->animationComponentGuid = request.animationComponentGuid;
			session->animatorAssetGuid = request.animatorAssetGuid;
			Vans::VansAssetGuid selectedAnimatorGuid;
			if (Vans::VansAssetGuid::TryParse(request.animatorAssetGuid, selectedAnimatorGuid))
			{
				if (const auto record = Vans::VansProjectManager::Get().FindAssetRecord(selectedAnimatorGuid))
					session->animatorAssetPath = (record->authoringPath.empty()
						? record->sourcePath : record->authoringPath).string();
			}
			session->sceneContentRevision = m_SceneContentRevision;
			session->originalPlaybackState = node->GetState();
			session->originalSpeed = node->GetSpeed();
			session->originalSceneStateCaptured = true;
			session->skeleton = compileSkeleton;
			session->originalTargetBindings = node->GetTargetBindings();
			if (useRetarget && node->GetController())
			{
				session->originalTargetPostProcess = node->GetController()->CloneTargetPostProcessGraph();
				session->originalFinalComposition = node->GetController()->CloneFinalCompositionGraph();
				session->originalFinalCompositionAfterProcedural = node->GetController()->IsFinalCompositionAfterProcedural();
				session->originalTargetParameters = node->GetController()->GetParameters();
			}
			bool controllerExchanged = false;
			if (useRetarget)
			{
				controllerExchanged = node->ExchangeRetargetSourceController(
					std::move(previewController), session->originalSceneController);
				session->replacedRetargetSourceController = controllerExchanged;
			}
			else
			{
				controllerExchanged = scene->ExchangeAnimationRuntimeController(
					node, std::move(previewController), session->originalSceneController);
			}
			if (!controllerExchanged || !session->originalSceneController)
			{
				scene->EndExternalAnimationEvaluation(node);
				result.message = "Scene Animation Component rejected the preview Animator";
				return result;
			}
			// Source 侧的图由同一 RetargetSource compiler 持有；不能按 Target 的骨架/clip 表执行。
			if (useRetarget && !compositionOnSource)
			{
				auto* targetController = node->GetController();
				if (selectedFinalComposition)
				{
					std::string graphError;
					if (!targetController->SetFinalCompositionGraph(
							std::move(selectedFinalComposition), graphError, selectedFinalCompositionAfterProcedural))
					{
						std::unique_ptr<VansGraphics::VansAnimationController> rejectedPreview;
						node->ExchangeRetargetSourceController(
							std::move(session->originalSceneController), rejectedPreview);
						scene->EndExternalAnimationEvaluation(node);
						result.message = graphError;
						return result;
					}
				}
				else targetController->ClearFinalCompositionGraph();
			}
			const AnimationPreviewWriteToken writeToken =
				MakeAnimationPreviewWriteToken(*session);
			m_AnimationPreviewSessionOwner->attachmentAuthoring.BeginSession(writeToken);
			std::string rigError;
			VansGraphics::VansAnimationController* targetController =
				node->GetController();
			if (!targetController || !m_AnimationPreviewSessionOwner->rigAuthoring.BeginSession(
				writeToken, *targetController, rigError))
			{
				if (rigError.empty())
					rigError = "target controller is unavailable";
				std::string ignoredAttachmentError;
				m_AnimationPreviewSessionOwner->attachmentAuthoring.EndSession(
					session->id, ignoredAttachmentError);
				std::unique_ptr<VansGraphics::VansAnimationController> rejectedPreview;
				const bool restored = session->replacedRetargetSourceController
					? node->ExchangeRetargetSourceController(
						std::move(session->originalSceneController), rejectedPreview)
					: scene->ExchangeAnimationRuntimeController(
						node, std::move(session->originalSceneController), rejectedPreview);
				scene->EndExternalAnimationEvaluation(node);
				result.message = restored
					? "Scene target Animation Rig is unavailable for Socket authoring: "
						+ rigError
					: "Scene preview rollback failed after Animation Rig initialization error";
				return result;
			}

			// A dedicated preview entity may keep its Renderer disabled so normal
			// Scene flow never sees it. Enable only the runtime render node here;
			// do not mutate entity/component flags or activate unrelated behavior.
			if (Vans::VansRuntimeWorld* world = scene->GetRuntimeWorld())
			{
				const Vans::VansEntityHandle targetEntity =
					world->Entities().FindByGuid(request.entityGuid);
				if (world->Entities().Get(targetEntity))
				{
					for (Vans::VansComponentHandle component :
						world->CollectComponentsInSubtree(targetEntity))
					{
						if (component.typeId != Vans::VansRuntimeComponentType_Render)
							continue;
						session->previewRenderComponents.emplace_back(
							component, world->IsComponentEffectivelyEnabled(component));
						scene->ApplyRuntimeComponentEnabled(component, true);
					}
				}
			}
			session->playing = true;
			session->speed = 1.0f;
			if (useRetarget)
				ApplyRetargetPreviewParameters(*session, *targetController, *node->GetCharacterMotionController());
			SetSceneAnimationPreviewSpeed(*node, session->speed);
			node->Play(scene->CreateAnimationFrameContext(*node, VansGraphics::VansAnimationEvaluationPurpose::EditorPreview));
			result.success = true;
			result.sessionId = session->id;
			if (useRetarget)
				result.retargetTargetAnimatorGuid = node->GetAnimatorAssetGuid();
			result.message = useRetarget
				? "Preview uses the Scene target's Retarget chain"
				: "Preview Animator matches the Scene target Skeleton directly";
			m_AnimationPreviewSessionOwner->sessions.emplace(session->id, std::move(session));
			return result;
		}

		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
		{
			result.message = "Runtime render device is not available for animation preview";
			return result;
		}
		session->modelGuid = request.previewModelGuid;
		std::filesystem::path modelPath;
		float scaleFactor = 1.0f;
		Vans::VansSkeletalMeshImportSettings importSettings;
		if (!ResolveAnimationPreviewModel(
			request.previewModelGuid, modelPath, scaleFactor,
			importSettings, result.message))
			return result;
		session->modelPath = modelPath.string();
		session->renderer = std::make_unique<VansGraphics::VansAnimationPreviewRenderer>();
		if (!m_RenderSystem)
		{
			result.message = "Render thread is not available for animation preview";
			return result;
		}
		if (!session->renderer->PrepareCpu(
			modelPath, scaleFactor, importSettings, result.message))
			return result;
		auto gpuState = std::make_shared<AnimationPreviewGpuTransactionState>();
		gpuState->operation = AnimationPreviewGpuTransactionState::Operation::Initialize;
		gpuState->renderer = session->renderer.get();
		gpuState->previewState = m_EditorPreviewRegistry.get();
		gpuState->sessionId = session->id;
		if (!m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<AnimationPreviewGpuTransaction>(gpuState)))
		{
			result.message = gpuState->error.empty()
				? "Render-thread animation preview initialization failed"
				: gpuState->error;
			return result;
		}
		session->skeleton = session->renderer->GetSkeleton();
		session->visualizationColors.resize(session->skeleton.bones.size(), glm::vec4(0.0f));
		session->texture = gpuState->texture;
		session->textureRegistration = gpuState->textureRegistration;
		if (!session->texture)
		{
			result.message = "Failed to register isolated animation preview texture";
			session->renderer.reset();
			return result;
		}
		result.success = true;
		result.sessionId = session->id;
		m_AnimationPreviewSessionOwner->sessions.emplace(session->id, std::move(session));
		return result;
	}

	AnimationPreviewUpdateResult EngineAPIImpl::UpdateAnimationPreviewDefinition(
		const AnimationPreviewDefinitionUpdate& update)
	{
		AnimationPreviewUpdateResult result;
		auto found = m_AnimationPreviewSessionOwner->sessions.find(update.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
		{
			result.message = "Animation preview session does not exist";
			return result;
		}
		AnimationPreviewSessionState& session = *found->second;
		if (update.revision < session.requestedRevision)
		{
			result.message = "Stale animation preview revision was ignored";
			result.acceptedRevision = session.requestedRevision;
			result.displayedRevision = session.displayedRevision;
			result.usingLastGoodDefinition = session.controller != nullptr;
			return result;
		}
		session.requestedRevision = update.revision;
		result.acceptedRevision = update.revision;

		VansGraphics::AnimatorAssetData asset;
		std::string compileError;
		try
		{
			const nlohmann::json root = nlohmann::json::parse(update.canonicalJson);
			if (!VansGraphics::VansAnimatorIO::DeserializeFromJsonObject(root, asset, compileError))
				throw std::runtime_error(compileError.empty() ? "Animator snapshot decode failed" : compileError);
		}
		catch (const std::exception& exception)
		{
			session.diagnostic = exception.what();
			result.message = session.diagnostic;
			result.displayedRevision = session.displayedRevision;
			result.usingLastGoodDefinition = session.controller != nullptr;
			return result;
		}

		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* sceneNode = session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent
			? ResolveSceneAnimationPreviewNode(scene, session.entityGuid, session.animationComponentGuid) : nullptr;
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent &&
			(!sceneNode || session.sceneContentRevision != m_SceneContentRevision))
		{
			result.message = "Scene preview target expired";
			return result;
		}
		const bool retarget = sceneNode && sceneNode->IsRetargetEnabled();
		std::optional<VansGraphics::AnimatorAssetData> targetDefinition;
		if (update.targetAnimatorCanonicalJson)
		{
			try
			{
				if (!retarget)
					throw std::runtime_error("Target Animator definition requires a retargeted Scene preview");
				const auto root = nlohmann::json::parse(*update.targetAnimatorCanonicalJson);
				targetDefinition.emplace();
				if (!VansGraphics::VansAnimatorIO::DeserializeFromJsonObject(root, *targetDefinition, compileError))
					throw std::runtime_error(compileError.empty() ? "Target Animator snapshot decode failed" : compileError);
			}
			catch (const std::exception& exception)
			{
				session.diagnostic = exception.what();
				result.message = session.diagnostic;
				result.displayedRevision = session.displayedRevision;
				result.usingLastGoodDefinition = sceneNode || session.controller != nullptr;
				return result;
			}
		}
		VansGraphics::VansAnimatorRuntimeCompileOptions options;
		options.mode = retarget ? VansGraphics::VansAnimatorRuntimeCompileMode::RetargetSource :
			VansGraphics::VansAnimatorRuntimeCompileMode::FullGraph;
		options.enableTargetPostProcess = !sceneNode || retarget;
		options.enableFinalComposition = !sceneNode || retarget;
		options.enableRootMotion = true;
		options.enableDebugMetrics = true;
		options.rigResolver = [](const std::string& guid, std::string& error)
		{
			return ResolveProjectAnimationObject<VansGraphics::VansAnimationRigAsset>(
				guid, Vans::VansAssetType::AnimationRig, error);
		};
		options.queryProfileResolver = [](const std::string& profile, std::uint32_t& mask, std::string& error)
		{
			return Vans::VansProjectManager::Get().GetProjectSettings()
				.ResolvePhysicsQueryProfile(profile, mask, error);
		};
		auto compiled = VansGraphics::VansAnimatorRuntimeCompiler::Compile(
			asset,
			session.skeleton,
			[](const VansGraphics::AnimatorClipRef& reference,
			   std::shared_ptr<const VansGraphics::VansAnimationClipAsset>& clip,
			   std::string& error)
			{
				clip = ResolveProjectAnimationObject<VansGraphics::VansAnimationClipAsset>(
					reference.assetGuid, Vans::VansAssetType::AnimationClip, error);
				return clip != nullptr;
			},
			ResolveAnimationPreviewMask,
			options,
			compileError);
		if (!compiled)
		{
			session.diagnostic = compileError;
			result.message = compileError;
			result.displayedRevision = session.displayedRevision;
			result.usingLastGoodDefinition = session.controller != nullptr;
			return result;
		}

		if (update.revision != session.requestedRevision)
		{
			result.message = "Animation preview compile result became stale";
			result.displayedRevision = session.displayedRevision;
			result.usingLastGoodDefinition = session.controller != nullptr;
			return result;
		}
		compiled->SetSpeed(session.speed);
		if (session.playing) compiled->Play();
		else compiled->Pause();
		if (sceneNode)
		{
			auto* target = sceneNode->GetController();
			if (!target)
			{
				result.message = "Scene animation controller is unavailable";
				return result;
			}
			std::unique_ptr<VansGraphics::VansAnimGraph> post;
			std::unique_ptr<VansGraphics::VansAnimGraph> composition;
			bool compositionAfterProcedural = asset.finalCompositionAfterProcedural;
			const auto* postAsset = retarget ? (targetDefinition ? &*targetDefinition : nullptr) : &asset;
			if (const auto* definition = postAsset ? postAsset->FindTargetPostProcessGraph() : nullptr)
				post = definition->Clone();
			if (retarget && asset.composeBeforeRetarget)
			{
				// 切回 Source 合成时恢复 Target 自己的资源关系，不能保留前一次转交的 Source 图。
				if (targetDefinition)
				{
					if (const auto* definition = targetDefinition->FindFinalCompositionGraph()) composition = definition->Clone();
					compositionAfterProcedural = targetDefinition->finalCompositionAfterProcedural;
				}
				else
				{
					if (session.originalFinalComposition) composition = session.originalFinalComposition->Clone();
					compositionAfterProcedural = session.originalFinalCompositionAfterProcedural;
				}
			}
			else if (const auto* definition = asset.FindFinalCompositionGraph()) composition = definition->Clone();
			// 在独立候选 Controller 上验证目标骨架图，通过后才交换会话实例。
			VansGraphics::VansAnimationController validation;
			const auto* targetRig = target->GetAnimationRig();
			if ((targetRig && (!validation.SetAnimationRig(*targetRig, options.queryProfileResolver, compileError)
				|| !validation.BindAnimationRigSkeleton(sceneNode->GetSkeleton(), compileError)))
				|| (post && !validation.SetTargetPostProcessGraph(std::move(post), compileError))
				|| (composition && !validation.SetFinalCompositionGraph(std::move(composition), compileError, compositionAfterProcedural)))
			{
				session.diagnostic = compileError;
				result.message = compileError;
				result.displayedRevision = session.displayedRevision;
				result.usingLastGoodDefinition = true;
				return result;
			}
			if (auto* current = ResolveAnimationPreviewController(session, scene))
			{
				std::string transferDiagnostic;
				compiled->TransferRuntimeStateFrom(*current, session.skeleton, transferDiagnostic);
			}
			std::unique_ptr<VansGraphics::VansAnimationController> previous;
			if (retarget)
			{
				if (!sceneNode->ExchangeRetargetSourceController(std::move(compiled), previous))
				{ result.message = "Source Animator exchange failed"; return result; }
				ApplyRetargetPreviewParameters(session, *target, *sceneNode->GetCharacterMotionController());
				if (targetDefinition)
				{
					post = validation.CloneTargetPostProcessGraph();
					if (post) target->SetTargetPostProcessGraph(std::move(post), compileError);
					else target->ClearTargetPostProcessGraph();
				}
				composition = validation.CloneFinalCompositionGraph();
				if (composition) target->SetFinalCompositionGraph(std::move(composition), compileError, compositionAfterProcedural);
				else target->ClearFinalCompositionGraph();
			}
			else
			{
				if (targetRig && !compiled->ReplaceAnimationRig(*targetRig, compileError))
				{ result.message = compileError; return result; }
				compiled->SetAnimationRigAssetGuid(target->GetAnimationRigAssetGuid());
				post = validation.CloneTargetPostProcessGraph();
				if (post && !compiled->SetTargetPostProcessGraph(std::move(post), compileError))
				{ result.message = compileError; return result; }
				composition = validation.CloneFinalCompositionGraph();
				if (composition && !compiled->SetFinalCompositionGraph(std::move(composition), compileError, compositionAfterProcedural))
				{ result.message = compileError; return result; }
				if (!scene->ExchangeAnimationRuntimeController(sceneNode, std::move(compiled), previous))
				{ result.message = "Target Animator exchange failed"; return result; }
			}
			sceneNode->Resume();
			scene->EvaluateExternalAnimationStep(sceneNode, 0.0f);
			session.displayedRevision = update.revision;
			session.slotHandles.clear();
			session.diagnostic.clear();
			result.success = true;
			result.displayedRevision = update.revision;
			return result;
		}
		session.controller = std::move(compiled);
		{
			std::string rigError;
			if (!m_AnimationPreviewSessionOwner->rigAuthoring.BeginSession(
				MakeAnimationPreviewWriteToken(session), *session.controller, rigError))
				session.diagnostic = std::move(rigError);
			else
				session.diagnostic.clear();
		}
		session.displayedRevision = update.revision;
		session.rootMotionPosition = glm::vec3(0.0f);
		session.rootMotionTrail.assign(1, glm::vec3(0.0f));
		session.slotHandles.clear();
		session.renderDirty = true;
		result.success = true;
		result.displayedRevision = update.revision;
		return result;
	}

	bool EngineAPIImpl::SetAnimationPreviewPlayback(const AnimationPreviewPlaybackRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
			return false;
		AnimationPreviewSessionState& session = *found->second;
		session.playing = request.playing;
		session.speed = std::clamp(request.speed, 0.0f, 8.0f);
		if (session.rootMotionMode != request.rootMotionMode)
		{
			session.rootMotionMode = request.rootMotionMode;
			session.rootMotionPosition = glm::vec3(0.0f);
			session.rootMotionTrail.assign(1, glm::vec3(0.0f));
			session.renderDirty = true;
		}
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			if (session.sceneContentRevision != m_SceneContentRevision)
			{
				session.diagnostic = "Scene preview target expired after scene reload";
				return false;
			}
			VansGraphics::VansAnimationNode* node = ResolveSceneAnimationPreviewNode(
				scene, session.entityGuid, session.animationComponentGuid);
			if (!node)
			{
				session.diagnostic = "Scene Animation Component no longer exists";
				return false;
			}
			session.diagnostic.clear();
			SetSceneAnimationPreviewSpeed(*node, session.speed);
			if (request.seek)
			{
				session.rootMotionPosition = glm::vec3(0.0f);
				session.rootMotionTrail.assign(1, glm::vec3(0.0f));
				if (!SeekSceneAnimationPreview(
					*scene, *node, request.seekSeconds, session.speed,
					session.rootMotionMode, session.rootMotionPosition,
					session.rootMotionTrail, session.diagnostic))
					return false;
				session.lastScenePoseRevision = node->GetFinalPoseView().revision;
			}
			// 暂停只冻结预览时钟，仍需重算编辑后的目标约束。
			if (node->GetState() == VansGraphics::AnimationState::Paused) node->Resume();
			else if (node->GetState() == VansGraphics::AnimationState::Stopped)
				node->Play(scene->CreateAnimationFrameContext(*node, VansGraphics::VansAnimationEvaluationPurpose::EditorPreview));
			return true;
		}

		if (!session.controller)
			return true;
		session.diagnostic.clear();
		session.controller->SetSpeed(session.speed);
		if (request.seek)
		{
			session.rootMotionPosition = glm::vec3(0.0f);
			session.rootMotionTrail.assign(1, glm::vec3(0.0f));
			if (!SeekIsolatedAnimationPreview(session, request.seekSeconds))
				return false;
		}
		if (request.playing)
		{
			if (session.controller->GetPlaybackState() == VansGraphics::AnimationState::Paused)
				session.controller->Resume();
			else if (session.controller->GetPlaybackState() == VansGraphics::AnimationState::Stopped)
				session.controller->Play();
		}
		else
			session.controller->Pause();
		return true;
	}

	bool EngineAPIImpl::SetAnimationPreviewParameter(const AnimationPreviewParameterValue& value)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(value.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second
			|| value.name.empty())
			return false;
		auto& session = *found->second;
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			if (session.sceneContentRevision != m_SceneContentRevision) return false;
			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			auto* node = ResolveSceneAnimationPreviewNode(scene, session.entityGuid, session.animationComponentGuid);
			if (!node || !AnimationPreviewParameterEditing::Apply(*node, value)) return false;
		}
		else
		{
			if (!session.controller || !AnimationPreviewParameterEditing::Apply(*session.controller, value)) return false;
			auto& controller = *session.controller;
			const bool paused = controller.GetPlaybackState() ==
				VansGraphics::AnimationState::Paused;
			if (paused) controller.Resume();
			controller.Update(0.0f, found->second->skeleton);
			if (paused) controller.Pause();
		}
		found->second->renderDirty = true;
		return true;
	}

	bool EngineAPIImpl::SwitchAnimationPreviewGraphSet(
		const AnimationPreviewGraphSetRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second
			|| request.graphSetId.empty())
			return false;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		VansGraphics::VansGraphSetSwitchResult result =
			VansGraphics::VansGraphSetSwitchResult::UnknownGraphSet;
		if (found->second->targetKind ==
			AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			if (VansGraphics::VansAnimationNode* node = ResolveSceneAnimationPreviewNode(
				scene, found->second->entityGuid,
				found->second->animationComponentGuid))
				result = node->SwitchGraphSet(request.graphSetId);
		}
		else if (found->second->controller)
			result = found->second->controller->SwitchGraphSet(request.graphSetId);
		const bool accepted = result == VansGraphics::VansGraphSetSwitchResult::Started
			|| result == VansGraphics::VansGraphSetSwitchResult::Completed
			|| result == VansGraphics::VansGraphSetSwitchResult::AlreadyActive
			|| result == VansGraphics::VansGraphSetSwitchResult::Queued;
		if (accepted) found->second->renderDirty = true;
		return accepted;
	}

	bool EngineAPIImpl::TriggerAnimationPreviewSlot(const AnimationPreviewSlotRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
			return false;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		VansGraphics::VansAnimationController* controller =
			ResolveAnimationPreviewController(*found->second, scene);
		if (!controller)
			return false;
		VansGraphics::VansSlotPlayRequest play;
		play.clipName = request.clipName;
		play.playRate = request.playRate;
		play.loopCount = request.loopCount;
		play.priority = request.priority;
		const VansGraphics::VansSlotPlaybackHandle handle =
			controller->PlaySlot(request.slotId, play);
		if (!handle)
			return false;
		found->second->slotHandles.push_back(handle);
		if (found->second->slotHandles.size() > 64)
			found->second->slotHandles.erase(found->second->slotHandles.begin(),
				found->second->slotHandles.begin() + 16);
		found->second->renderDirty = true;
		return true;
	}

	void EngineAPIImpl::TickAnimationPreview(AnimationPreviewSessionId sessionId, float deltaTime)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
			return;
		AnimationPreviewSessionState& session = *found->second;
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			VansGraphics::VansAnimationNode* node = ResolveSceneAnimationPreviewNode(
				scene, session.entityGuid, session.animationComponentGuid);
			if (!node || session.sceneContentRevision != m_SceneContentRevision)
			{
				session.diagnostic = "Scene animation preview target is no longer valid";
				return;
			}
			const auto begin = std::chrono::steady_clock::now();
			if (!scene->EvaluateExternalAnimationStep(
				node, session.playing ? std::max(deltaTime, 0.0f) : 0.0f))
			{
				session.diagnostic = "Scene rejected the Editor animation preview frame";
				return;
			}
			const auto end = std::chrono::steady_clock::now();
			session.lastUpdateMilliseconds =
				std::chrono::duration<float, std::milli>(end - begin).count();
			const std::uint64_t poseRevision = node->GetFinalPoseView().revision;
			if (session.playing && poseRevision != 0 &&
				poseRevision != session.lastScenePoseRevision &&
				session.rootMotionMode !=
					AnimationPreviewPlaybackRequest::RootMotionMode::InPlace)
			{
				AccumulateAnimationPreviewRootMotion(
					node->GetRootMotionDelta(), session.rootMotionPosition,
					session.rootMotionTrail);
			}
			session.lastScenePoseRevision = poseRevision;
			return;
		}
		if (!session.controller)
			return;
		const auto begin = std::chrono::steady_clock::now();
		session.controller->Update(
			session.playing ? std::max(deltaTime, 0.0f) : 0.0f,
			session.skeleton);
		if (session.playing
			&& session.rootMotionMode != AnimationPreviewPlaybackRequest::RootMotionMode::InPlace)
		{
			AccumulateAnimationPreviewRootMotion(
				session.controller->GetRootMotionDelta(),
				session.rootMotionPosition, session.rootMotionTrail);
		}
		const auto end = std::chrono::steady_clock::now();
		session.lastUpdateMilliseconds =
			std::chrono::duration<float, std::milli>(end - begin).count();

		session.renderAccumulator += std::max(deltaTime, 0.0f);
		if (session.renderer && (session.renderDirty || session.renderAccumulator >= (1.0f / 30.0f)))
		{
			const auto& layerInfo = session.controller->GetLayerRuntimeDebugInfo();
			if (session.visualizationColors.size() != session.skeleton.bones.size())
				session.visualizationColors.resize(session.skeleton.bones.size());
			std::fill(session.visualizationColors.begin(), session.visualizationColors.end(), glm::vec4(0.0f));
			static const glm::vec3 palette[] = {
				{ 0.35f, 0.80f, 0.96f }, { 0.96f, 0.58f, 0.24f },
				{ 0.70f, 0.40f, 0.94f }, { 0.30f, 0.86f, 0.52f },
				{ 0.96f, 0.34f, 0.48f }
			};
			for (std::size_t bone = 0; bone < session.visualizationColors.size(); ++bone)
			{
				std::size_t dominantLayer = 0;
				float dominantWeight = 0.0f;
				for (std::size_t layer = 1; layer < layerInfo.size(); ++layer)
				{
					const auto& weights = layerInfo[layer].boneWeights;
					const float weight = bone < weights.size() ? weights[bone] : 0.0f;
					if (weight >= dominantWeight && weight > 0.0001f)
					{
						dominantLayer = layer;
						dominantWeight = weight;
					}
				}
				if (dominantLayer > 0)
					session.visualizationColors[bone] = glm::vec4(
						palette[dominantLayer % (sizeof(palette) / sizeof(palette[0]))],
						std::clamp(0.35f + dominantWeight * 0.60f, 0.0f, 0.95f));
			}

			const glm::vec3 modelOffset =
				session.rootMotionMode == AnimationPreviewPlaybackRequest::RootMotionMode::VisualOffset
					? session.rootMotionPosition : glm::vec3(0.0f);
			std::string renderError;
			if (!session.renderer->RasterizeFrame(
				session.controller->GetBoneMatricesSSBO(),
				session.visualizationColors,
				modelOffset,
				session.view,
				renderError))
			{
				session.diagnostic = renderError;
			}
			else if (!m_RenderSystem)
			{
				session.diagnostic =
					"Render thread is not available for animation preview upload";
			}
			else
			{
				auto gpuState = std::make_shared<AnimationPreviewGpuTransactionState>();
				gpuState->operation = AnimationPreviewGpuTransactionState::Operation::Upload;
				gpuState->renderer = session.renderer.get();
				if (!m_RenderSystem->ExecuteRenderThreadTransaction(
					std::make_unique<AnimationPreviewGpuTransaction>(gpuState)))
				{
					session.diagnostic = gpuState->error.empty()
						? "Render-thread animation preview upload failed"
						: gpuState->error;
				}
			}
			if (session.diagnostic.empty() && !session.renderLogged)
			{
				const auto& stats = session.renderer->GetStats();
				VANS_LOG("[AnimationPreview] Isolated skinned model rendered: vertices="
					<< stats.vertexCount << " sampledTriangles=" << stats.renderedTriangleCount
					<< " texture=" << stats.width << "x" << stats.height
					<< " renderMs=" << stats.renderMilliseconds);
				session.renderLogged = true;
			}
			session.renderAccumulator = 0.0f;
			session.renderDirty = false;
		}
	}

	AnimationPreviewSnapshot EngineAPIImpl::GetAnimationPreviewSnapshot(
		AnimationPreviewSessionId sessionId) const
	{
		AnimationPreviewSnapshot snapshot;
		auto found = m_AnimationPreviewSessionOwner->sessions.find(sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
			return snapshot;
		AnimationPreviewSessionState& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		VansGraphics::VansAnimationNode* sceneNode = nullptr;
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			sceneNode = ResolveSceneAnimationPreviewNode(
				scene, session.entityGuid, session.animationComponentGuid);
			if (!sceneNode || session.sceneContentRevision != m_SceneContentRevision)
			{
				snapshot.available = true;
				snapshot.sceneTarget = true;
				snapshot.entityGuid = session.entityGuid;
				snapshot.animationComponentGuid = session.animationComponentGuid;
				snapshot.diagnostic = "Scene animation preview target expired";
				return snapshot;
			}
		}
		VansGraphics::VansAnimationController* controller =
			ResolveAnimationPreviewController(session, scene);
		VansGraphics::VansAnimationController* poseController = sceneNode
			? sceneNode->GetController() : controller;
		const VansGraphics::Skeleton* skeleton = sceneNode
			? &sceneNode->GetSkeleton() : &session.skeleton;
		snapshot.available = true;
		snapshot.compiled = controller != nullptr && poseController != nullptr;
		snapshot.playing = session.playing;
		snapshot.sceneTarget = sceneNode != nullptr;
		snapshot.entityGuid = session.entityGuid;
		snapshot.animationComponentGuid = session.animationComponentGuid;
		snapshot.speed = session.speed;
		snapshot.requestedRevision = session.requestedRevision;
		snapshot.displayedRevision = session.displayedRevision;
		snapshot.usingLastGoodDefinition = !sceneNode && session.controller
			&& session.displayedRevision != session.requestedRevision;
		snapshot.diagnostic = session.diagnostic;
		snapshot.lastUpdateMilliseconds = session.lastUpdateMilliseconds;
		if (controller)
		{
			if (controller->IsGraphSetTransitioning())
			{
				snapshot.seekSupported = false;
				snapshot.seekUnavailableReason =
					"Timeline seek waits for the active Graph Set transition to finish";
			}
			if (const VansGraphics::MotionMatchingDebugData* motionMatching =
				controller->GetMotionMatchingDebugData())
			{
				if (motionMatching->usedThisFrame)
				{
					snapshot.seekSupported = false;
					if (snapshot.seekUnavailableReason.empty())
						snapshot.seekUnavailableReason =
							"Motion Matching timeline seek is disabled because trajectory and turn-warp history require forward playback";
				}
			}
		}
		if (!sceneNode)
		{
			snapshot.modelTexture = session.texture;
			if (session.renderer && session.renderer->IsReady())
			{
				const auto& stats = session.renderer->GetStats();
				snapshot.modelRendered = session.texture != nullptr;
				snapshot.modelTextureWidth = stats.width;
				snapshot.modelTextureHeight = stats.height;
				snapshot.modelCenter = ToEditorVec3(session.renderer->GetModelCenter());
				snapshot.modelRadius = session.renderer->GetModelRadius();
				snapshot.modelVertexCount =
					static_cast<std::uint64_t>(stats.vertexCount);
				snapshot.modelTriangleCount =
					static_cast<std::uint64_t>(stats.renderedTriangleCount);
				snapshot.modelRenderMilliseconds = stats.renderMilliseconds;
			}
		}
		if (controller)
		{
			snapshot.frameScratchAllocations = static_cast<std::uint64_t>(
				controller->GetLastFrameScratchAllocations());
			snapshot.frameScratchAllocatedBytes = static_cast<std::uint64_t>(
				controller->GetLastFrameScratchAllocatedBytes());
		}

		std::vector<glm::mat4> globals(skeleton->bones.size(), glm::mat4(1.0f));
		if (poseController &&
			poseController->GetCachedGlobalTransforms().size() == skeleton->bones.size())
			globals = poseController->GetCachedGlobalTransforms();
		else
		{
			auto accumulate = [&](int index)
			{
				if (index < 0 || index >= static_cast<int>(skeleton->bones.size())) return;
				const auto& bone = skeleton->bones[index];
				globals[index] = bone.parentIndex >= 0
					&& bone.parentIndex < static_cast<int>(globals.size())
					? globals[bone.parentIndex] * bone.localTransform : bone.localTransform;
			};
			if (!skeleton->topologicalOrder.empty())
				for (int index : skeleton->topologicalOrder) accumulate(index);
			else
				for (int index = 0; index < static_cast<int>(skeleton->bones.size()); ++index)
					accumulate(index);
		}
		snapshot.bones.reserve(skeleton->bones.size());
		for (std::size_t index = 0; index < skeleton->bones.size(); ++index)
		{
			AnimationPreviewBoneSnapshot bone;
			bone.guid = skeleton->bones[index].guid;
			bone.name = skeleton->bones[index].name;
			bone.parentIndex = skeleton->bones[index].parentIndex;
			glm::vec3 position = glm::vec3(globals[index][3]);
			if (!sceneNode && session.rootMotionMode ==
				AnimationPreviewPlaybackRequest::RootMotionMode::VisualOffset)
				position += session.rootMotionPosition;
			bone.position = ToEditorVec3(position);
			snapshot.bones.push_back(std::move(bone));
		}
		snapshot.sockets = GetAnimationPreviewRigSnapshot(sessionId).sockets;
		if (sceneNode && !globals.empty())
		{
			glm::vec3 minimum(std::numeric_limits<float>::max());
			glm::vec3 maximum(std::numeric_limits<float>::lowest());
			for (const glm::mat4& transform : globals)
			{
				const glm::vec3 position(transform[3]);
				minimum = glm::min(minimum, position);
				maximum = glm::max(maximum, position);
			}
			const glm::vec3 center = (minimum + maximum) * 0.5f;
			snapshot.modelCenter = ToEditorVec3(center);
			snapshot.modelRadius = (std::max)(glm::length(maximum - center), 0.01f);
		}
		if (!controller)
			return snapshot;

		snapshot.currentTime = controller->GetCurrentPlayTime();
		snapshot.duration = controller->GetCurrentDuration();
		snapshot.normalizedTime = controller->GetNormalizedTime();
		snapshot.activeGraphSetId = controller->GetActiveGraphSetId();
		snapshot.incomingGraphSetId = controller->GetIncomingGraphSetId();
		snapshot.graphSetTransitionProgress =
			controller->GetGraphSetTransitionProgress();
		snapshot.rootMotionDelta = ToEditorVec3(controller->GetRootMotionDelta());
		snapshot.rootMotionPosition = ToEditorVec3(session.rootMotionPosition);
		snapshot.rootMotionTrail.reserve(session.rootMotionTrail.size());
		for (const glm::vec3& point : session.rootMotionTrail)
			snapshot.rootMotionTrail.push_back(ToEditorVec3(point));
		for (const auto& source : controller->GetLayerRuntimeDebugInfo())
		{
			AnimationPreviewLayerSnapshot layer;
			layer.id = source.id;
			layer.name = source.name;
			layer.state = source.state;
			layer.clip = source.clip;
			layer.weight = source.weight;
			layer.normalizedTime = source.normalizedTime;
			layer.enabled = source.enabled;
			layer.overlay = source.kind == VansGraphics::VansAnimationLayerKind::Overlay;
			layer.additive = source.blendMode == VansGraphics::VansLayerBlendMode::Additive;
			layer.evaluationMilliseconds = source.evaluationMilliseconds;
			layer.boneWeights = source.boneWeights;
			snapshot.layers.push_back(std::move(layer));
		}
		for (std::size_t boneIndex = 0; boneIndex < snapshot.bones.size(); ++boneIndex)
		{
			for (std::size_t layerIndex = 1; layerIndex < snapshot.layers.size(); ++layerIndex)
			{
				const auto& weights = snapshot.layers[layerIndex].boneWeights;
				const float weight = boneIndex < weights.size() ? weights[boneIndex] : 0.0f;
				if (weight >= snapshot.bones[boneIndex].dominantLayerWeight && weight > 0.0001f)
				{
					snapshot.bones[boneIndex].dominantLayerIndex = static_cast<int>(layerIndex);
					snapshot.bones[boneIndex].dominantLayerWeight = weight;
				}
			}
		}
		for (const auto& source : controller->GetSampledEvents())
		{
			AnimationPreviewEventSnapshot event;
			event.name = std::string(source.name);
			event.time = source.sourceTime;
			std::visit([&](const auto& payload)
			{
				using T = std::decay_t<decltype(payload)>;
				if constexpr (std::is_same_v<T, bool>) event.payload = payload ? "true" : "false";
				else if constexpr (std::is_same_v<T, std::int64_t>) event.payload = std::to_string(payload);
				else if constexpr (std::is_same_v<T, double>) event.payload = std::to_string(payload);
				else if constexpr (std::is_same_v<T, std::string>) event.payload = payload;
				else if constexpr (std::is_same_v<T, glm::vec3>)
					event.payload = std::to_string(payload.x) + ", " + std::to_string(payload.y) + ", " + std::to_string(payload.z);
			}, source.payload);
			snapshot.events.push_back(std::move(event));
		}
		for (const auto& source : controller->GetSampledCurves())
			if (source.present)
				snapshot.curves.push_back({ std::string(source.name), source.value });
		const VansGraphics::VansAnimationSyncState& sync = controller->GetSyncState();
		snapshot.syncValid = sync.valid;
		snapshot.syncMarkerId = sync.markerId;
		snapshot.syncNextMarkerId = sync.nextMarkerId;
		snapshot.syncPhase = sync.phase;
		for (const VansGraphics::VansSlotPlaybackHandle handle : session.slotHandles)
		{
			const VansGraphics::VansSlotPlaybackStatus status =
				controller->GetSlotStatus(handle);
			if (status.state == VansGraphics::VansSlotPlaybackState::Invalid)
				continue;
			AnimationPreviewSlotSnapshot slot;
			slot.handle = handle.value;
			slot.slotId = status.slotId;
			slot.clipName = status.clipName;
			slot.tag = status.tag;
			slot.state = AnimationPreviewSlotStateName(status.state);
			slot.playbackTime = status.playbackTime;
			slot.weight = status.weight;
			snapshot.slots.push_back(std::move(slot));
		}
		for (const VansGraphics::VansSlotLifecycleEvent& event :
			controller->GetSlotLifecycleEvents())
		{
			AnimationPreviewSlotEventSnapshot output;
			output.handle = event.handle.value;
			output.slotId = event.slotId;
			output.clipName = event.clipName;
			output.type = AnimationPreviewSlotEventName(event.type);
			snapshot.slotEvents.push_back(std::move(output));
		}
		return snapshot;
	}

	AnimationPreviewRigSnapshot EngineAPIImpl::GetAnimationPreviewRigSnapshot(
		AnimationPreviewSessionId sessionId) const
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
		{
			AnimationPreviewRigSnapshot snapshot;
			snapshot.diagnostic = "Animation preview session does not exist";
			return snapshot;
		}
		AnimationPreviewSessionState& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent
			&& session.sceneContentRevision != m_SceneContentRevision)
		{
			AnimationPreviewRigSnapshot snapshot;
			snapshot.sessionId = sessionId;
			snapshot.entityGuid = session.entityGuid;
			snapshot.animationComponentGuid = session.animationComponentGuid;
			snapshot.diagnostic = "Scene animation preview target expired";
			return snapshot;
		}
		AnimationPreviewRigContext context;
		VansGraphics::VansAnimationController* controller = nullptr;
		const VansGraphics::Skeleton* skeleton = nullptr;
		if (!ResolveAnimationPreviewRigContext(
			session, scene, context, controller, skeleton))
		{
			AnimationPreviewRigSnapshot snapshot;
			snapshot.sessionId = sessionId;
			snapshot.sceneContentRevision = session.sceneContentRevision;
			snapshot.entityGuid = session.entityGuid;
			snapshot.animationComponentGuid = session.animationComponentGuid;
			snapshot.diagnostic = "Animation preview Rig target is unavailable";
			return snapshot;
		}
		AnimationPreviewRigSnapshot snapshot =
			m_AnimationPreviewSessionOwner->rigAuthoring.GetSnapshot(
				context, *controller, *skeleton);
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent
			&& scene)
		{
			snapshot.bindingRevision = session.bindingRevision;
			if (auto* node = ResolveSceneAnimationPreviewNode(scene, session.entityGuid, session.animationComponentGuid))
			{
				if (node->GetController())
					if (const auto* records = node->GetController()->GetProceduralDebugRecords())
						for (const auto& record : *records)
							if (!record.diagnostic.empty()) snapshot.constraintDiagnostics.push_back(record.diagnostic);
				for (const auto& binding : node->GetTargetBindings())
				{
					AnimationTargetBindingDTO item{ binding.id, binding.targetEntityGuid, {} };
					if (auto* controller = node->GetController())
						for (const auto& target : controller->GetAnimationExternalInput().targets)
							if (target.id == binding.id) item.diagnostic = target.diagnostic;
					snapshot.targetBindings.push_back(std::move(item));
				}
			}
			snapshot.attachments =
				m_AnimationPreviewSessionOwner->attachmentAuthoring.GetSnapshots(
					MakeAnimationPreviewWriteToken(session), *scene, session.entityGuid,
					session.animationComponentGuid, snapshot.attachmentRevision);
			for (auto& socket : snapshot.sockets)
			{
				socket.attachmentCount = static_cast<std::size_t>(std::count_if(
					snapshot.attachments.begin(), snapshot.attachments.end(),
					[&](const auto& attachment)
					{
						return attachment.parent.kind == RuntimeParentKind::Socket
							&& attachment.parent.anchorGuid == socket.guid;
					}));
			}
		}
		return snapshot;
	}

	std::vector<AnimationPreviewSceneEntitySnapshot>
	EngineAPIImpl::QueryAnimationPreviewSceneEntities(
		AnimationPreviewSessionId sessionId) const
	{
		std::vector<AnimationPreviewSceneEntitySnapshot> entities;
		auto found = m_AnimationPreviewSessionOwner->sessions.find(sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second
			|| found->second->targetKind !=
				AnimationPreviewTargetKind::SceneAnimationComponent
			|| found->second->sceneContentRevision != m_SceneContentRevision)
		{
			return entities;
		}
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		const Vans::VansRuntimeWorld* world = scene ? scene->GetRuntimeWorld() : nullptr;
		if (!world)
			return entities;

		for (const VansScriptObject* object : scene->GetSceneObjects())
		{
			if (!object || object->m_EntityGuid.empty()
				|| object->m_EntityGuid == found->second->entityGuid
				|| !Vans::VansTransformStore::IsAllocated(object->m_TransformID))
			{
				continue;
			}
			const Vans::VansEntityHandle handle =
				world->Entities().FindByGuid(object->m_EntityGuid);
			const Vans::VansEntityRecord* entity = world->Entities().Get(handle);
			entities.push_back({
				object->m_EntityGuid,
				object->m_ObjectName.empty() ? object->m_EntityGuid : object->m_ObjectName,
				object->m_ModelAssetGuid,
				entity ? entity->hierarchyActive : false });
		}
		std::sort(entities.begin(), entities.end(),
			[](const auto& lhs, const auto& rhs)
			{
				if (lhs.name != rhs.name) return lhs.name < rhs.name;
				return lhs.entityGuid < rhs.entityGuid;
			});
		return entities;
	}

	AnimationPreviewRigEditResult EngineAPIImpl::SetAnimationPreviewRigDefinition(const AnimationPreviewRigDefinitionRequest& request)
	{
		AnimationPreviewRigEditResult result;
		auto found=m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if(found==m_AnimationPreviewSessionOwner->sessions.end() || !found->second) return result;
		auto& session=*found->second;
		if(session.targetKind==AnimationPreviewTargetKind::SceneAnimationComponent &&
			session.sceneContentRevision!=m_SceneContentRevision)
		{result.message="Scene preview target expired";return result;}
		const auto encoded=EncodeAnimationRigDocument(request.document);
		if(!encoded.success){result.message=encoded.message;return result;}
		AnimationPreviewRigContext context;
		VansGraphics::VansAnimationController* controller = nullptr;
		const VansGraphics::Skeleton* skeleton = nullptr;
		if (!ResolveAnimationPreviewRigContext(
			session, static_cast<VansGraphics::VansScene*>(m_Scene),
			context, controller, skeleton))
		{
			result.message = "Animation preview Rig target is unavailable";
			return result;
		}
		result = m_AnimationPreviewSessionOwner->rigAuthoring.SetDefinition(
			context, *controller, *skeleton, request.expectedRigRevision,
			encoded.canonicalJson);
		if (result.success)
		{
			session.renderDirty = true;
			session.diagnostic.clear();
		}
		return result;
	}

	AnimationPreviewRigEditResult EngineAPIImpl::SetAnimationPreviewRigSocketTransform(
		const AnimationPreviewRigSocketTransformRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
		{
			AnimationPreviewRigEditResult result;
			result.message = "Animation preview session does not exist";
			return result;
		}
		AnimationPreviewSessionState& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		AnimationPreviewRigContext context;
		VansGraphics::VansAnimationController* controller = nullptr;
		const VansGraphics::Skeleton* skeleton = nullptr;
		AnimationPreviewRigEditResult result;
		if (!ResolveAnimationPreviewRigContext(
			session, scene, context, controller, skeleton))
		{
			result.message = "Animation preview Rig target is unavailable";
			return result;
		}
		result = m_AnimationPreviewSessionOwner->rigAuthoring.SetSocketTransform(
			context, *controller, *skeleton, request);
		if (result.success)
		{
			session.renderDirty = true;
			session.diagnostic.clear();
		}
		else
			session.diagnostic = result.message;
		return result;
	}

	AnimationPreviewRigEditResult EngineAPIImpl::SetAnimationPreviewRigAttachmentProfile(
		const AnimationPreviewRigAttachmentProfileRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
		{
			AnimationPreviewRigEditResult result;
			result.message = "Animation preview session does not exist";
			return result;
		}
		AnimationPreviewSessionState& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		AnimationPreviewRigContext context;
		VansGraphics::VansAnimationController* controller = nullptr;
		const VansGraphics::Skeleton* skeleton = nullptr;
		AnimationPreviewRigEditResult result;
		if (!ResolveAnimationPreviewRigContext(
			session, scene, context, controller, skeleton))
		{
			result.message = "Animation preview Rig target is unavailable";
			return result;
		}
		result = m_AnimationPreviewSessionOwner->rigAuthoring.SetAttachmentProfile(
			context, *controller, *skeleton, request);
		if (result.success)
		{
			session.renderDirty = true;
			session.diagnostic.clear();
		}
		else
			session.diagnostic = result.message;
		return result;
	}

	AnimationRigDocumentDecodeResult EngineAPIImpl::GetAnimationPreviewWorkingRigDocument(
		AnimationPreviewSessionId sessionId) const
	{
		std::string canonicalJson;
		std::string error;
		if (!m_AnimationPreviewSessionOwner->rigAuthoring.GetWorkingCanonicalJson(
			sessionId, canonicalJson, error))
		{
			AnimationRigDocumentDecodeResult result;
			result.message = std::move(error);
			return result;
		}
		return AnimationAuthoringBridge::DecodeAnimationRig(canonicalJson);
	}

	AnimationPreviewRigEditResult EngineAPIImpl::SetAnimationPreviewTargetBindings(
		const AnimationPreviewTargetBindingsRequest& request)
	{
		AnimationPreviewRigEditResult result;
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second) return result;
		auto& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* node = ResolveSceneAnimationPreviewNode(scene, session.entityGuid, session.animationComponentGuid);
		if (!node || session.sceneContentRevision != m_SceneContentRevision ||
			request.expectedRevision != session.bindingRevision)
		{ result.message = "Scene target or binding revision expired"; return result; }
		std::unordered_set<std::string> ids;
		std::vector<VansGraphics::VansAnimationTargetBinding> bindings;
		for (const auto& item : request.bindings)
		{
			Vans::VansAssetGuid guid;
			if (item.id.empty() || !ids.insert(item.id).second ||
				!Vans::VansAssetGuid::TryParse(item.targetEntityGuid, guid))
			{ result.message = "Binding IDs must be unique; target requires a Scene Entity GUID"; return result; }
			bindings.push_back({ item.id, item.targetEntityGuid });
		}
		node->SetTargetBindings(std::move(bindings));
		result.success = true;
		result.acceptedRevision = ++session.bindingRevision;
		result.message = "Transform target bindings applied to preview";
		return result;
	}

	bool EngineAPIImpl::AdoptAnimationPreviewSceneChanges(const AnimationPreviewSceneAdoptRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second) return false;
		auto& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* node = ResolveSceneAnimationPreviewNode(scene, session.entityGuid, session.animationComponentGuid);
		if (!node || session.sceneContentRevision != m_SceneContentRevision) return false;
		const auto adopt = m_AnimationPreviewSessionOwner->attachmentAuthoring.PrepareSavedTransforms(
			MakeAnimationPreviewWriteToken(session), request.expectedAttachmentRevision,
			*scene, request.savedTransformEntities);
		if (!adopt) return false;
		adopt();
		session.originalTargetBindings = node->GetTargetBindings();
		return true;
	}

	AnimationPreviewAttachmentEditResult EngineAPIImpl::SetAnimationPreviewAttachmentTransform(
		const AnimationPreviewAttachmentTransformRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second
			|| found->second->targetKind != AnimationPreviewTargetKind::SceneAnimationComponent)
			return { false, 0, {}, "Attachment preview transform requires a Scene target" };
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || found->second->sceneContentRevision != m_SceneContentRevision)
			return { false, 0, {}, "Attachment preview Scene target expired" };
		auto result = m_AnimationPreviewSessionOwner->attachmentAuthoring.SetTransform(
			MakeAnimationPreviewWriteToken(*found->second),
			request, *scene, found->second->entityGuid,
			found->second->animationComponentGuid);
		found->second->diagnostic = result.success ? std::string{} : result.message;
		return result;
	}

	AnimationPreviewAttachmentEditResult EngineAPIImpl::SetAnimationPreviewAttachmentBinding(
		const AnimationPreviewAttachmentBindingRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second
			|| found->second->targetKind != AnimationPreviewTargetKind::SceneAnimationComponent)
			return { false, 0, {}, "Attachment binding requires a Scene target" };
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || found->second->sceneContentRevision != m_SceneContentRevision)
			return { false, 0, {}, "Attachment preview Scene target expired" };
		auto result = m_AnimationPreviewSessionOwner->attachmentAuthoring.SetBinding(
			MakeAnimationPreviewWriteToken(*found->second),
			request, *scene, found->second->entityGuid,
			found->second->animationComponentGuid);
		found->second->diagnostic = result.success ? std::string{} : result.message;
		return result;
	}

	AnimationPreviewSavePreparation EngineAPIImpl::PrepareAnimationPreviewSave(
		const AnimationPreviewSaveRequest& request)
	{
		const auto failure = [](std::string message)
		{
			AnimationPreviewSavePreparation failed;
			failed.message = std::move(message);
			return failed;
		};
		const auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
			return failure("Animation preview session does not exist");
		auto& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		const bool sceneTarget = session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent;
		if (sceneTarget && session.sceneContentRevision != m_SceneContentRevision)
			return failure("Animation preview Scene target expired");
		auto* controller = ResolveAnimationPreviewPoseController(session, scene);
		if (!controller)
			return failure("Animation Rig save target is unavailable");

		const auto token = MakeAnimationPreviewWriteToken(session);
		auto result = m_AnimationPreviewSessionOwner->rigAuthoring.PrepareSave(
			token, request.expectedRigRevision, *controller);
		if (!result.commit)
			return result;

		std::function<void()> commitScene;
		if (request.scene)
		{
			auto* node = sceneTarget
				? ResolveSceneAnimationPreviewNode(scene, session.entityGuid, session.animationComponentGuid)
				: nullptr;
			if (!node || request.scene->sessionId != request.sessionId)
				return failure("Animation setup save target is unavailable");
			auto commitTransforms = m_AnimationPreviewSessionOwner->attachmentAuthoring.PrepareSavedTransforms(
				token, request.scene->expectedAttachmentRevision, *scene, request.scene->savedTransformEntities);
			if (!commitTransforms)
				return failure("Animation attachment revision or target expired");
			commitScene = [&session, bindings = node->GetTargetBindings(),
				commitTransforms = std::move(commitTransforms)]() mutable
			{
				commitTransforms();
				session.originalTargetBindings = std::move(bindings);
			};
		}

		using PreparedRig = VansGraphics::VansAnimationController::PreparedRigReplacement;
		std::shared_ptr<PreparedRig> suspendedRig;
		if (result.rigDirty && sceneTarget && !session.replacedRetargetSourceController &&
			session.originalSceneController)
		{
			std::string error;
			auto prepared = session.originalSceneController->PrepareAnimationRigReplacement(
				*controller->GetAnimationRig(), error);
			if (!prepared)
				return failure("Suspended Scene controller rejected the Rig: " + error);
			suspendedRig = std::make_shared<PreparedRig>(std::move(*prepared));
		}
		result.commit = [&session, commitRig = std::move(result.commit), commitScene = std::move(commitScene),
			suspendedRig = std::move(suspendedRig), rigGuid = controller->GetAnimationRigAssetGuid()]() mutable
		{
			if (suspendedRig)
			{
				session.originalSceneController->CommitAnimationRigReplacement(std::move(*suspendedRig));
				session.originalSceneController->SetAnimationRigAssetGuid(std::move(rigGuid));
			}
			commitRig();
			if (commitScene) commitScene();
		};
		return result;
	}

	void EngineAPIImpl::DestroyAnimationPreview(AnimationPreviewSessionId sessionId)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end()) return;
		if (found->second && found->second->targetKind ==
			AnimationPreviewTargetKind::SceneAnimationComponent)
		{
			AnimationPreviewSessionState& session = *found->second;
			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			VansGraphics::VansAnimationNode* node =
				session.originalSceneStateCaptured &&
				session.sceneContentRevision == m_SceneContentRevision
					? ResolveSceneAnimationPreviewNode(
							scene, session.entityGuid, session.animationComponentGuid)
					: nullptr;
			std::string attachmentRestoreError;
			const bool attachmentsRestored = node
				? m_AnimationPreviewSessionOwner->attachmentAuthoring.EndSession(
					sessionId, *scene, attachmentRestoreError)
				: m_AnimationPreviewSessionOwner->attachmentAuthoring.EndSession(
					sessionId, attachmentRestoreError);
			if (!attachmentsRestored)
			{
				VANS_LOG_ERROR("[AnimationPreview] Failed to restore attachment preview state: "
					<< attachmentRestoreError);
			}
			if (node && node->GetController()) node->GetController()->ClearTargetPostProcessGraph();
			std::string rigRestoreError;
			const bool rigRestored = node && node->GetController()
				? m_AnimationPreviewSessionOwner->rigAuthoring.EndSession(
					sessionId, *node->GetController(), rigRestoreError)
				: m_AnimationPreviewSessionOwner->rigAuthoring.EndSession(
					sessionId, rigRestoreError);
			if (!rigRestored)
			{
				VANS_LOG_ERROR("[AnimationPreview] Failed to restore last-good Animation Rig: "
					<< rigRestoreError);
			}
			if (node)
			{
				std::unique_ptr<VansGraphics::VansAnimationController> previewController;
				node->SetTargetBindings(session.originalTargetBindings);
				if (session.replacedRetargetSourceController && node->GetController())
				{
					std::string graphError;
					node->GetController()->ReplaceParameters(std::move(session.originalTargetParameters));
					if (session.originalTargetPostProcess)
						node->GetController()->SetTargetPostProcessGraph(std::move(session.originalTargetPostProcess), graphError);
					else node->GetController()->ClearTargetPostProcessGraph();
					if (session.originalFinalComposition)
						node->GetController()->SetFinalCompositionGraph(std::move(session.originalFinalComposition), graphError,
							session.originalFinalCompositionAfterProcedural);
					else node->GetController()->ClearFinalCompositionGraph();
				}
				const bool controllerRestored = session.replacedRetargetSourceController
					? node->ExchangeRetargetSourceController(
						std::move(session.originalSceneController), previewController)
					: scene->ExchangeAnimationRuntimeController(
						node, std::move(session.originalSceneController), previewController);
				if (!controllerRestored)
				{
					VANS_LOG_ERROR("[AnimationPreview] Failed to restore the Scene Animation controller");
				}
				SetSceneAnimationPreviewSpeed(*node, session.originalSpeed);
				switch (session.originalPlaybackState)
				{
				case VansGraphics::AnimationState::Playing:
				case VansGraphics::AnimationState::Blending:
					break;
				case VansGraphics::AnimationState::Paused:
					node->Pause();
					break;
				case VansGraphics::AnimationState::Stopped:
				default:
					node->Stop();
					break;
				}
				scene->EndExternalAnimationEvaluation(node);
				if (controllerRestored && session.reloadAnimationOnStop)
				{
					std::string reloadError;
					if (!ReloadSceneAnimationDefinitions(reloadError, node))
						VANS_LOG_WARN("[AnimationPreview] " << reloadError);
				}
				if (Vans::VansRuntimeWorld* world = scene->GetRuntimeWorld())
				{
					for (const auto& [component, enabled] :
						session.previewRenderComponents)
					{
						if (world->GetComponentHeader(component))
							scene->ApplyRuntimeComponentEnabled(component, enabled);
					}
				}
			}
		}
		else if (found->second)
		{
			std::string ignoredRigError;
			m_AnimationPreviewSessionOwner->rigAuthoring.EndSession(
				sessionId, ignoredRigError);
			auto gpuState = std::make_shared<AnimationPreviewGpuTransactionState>();
			gpuState->operation = AnimationPreviewGpuTransactionState::Operation::Destroy;
			gpuState->previewState = m_EditorPreviewRegistry.get();
			gpuState->texture = found->second->texture;
			gpuState->textureRegistration = found->second->textureRegistration;
			gpuState->ownedRenderer = std::move(found->second->renderer);
			found->second->texture = nullptr;
			found->second->textureRegistration = 0;
			if (!m_RenderSystem || !m_RenderSystem->ExecuteRenderThreadTransaction(
				std::make_unique<AnimationPreviewGpuTransaction>(gpuState)))
			{
				VANS_LOG_ERROR("[AnimationPreview] Render-thread destruction failed.");
			}
		}
		m_AnimationPreviewSessionOwner->sessions.erase(found);
	}

	std::shared_ptr<Vans::VansTerrainAuthoringSession>
	EngineAPIImpl::EnsureTerrainAuthoringSession(std::string& error) const
	{
		error.clear();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		VansGraphics::VansTerrain* terrain = GetRuntimeTerrain(scene);
		if (!terrain || !terrain->GetAssetGuid().IsValid())
		{
			error = "Scene has no editable terrain asset";
			return {};
		}
		const auto& runtimeSnapshot = terrain->GetAssetSnapshot();
		if (m_TerrainAuthoringSession && m_TerrainRuntimeSnapshot.lock() == runtimeSnapshot)
			return m_TerrainAuthoringSession;

		auto& project = Vans::VansProjectManager::Get();
		const auto record = project.FindAssetRecord(terrain->GetAssetGuid());
		const auto asset = project.GetAssetObjectRepository()
			.ResolveLatest<Vans::VansTerrainAsset>(terrain->GetAssetGuid());
		if (!record || record->type != Vans::VansAssetType::Terrain || !asset)
		{
			error = "Terrain asset is not indexed or has no memory snapshot";
			return {};
		}
		std::array<std::filesystem::path, 3> imagePaths;
		const std::array<Vans::VansAssetGuid, 3> imageGuids{
			asset->heightmap, asset->splatmaps[0], asset->splatmaps[1] };
		for (std::size_t index = 0; index < imageGuids.size(); ++index)
		{
			const auto imageRecord = project.FindAssetRecord(imageGuids[index]);
			if (!imageRecord || imageRecord->type != Vans::VansAssetType::Texture ||
				imageRecord->state == Vans::VansAssetState::Missing)
			{
				error = "Terrain image dependency is missing: " + imageGuids[index].ToString();
				return {};
			}
			imagePaths[index] = imageRecord->sourcePath;
		}
		const auto session = Vans::VansTerrainAuthoringSession::Open(
			*record, asset, std::move(imagePaths),
			project.GetAssetObjectRepository(), error);
		if (!session)
			return {};
		m_TerrainAuthoringSession = session;
		m_TerrainRuntimeSnapshot = runtimeSnapshot;
		return session;
	}

	VansTerrainInteraction EngineAPIImpl::GetTerrainInteraction() const
	{
		const auto* scene=static_cast<const VansGraphics::VansScene*>(m_Scene);
		return scene?scene->GetTerrainInteraction():VansTerrainInteraction{};
	}
	TerrainEditorOperationResult EngineAPIImpl::ApplyTerrainInteraction(const VansTerrainInteraction& input)
	{
		TerrainEditorOperationResult result;
		auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady()) {result.message="No active Terrain scene";return result;}
		result.success=scene->SetTerrainInteraction(input,result.message);
		return result;
	}

	TerrainSettingsSnapshot EngineAPIImpl::GetTerrainSettings() const
	{
		TerrainSettingsSnapshot snapshot;
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session)
			return snapshot;
		const Vans::VansTerrainAssetSettings& settings = session->WorkingAsset().settings;
		snapshot.available = true;
		snapshot.tessellationEnabled = settings.tessellationEnabled;
		snapshot.tessellationDistance = settings.tessellationDistance;
		snapshot.maxTessellationLevel = settings.maxTessellationLevel;
		snapshot.tessellationTargetPixels = settings.tessellationTargetPixels;
		snapshot.heightDetailEnabled = settings.heightDetailEnabled;
		snapshot.heightDetailStrength = settings.heightDetailStrength;
		snapshot.heightDetailFadeStart = settings.heightDetailFadeStart;
		snapshot.ambientOcclusionFloor = settings.ambientOcclusionFloor;
		snapshot.terrainSize = settings.terrainSize;
		snapshot.lodBaseDistance = settings.lodBaseDistance;
		snapshot.lodRangeRatio = settings.lodRangeRatio;
		snapshot.morphStartRatio = settings.morphStartRatio;
		snapshot.wetAlbedoScale = settings.wetSurface.albedoScale;
		snapshot.wetRoughness = settings.wetSurface.roughness;
		snapshot.puddleNoiseScaleMeters = settings.puddle.scaleMeters;
		snapshot.puddleNoiseDetailScale = settings.puddle.detailScale;
		snapshot.puddleNoiseThreshold = settings.puddle.threshold;
		snapshot.puddleNoiseSoftness = settings.puddle.softness;
		snapshot.puddleNoiseStrength = settings.puddle.strength;
		snapshot.puddleNoiseSeed = settings.puddle.seed;
		snapshot.rvtEnabled = settings.rvt.enabled;
		snapshot.rvtTexelsPerMeter = settings.rvt.texelsPerMeter;
		return snapshot;
	}

	TerrainRvtDiagnosticsSnapshot EngineAPIImpl::GetTerrainRvtDiagnostics() const
	{
		TerrainRvtDiagnosticsSnapshot snapshot;
		const auto* terrain = GetRuntimeTerrain(static_cast<VansGraphics::VansScene*>(m_Scene));
		const auto diagnostics = terrain ? terrain->GetRvtDiagnostics() : nullptr;
		if (!diagnostics)
			return snapshot;
		snapshot.available = true;
		snapshot.requested = diagnostics->requested;
		snapshot.effective = diagnostics->effective;
		snapshot.generation = diagnostics->generation;
		snapshot.frameIndex = diagnostics->frameIndex;
		snapshot.worldSize = diagnostics->worldSize;
		snapshot.basePagesPerAxis = diagnostics->basePagesPerAxis;
		snapshot.mipCount = diagnostics->mipCount;
		snapshot.capacity = diagnostics->capacity;
		snapshot.decalBasePagesPerAxis = diagnostics->decalBasePagesPerAxis;
		snapshot.decalMipCount = diagnostics->decalMipCount;
		snapshot.decalCapacity = diagnostics->decalCapacity;
		snapshot.decalPageExtent = diagnostics->decalPageExtent;
		snapshot.decalAtlasColumns = diagnostics->decalAtlasColumns;
		snapshot.decalEvicted = diagnostics->decalEvicted;
		snapshot.feedbackFrame = diagnostics->feedbackFrame;
		snapshot.feedbackBaseRequests = diagnostics->feedbackBaseRequests;
		snapshot.feedbackPcgRequests = diagnostics->feedbackPcgRequests;
		snapshot.feedbackBaseDropped = diagnostics->feedbackBaseDropped;
		snapshot.feedbackPcgDropped = diagnostics->feedbackPcgDropped;
		snapshot.queued = diagnostics->queued;
		snapshot.built = diagnostics->built;
		snapshot.evicted = diagnostics->evicted;
		snapshot.routedSplineDecals = diagnostics->routedSplineDecals;
		snapshot.allocatedBytes = diagnostics->allocatedBytes;
		snapshot.message = diagnostics->message;
		const auto projectPages = [](const auto& source, auto& target, auto& resident)
		{
			target.reserve(source.size());
			for (const auto& page : source)
			{
				TerrainRvtPageState state = TerrainRvtPageState::Absent;
				if (page.state == VansGraphics::TerrainRvtPageState::Queued)
					state = TerrainRvtPageState::Queued;
				else if (page.state == VansGraphics::TerrainRvtPageState::Ready)
				{
					state = TerrainRvtPageState::Ready;
					++resident;
				}
				target.push_back({page.mip, page.x, page.z, page.physicalSlot, state,
					page.requested, page.mapped, page.contributorCount, page.demandPixels});
			}
		};
		projectPages(diagnostics->pages, snapshot.pages, snapshot.baseResidentPages);
		projectPages(diagnostics->decalPages, snapshot.decalPages, snapshot.decalResidentPages);
		snapshot.decalRoutedPages = static_cast<std::uint32_t>(std::count_if(
			snapshot.decalPages.begin(), snapshot.decalPages.end(), [](const auto& page) { return page.mapped; }));
		return snapshot;
	}

	void EngineAPIImpl::ApplyTerrainRuntimeSettings(const TerrainSettingsSnapshot& settings)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* terrain = GetRuntimeTerrain(scene);
		if (!terrain)
			return;

		terrain->SetTessellationEnabled(settings.tessellationEnabled);
		terrain->SetTessellationDistance(settings.tessellationDistance);
		terrain->SetMaxTessellationLevel(settings.maxTessellationLevel);
		terrain->SetTessellationTargetPixels(settings.tessellationTargetPixels);
		terrain->SetHeightDetailEnabled(settings.heightDetailEnabled);
		terrain->SetHeightDetailStrength(settings.heightDetailStrength);
		terrain->SetHeightDetailFadeStart(settings.heightDetailFadeStart);
		terrain->SetAmbientOcclusionFloor(settings.ambientOcclusionFloor);
		terrain->SetLodBaseDistance(settings.lodBaseDistance);
		terrain->SetLodRangeRatio(settings.lodRangeRatio);
		terrain->SetMorphStartRatio(settings.morphStartRatio);
		Vans::VansTerrainPuddleSettings puddle;
		puddle.scaleMeters = settings.puddleNoiseScaleMeters;
		puddle.detailScale = settings.puddleNoiseDetailScale;
		puddle.threshold = settings.puddleNoiseThreshold;
		puddle.softness = settings.puddleNoiseSoftness;
		puddle.strength = settings.puddleNoiseStrength;
		puddle.seed = settings.puddleNoiseSeed;
		terrain->SetWetSurfaceResponse(
			settings.wetAlbedoScale,
			settings.wetRoughness);
		terrain->SetPuddleResponse(puddle);
		terrain->SetRvtSettings(Vans::VansTerrainRvtSettings{
			settings.rvtEnabled, settings.rvtTexelsPerMeter});
	}

	TerrainEditorOperationResult EngineAPIImpl::ApplyTerrainSettings(
		const TerrainSettingsSnapshot& settings)
	{
		TerrainEditorOperationResult result;
		if (m_PlayState != EnginePlayState::Edit)
		{
			result.message = "Terrain settings can be edited only in Edit mode";
			return result;
		}
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session)
		{
			result.message = std::move(error);
			return result;
		}
		Vans::VansTerrainAssetSettings updated = session->WorkingAsset().settings;
		updated.tessellationEnabled = settings.tessellationEnabled;
		updated.tessellationDistance = settings.tessellationDistance;
		updated.maxTessellationLevel = settings.maxTessellationLevel;
		updated.tessellationTargetPixels = settings.tessellationTargetPixels;
		updated.heightDetailEnabled = settings.heightDetailEnabled;
		updated.heightDetailStrength = settings.heightDetailStrength;
		updated.heightDetailFadeStart = settings.heightDetailFadeStart;
		updated.ambientOcclusionFloor = settings.ambientOcclusionFloor;
		updated.lodBaseDistance = settings.lodBaseDistance;
		updated.lodRangeRatio = settings.lodRangeRatio;
		updated.morphStartRatio = settings.morphStartRatio;
		updated.wetSurface.albedoScale = settings.wetAlbedoScale;
		updated.wetSurface.roughness = settings.wetRoughness;
		updated.puddle.scaleMeters = settings.puddleNoiseScaleMeters;
		updated.puddle.detailScale = settings.puddleNoiseDetailScale;
		updated.puddle.threshold = settings.puddleNoiseThreshold;
		updated.puddle.softness = settings.puddleNoiseSoftness;
		updated.puddle.strength = settings.puddleNoiseStrength;
		updated.puddle.seed = settings.puddleNoiseSeed;
		updated.rvt.enabled = settings.rvtEnabled;
		updated.rvt.texelsPerMeter = settings.rvtTexelsPerMeter;
		if (!session->ApplyDefinition(updated, error))
		{
			result.message = std::move(error);
			return result;
		}
		ApplyTerrainRuntimeSettings(settings);
		result.success = true;
		return result;
	}

	TerrainEditorSnapshot EngineAPIImpl::GetTerrainEditorSnapshot() const
	{
		TerrainEditorSnapshot snapshot;
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session)
		{
			snapshot.message = std::move(error);
			return snapshot;
		}
		const Vans::VansTerrainAsset& asset = session->WorkingAsset();
		snapshot.available = true;
		snapshot.editable = m_PlayState == EnginePlayState::Edit;
		snapshot.brushEnabled = m_TerrainBrushConfiguration.enabled && snapshot.editable;
		snapshot.dirty = session->Document()->IsDirty();
		const Vans::VansAuthoringHistorySnapshot history =
			Vans::VansAssetDocumentEditService::HistorySnapshot(
				session->Document()->sourceDocument);
		snapshot.canUndo = history.CanUndo();
		snapshot.canRedo = history.CanRedo();
		snapshot.undoSequence = history.undoSequence;
		snapshot.redoSequence = history.redoSequence;
		snapshot.assetGuid = GetRuntimeTerrain(static_cast<VansGraphics::VansScene*>(m_Scene))
			->GetAssetGuid().ToString();
		snapshot.sourcePath = asset.sourcePath.string();
		snapshot.width = asset.width;
		snapshot.height = asset.height;
		snapshot.tool = m_TerrainBrushConfiguration.tool;
		snapshot.radius = m_TerrainBrushConfiguration.radius;
		snapshot.strength = m_TerrainBrushConfiguration.strength;
		snapshot.hardness = m_TerrainBrushConfiguration.hardness;
		snapshot.pattern = m_TerrainBrushConfiguration.pattern;
		snapshot.rotationRadians = m_TerrainBrushConfiguration.rotationRadians;
		snapshot.flattenHeight = m_TerrainBrushConfiguration.flattenHeight;
		snapshot.selectedLayer = m_TerrainBrushConfiguration.selectedLayer;
		for (std::uint32_t index = 0; index < asset.layers.size(); ++index)
			snapshot.layers.push_back({ index, asset.layers[index].id, asset.layers[index].name });
		return snapshot;
	}

	TerrainEditorOperationResult EngineAPIImpl::ConfigureTerrainBrush(
		const TerrainBrushConfiguration& configuration)
	{
		TerrainEditorOperationResult result;
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session)
		{
			result.message = std::move(error);
			return result;
		}
		if (m_PlayState != EnginePlayState::Edit)
		{
			result.message = "Terrain editing is available only in Edit mode";
			return result;
		}
		if (!std::isfinite(configuration.radius) || configuration.radius <= 0.0f ||
			!std::isfinite(configuration.strength) || configuration.strength < 0.0f || configuration.strength > 1.0f ||
			!std::isfinite(configuration.hardness) || configuration.hardness < 0.0f || configuration.hardness > 1.0f ||
			!std::isfinite(configuration.rotationRadians) ||
			!std::isfinite(configuration.flattenHeight) || configuration.flattenHeight < 0.0f || configuration.flattenHeight > 1.0f ||
			configuration.selectedLayer >= session->WorkingAsset().layers.size())
		{
			result.message = "Terrain brush configuration is outside its valid range";
			return result;
		}
		if (m_TerrainStrokeActive &&
			(!configuration.enabled ||
			 configuration.tool != m_TerrainBrushConfiguration.tool ||
			 configuration.selectedLayer != m_TerrainBrushConfiguration.selectedLayer))
		{
			if (!session->EndStroke(error))
			{
				result.message = std::move(error);
				return result;
			}
			m_TerrainStrokeActive = false;
			QueueTerrainPixelChange();
		}
		if (configuration.enabled)
		{
			const auto pcgFinished = SelectPcgBrushTarget({}, false);
			if (!pcgFinished.success) { result.message = pcgFinished.message; return result; }
		}
		m_TerrainBrushConfiguration = configuration;
		result.success = true;
		return result;
	}

	namespace
	{
		Vans::VansTerrainBrushPattern ToTerrainBrushPattern(TerrainBrushPattern pattern)
		{
			switch (pattern)
			{
			case TerrainBrushPattern::SmoothCircle: return Vans::VansTerrainBrushPattern::SmoothCircle;
			case TerrainBrushPattern::LinearCircle: return Vans::VansTerrainBrushPattern::LinearCircle;
			case TerrainBrushPattern::Sphere: return Vans::VansTerrainBrushPattern::Sphere;
			case TerrainBrushPattern::Tip: return Vans::VansTerrainBrushPattern::Tip;
			case TerrainBrushPattern::SoftSquare: return Vans::VansTerrainBrushPattern::SoftSquare;
			case TerrainBrushPattern::Ridge: return Vans::VansTerrainBrushPattern::Ridge;
			case TerrainBrushPattern::Crater: return Vans::VansTerrainBrushPattern::Crater;
			case TerrainBrushPattern::Rocky: return Vans::VansTerrainBrushPattern::Rocky;
			}
			return Vans::VansTerrainBrushPattern::SmoothCircle;
		}

		Vans::VansTerrainBrushOperation ToTerrainBrushOperation(
			TerrainBrushTool tool, bool invert)
		{
			if (invert && tool == TerrainBrushTool::Raise) tool = TerrainBrushTool::Lower;
			else if (invert && tool == TerrainBrushTool::Lower) tool = TerrainBrushTool::Raise;
			else if (invert && tool == TerrainBrushTool::PaintLayer) tool = TerrainBrushTool::EraseLayer;
			else if (invert && tool == TerrainBrushTool::EraseLayer) tool = TerrainBrushTool::PaintLayer;
			switch (tool)
			{
			case TerrainBrushTool::Raise: return Vans::VansTerrainBrushOperation::Raise;
			case TerrainBrushTool::Lower: return Vans::VansTerrainBrushOperation::Lower;
			case TerrainBrushTool::SmoothHeight: return Vans::VansTerrainBrushOperation::SmoothHeight;
			case TerrainBrushTool::Flatten: return Vans::VansTerrainBrushOperation::Flatten;
			case TerrainBrushTool::Noise: return Vans::VansTerrainBrushOperation::Noise;
			case TerrainBrushTool::PaintLayer: return Vans::VansTerrainBrushOperation::PaintLayer;
			case TerrainBrushTool::EraseLayer: return Vans::VansTerrainBrushOperation::EraseLayer;
			case TerrainBrushTool::SmoothWeights: return Vans::VansTerrainBrushOperation::SmoothWeights;
			}
			return Vans::VansTerrainBrushOperation::Raise;
		}
	}

	void EngineAPIImpl::QueueTerrainPixelChange()
	{
		if (!m_TerrainAuthoringSession)
			return;
		const auto change = m_TerrainAuthoringSession->TakePendingPixelChange();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* terrain = GetRuntimeTerrain(scene);
		if (!change || !scene || !terrain)
			return;
		const Vans::VansTerrainAsset& asset = m_TerrainAuthoringSession->WorkingAsset();
		const auto appendUpload = [&](VansGraphics::VansRenderTerrainTexture texture,
			const void* pixels, std::size_t bytesPerPixel)
		{
			VansGraphics::VansRenderTerrainRegionUpload upload;
			upload.assetGuid = terrain->GetAssetGuid().ToString();
			upload.texture = texture;
			upload.x = change->rect.minX;
			upload.y = change->rect.minY;
			upload.width = change->rect.Width();
			upload.height = change->rect.Height();
			upload.bytes.resize(static_cast<std::size_t>(upload.width) * upload.height * bytesPerPixel);
			const auto* source = static_cast<const std::uint8_t*>(pixels);
			for (std::uint32_t row = 0; row < upload.height; ++row)
			{
				const std::size_t sourceOffset =
					(static_cast<std::size_t>(upload.y + row) * asset.width + upload.x) * bytesPerPixel;
				const std::size_t destinationOffset = static_cast<std::size_t>(row) * upload.width * bytesPerPixel;
				std::memcpy(upload.bytes.data() + destinationOffset,
					source + sourceOffset, static_cast<std::size_t>(upload.width) * bytesPerPixel);
			}
			scene->QueueTerrainRegionUpload(std::move(upload));
		};
		if (change->height && scene->GetSplineAssetGuid().IsValid())
		{
			UpdatePcgSplineAuthoring();
			m_PcgSplineAuthoring->NotifyTerrainHeightChanged();
			UpdatePcgSplineAuthoring();
		}
		else if (change->height)
			appendUpload(VansGraphics::VansRenderTerrainTexture::Height,
				asset.heights.data(), sizeof(std::uint16_t));
		if (change->splat0)
			appendUpload(VansGraphics::VansRenderTerrainTexture::Splat0,
				asset.splatPixels[0].data(), sizeof(std::uint8_t) * 4u);
		if (change->splat1)
			appendUpload(VansGraphics::VansRenderTerrainTexture::Splat1,
				asset.splatPixels[1].data(), sizeof(std::uint8_t) * 4u);
	}

	TerrainBrushInputResult EngineAPIImpl::ApplyTerrainBrushInput(
		const TerrainBrushInput& input)
	{
		TerrainBrushInputResult result;
		std::string error;
		if (input.phase == TerrainBrushInputPhase::End || input.phase == TerrainBrushInputPhase::Cancel)
		{
			result.success = true;
			if (!m_TerrainStrokeActive || !m_TerrainAuthoringSession)
				return result;

			if (input.phase == TerrainBrushInputPhase::Cancel)
				m_TerrainAuthoringSession->CancelStroke();
			else
				result.success = m_TerrainAuthoringSession->EndStroke(result.message);
			m_TerrainStrokeActive = false;
			QueueTerrainPixelChange();
			return result;
		}
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session || m_PlayState != EnginePlayState::Edit || !m_TerrainBrushConfiguration.enabled)
		{
			result.message = session ? "Terrain brush is disabled in the current editor mode" : std::move(error);
			return result;
		}
		std::array<float, 3> hit{};
		float pixelX = 0.0f;
		float pixelY = 0.0f;
		result.hit = session->Raycast(
			{ input.ray.origin.x, input.ray.origin.y, input.ray.origin.z },
			{ input.ray.direction.x, input.ray.direction.y, input.ray.direction.z },
			hit, pixelX, pixelY);
		result.success = true;
		if (result.hit)
			result.worldPosition = { hit[0], hit[1], hit[2] };

		if (input.phase == TerrainBrushInputPhase::Hover || !result.hit)
			return result;

		const Vans::VansTerrainBrushOperation requestedOperation =
			ToTerrainBrushOperation(m_TerrainBrushConfiguration.tool, input.invert);
		if (input.phase == TerrainBrushInputPhase::Begin)
		{
			if (m_TerrainStrokeActive)
			{
				if (!session->EndStroke(error))
				{
					result.success = false;
					result.message = std::move(error);
					return result;
				}
				m_TerrainStrokeActive = false;
				QueueTerrainPixelChange();
			}
			if (!session->BeginStroke(requestedOperation, error))
			{
				result.success = false;
				result.message = std::move(error);
				return result;
			}
			m_TerrainStrokeActive = true;
			m_ActiveTerrainStrokeTool = m_TerrainBrushConfiguration.tool;
			m_TerrainStrokeLastPixelX = pixelX;
			m_TerrainStrokeLastPixelY = pixelY;
			++m_TerrainStrokeSeed;
		}
		if (!m_TerrainStrokeActive)
			return result;

		const Vans::VansTerrainBrushOperation operation =
			ToTerrainBrushOperation(m_ActiveTerrainStrokeTool, input.invert);
		const float radiusPixels = m_TerrainBrushConfiguration.radius /
			session->WorkingAsset().settings.terrainSize *
			static_cast<float>(session->WorkingAsset().width - 1u);
		const float dx = pixelX - m_TerrainStrokeLastPixelX;
		const float dy = pixelY - m_TerrainStrokeLastPixelY;
		const float distance = std::sqrt(dx * dx + dy * dy);
		const float spacing = std::max(radiusPixels * 0.2f, 1.0f);
		const std::uint32_t dabCount = input.phase == TerrainBrushInputPhase::Begin
			? 1u
			: std::clamp(static_cast<std::uint32_t>(std::ceil(distance / spacing)), 1u, 64u);
		const float frameScale = std::clamp(
			std::isfinite(input.deltaTimeSeconds) ? input.deltaTimeSeconds * 60.0f : 1.0f,
			0.25f, 4.0f);
		for (std::uint32_t index = 1; index <= dabCount; ++index)
		{
			const float t = input.phase == TerrainBrushInputPhase::Begin
				? 1.0f : static_cast<float>(index) / static_cast<float>(dabCount);
			Vans::VansTerrainBrushDab dab;
			dab.operation = operation;
			dab.centerX = m_TerrainStrokeLastPixelX + dx * t;
			dab.centerY = m_TerrainStrokeLastPixelY + dy * t;
			dab.radius = radiusPixels;
			dab.strength = std::min(1.0f,
				m_TerrainBrushConfiguration.strength * frameScale /
				static_cast<float>(dabCount));
			dab.hardness = m_TerrainBrushConfiguration.hardness;
			dab.pattern = ToTerrainBrushPattern(m_TerrainBrushConfiguration.pattern);
			dab.rotationRadians = m_TerrainBrushConfiguration.rotationRadians;
			dab.targetHeight = m_TerrainBrushConfiguration.flattenHeight;
			dab.selectedLayer = m_TerrainBrushConfiguration.selectedLayer;
			dab.weightBaseLayer = 0;
			dab.noiseSeed = m_TerrainStrokeSeed;
			const Vans::VansTerrainBrushResult applied = session->ApplyDab(dab);
			if (!applied)
			{
				result.success = false;
				result.message = applied.error;
				return result;
			}
			result.changed |= applied.changed;
		}
		m_TerrainStrokeLastPixelX = pixelX;
		m_TerrainStrokeLastPixelY = pixelY;
		QueueTerrainPixelChange();
		return result;
	}

	TerrainEditorOperationResult EngineAPIImpl::UndoTerrainEdit()
	{
		TerrainEditorOperationResult result;
		if (m_PlayState != EnginePlayState::Edit)
		{
			result.message = "Terrain editing is available only in Edit mode";
			return result;
		}
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session) { result.message = std::move(error); return result; }
		const Vans::AssetDocumentEditResult edit = Vans::VansAssetDocumentEditService::Undo(
			session->Document()->sourceDocument);
		if (!edit) { result.message = edit.message; return result; }
		if (!session->SyncDefinitionFromDocument(error)) { result.message = std::move(error); return result; }
		QueueTerrainPixelChange();
		ApplyTerrainRuntimeSettings(GetTerrainSettings());
		result.success = true;
		return result;
	}

	TerrainEditorOperationResult EngineAPIImpl::RedoTerrainEdit()
	{
		TerrainEditorOperationResult result;
		if (m_PlayState != EnginePlayState::Edit)
		{
			result.message = "Terrain editing is available only in Edit mode";
			return result;
		}
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session) { result.message = std::move(error); return result; }
		const Vans::AssetDocumentEditResult edit = Vans::VansAssetDocumentEditService::Redo(
			session->Document()->sourceDocument);
		if (!edit) { result.message = edit.message; return result; }
		if (!session->SyncDefinitionFromDocument(error)) { result.message = std::move(error); return result; }
		QueueTerrainPixelChange();
		ApplyTerrainRuntimeSettings(GetTerrainSettings());
		result.success = true;
		return result;
	}

	TerrainEditorOperationResult EngineAPIImpl::RevertTerrainEdits()
	{
		TerrainEditorOperationResult result;
		if (m_PlayState != EnginePlayState::Edit)
		{
			result.message = "Terrain editing is available only in Edit mode";
			return result;
		}
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session) { result.message = std::move(error); return result; }
		const Vans::AssetDocumentEditResult edit = Vans::VansAssetDocumentEditService::RevertToSaved(
			session->Document()->sourceDocument);
		if (!edit) { result.message = edit.message; return result; }
		if (!session->SyncDefinitionFromDocument(error)) { result.message = std::move(error); return result; }
		QueueTerrainPixelChange();
		ApplyTerrainRuntimeSettings(GetTerrainSettings());
		result.success = true;
		return result;
	}

	TerrainEditorOperationResult EngineAPIImpl::SaveTerrainAsset()
	{
		TerrainEditorOperationResult result;
		if (m_PlayState != EnginePlayState::Edit)
		{
			result.message = "Terrain authoring assets can be saved only in Edit mode";
			return result;
		}
		std::string error;
		const auto session = EnsureTerrainAuthoringSession(error);
		if (!session) { result.message = std::move(error); return result; }
		const bool rebind = session->HasPendingImageRebind();
		const Vans::VansAuthoringSaveResult saved = SaveAuthoringDocument(session->Document());
		result.success = saved.success;
		result.message = saved.message;
		result.reloadScene = saved.success && rebind;
		return result;
	}

	bool EngineAPIImpl::ApplyRuntimeEntityPreviewChange(const RuntimeEntityPreviewChange& change)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || change.Empty())
			return false;

		bool applied = false;
		bool failed = false;
		if(!change.navigationEdits.empty())
		{
			const bool navigationApplied=ApplyNavigationComponentPreview(change.navigationEdits);
			applied=navigationApplied || applied; failed=!navigationApplied || failed;
		}
		for (const RuntimeEntityNameEdit& nameEdit : change.nameEdits)
		{
			const bool nameApplied = scene->SetEntityNameByGuid(nameEdit.entityGuid, nameEdit.name);
			applied = nameApplied || applied;
			failed = !nameApplied || failed;
		}

		for (const RuntimeEntityActiveEdit& activeEdit : change.activeEdits)
		{
			const bool activeApplied = scene->SetEntityActiveByGuid(activeEdit.entityGuid, activeEdit.active);
			applied = activeApplied || applied;
			failed = !activeApplied || failed;
		}

		for (const RuntimeComponentEnabledEdit& componentEdit : change.componentEnabled)
		{
			const bool componentApplied = SetRuntimeComponentEnabled(
				componentEdit.entityGuid,
				componentEdit.componentGuid,
				componentEdit.componentType,
				componentEdit.enabled);
			applied = componentApplied || applied;
			failed = !componentApplied || failed;
		}

		for (const RuntimeEntityParentEdit& parentEdit : change.parentEdits)
		{
			std::optional<Vans::VansSceneParentReference> parent;
			std::string parentError;
			const bool parentDecoded = TryToSceneParentReference(parentEdit.parent, parent, parentError);
			const bool parentApplied = parentDecoded && scene->SetEntityParentReferenceByGuid(
				parentEdit.entityGuid,
				parent ? &*parent : nullptr,
				ToRuntimeReparentMode(parentEdit.transformPolicy));
			applied = parentApplied || applied;
			failed = !parentApplied || failed;
		}

		if (change.hasTransform)
		{
			const std::uint32_t transformId = ResolveRuntimeTransformId(
				scene, change.transform.entityGuid);
			const bool transformApplied = ApplyRuntimeTransformById(
				scene, transformId, change.transform);
			applied = transformApplied || applied;
			failed = !transformApplied || failed;
		}

        // Full authoring projections include the desired Cloth component.
        // Resolve its bind after the parent/local pose has been applied; the
        // Scene edit lifecycle restores that pose if candidate preparation fails.
        if(!change.clothComponentEdits.empty())
        {
            if(failed || !ApplyClothComponentPreview(change.clothComponentEdits))return false;
            applied=true;
        }
		for (RuntimeLightEdit lightEdit : change.lights)
		{
			if (lightEdit.writeCookie && !lightEdit.cookie.textureGuid.empty() &&
				!scene->GetTextureAsset(lightEdit.cookie.textureGuid))
			{
				auto& projects = Vans::VansProjectManager::Get();
				Vans::VansAssetGuid guid;
				const auto record = Vans::VansAssetGuid::TryParse(lightEdit.cookie.textureGuid, guid)
					? projects.FindAssetRecord(guid) : std::optional<Vans::VansAssetRecord>{};
				if (!record || record->type != Vans::VansAssetType::Texture ||
					record->state == Vans::VansAssetState::Missing || !record->textureImport.available ||
					!record->textureImport.linear || !m_RenderSystem)
				{
					VANS_LOG_ERROR("[LightCookie] Select an imported linear Texture2D: " << lightEdit.cookie.textureGuid);
					failed = true;
					continue;
				}
				Vans::VansSceneTextureResourceRequest request;
				request.name = request.assetGuid = lightEdit.cookie.textureGuid;
				request.path = record->sourcePath.string();
				request.artifactPath = record->artifactPath.string();
				request.textureType = 0;
				request.ApplyImportSettings(record->textureImport);
				request.srgb = false;
				request.addressMode = "clamp";
				class CookieTextureTransaction final : public VansGraphics::IVansRenderThreadTransaction
				{
				public:
					CookieTextureTransaction(VansGraphics::VansScene* scene,
						Vans::VansSceneTextureResourceRequest request, Vans::VansSceneResourceLoadContext context)
						: m_Scene(scene), m_Request(std::move(request)), m_Context(std::move(context)) {}
					bool Execute(VansGraphics::VansGraphicsDevice& backend) override
					{
						VANS_ASSERT_RENDER_THREAD();
						return backend.WaitForIdle() && VansGraphics::VansSceneProjectResourceBuilder::LoadTextures(
							*m_Scene, {m_Request}, m_Context, m_Scene->GetRuntimeResourceDevice(), false);
					}
				private:
					VansGraphics::VansScene* m_Scene;
					Vans::VansSceneTextureResourceRequest m_Request;
					Vans::VansSceneResourceLoadContext m_Context;
				};
				if (!m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<CookieTextureTransaction>(
					scene, std::move(request), Vans::VansSceneResourceLoadContext::ForEditor(
						projects.GetProjectRootPath(), projects.GetPathResolver().GetEngineRoot(), projects.EnumerateAssetRecords()))))
				{
					failed = true;
					continue;
				}
			}
			const bool lightApplied = ApplyRuntimeLightEdit(
				lightEdit,
				ResolveRuntimeLightBinding(scene, lightEdit.type, lightEdit.entityGuid));
			applied = lightApplied || applied;
			failed = !lightApplied || failed;
		}

		// Playback lives on the scene thread. The renderer only reads the published snapshot.
		for (const auto& edit : change.sparseVolumeEdits)
		{
			auto* object = scene->FindObjectByGuid(edit.entityGuid);
			auto* volume = object ? object->GetComponent<VansScriptSparseVolumeComponent>() : nullptr;
			Vans::VansSceneSparseVolumeConfig settings;
			std::string error;
			if (!volume || edit.componentGuid.empty() || volume->m_ComponentGuid != edit.componentGuid ||
				!Vans::VansSceneRuntimeProjection::ProjectSparseVolumeComponent(edit.component, settings, error) ||
				volume->m_Settings.source != settings.source)
			{
				failed = true;
				continue;
			}
			if (settings.timeSeconds != volume->m_Settings.timeSeconds ||
				settings.firstFrame != volume->m_Settings.firstFrame || settings.lastFrame != volume->m_Settings.lastFrame)
				volume->m_PlayedSeconds = 0.;
			volume->m_Settings = std::move(settings);
			applied = true;
		}

		if (!change.localVolumetricFogEdits.empty())
		{
			struct PreparedLocalFogEdit final
			{
				std::string entityGuid;
				std::string componentGuid;
				Vans::VansSceneLocalVolumetricFogComponentConfig settings;
			};
			struct LocalFogPreviewState final
			{
				VansGraphics::VansScene* scene = nullptr;
				std::vector<PreparedLocalFogEdit> edits;
				std::vector<Vans::VansSceneTextureResourceRequest> textureRequests;
				std::shared_ptr<Vans::VansSceneResourceLoadContext> loadContext;
				bool anyApplied = false;
				bool anyFailed = false;
			};
			class LocalFogPreviewTransaction final
				: public VansGraphics::IVansRenderThreadTransaction
			{
			public:
				explicit LocalFogPreviewTransaction(
					std::shared_ptr<LocalFogPreviewState> state)
					: m_State(std::move(state)) {}

				bool Execute(VansGraphics::VansGraphicsDevice& backend) override
				{
					VANS_ASSERT_RENDER_THREAD();
					if (!m_State || !m_State->scene)
						return false;

					std::vector<Vans::VansSceneTextureResourceRequest> missingTextures;
					for (const auto& request : m_State->textureRequests)
					{
						if (!m_State->scene->GetTextureAsset(request.name))
							missingTextures.push_back(request);
					}
					if (!missingTextures.empty())
					{
						auto* vkDevice = m_State->scene->GetRuntimeResourceDevice();
						if (!m_State->loadContext || !vkDevice || !backend.WaitForIdle() ||
							!VansGraphics::VansSceneProjectResourceBuilder::LoadTextures(
								*m_State->scene,
								missingTextures,
								*m_State->loadContext,
								vkDevice,
								false))
						{
							m_State->anyFailed = true;
							return false;
						}
					}

					for (const PreparedLocalFogEdit& edit : m_State->edits)
					{
						VansScriptObject* object =
							m_State->scene->FindObjectByGuid(edit.entityGuid);
						auto* localFog = object
							? object->GetComponent<VansScriptLocalVolumetricFogComponent>()
							: nullptr;
						const bool matches = localFog &&
							localFog->m_ComponentGuid == edit.componentGuid;
						if (!matches)
						{
							m_State->anyFailed = true;
							continue;
						}
						localFog->m_Settings = edit.settings;
						m_State->anyApplied = true;
					}
					return !m_State->anyFailed;
				}

			private:
				std::shared_ptr<LocalFogPreviewState> m_State;
			};

			auto state = std::make_shared<LocalFogPreviewState>();
			state->scene = scene;
			std::vector<std::pair<std::string, int>> textureRequirements;
			const auto requireTexture = [&textureRequirements](
				const std::string& assetGuid, int requiredChannels)
			{
				if (assetGuid.empty())
					return;
				auto found = std::find_if(textureRequirements.begin(), textureRequirements.end(),
					[&assetGuid](const auto& item) { return item.first == assetGuid; });
				if (found == textureRequirements.end())
					textureRequirements.emplace_back(assetGuid, requiredChannels);
				else
					found->second = (std::max)(found->second, requiredChannels);
			};

			for (const RuntimeVolumeComponentEdit& edit :
				change.localVolumetricFogEdits)
			{
				Vans::VansSceneLocalVolumetricFogComponentConfig settings;
				if (edit.entityGuid.empty() || edit.componentGuid.empty() ||
					!Vans::VansSceneRuntimeProjection::ProjectLocalVolumetricFogComponent(
						edit.component, settings))
				{
					failed = true;
					continue;
				}
				state->edits.push_back({ edit.entityGuid, edit.componentGuid, settings });
				if (settings.shapeMask.enabled)
					requireTexture(settings.shapeMask.source.assetGuid,
						Vans::RequiredLocalFogFieldChannelCount(
							settings.shapeMask.source.channel));
				if (settings.detailNoise.enabled)
					requireTexture(settings.detailNoise.source.assetGuid,
						Vans::RequiredLocalFogFieldChannelCount(
							settings.detailNoise.source.channel));
				if (settings.flow.enabled)
					requireTexture(settings.flow.source.assetGuid,
						(std::max)(
							Vans::RequiredLocalFogFieldChannelCount(
								settings.flow.source.xChannel),
							Vans::RequiredLocalFogFieldChannelCount(
								settings.flow.source.zChannel)));
			}

			auto& projectManager = Vans::VansProjectManager::Get();
			for (const auto& [assetGuid, requiredChannels] : textureRequirements)
			{
				Vans::VansAssetGuid guid;
				const bool guidValid = Vans::VansAssetGuid::TryParse(assetGuid, guid);
				const auto record = guidValid
					? projectManager.FindAssetRecord(guid)
					: std::optional<Vans::VansAssetRecord>{};
				if (!record || record->type != Vans::VansAssetType::Texture ||
					record->state == Vans::VansAssetState::Missing ||
					!record->textureImport.available ||
					!Vans::ValidateLocalFogFieldTextureImportSettings({
						record->textureImport.linear,
						record->textureImport.compressed,
						record->textureImport.mipmapped,
						record->textureImport.channelCount,
						record->textureImport.precision }, requiredChannels))
				{
					VANS_LOG_ERROR("[RuntimePreview] Local Fog field texture is invalid or unavailable: "
						<< assetGuid);
					failed = true;
					continue;
				}
				Vans::VansSceneTextureResourceRequest request;
				request.name = assetGuid;
				request.assetGuid = assetGuid;
				request.path = record->sourcePath.string();
				request.artifactPath = record->artifactPath.string();
				request.textureType = 0;
				request.ApplyImportSettings(record->textureImport);
				request.addressMode = "repeat";
				state->textureRequests.push_back(std::move(request));
			}

			if (!failed && !state->edits.empty() && m_RenderSystem)
			{
				state->loadContext = std::make_shared<Vans::VansSceneResourceLoadContext>(
					Vans::VansSceneResourceLoadContext::ForEditor(
						projectManager.GetProjectRootPath(),
						projectManager.GetPathResolver().GetEngineRoot(),
						projectManager.EnumerateAssetRecords()));
				const bool transactionSucceeded =
					m_RenderSystem->ExecuteRenderThreadTransaction(
						std::make_unique<LocalFogPreviewTransaction>(state));
				applied |= state->anyApplied;
				failed |= !transactionSucceeded || state->anyFailed;
			}
			else if (!state->edits.empty())
			{
				failed = true;
			}
		}

		return applied && !failed;
	}

	bool EngineAPIImpl::SetRuntimeComponentEnabled(
		const std::string& entityGuid,
		const std::string& componentGuid,
		const std::string& componentType,
		bool enabled)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || componentGuid.empty())
			return false;

		const std::string runtimeKey = Vans::CanonicalRuntimeComponentKeyForName(componentType);
		if (auto* runtimeWorld = scene->GetRuntimeWorld())
		{
			const auto typeId = Vans::VansRuntimeComponentTypeIdForKey(runtimeKey);
			const auto handle = runtimeWorld->FindComponentByGuid(componentGuid, typeId);
			if (const auto* header = runtimeWorld->GetComponentHeader(handle))
			{
				if (!entityGuid.empty() && runtimeWorld->Entities().FindByGuid(entityGuid) != header->owner)
					return false;
				runtimeWorld->Commands().SetComponentEnabled(handle, enabled);
				return scene->ApplyRuntimeActivity(runtimeWorld->CommitCommands(
					Vans::VansRuntimeCommandCommitPoint::AuthoringTransaction));
			}
		}

		auto* obj = scene->FindObjectByGuid(entityGuid);
		auto* comp = obj ? obj->FindComponentByGuid(componentGuid) : nullptr;
		if (!comp || (!runtimeKey.empty() && Vans::CanonicalRuntimeComponentKeyForName(comp->m_ComponentName) != runtimeKey))
			return false;
		comp->SetEnabled(enabled);
		return true;
	}

	bool EngineAPIImpl::ApplyRuntimeMaterialPreviewChange(const RuntimeMaterialPreviewChange& change)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !m_RenderSystem || change.Empty())
			return false;
		const std::filesystem::path assetPath(change.assetPath);
		VansGraphics::VansClothMaterial* clothBatch = nullptr;
		Vans::VansClothMaterialParameters targetCloth;
		std::string clothName;
		if (!change.parameters.empty() && !change.textures.empty())
		{
			auto* database = Vans::VansProjectManager::Get().GetAssetDatabase();
			const auto record = database ? database->Find(assetPath) : std::nullopt;
			if (record)
			{
				clothName = record->guid.ToString();
				clothBatch = dynamic_cast<VansGraphics::VansClothMaterial*>(scene->FindMaterialAsset(clothName));
			}
			if (clothBatch)
			{
				targetCloth = clothBatch->m_Params;
				for (const auto& edit : change.parameters)
				{
					const auto input = std::visit([](const auto& value) -> Vans::VansSerializedValue
					{
						using T = std::decay_t<decltype(value)>;
						if constexpr (std::is_same_v<T, bool>) return Vans::VansSerializedValue::Bool(value);
						else if constexpr (std::is_integral_v<T>) return Vans::VansSerializedValue::Int(value);
						else if constexpr (std::is_same_v<T, float>) return Vans::VansSerializedValue::Float(value);
						else if constexpr (std::is_same_v<T, std::string>) return Vans::VansSerializedValue::String(value);
						else if constexpr (std::is_same_v<T, Vec3>)
							return Vans::VansSerializedValue::Array({Vans::VansSerializedValue::Float(value.x),
								Vans::VansSerializedValue::Float(value.y), Vans::VansSerializedValue::Float(value.z)});
						else return Vans::VansSerializedValue::Null();
					}, edit.value);
					std::string error;
					if (!Vans::ApplyClothMaterialParameter(targetCloth, edit.parameterPath, input, error))
					{
						VANS_LOG_ERROR("[Cloth] Preview rejected: " << error);
						return false;
					}
				}
			}
		}
		bool parameterApplied = false;
		if (!clothBatch && !change.parameters.empty())
		{
			VansGraphics::VansMaterialLiveEditService liveEdit;
			parameterApplied = liveEdit.ApplyMaterialPreviewChange(
				scene, assetPath, change.parameters, {});
		}
		if (change.textures.empty())
			return parameterApplied;

		struct MaterialPreviewState final
		{
			VansGraphics::VansScene* scene = nullptr;
			std::filesystem::path assetPath;
			std::vector<RuntimeMaterialTextureEdit> textures;
			std::optional<Vans::VansClothAlphaMode> pendingClothAlphaMode;
			bool applied = false;
		};
		class MaterialPreviewTransaction final
			: public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			explicit MaterialPreviewTransaction(
				std::shared_ptr<MaterialPreviewState> state)
				: m_State(std::move(state)) {}

			bool Execute(VansGraphics::VansGraphicsDevice&) override
			{
				VANS_ASSERT_RENDER_THREAD();
				if (!m_State || !m_State->scene)
					return false;
				VansGraphics::VansMaterialLiveEditService liveEdit;
				m_State->applied = liveEdit.ApplyMaterialPreviewChange(
					m_State->scene,
					m_State->assetPath,
					{},
					m_State->textures,
					m_State->pendingClothAlphaMode);
				return m_State->applied;
			}

		private:
			std::shared_ptr<MaterialPreviewState> m_State;
		};

		auto state = std::make_shared<MaterialPreviewState>();
		state->scene = scene;
		state->assetPath = assetPath;
		state->textures = change.textures;
		// Validate opacity against the complete target state on RT. Main publishes
		// the parameters only after that transaction succeeds, before another frame.
		if (clothBatch) state->pendingClothAlphaMode = targetCloth.alphaMode;
		const bool textureTransactionSucceeded =
			m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<MaterialPreviewTransaction>(state)) &&
			state->applied;
		if (clothBatch)
		{
			VansGraphics::VansMaterialLiveEditService liveEdit;
			if (!textureTransactionSucceeded) return false;
			const std::string mode = targetCloth.alphaMode == Vans::VansClothAlphaMode::Mask ? "mask" : "opaque";
			if (!liveEdit.ApplyMaterialParameter(scene, clothName, "alphaMode", mode)) return false;
			bool allApplied = true;
			for (const auto& edit : change.parameters)
				if (edit.parameterPath != "alphaMode")
					allApplied &= liveEdit.ApplyMaterialParameter(scene, clothName, edit.parameterPath, edit.value);
			return allApplied;
		}
		return parameterApplied || textureTransactionSucceeded;
	}

	LightingSettingsSnapshot EngineAPIImpl::GetLightingSettings() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* lightManager = scene ? scene->GetLightManager() : nullptr;
		return CaptureLightingSettings(lightManager);
	}

	void EngineAPIImpl::ApplyLightingSettings(const LightingSettingsSnapshot& settings)
	{
        auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
        std::vector<VansGraphics::VansRectLight> candidates;
        if (!PrepareLightingSettings(scene ? scene->GetLightManager() : nullptr, settings, candidates)) return;
		SubmitCommand(std::make_unique<SetLightingSettingsCommand>(settings));
	}

    WindWeatherSettingsSnapshot EngineAPIImpl::GetWindWeatherSettings() const
    {
        const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
        if (!scene || !scene->IsSceneReady()) return {};
        const auto& wind = scene->GetWindSettings();
        return {true, wind.directionX, wind.directionZ, wind.speedMetersPerSecond,wind.turbulenceIntensity,wind.turbulenceLengthMeters};
    }
    WindWeatherApplyResult EngineAPIImpl::ApplyWindWeatherSettings(const WindWeatherSettingsSnapshot& snapshot)
    {
        WindWeatherApplyResult result;
        auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
        if (!scene || !scene->IsSceneReady()) { result.message = "Scene wind runtime is unavailable"; return result; }
        Vans::VansWindSettings settings{snapshot.directionX, snapshot.directionZ, snapshot.speedMetersPerSecond,
            snapshot.turbulenceIntensity,snapshot.turbulenceLengthMeters};
        if (!Vans::ValidateWindSettings(settings, result.message)) return result;
        SubmitCommand(std::make_unique<SetWindWeatherSettingsCommand>(settings));
        result.accepted = true; result.message = "Wind runtime preview updated"; return result;
    }
    bool EngineAPIImpl::CommitWindWeatherSettings()
    {
        if (m_PlayState != EnginePlayState::Edit)
            return false;
        const auto settings = GetWindWeatherSettings();
        if (!settings.available) return false;
        const bool committed = CommitScenePropertyValue("/settings/weather/wind", Vans::WriteSceneWindSettings(settings));
        if (committed) BreakCommandMergeGroup();
        return committed;
    }
	RainWeatherSettingsSnapshot EngineAPIImpl::GetRainWeatherSettings() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
			return {};
		return ToAPIRainWeatherSettings(
			scene->GetRainSettings(), scene->GetRainState());
	}

	RainWeatherApplyResult EngineAPIImpl::ApplyRainWeatherSettings(
		const RainWeatherSettingsSnapshot& snapshot)
	{
		RainWeatherApplyResult result;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
		{
			result.message = "Scene rain runtime is unavailable";
			return result;
		}

		Vans::VansRainSettings settings = ToRuntimeRainWeatherSettings(snapshot);
		if (!Vans::ValidateRainSettings(settings, result.message))
			return result;
		if (snapshot.applyPuddleFillPreview &&
			(!std::isfinite(snapshot.puddleFill) ||
				snapshot.puddleFill < 0.0f || snapshot.puddleFill > 1.0f))
		{
			result.message = "Rain puddle-fill preview must be finite and within [0, 1]";
			return result;
		}

		SubmitCommand(std::make_unique<SetRainWeatherSettingsCommand>(
			std::move(settings),
			snapshot.applyPuddleFillPreview
				? std::optional<float>(snapshot.puddleFill)
				: std::nullopt));
		result.accepted = true;
		result.message = "Runtime preview updated";
		return result;
	}

	bool EngineAPIImpl::CommitRainWeatherSettings()
	{
		if (m_PlayState != EnginePlayState::Edit)
			return false;
		const RainWeatherSettingsSnapshot settings = GetRainWeatherSettings();
		if (!settings.available)
			return false;
		const bool committed = CommitScenePropertyValue(
			"/settings/weather/rain",
			Vans::WriteSceneRainSettings(settings));
		if (committed)
			BreakCommandMergeGroup();
		return committed;
	}

	PostProcessSettingsSnapshot EngineAPIImpl::GetPostProcessSettings() const
	{
		const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
		return scene ? ToAPIPostProcessSettings(scene->GetPostProcessProfile()) : PostProcessSettingsSnapshot{};
	}

    void EngineAPIImpl::ApplyPostProcessSettings(const PostProcessSettingsSnapshot& settings)
    {
        if(!settings.available)return;
        auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
        if(!scene)return;
        auto candidate=scene->GetPostProcessProfile();
        std::string error;
        if(!AdoptPostProcessSettings(settings,candidate,error))
        {VANS_LOG_ERROR("[PostProcess] " << error);return;}
        PreviewPostProcessProfile(std::move(candidate));
    }
    void EngineAPIImpl::ResetPostProcessSettings()
    {
        if(m_Scene)PreviewPostProcessProfile(VansGraphics::VansPostProcessProfile{});
    }

    void EngineAPIImpl::PreviewPostProcessProfile(VansGraphics::VansPostProcessProfile profile)
    {
        // Edit 的持久历史归 SceneDocument；拖动预览不再创建第二份 runtime 历史。
        if(m_PlayState==EnginePlayState::Edit && m_SceneAuthoringHost)
        {
            EngineCommandContext context(m_Scene,m_Device);
            SetPostProcessSettingsCommand command(std::move(profile));command.Execute(context);
        }
        else SubmitCommand(std::make_unique<SetPostProcessSettingsCommand>(std::move(profile)));
    }

    bool EngineAPIImpl::RefreshPostProcessPreviewFromDocument()
    {
        if(m_PlayState!=EnginePlayState::Edit || !m_Scene || !m_SceneAuthoringHost || !m_SceneAuthoringHost->SceneDocument())return false;
        const auto snapshot=m_SceneAuthoringHost->SceneDocument()->CreateSnapshot();
        const auto* settings=Vans::FindObjectField(snapshot.Root(),"settings");
        const auto* value=settings?Vans::FindObjectField(*settings,"postProcess"):nullptr;
        VansGraphics::VansPostProcessProfile profile;
        std::string error;
        if(value && !VansGraphics::VansPostProcessProfileJsonCodec::Decode(*value,"Scene.settings.postProcess",profile,error))
        {VANS_LOG_ERROR("[PostProcess] " << error);return false;}
        PreviewPostProcessProfile(std::move(profile));return true;
    }

	void EngineAPIImpl::CommitPostProcessSettings()
	{
		if (m_PlayState != EnginePlayState::Edit)
			return;
		const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return;

		CommitScenePropertyValue(
			"/settings/postProcess",
			VansGraphics::VansPostProcessProfileJsonCodec::Encode(
				scene->GetPostProcessProfile()));
	}

	Vans::VansSceneEnvironmentSettingsConfig EngineAPIImpl::GetEnvironmentSettings() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		return scene ? scene->GetEnvironmentSettings() : Vans::VansSceneEnvironmentSettingsConfig{};
	}

	void EngineAPIImpl::ApplyEnvironmentSettings(const Vans::VansSceneEnvironmentSettingsConfig& settings)
	{
		if (m_RenderSystem && !m_RenderSystem->WaitForIdle())
			return;
		auto runtimeSettings = settings;
		runtimeSettings.skyLighting.intensity = std::isfinite(settings.skyLighting.intensity)
			? std::max(settings.skyLighting.intensity, 0.0f) : 1.0f;
		SubmitCommand(std::make_unique<SetEnvironmentSettingsCommand>(std::move(runtimeSettings)));
	}

    void EngineAPIImpl::CommitEnvironmentSettings()
    {
        if (m_PlayState != EnginePlayState::Edit)
            return;
		CommitScenePropertyValue(
			"/settings/environment",
			Vans::WriteSceneEnvironmentSettings(GetEnvironmentSettings()));
	}

	EnginePlayState EngineAPIImpl::GetPlayState() const
	{
		return m_PlayState;
	}

    void EngineAPIImpl::UpdateGameCursorViewport(bool interactive)
    {
        Vans::VansInputManager::Get().SetCursorContext(
            interactive && m_PlayState == EnginePlayState::Play
                ? Vans::VansCursorContext::Viewport : Vans::VansCursorContext::Inactive);
    }

    bool EngineAPIImpl::RequestSkyLightingRebuild()
    {
        auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
        if (!scene || !m_RenderSystem || m_PlayState != EnginePlayState::Edit) return false;

        class QueueSkyRebuild final : public VansGraphics::IVansRenderThreadTransaction
        {
        public:
            explicit QueueSkyRebuild(VansGraphics::VansScene& scene) : m_Scene(scene) {}
            bool RequiresIdle() const override { return false; }
            bool Execute(VansGraphics::VansGraphicsDevice& backend) override
            {
                VANS_ASSERT_RENDER_THREAD();
                auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
                return device && device->RequestSkyLightingRebuild(m_Scene);
            }
        private:
            VansGraphics::VansScene& m_Scene;
        };
        return m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<QueueSkyRebuild>(*scene));
    }

    Vans::VansSkyLightingRebuildState EngineAPIImpl::GetSkyLightingRebuildState() const
    {
        const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
        const auto* device = dynamic_cast<const VansGraphics::VansVKDevice*>(static_cast<VansGraphics::VansGraphicsDevice*>(m_Device));
        return scene && device ? device->GetSkyLightingRebuildState(scene->GetRenderSceneEpoch()) :
            Vans::VansSkyLightingRebuildState::Ready;
    }

    bool EngineAPIImpl::IsGameCursorHidden() const
    {
        return Vans::VansInputManager::Get().GetEffectiveCursorMode() == Vans::VansCursorMode::Hidden;
    }

	void EngineAPIImpl::SetPlayState(EnginePlayState state)
	{
		// A runtime scene switch can unload the script/plugin session while
		// the editor stays in Play. Reacquire it before the next script update.
		if (m_PlayState == state && state != EnginePlayState::Play)
			return;

		const EnginePlayState previousState = m_PlayState;
		if (previousState == EnginePlayState::Edit && state != EnginePlayState::Edit)
		{
			const auto splineFinished=FinishPcgSplineEdit();
			if (!splineFinished.success) { VANS_LOG_ERROR("[PCG] " << splineFinished.message); return; }
			const auto pcgFinished = SelectPcgBrushTarget({}, false);
			if (!pcgFinished.success) { VANS_LOG_ERROR("[PCG] " << pcgFinished.message); return; }
		}
		if (previousState == EnginePlayState::Edit && state != EnginePlayState::Edit &&
			m_TerrainStrokeActive && m_TerrainAuthoringSession)
		{
			std::string error;
			if (!m_TerrainAuthoringSession->EndStroke(error))
				VANS_LOG_ERROR("[TerrainEditor] " << error);
			m_TerrainStrokeActive = false;
			QueueTerrainPixelChange();
		}
        if(previousState==EnginePlayState::Edit && state!=EnginePlayState::Edit)
        {
            auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
            std::string navigationError;
            if(scene && scene->GetNavigationWorld() && !scene->SynchronizeNavigation(navigationError))
            { VANS_LOG_ERROR("[Navigation] Cannot enter Gameplay: "<<navigationError); return; }
        }
		if (m_ScriptContext && state == EnginePlayState::Edit)
        {
            m_ScriptContext->m_PlayScene = {};
            m_ScriptContext->StopRuntimeScripts();
        }
        if (m_ScriptContext && state == EnginePlayState::Play)
            m_ScriptContext->m_PlayScene.enabled = true;
		if (m_ScriptContext && state != EnginePlayState::Edit)
		{
			std::string error;
			if (!m_ScriptContext->StartRuntimePlugins(error))
			{
				VANS_LOG_ERROR("[Plugins] Cannot enter Gameplay: " << error);
				if (previousState == EnginePlayState::Play) m_PlayState = EnginePlayState::Pause;
				return;
			}
		}
		if (m_PlayState == state) return;
		m_PlayState = state;
        UpdateGameCursorViewport(false);
        if (state == EnginePlayState::Edit)
            Vans::VansInputManager::Get().SetCursorMode(Vans::VansCursorMode::Visible);
	}

    bool EngineAPIImpl::TryGetRuntimePunctualLightBinding(const std::string& entityGuid,
        PunctualShadowLightKind kind, std::uint32_t& stableLightId,
        std::uint32_t& currentLightIndex) const
    {
        stableLightId = 0u;
        currentLightIndex = UINT32_MAX;
        auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
        if (!scene || entityGuid.empty()) return false;
        RuntimePreviewLightType type;
        switch (kind)
        {
        case PunctualShadowLightKind::Point: type = RuntimePreviewLightType::Point; break;
        case PunctualShadowLightKind::Spot: type = RuntimePreviewLightType::Spot; break;
        case PunctualShadowLightKind::Rect: type = RuntimePreviewLightType::Rect; break;
        default: return false;
        }
        const auto binding = ResolveRuntimeLightBinding(scene, type, entityGuid);
        if (!binding.manager || binding.manager != scene->GetLightManager() || binding.index < 0)
            return false;
        const auto index = static_cast<std::uint32_t>(binding.index);
        const std::vector<VansGraphics::VansPunctualShadowRegistration>* registrations = nullptr;
        std::size_t count = 0;
        std::uint32_t capacity = 0;
        switch (kind)
        {
        case PunctualShadowLightKind::Point:
            registrations = &binding.manager->GetPointShadowRegistrations();
            count = binding.manager->GetPointLights().size();
            capacity = binding.manager->GetMaxPointLightCount(); break;
        case PunctualShadowLightKind::Spot:
            registrations = &binding.manager->GetSpotShadowRegistrations();
            count = binding.manager->GetSpotLight().size();
            capacity = binding.manager->GetMaxSpotLightCount(); break;
        case PunctualShadowLightKind::Rect:
            registrations = &binding.manager->GetRectShadowRegistrations();
            count = binding.manager->GetRectLights().size();
            capacity = binding.manager->GetMaxRectLightCount(); break;
        default: return false;
        }
        if (index >= count || index >= registrations->size() || index >= capacity ||
            (*registrations)[index].stableLightId == 0u) return false;
        stableLightId = (*registrations)[index].stableLightId;
        currentLightIndex = index;
        return true;
    }

	RuntimeTransformSnapshot EngineAPIImpl::GetRuntimeTransform(
		const std::string& entityGuid, RuntimeTransformSpace space) const
	{
		RuntimeTransformSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || entityGuid.empty())
			return snapshot;

		ReadRuntimeTransformById(
			scene,
			ResolveRuntimeTransformId(scene, entityGuid),
			entityGuid,
			space,
			snapshot);
		return snapshot;
	}

	std::vector<RuntimeMultiMeshGroupSnapshot> EngineAPIImpl::BuildRuntimeMultiMeshExpansionSnapshot()
	{
		std::vector<RuntimeMultiMeshGroupSnapshot> snapshots;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
			return snapshots;

		auto* database = Vans::VansProjectManager::Get().GetAssetDatabase();
		if (database == nullptr)
			return snapshots;

		const auto& groups = scene->GetMultiMeshGroups();
		snapshots.reserve(groups.size());
		for (const auto& [parentName, group] : groups)
		{
			if (group.sourceMesh == nullptr || group.childNodes.empty())
				continue;

			RuntimeMultiMeshGroupSnapshot snapshot;
			snapshot.parentName = group.parentName;
            snapshot.parentEntityGuid = group.parentEntityGuid;
			snapshot.children.reserve(group.childNodes.size());

			for (VansGraphics::VansRenderNode* childNode : group.childNodes)
			{
				if (childNode == nullptr || childNode->m_SubmeshIndex == UINT32_MAX)
					continue;

				RuntimeMultiMeshChildSnapshot child;
				child.enabled = childNode->IsEnabled();
				child.rayTracingRequested = childNode->m_RayTracingEnabled;
				child.meshSupportsRayTracing = childNode->m_Mesh && childNode->m_Mesh->m_SupportRayTracing;
				child.blasAvailable = childNode->m_Mesh && childNode->m_Mesh->GetBLAS() != VK_NULL_HANDLE;
				const auto& geometry = scene->GetRayTracingGeometry();
				child.rayTracingGeometryMember = std::find(geometry.instanceNodes.begin(),geometry.instanceNodes.end(),childNode) != geometry.instanceNodes.end();
				child.submeshIndex = childNode->m_SubmeshIndex;
				child.sourceNode = SanitizeRuntimeGeneratedMaterialText(childNode->m_Mesh ? childNode->m_Mesh->m_SourceNodeName : std::string{});
				child.sourceMaterial = SanitizeRuntimeGeneratedMaterialText(childNode->m_Material ? childNode->m_Material->m_AssetName : std::string{});
				const RuntimeGeneratedMaterialDraft material =
					BuildRuntimeGeneratedMaterialDraft(parentName, childNode, *database);
				child.materialGuid = material.guid;
				child.materialRequiresSave = material.requiresSave;
				child.materialSourcePath = material.sourcePath;
				child.materialSourceCanonicalJson = material.sourceCanonicalJson;
				child.materialMetaCanonicalJson = material.metaCanonicalJson;
				if (!child.materialGuid.empty())
					snapshot.children.push_back(std::move(child));
			}

			if (!snapshot.children.empty())
				snapshots.push_back(std::move(snapshot));
		}

		return snapshots;
	}

	std::vector<std::string> EngineAPIImpl::GetRuntimeCollisionLayerNames() const
	{
		std::vector<std::string> names;
		auto& layers = VansEngine::VansCollisionLayerManager::Get();
		names.reserve(static_cast<std::size_t>(layers.GetLayerCount()));
		for (int index = 0; index < layers.GetLayerCount(); ++index)
			names.push_back(layers.GetLayerName(index));
		return names;
	}

	void EngineAPIImpl::InstallRuntimeVehiclePhysicsStepCallback()
	{
		VansEngine::VansPhysicsSystem::GetInstance().SetPreSimulateCallback([this](float dt)
		{
			StepRuntimeVehicle(dt);
		});
	}

	void EngineAPIImpl::ClearRuntimePhysicsStepCallback()
	{
		VansEngine::VansPhysicsSystem::GetInstance().SetPreSimulateCallback(nullptr);
	}

	bool EngineAPIImpl::IsRuntimePhysicsRunning() const
	{
		return VansEngine::VansPhysicsSystem::GetInstance().IsSimulationRunning();
	}

	void EngineAPIImpl::StartRuntimePhysicsIfNeeded()
	{
		auto& physics = VansEngine::VansPhysicsSystem::GetInstance();
		if (!physics.IsSimulationRunning())
			physics.StartSimulation();
		else
			physics.ResumeSimulation();
	}

	void EngineAPIImpl::PauseRuntimePhysics()
	{
		VansEngine::VansPhysicsSystem::GetInstance().PauseSimulation();
	}

	void EngineAPIImpl::ResumeRuntimePhysics()
	{
		VansEngine::VansPhysicsSystem::GetInstance().ResumeSimulation();
	}

	void EngineAPIImpl::StepRuntimeVehicle(float deltaTimeSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->GetVehicle())
			return;

		scene->GetVehicle()->Step(deltaTimeSeconds);
	}

	void EngineAPIImpl::RunRuntimeGameplayFrame(double deltaSeconds)
	{
		class VansEditorRuntimeFramePreviewPort final : public IVansRuntimeFramePreviewPort
		{
		public:
			VansEditorRuntimeFramePreviewPort(EngineAPIImpl& editor, VansGraphics::VansScene* scene)
				: m_Editor(editor), m_Scene(scene)
			{
			}

			void AfterPrepareNavigation() override
			{
				m_Editor.TickNavigationAuthoringPreview();
			}

			void UpdatePostScriptControllers(const VansRuntimeFrameContext&) override
			{
				m_Scene->UpdateTimelinePreviewsPostScript(VansGraphics::VansTimer::GetRealDeltaTime());
			}

			void UpdateCameraControllers(const VansRuntimeFrameContext& frame) override
			{
				m_Scene->UpdateTimelinePreviewsCamera(frame.m_DeltaSeconds);
			}

		private:
			EngineAPIImpl& m_Editor;
			VansGraphics::VansScene* m_Scene;
		};

		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		const bool sceneReady = scene && scene->IsSceneReady();
		const VansRuntimeFramePolicy policy{
			sceneReady,
			sceneReady && IsRuntimePhysicsRunning(),
			sceneReady && m_PlayState == EnginePlayState::Play,
			sceneReady
		};
		VansSceneRuntimeFramePort runtimePort(scene, m_ScriptContext);
		VansEditorRuntimeFramePreviewPort previewPort(*this, scene);
		VansRuntimeFrameScheduler::RunGameplay(runtimePort, &previewPort, policy, {deltaSeconds});
	}

	TimelinePreviewResult EngineAPIImpl::GetTimelinePreview(const std::string& previewId) const
	{
		TimelinePreviewResult result;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		int state = 0;
		std::int64_t tick = 0;
		if (!scene || !scene->GetTimelinePreviewState(previewId, state, tick))
		{
			result.message = "Timeline preview is detached";
			return result;
		}
		result.success = true;
		result.currentTick = tick;
		switch (static_cast<Vans::VansTimelinePlayerState>(state))
		{
		case Vans::VansTimelinePlayerState::Playing: result.state = TimelinePreviewState::Playing; break;
		case Vans::VansTimelinePlayerState::Paused: result.state = TimelinePreviewState::Paused; break;
		case Vans::VansTimelinePlayerState::Completed: result.state = TimelinePreviewState::Completed; break;
		case Vans::VansTimelinePlayerState::Error: result.state = TimelinePreviewState::Error; break;
		default: result.state = TimelinePreviewState::Stopped; break;
		}
		return result;
	}

	TimelinePreviewResult EngineAPIImpl::StartTimelinePreview(const TimelinePreviewStartRequest& request)
	{
		TimelinePreviewResult result;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
		{
			result.message = "Runtime scene is not ready";
			return result;
		}
		std::string ownerEntityGuid = request.ownerEntityGuid;
		if (ownerEntityGuid.empty() && !request.sourceAssetPath.empty())
		{
			const Vans::VansAssetDatabase* database =
				Vans::VansProjectManager::Get().GetAssetDatabase();
			const auto record = database
				? database->Find(std::filesystem::path(request.sourceAssetPath)) : std::nullopt;
			if (record && record->type == Vans::VansAssetType::Timeline)
				ownerEntityGuid = scene->FindTimelineInstanceOwnerGuid(record->guid.ToString());
		}
		if (!scene->StartTimelinePreview(request.previewId, request.canonicalJson,
			ownerEntityGuid, request.safeEvents, request.includeSubTimelines, result.message))
			return result;
		result = GetTimelinePreview(request.previewId);
		result.ownerEntityGuid = std::move(ownerEntityGuid);
		return result;
	}

	TimelinePreviewResult EngineAPIImpl::ConfigureTimelinePreviewPlayback(
		const TimelinePreviewPlaybackRequest& request)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->ConfigureTimelinePreviewPlayback(request.previewId,
			request.playRate, request.direction, request.loopPlaybackRange, request.safeEvents, request.includeSubTimelines))
			return { false, TimelinePreviewState::Detached, 0, "Timeline preview is unavailable" };
		return GetTimelinePreview(request.previewId);
	}

	TimelinePreviewResult EngineAPIImpl::PlayTimelinePreview(const std::string& previewId)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->PlayTimelinePreview(previewId))
			return { false, TimelinePreviewState::Detached, 0, "Timeline preview is unavailable" };
		return GetTimelinePreview(previewId);
	}

	TimelinePreviewResult EngineAPIImpl::PauseTimelinePreview(const std::string& previewId)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->PauseTimelinePreview(previewId))
			return { false, TimelinePreviewState::Detached, 0, "Timeline preview is unavailable" };
		return GetTimelinePreview(previewId);
	}

	TimelinePreviewResult EngineAPIImpl::SeekTimelinePreview(
		const std::string& previewId,
		std::int64_t tick,
		bool safeEdges)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->SeekTimelinePreview(previewId, tick, safeEdges))
			return { false, TimelinePreviewState::Detached, 0, "Timeline preview is unavailable" };
		return GetTimelinePreview(previewId);
	}

	TimelinePreviewResult EngineAPIImpl::StopTimelinePreview(const std::string& previewId)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		TimelinePreviewResult result;
		result.success = scene && scene->StopTimelinePreview(previewId);
		result.state = TimelinePreviewState::Detached;
		if (!result.success) result.message = "Timeline preview is unavailable";
		return result;
	}

	void EngineAPIImpl::InitializeRuntimeScripts()
	{
		if (!m_ScriptContext)
			m_ScriptContext = &GetDefaultScriptContext();
		m_ScriptContext->VansScriptSetup();
	}

	void EngineAPIImpl::SetupRuntimeScriptProjectVenv(const std::string& projectRootPath)
	{
		if (!m_ScriptContext)
			m_ScriptContext = &GetDefaultScriptContext();
		m_ScriptContext->SetActiveProjectRoot(projectRootPath);
	}

	void EngineAPIImpl::ReloadRuntimeScripts()
	{
		if (m_ScriptContext)
			m_ScriptContext->ReloadAllLuaScripts(m_PlayState != EnginePlayState::Edit);
	}

	void EngineAPIImpl::DiscardStaleRuntimeRedo() const
	{
		if (!m_RedoStack.empty() &&
			m_RedoRevision != Vans::VansAuthoringHistory::CurrentRevision())
		{
			m_RedoStack.clear();
			m_RedoRevision = 0;
		}
	}

	EditorCommandHistorySnapshot EngineAPIImpl::GetRuntimeCommandHistory() const
	{
		DiscardStaleRuntimeRedo();
		return {
			m_UndoStack.empty() ? 0 : m_UndoStack.back().sequence,
			m_RedoStack.empty() ? 0 : m_RedoStack.back().sequence
		};
	}

	void EngineAPIImpl::Undo()
	{
		if (m_UndoStack.empty())
			return;
		if (m_RenderSystem && !m_RenderSystem->WaitForIdle())
			return;
		DiscardStaleRuntimeRedo();

		RuntimeHistoryEntry entry = std::move(m_UndoStack.back());
		m_UndoStack.pop_back();
		EngineCommandContext context(m_Scene, m_Device);
		entry.command->Undo(context);
		if (m_RedoStack.empty())
			m_RedoRevision = Vans::VansAuthoringHistory::CurrentRevision();
		m_RedoStack.push_back(std::move(entry));
		m_AllowNextCommandMerge = false;
	}

	void EngineAPIImpl::Redo()
	{
		DiscardStaleRuntimeRedo();
		if (m_RedoStack.empty())
			return;
		if (m_RenderSystem && !m_RenderSystem->WaitForIdle())
			return;

		RuntimeHistoryEntry entry = std::move(m_RedoStack.back());
		m_RedoStack.pop_back();
		EngineCommandContext context(m_Scene, m_Device);
		entry.command->Execute(context);
		m_UndoStack.push_back(std::move(entry));
		if (m_RedoStack.empty())
			m_RedoRevision = 0;
		m_AllowNextCommandMerge = false;
	}

}
