#include "../../SceneCore/VansSceneEnvironmentAuthoring.h"
#include "../../SceneCore/VansSceneRainAuthoring.h"
#include "../../SceneCore/VansSceneWindAuthoring.h"
#include "../../AICore/VansAIWorld.h"
#include "../../RenderCore/VansCameraControlArbiter.h"
#include "../../ParticleCore/Authoring/VansParticleAuthoringSchema.h"
#include "EngineAPIImpl.h"
#include "VansEditorRuntimeComponentAccess.h"
#include "VansEditorValueConversions.h"
#include "../../Util/VansProfiler.h"
#include "VansRenderTexturePreviewSession.h"
#include "VansEditorPreviewRegistry.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../RenderCore/PcgCore/VansPcgSplineFieldResources.h"
#include "../../RenderCore/WaterCore/VansWaterGeometryClipmap.h"

#include "AnimationAuthoringBridge.h"
#include "AnimationPreviewAttachmentAuthoringService.h"
#include "AnimationPreviewAdoptService.h"
#include "AnimationPreviewRigAuthoringService.h"
#include "AnimationPreviewParameterEditing.h"
#include "EngineCommandContext.h"
#include "ModelAssetPlacementPreparationService.h"
#include "RuntimeGeneratedMaterialAssetService.h"
#include "VansMaterialLiveEditService.h"
#include "VansEditorTextureBridge.h"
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
#include "../../RenderCore/Serialization/VansPostProcessProfileJsonCodec.h"
#include "../../RenderCore/ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "../../RenderCore/VansScene.h"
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
#include <stdexcept>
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

		struct RenderSettingsTransactionState final
		{
			enum class Operation
			{
				ApplyUpscaler,
				ApplyCommandRecording,
				ApplyTransparency,
				ApplyProjectRuntimeConfig,
				RefreshPipelineCachePath
			};

			Operation operation = Operation::ApplyUpscaler;
			VansGraphics::VansUpscalerConfig upscalerConfig;
			VansGraphics::VansUpscalerSelectionChange upscalerSelection;
			VansGraphics::VansRenderRuntimeConfig runtimeConfig;
			CommandRecordingSettingsSnapshot commandRecording;
			VansGraphics::VansTransparencyConfig transparency;
			std::string transparencyError;
			std::uint32_t outputWidth = 0;
			std::uint32_t outputHeight = 0;
		};

		// EngineAPILayer 只负责 DTO/设置翻译；所有会改变 Vulkan backend 的操作
		// 都作为有序事务进入 RenderThread，不能从 Editor/Main 直接写 device。
		class RenderSettingsTransaction final
			: public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			explicit RenderSettingsTransaction(
				std::shared_ptr<RenderSettingsTransactionState> state)
				: m_State(std::move(state)) {}

			bool Execute(VansGraphics::VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
				if (!m_State || !device)
					return false;

				switch (m_State->operation)
				{
				case RenderSettingsTransactionState::Operation::ApplyUpscaler:
					m_State->upscalerSelection = device->RequestUpscalerConfig(
						m_State->upscalerConfig,
						m_State->outputWidth,
						m_State->outputHeight);
					if (!m_State->upscalerSelection.accepted)
						return false;
					// 在事务返回前完成 resolution-owned 资源切换，使下一次
					// Main BuildRenderViewSnapshot 读取到匹配的新 render extent。
					device->CommitRenderRuntimeConfigAtSafePoint();
					{
						const VkExtent2D outputExtent = device->GetUpscalerOutputExtent();
						m_State->outputWidth = outputExtent.width;
						m_State->outputHeight = outputExtent.height;
					}
					return true;
				case RenderSettingsTransactionState::Operation::ApplyCommandRecording:
				{
					const bool applied = device->ApplyCommandRecordingSettings(
						m_State->commandRecording.parallelEnabled,
						m_State->commandRecording.framesInFlight,
						m_State->commandRecording.asyncComputeRequested);
					if (!applied && device->HasFSRContextDestructionFailure())
						device->CommitRenderRuntimeConfigAtSafePoint();
					return applied;
				}
				case RenderSettingsTransactionState::Operation::ApplyProjectRuntimeConfig:
				{
					device->GetPipelineCacheService().RefreshPersistencePath();
					const VkExtent2D outputExtent = device->GetUpscalerOutputExtent();
					m_State->upscalerSelection = device->ApplyRenderRuntimeConfig(
						m_State->runtimeConfig,
						outputExtent.width,
						outputExtent.height);
					if (!m_State->upscalerSelection.accepted)
					{
						if (device->HasFSRContextDestructionFailure())
							device->CommitRenderRuntimeConfigAtSafePoint();
						return false;
					}
					device->CommitRenderRuntimeConfigAtSafePoint();
					const VkExtent2D appliedOutputExtent = device->GetUpscalerOutputExtent();
					m_State->outputWidth = appliedOutputExtent.width;
					m_State->outputHeight = appliedOutputExtent.height;
					return true;
				}
				case RenderSettingsTransactionState::Operation::ApplyTransparency:
					return device->ApplyTransparencyConfigAtSafePoint(m_State->transparency, m_State->transparencyError);
				case RenderSettingsTransactionState::Operation::RefreshPipelineCachePath:
					device->GetPipelineCacheService().RefreshPersistencePath();
					return true;
				}
				return false;
			}

		private:
			std::shared_ptr<RenderSettingsTransactionState> m_State;
		};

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

		bool TryToRenderBackend(
			UpscalerBackend backend,
			VansGraphics::VansUpscalerBackend& output)
		{
			switch (backend)
			{
			case UpscalerBackend::Off:
				output = VansGraphics::VansUpscalerBackend::Off;
				return true;
			case UpscalerBackend::FSR:
				output = VansGraphics::VansUpscalerBackend::FSR;
				return true;
			case UpscalerBackend::DLSS:
				output = VansGraphics::VansUpscalerBackend::DLSS;
				return true;
			default:
				return false;
			}
		}

		UpscalerBackend ToEditorBackend(VansGraphics::VansUpscalerBackend backend)
		{
			switch (backend)
			{
			case VansGraphics::VansUpscalerBackend::Off: return UpscalerBackend::Off;
			case VansGraphics::VansUpscalerBackend::FSR: return UpscalerBackend::FSR;
			case VansGraphics::VansUpscalerBackend::DLSS: return UpscalerBackend::DLSS;
			default: return UpscalerBackend::Off;
			}
		}

		bool TryToRenderQuality(
			UpscaleQualityMode quality,
			VansGraphics::VansUpscaleQualityMode& output)
		{
			switch (quality)
			{
			case UpscaleQualityMode::NativeAA:
				output = VansGraphics::VansUpscaleQualityMode::NativeAA;
				return true;
			case UpscaleQualityMode::Quality:
				output = VansGraphics::VansUpscaleQualityMode::Quality;
				return true;
			case UpscaleQualityMode::Balanced:
				output = VansGraphics::VansUpscaleQualityMode::Balanced;
				return true;
			case UpscaleQualityMode::Performance:
				output = VansGraphics::VansUpscaleQualityMode::Performance;
				return true;
			case UpscaleQualityMode::UltraPerformance:
				output = VansGraphics::VansUpscaleQualityMode::UltraPerformance;
				return true;
			default:
				return false;
			}
		}

		UpscaleQualityMode ToEditorQuality(VansGraphics::VansUpscaleQualityMode quality)
		{
			switch (quality)
			{
			case VansGraphics::VansUpscaleQualityMode::NativeAA:
				return UpscaleQualityMode::NativeAA;
			case VansGraphics::VansUpscaleQualityMode::Quality:
				return UpscaleQualityMode::Quality;
			case VansGraphics::VansUpscaleQualityMode::Balanced:
				return UpscaleQualityMode::Balanced;
			case VansGraphics::VansUpscaleQualityMode::Performance:
				return UpscaleQualityMode::Performance;
			case VansGraphics::VansUpscaleQualityMode::UltraPerformance:
				return UpscaleQualityMode::UltraPerformance;
			default:
				return UpscaleQualityMode::NativeAA;
			}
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
		using LayerPreviewCache = VansEditorPreviewRegistry::LayerPreviewCache;

		void RetireImageView(VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device, VkDevice logicalDevice, VkImageView view)
		{
			if (view == VK_NULL_HANDLE || logicalDevice == VK_NULL_HANDLE) return;
			previewState.RetireResource([logicalDevice, view]() mutable
				{ VansGraphics::VansVKImage::DestroyImageView(logicalDevice, view); }, device);
		}

		std::filesystem::path ResolveEditorUIAssetPath(const std::string& path)
		{
			std::filesystem::path candidate(path);
			if (candidate.is_absolute())
				return candidate;

			auto& projectManager = Vans::VansProjectManager::Get();
			if (projectManager.IsProjectLoaded())
				return std::filesystem::path(projectManager.ResolveAssetPath(path));

			const std::string& engineRoot = projectManager.GetPathResolver().GetEngineRoot();
			return engineRoot.empty() ? candidate : std::filesystem::path(engineRoot) / path;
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

		void RecordPreviewImageBarrier(
			VkCommandBuffer cmd,
			VkImage image,
			VkImageLayout oldLayout,
			VkImageLayout newLayout,
			VkAccessFlags srcAccess,
			VkAccessFlags dstAccess,
			VkPipelineStageFlags srcStage,
			VkPipelineStageFlags dstStage)
		{
			VkImageMemoryBarrier barrier{};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.srcAccessMask = srcAccess;
			barrier.dstAccessMask = dstAccess;
			barrier.oldLayout = oldLayout;
			barrier.newLayout = newLayout;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			barrier.subresourceRange.baseMipLevel = 0;
			barrier.subresourceRange.levelCount = 1;
			barrier.subresourceRange.baseArrayLayer = 0;
			barrier.subresourceRange.layerCount = 1;
			VansGraphics::vkCmdPipelineBarrier(
				cmd,
				srcStage,
				dstStage,
				0,
				0,
				nullptr,
				0,
				nullptr,
				1,
				&barrier);
		}

		bool CreateUIPreviewRenderPass(
			VkDevice device,
			VkFormat format,
			VkRenderPass& renderPass,
			std::string& error)
		{
			VkAttachmentDescription colorAttachment{};
			colorAttachment.format = format;
			colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
			colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			colorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			VkAttachmentReference colorReference{};
			colorReference.attachment = 0;
			colorReference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			VkSubpassDescription subpass{};
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount = 1;
			subpass.pColorAttachments = &colorReference;

			VkSubpassDependency dependencies[2]{};
			dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
			dependencies[0].dstSubpass = 0;
			dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			dependencies[0].srcAccessMask = 0;
			dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			dependencies[1].srcSubpass = 0;
			dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
			dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			VkRenderPassCreateInfo createInfo{};
			createInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
			createInfo.attachmentCount = 1;
			createInfo.pAttachments = &colorAttachment;
			createInfo.subpassCount = 1;
			createInfo.pSubpasses = &subpass;
			createInfo.dependencyCount = 2;
			createInfo.pDependencies = dependencies;

			const VkResult result = VansGraphics::vkCreateRenderPass(
				device,
				&createInfo,
				nullptr,
				&renderPass);
			if (result != VK_SUCCESS)
			{
				error = "Failed to create UI preview render pass.";
				return false;
			}
			return true;
		}

		bool ReadEditorUIScreenConfig(const std::string& path,
		                              VansRuntime::VansUIScreenConfig& config,
		                              std::vector<std::string>& diagnostics)
		{
			if (path.find(".vui.") == std::string::npos)
				return false;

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

		void AppendScreenConfigDiagnostics(const std::string& path, UIDiagnosticsSnapshot& diagnostics)
		{
			if (path.find(".vui.") == std::string::npos)
				return;

			VansRuntime::VansUIScreenConfig config;
			std::vector<std::string> configDiagnostics;
			const bool configOk = ReadEditorUIScreenConfig(path, config, configDiagnostics);

			diagnostics.messages.push_back(configOk ? "Config: valid screen asset." : "Config: invalid screen asset.");
			for (const std::string& message : configDiagnostics)
				diagnostics.messages.push_back(message);

			diagnostics.messages.push_back("XAML asset: " + config.xamlAssetGuid);
			diagnostics.messages.push_back("Budget: drawCalls <= " + std::to_string(config.performanceBudget.maxDrawCalls)
				+ ", textureMB <= " + std::to_string(config.performanceBudget.maxTextureMemoryMB)
				+ ", layoutMs <= " + std::to_string(config.performanceBudget.maxLayoutMs));
			for (const std::string& tokenAssetGuid : config.tokenAssetGuids)
				diagnostics.messages.push_back("Tokens: " + tokenAssetGuid);
			for (const std::string& localizationAssetGuid : config.localizationAssetGuids)
				diagnostics.messages.push_back("Localization: " + localizationAssetGuid);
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
			for (auto& cache : previewState.frameImageCaches)
				for (auto& target : cache.targets)
			{
				previewState.RetireTexture(target.registration, device);
				RetireImageView(previewState, device, logicalDevice, target.opaqueView);
				target = {};
			}
			previewState.frameImageCaches.clear();

			for (auto& cache : previewState.layerCaches)
			{
				previewState.RetireTexture(cache.registration, device);
				RetireImageView(previewState, device, logicalDevice, cache.view);
				cache = {};
			}
			previewState.layerCaches.clear();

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
				cache.registration = previewState.RegisterTexture(
					"render-texture:" + std::to_string(id),
					sampler,
					opaque ? cache.opaqueView : imageView,
					layout,
					image.GetImage(),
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

		RenderTexturePreview BuildFrameImagePreview(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device,
			VansGraphics::VansRenderPassManager& passes,
			RenderTextureId id,
			const char* name,
			VansGraphics::VansVKImage& first,
			VansGraphics::VansVKImage* second,
			bool opaque = false)
		{
			auto& caches = previewState.frameImageCaches;
			auto it = std::find_if(caches.begin(), caches.end(),
				[id](const VansEditorPreviewRegistry::FramePreviewTextureCache& cache)
				{ return cache.id == id; });
			if (it == caches.end())
				it = caches.insert(caches.end(),
					VansEditorPreviewRegistry::FramePreviewTextureCache{ id });
			RenderTexturePreview preview = BuildImagePreviewInCache(
				previewState, device, it->targets[0], id, name, first,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_NULL_HANDLE, opaque);
			if (!preview.texture)
				return preview;
			if (passes.GetGBufferFrameTargetCount() == 1)
			{
				Vans::Editor::VansEditorTextureBridge::UnregisterFrameTextureVariant(
					preview.texture);
				return preview;
			}
			if (second == nullptr)
				return { id, preview.name, nullptr, 0, 0 };
			const EditorTextureHandle alternate = BuildImagePreviewInCache(
				previewState, device, it->targets[1], id, name, *second,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_NULL_HANDLE, opaque).texture;
			if (!Vans::Editor::VansEditorTextureBridge::RegisterFrameTextureVariant(
				preview.texture, alternate))
				preview.texture = nullptr;
			return preview;
		}

		RenderTexturePreview BuildFrameImagePreviewById(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device,
			VansGraphics::VansRenderPassManager& passes,
			RenderTextureId id)
		{
			const bool hasSecond = passes.GetGBufferFrameTargetCount() > 1;
			switch (id)
			{
			case 100:
				return BuildFrameImagePreview(previewState, device, passes, id,
					"GBuffer 0 (Albedo + Roughness)", passes.GetGbuffer0(0),
					hasSecond ? &passes.GetGbuffer0(1) : nullptr);
			case 101:
				return BuildFrameImagePreview(previewState, device, passes, id,
					"GBuffer 1 (Metallic + AO + MatID)", passes.GetGbuffer1(0),
					hasSecond ? &passes.GetGbuffer1(1) : nullptr);
			case 102:
				return BuildFrameImagePreview(previewState, device, passes, id,
					"GBuffer 2 (WorldPos + LinearDepth)", passes.GetGbuffer2(0),
					hasSecond ? &passes.GetGbuffer2(1) : nullptr);
			case 103:
				return BuildFrameImagePreview(previewState, device, passes, id,
					"Normal", passes.GetNormal(0),
					hasSecond ? &passes.GetNormal(1) : nullptr, true);
			case 140:
				return BuildFrameImagePreview(previewState, device, passes, id,
					"Motion Vector", passes.GetMotionVector(0),
					hasSecond ? &passes.GetMotionVector(1) : nullptr);
			default:
				return {};
			}
		}

		void RetireSecondFramePreviewTargets(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device)
		{
			const VkDevice logicalDevice = device ? device->GetLogicDevice() : VK_NULL_HANDLE;
			for (auto& cache : previewState.frameImageCaches)
			{
				if (cache.targets[0].texture)
					Vans::Editor::VansEditorTextureBridge::UnregisterFrameTextureVariant(
						cache.targets[0].texture);
				auto& second = cache.targets[1];
				previewState.RetireTexture(second.registration, device);
				RetireImageView(previewState, device, logicalDevice, second.opaqueView);
				second = {};
			}
		}

		void RefreshCachedFrameImagePreviews(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* device,
			VansGraphics::VansRenderPassManager& passes)
		{
			if (passes.GetGBufferFrameTargetCount() == 0)
				return;
			std::vector<RenderTextureId> activeIds;
			activeIds.reserve(previewState.frameImageCaches.size());
			for (const auto& cache : previewState.frameImageCaches)
				activeIds.push_back(cache.id);
			for (RenderTextureId id : activeIds)
				BuildFrameImagePreviewById(previewState, device, passes, id);
		}

		RenderTexturePreview BuildLayerImagePreview(
			VansEditorPreviewRegistry& previewState,
			VansGraphics::VansVKDevice* renderDevice,
			RenderTextureId id,
			const char* name,
			VansGraphics::VansVKImage& image,
			std::uint32_t requestedLayer,
			std::uint32_t requestedMip,
			VkImageLayout layout)
		{
			RenderTexturePreview preview;
			preview.id = id;
			preview.name = name ? name : "";

			const VkDevice logicalDevice = renderDevice ? renderDevice->GetLogicDevice() : VK_NULL_HANDLE;
			if (logicalDevice == VK_NULL_HANDLE || image.GetImage() == VK_NULL_HANDLE || image.GetSampler() == VK_NULL_HANDLE)
				return preview;

			const uint32_t layerCount = std::max(image.GetImageCreateInfo().arrayLayers, 1u);
			const uint32_t layer = std::min(requestedLayer, layerCount - 1u);
			const uint32_t mipCount = std::max(image.GetImageCreateInfo().mipLevels, 1u);
			const uint32_t mipLevel = std::min(requestedMip, mipCount - 1u);

			auto& caches = previewState.layerCaches;

			auto it = std::find_if(caches.begin(), caches.end(),
				[id](const LayerPreviewCache& cache)
				{
					return cache.id == id;
				});
			if (it == caches.end())
				it = caches.insert(caches.end(), LayerPreviewCache{ id });

			if (!it->texture || it->image != image.GetImage() ||
				it->layer != layer || it->mipLevel != mipLevel)
			{
				previewState.RetireTexture(it->registration, renderDevice);
				it->texture = nullptr;
				if (it->view != VK_NULL_HANDLE)
				{
					RetireImageView(previewState, renderDevice, logicalDevice, it->view);
					it->view = VK_NULL_HANDLE;
				}

				it->view = image.CreateLayerMipView(logicalDevice, layer, mipLevel);
				it->image = image.GetImage();
				it->layer = layer;
				it->mipLevel = mipLevel;
				if (it->view != VK_NULL_HANDLE)
				{
					it->registration = previewState.RegisterTexture(
						"render-layer:" + std::to_string(id),
						image.GetSampler(),
						it->view,
						layout,
						image.GetImage(),
						it->texture);
				}
			}

			VkExtent3D extent = image.GetImageDimension();
			preview.texture = it->texture;
			preview.width = (std::max)(extent.width >> mipLevel, 1u);
			preview.height = (std::max)(extent.height >> mipLevel, 1u);
			return preview;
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
			bool enableTargetPostProcess,
			bool enableRootMotion,
			bool externalPoseTarget,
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
			options.mode = externalPoseTarget
				? VansGraphics::VansAnimatorRuntimeCompileMode::ExternalPoseTarget
				: VansGraphics::VansAnimatorRuntimeCompileMode::FullGraph;
			options.enableTargetPostProcess = enableTargetPostProcess;
			options.enableFinalComposition = enableTargetPostProcess;
			options.enableRootMotion = enableRootMotion && !externalPoseTarget;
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
			std::unique_ptr<VansGraphics::VansAnimGraph> originalTargetPostProcess;
			std::unique_ptr<VansGraphics::VansAnimGraph> originalFinalComposition;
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
					m_State->renderer->GetColorImage().GetSampler(),
					m_State->renderer->GetColorImage().GetImageView(),
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					m_State->renderer->GetColorImage().GetImage(),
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

		bool ApplyRuntimeLightEdit(
			const RuntimeLightEdit& patch,
			const RuntimeLightBinding& binding)
		{
			if (!binding.manager)
				return false;

            if (patch.writeCookie && binding.index >= 0 &&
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
				auto& light = lights[static_cast<std::size_t>(binding.index)];
				if (patch.writeColor)
					light.m_Color = ToRuntimeVec3(patch.color);
				if (patch.writeIntensity)
					light.m_Intensity = patch.intensity;
				if (patch.writeRectWidth)
					light.m_HalfWidth = patch.rectWidth * 0.5f;
				if (patch.writeRectHeight)
					light.m_HalfHeight = patch.rectHeight * 0.5f;
				if (patch.writeRectRange)
					light.m_Range = patch.rectRange;
				if (patch.writeRectTwoSided)
					light.m_TwoSided = patch.rectTwoSided;
				if (patch.writeRectShadow)
				{
					auto& registrations = binding.manager->GetRectShadowRegistrations();
					if (static_cast<std::size_t>(binding.index) < registrations.size())
						registrations[static_cast<std::size_t>(binding.index)].settings.castShadows = patch.rectShadowIndex >= 0.0f;
				}
				return true;
			}
			}
			return false;
		}

		void CommitRuntimeLighting(VansGraphics::VansScene* scene)
		{
			if (!scene)
				return;

			VansGraphics::VansLightManager* lightManager = scene->GetLightManager();
			if (!lightManager)
				return;

			lightManager->RefreshDerivedLightingState();
		}

		LightingSettingsSnapshot CaptureLightingSettings(VansGraphics::VansLightManager* lightManager)
		{
			LightingSettingsSnapshot snapshot;
			if (!lightManager)
				return snapshot;

			const auto& directionalLights = lightManager->GetDirectionLights();
			snapshot.directionalLights.reserve(directionalLights.size());
			for (const auto& source : directionalLights)
			{
				DirectionalLightSettings light;
                light.cookie = lightManager->Cookie(0, static_cast<unsigned>(snapshot.directionalLights.size()));
				light.direction = ToEditorVec3(source.m_Direction);
				light.color = ToEditorVec3(source.m_Color);
				light.intensity = source.m_Intensity;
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
				light.intensity = source.m_Intensity;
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

		void ApplyLightingSettingsToManager(
			VansGraphics::VansLightManager* lightManager,
			const LightingSettingsSnapshot& settings)
		{
			if (!lightManager)
				return;

			auto& directionalLights = lightManager->GetDirectionLights();
			const std::size_t directionalCount = std::min(directionalLights.size(), settings.directionalLights.size());
			for (std::size_t i = 0; i < directionalCount; ++i)
			{
                lightManager->Cookie(0, static_cast<unsigned>(i)) = VansGraphics::VansLightCookieSettings(settings.directionalLights[i].cookie);
				const DirectionalLightSettings& source = settings.directionalLights[i];
				directionalLights[i].m_Direction = ToRuntimeVec3(source.direction);
				directionalLights[i].m_Color = ToRuntimeVec3(source.color);
				directionalLights[i].m_Intensity = source.intensity;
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
				rectLights[i].m_Position = ToRuntimeVec3(source.position);
				rectLights[i].m_Normal = ToRuntimeVec3(source.normal);
				rectLights[i].m_Color = ToRuntimeVec3(source.color);
				rectLights[i].m_Intensity = source.intensity;
				rectLights[i].m_HalfWidth = std::max(source.width * 0.5f, 0.001f);
				rectLights[i].m_HalfHeight = std::max(source.height * 0.5f, 0.001f);
				rectLights[i].m_Range = std::max(source.range, 0.01f);
				rectLights[i].m_TwoSided = source.twoSided ? 1.0f : 0.0f;
				if (i < rectRegistrations.size())
					applyShadow(source.shadow, rectRegistrations[i].settings);
			}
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

				if (!m_HasBefore)
				{
					m_Before = CaptureLightingSettings(lightManager);
					m_HasBefore = true;
				}

				ApplyLightingSettingsToManager(lightManager, m_Settings);
				CommitRuntimeLighting(scene);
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
				CommitRuntimeLighting(scene);
			}

			std::string GetDescription() const override
			{
				return "Set lighting settings";
			}

			bool CanMergeWith(const IVansEditorRuntimeCommand& other) const override
			{
				return dynamic_cast<const SetLightingSettingsCommand*>(&other) != nullptr;
			}

			bool MergeWith(const IVansEditorRuntimeCommand& other, EngineCommandContext& context) override
			{
				const auto* next = dynamic_cast<const SetLightingSettingsCommand*>(&other);
				if (!next)
					return false;

				m_Settings = next->m_Settings;
				Execute(context);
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
		PostProcessSettingsSnapshot ToAPIPostProcessSettings(
			const VansGraphics::VansPostProcessProfile& source)
		{
			PostProcessSettingsSnapshot settings;
			settings.available = true;
			settings.enableAutoExposure = source.m_EnableAutoExposure;
			settings.exposureCompensation = source.m_ExposureCompensation;
			settings.minEV100 = source.m_MinEV100;
			settings.maxEV100 = source.m_MaxEV100;
			settings.adaptationSpeedUp = source.m_AdaptationSpeedUp;
			settings.adaptationSpeedDown = source.m_AdaptationSpeedDown;
			settings.enableBloom = source.m_EnableBloom;
			settings.bloomThreshold = source.m_BloomThreshold;
			settings.bloomKnee = source.m_BloomKnee;
			settings.bloomIntensity = source.m_BloomIntensity;
			settings.bloomScatter = source.m_BloomScatter;
			settings.bloomClamp = source.m_BloomClamp;
			settings.bloomTintR = source.m_BloomTintR;
			settings.bloomTintG = source.m_BloomTintG;
			settings.bloomTintB = source.m_BloomTintB;
			settings.bloomShapeMode = source.m_BloomShapeMode;
			settings.bloomShapeIntensity = source.m_BloomShapeIntensity;
			settings.bloomShapeBlend = source.m_BloomShapeBlend;
			settings.bloomShapeAngleDeg = source.m_BloomShapeAngleDeg;
			settings.bloomAnamorphicStretch = source.m_BloomAnamorphicStretch;
			settings.bloomStreakCount = source.m_BloomStreakCount;
			settings.bloomStreakLength = source.m_BloomStreakLength;
			settings.bloomStreakAttenuation = source.m_BloomStreakAttenuation;
			settings.enableDOF = source.m_EnableDOF;
			settings.focusDistance = source.m_FocusDistance;
			settings.focalLengthMm = source.m_FocalLengthMm;
			settings.fStop = source.m_FStop;
			settings.sensorHeightMm = source.m_SensorHeightMm;
			settings.maxCoC = source.m_MaxCoC;
			settings.dofBlurTransmissionBackground = source.m_DOFBlurTransmissionBackground;
			settings.toneMapperType = source.m_ToneMapperType;
			settings.whitePoint = source.m_WhitePoint;
			settings.enableColorGrading = source.m_EnableColorGrading;
			settings.contrast = source.m_Contrast;
			settings.saturation = source.m_Saturation;
			settings.hueShift = source.m_HueShift;
			settings.temperature = source.m_Temperature;
			settings.tint = source.m_Tint;
			return settings;
		}

		void ApplyPostProcessSettingsToProfile(
			const PostProcessSettingsSnapshot& settings,
			VansGraphics::VansPostProcessProfile& destination)
		{
			destination.m_EnableAutoExposure = settings.enableAutoExposure;
			destination.m_ExposureCompensation = std::clamp(settings.exposureCompensation, -16.0f, 16.0f);
			destination.m_MinEV100 = std::clamp(settings.minEV100, -24.0f, 24.0f);
			destination.m_MaxEV100 = std::clamp(settings.maxEV100, destination.m_MinEV100, 24.0f);
			destination.m_AdaptationSpeedUp = std::clamp(settings.adaptationSpeedUp, 0.0f, 20.0f);
			destination.m_AdaptationSpeedDown = std::clamp(settings.adaptationSpeedDown, 0.0f, 20.0f);
			destination.m_EnableBloom = settings.enableBloom;
			destination.m_BloomThreshold = std::clamp(settings.bloomThreshold, 0.0f, 64.0f);
			destination.m_BloomKnee = std::clamp(settings.bloomKnee, 0.0f, 1.0f);
			destination.m_BloomIntensity = std::clamp(settings.bloomIntensity, 0.0f, 10.0f);
			destination.m_BloomScatter = std::clamp(settings.bloomScatter, 0.0f, 1.0f);
			destination.m_BloomClamp = std::clamp(settings.bloomClamp, 0.0f, 1024.0f);
			destination.m_BloomTintR = std::clamp(settings.bloomTintR, 0.0f, 8.0f);
			destination.m_BloomTintG = std::clamp(settings.bloomTintG, 0.0f, 8.0f);
			destination.m_BloomTintB = std::clamp(settings.bloomTintB, 0.0f, 8.0f);
			destination.m_BloomShapeMode = std::clamp(settings.bloomShapeMode, 0, 2);
			destination.m_BloomShapeIntensity = std::clamp(settings.bloomShapeIntensity, 0.0f, 4.0f);
			destination.m_BloomShapeBlend = std::clamp(settings.bloomShapeBlend, 0.0f, 1.0f);
			destination.m_BloomShapeAngleDeg = std::clamp(settings.bloomShapeAngleDeg, -360.0f, 360.0f);
			destination.m_BloomAnamorphicStretch = std::clamp(settings.bloomAnamorphicStretch, 0.0f, 16.0f);
			destination.m_BloomStreakCount = std::clamp(settings.bloomStreakCount, 2, 8);
			destination.m_BloomStreakLength = std::clamp(settings.bloomStreakLength, 0.0f, 128.0f);
			destination.m_BloomStreakAttenuation = std::clamp(settings.bloomStreakAttenuation, 0.0f, 0.98f);
			destination.m_EnableDOF = settings.enableDOF;
			destination.m_FocusDistance = std::clamp(settings.focusDistance, 0.01f, 100000.0f);
			destination.m_FocalLengthMm = std::clamp(settings.focalLengthMm, 8.0f, 300.0f);
			destination.m_FStop = std::clamp(settings.fStop, 0.7f, 32.0f);
			destination.m_SensorHeightMm = std::clamp(settings.sensorHeightMm, 1.0f, 80.0f);
			destination.m_MaxCoC = std::clamp(settings.maxCoC, 0.0f, 64.0f);
			destination.m_DOFBlurTransmissionBackground = settings.dofBlurTransmissionBackground;
			destination.m_ToneMapperType = std::clamp(settings.toneMapperType, 0, 2);
			destination.m_WhitePoint = std::clamp(settings.whitePoint, 0.1f, 64.0f);
			destination.m_EnableColorGrading = settings.enableColorGrading;
			destination.m_Contrast = std::clamp(settings.contrast, 0.0f, 4.0f);
			destination.m_Saturation = std::clamp(settings.saturation, 0.0f, 4.0f);
			destination.m_HueShift = std::clamp(settings.hueShift, -1.0f, 1.0f);
			destination.m_Temperature = std::clamp(settings.temperature, -1.0f, 1.0f);
			destination.m_Tint = std::clamp(settings.tint, -1.0f, 1.0f);
			destination.m_IsDirty = true;
		}

		class SetPostProcessSettingsCommand final : public IVansEditorRuntimeCommand
		{
		public:
			explicit SetPostProcessSettingsCommand(PostProcessSettingsSnapshot settings)
				: m_Settings(settings)
			{
			}

			void Execute(EngineCommandContext& context) override
			{
				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				auto* materialManager = scene ? scene->GetMaterialManager() : nullptr;
				if (!materialManager)
					return;

				if (!m_HasBefore)
				{
					m_Before = ToAPIPostProcessSettings(materialManager->m_PostProcessProfile);
					m_HasBefore = true;
				}
				ApplyPostProcessSettingsToProfile(m_Settings, materialManager->m_PostProcessProfile);
			}

			void Undo(EngineCommandContext& context) override
			{
				if (!m_HasBefore)
					return;

				auto* scene = static_cast<VansGraphics::VansScene*>(context.GetScene());
				auto* materialManager = scene ? scene->GetMaterialManager() : nullptr;
				if (materialManager)
					ApplyPostProcessSettingsToProfile(m_Before, materialManager->m_PostProcessProfile);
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
			PostProcessSettingsSnapshot m_Settings;
			PostProcessSettingsSnapshot m_Before;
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
                field.minimum, field.maximum, field.step});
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

	bool EngineAPIImpl::ReloadSceneAnimationDefinitions(std::string& error)
	{
		error.clear();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return true;

		struct PendingReload
		{
			VansGraphics::VansAnimationNode* node = nullptr;
			bool retargetSource = false;
			std::unique_ptr<VansGraphics::VansAnimationController> controller;
			std::string stateDiagnostic;
		};
		std::vector<PendingReload> pending;
		for (VansGraphics::VansAnimationNode* node : scene->GetAnimationNodes())
		{
			if (!node)
				continue;
			if (VansGraphics::VansAnimationController* previous = node->GetController())
			{
				if (!node->GetAnimatorAssetGuid().empty())
				{
					std::string compileError;
					const bool externalPoseTarget = node->IsRetargetEnabled();
					auto compiled = CompileProjectAnimator(node->GetAnimatorAssetGuid(), node->GetSkeleton(), true,
						previous->IsRootMotionEnabled(), externalPoseTarget,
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
				if (!sourceAnimatorGuid.empty())
				{
					VansGraphics::VansAnimationController* previous = node->GetRetargetSourceController();
					std::string compileError;
					auto compiled = CompileProjectAnimator(sourceAnimatorGuid,
						node->GetRetargetSourceSkeleton(), false,
						previous->IsRootMotionEnabled(), false,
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
			// CommitRenderRuntimeConfigAtSafePoint may recreate FinalDisplayColor.
			// Invalidate editor-owned descriptors at the mutation boundary so the
			// next viewport frame always registers the replacement image view.
			ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, device);

			auto state = std::make_shared<RenderSettingsTransactionState>();
			state->operation =
				RenderSettingsTransactionState::Operation::ApplyProjectRuntimeConfig;
			state->runtimeConfig =
				projectManager.GetProjectSettings().GetRenderRuntimeConfig();
			bool applied = false;
			if (m_RenderSystem)
			{
				applied = m_RenderSystem->ExecuteRenderThreadTransaction(
					std::make_unique<RenderSettingsTransaction>(state));
			}
			else
			{
				// RenderSystem 尚未绑定时只可能处于 backend 启动前，不存在并发 RT。
				device->GetPipelineCacheService().RefreshPersistencePath();
				const VkExtent2D outputExtent = device->GetUpscalerOutputExtent();
				state->upscalerSelection = device->ApplyRenderRuntimeConfig(
					state->runtimeConfig,
					outputExtent.width,
					outputExtent.height);
				applied = state->upscalerSelection.accepted;
				if (applied)
				{
					device->CommitRenderRuntimeConfigAtSafePoint();
					const VkExtent2D appliedOutputExtent = device->GetUpscalerOutputExtent();
					state->outputWidth = appliedOutputExtent.width;
					state->outputHeight = appliedOutputExtent.height;
				}
				else if (device->HasFSRContextDestructionFailure())
				{
					device->CommitRenderRuntimeConfigAtSafePoint();
				}
			}
			if (!applied)
			{
				result.success = false;
				result.message = state->upscalerSelection.error.empty()
					? "Render-thread project settings application failed"
					: state->upscalerSelection.error;
				return result;
			}
			ApplyRuntimeUIOutputExtent(state->outputWidth, state->outputHeight);
		}
		return result;
	}

	void EngineAPIImpl::CloseProject()
	{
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
				if (m_RenderSystem)
				{
					auto state = std::make_shared<RenderSettingsTransactionState>();
					state->operation = RenderSettingsTransactionState::Operation::RefreshPipelineCachePath;
					if (!m_RenderSystem->ExecuteRenderThreadTransaction(
						std::make_unique<RenderSettingsTransaction>(state)))
					{
						VANS_LOG_ERROR(
							"[EngineAPI] Render-thread pipeline-cache path refresh failed");
					}
				}
				else
				{
					device->GetPipelineCacheService().RefreshPersistencePath();
				}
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
			cache.registration = m_EditorPreviewRegistry->RegisterTexture(
				"viewport:final-display",
				sampler,
				imageView,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				image.GetImage(),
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
		if (!TryToRenderBackend(settings.desiredBackend, config.backend) ||
			!TryToRenderQuality(settings.desiredQuality, config.quality))
		{
			result.message = "Unknown upscaler backend or quality";
			return result;
		}
		Vans::VansProjectRenderOutputSettings outputSettings;
		outputSettings.width = settings.outputWidth;
		outputSettings.height = settings.outputHeight;
		config.fsrSharpness = settings.fsrSharpness;
		config.fsrDebugView = settings.fsrDebugView;
		if (!VansGraphics::VansUpscaleResolutionPolicy::ValidateConfig(
			config, result.message) ||
			!VansGraphics::VansUpscaleResolutionPolicy::ValidateOutputExtent(
				{ outputSettings.width, outputSettings.height },
				false, 0u, result.message))
		{
			return result;
		}

		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!device)
		{
			result.message = "Render device is unavailable";
			return result;
		}
		const VansGraphics::VansUpscalerCapabilities capabilities =
			device->GetUpscalerCapabilities(config.backend);
		if (config.backend != VansGraphics::VansUpscalerBackend::DLSS &&
			(!capabilities.compiledIn ||
			 !capabilities.runtimeAvailable ||
			 !capabilities.deviceSupported ||
			 !capabilities.Supports(config.quality)))
		{
			result.message = capabilities.unavailableReason.empty()
				? "Selected upscaler configuration is unavailable"
				: capabilities.unavailableReason;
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

		VansGraphics::VansUpscalerSelectionChange selection;
		std::uint32_t appliedOutputWidth = 0;
		std::uint32_t appliedOutputHeight = 0;
		bool backendApplied = false;
		if (m_RenderSystem)
		{
			auto state = std::make_shared<RenderSettingsTransactionState>();
			state->operation = RenderSettingsTransactionState::Operation::ApplyUpscaler;
			state->upscalerConfig = config;
			state->outputWidth = outputSettings.width;
			state->outputHeight = outputSettings.height;
			backendApplied = m_RenderSystem->ExecuteRenderThreadTransaction(
				std::make_unique<RenderSettingsTransaction>(state));
			selection = state->upscalerSelection;
			appliedOutputWidth = state->outputWidth;
			appliedOutputHeight = state->outputHeight;
		}
		else
		{
			selection = device->RequestUpscalerConfig(
				config,
				outputSettings.width,
				outputSettings.height);
			if (selection.accepted)
			{
				device->CommitRenderRuntimeConfigAtSafePoint();
				const VkExtent2D outputExtent = device->GetUpscalerOutputExtent();
				appliedOutputWidth = outputExtent.width;
				appliedOutputHeight = outputExtent.height;
			}
			backendApplied = selection.accepted;
		}
		if (!backendApplied || !selection.accepted)
		{
			result.message = selection.error.empty()
				? "Render-thread upscaler settings application failed"
				: selection.error;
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
		ApplyRuntimeUIOutputExtent(appliedOutputWidth, appliedOutputHeight);

		result.accepted = true;
		result.runtimeFallbackExpected = selection.fallbackActive;
		result.message = result.runtimeFallbackExpected
			? "Settings applied in memory; runtime will use a supported fallback"
			: "Upscaler settings applied in memory";
		return result;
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
			if (m_RenderSystem)
			{
				auto state = std::make_shared<RenderSettingsTransactionState>();
				state->operation = RenderSettingsTransactionState::Operation::ApplyTransparency;
				state->transparency = requested;
				if (!m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<RenderSettingsTransaction>(state)))
				{
					result.message = state->transparencyError.empty() ? "Transparency render-thread transaction failed" : state->transparencyError;
					return result;
				}
			}
			else if (!device->ApplyTransparencyConfigAtSafePoint(requested, result.message)) return result;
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
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		auto* passes = VansGraphics::VansRenderPassManager::GetInstance();
		if (device && passes && m_EditorPreviewRegistry &&
			settings.framesInFlight < passes->GetGBufferFrameTargetCount())
			RetireSecondFramePreviewTargets(*m_EditorPreviewRegistry, device);
		bool backendApplied = device == nullptr;
		if (device)
		{
			if (m_RenderSystem)
			{
				auto state = std::make_shared<RenderSettingsTransactionState>();
				state->operation =
					RenderSettingsTransactionState::Operation::ApplyCommandRecording;
				state->commandRecording = settings;
				backendApplied = m_RenderSystem->ExecuteRenderThreadTransaction(
					std::make_unique<RenderSettingsTransaction>(state));
			}
			else
			{
				backendApplied = device->ApplyCommandRecordingSettings(
					settings.parallelEnabled,
					settings.framesInFlight,
					settings.asyncComputeRequested);
				if (!backendApplied && device->HasFSRContextDestructionFailure())
					device->CommitRenderRuntimeConfigAtSafePoint();
			}
		}
		if (!backendApplied)
		{
			result.message = "Render-thread command-recording settings application failed";
			VANS_LOG_ERROR("[EngineAPI] " << result.message);
			return result;
		}

		if (device && passes && m_EditorPreviewRegistry)
			RefreshCachedFrameImagePreviews(*m_EditorPreviewRegistry, device, *passes);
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
	std::vector<RenderTextureSourceInfo> EngineAPIImpl::QueryAvailableRenderTextures(RenderTextureFilter filter) const
	{
		EnsureRenderTexturePreviewSession();
		return m_RenderTexturePreviewSession ? m_RenderTexturePreviewSession->Sources(std::move(filter)) : std::vector<RenderTextureSourceInfo>{};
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
	std::vector<RenderTexturePreview> EngineAPIImpl::QueryRenderTexturePreviews(RenderTextureFilter filter) const
	{
		std::vector<RenderTexturePreview> previews;
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (filter.category == "water")
		{
			RenderTexturePreview preview = BuildWaterTexturePreview(filter);
			if (preview.texture)
				previews.push_back(preview);
			return previews;
		}
		if (filter.category == "pcg_splines")
		{
			const auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
			const auto* fields=scene?scene->GetSplineFieldResources():nullptr;
			const char* names[]={"Height (road / river)","Velocity (world X / Z)","Coverage (R road / G river / B wetness / A terrain)","River coordinates and weights","River coordinate Jacobians","Spline vegetation exclusion"};
			if (fields) for(std::size_t i=0;i<6;++i) if(auto* texture=fields->Texture(i))
				previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device,380+i,names[i],texture->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_NULL_HANDLE,true));
			return previews;
		}

		if (filter.category == "reflection_probe")
		{
			RenderTexturePreview preview = BuildReflectionProbePreview(filter);
			if (preview.texture)
				previews.push_back(preview);
			return previews;
		}

		auto* renderPassManager = VansGraphics::VansRenderPassManager::GetInstance();
		if (!renderPassManager)
			return previews;

		if (filter.category == "gbuffer")
		{
			if (renderPassManager->GetGBufferFrameTargetCount() == 0)
				return previews;
			for (RenderTextureId id : { 100u, 101u, 102u, 103u })
				previews.push_back(BuildFrameImagePreviewById(
					*m_EditorPreviewRegistry, device, *renderPassManager, id));
			return previews;
		}

		if (filter.category == "water_gbuffer")
		{
			previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 120, "WaterGBuf Normal", renderPassManager->GetWaterGBufNormal(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
			previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 121, "WaterGBuf WorldPos+Depth (RGBA16F)", renderPassManager->GetWaterGBufLinearDepth(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
			return previews;
		}

		if (filter.category == "render_debug")
		{
			if (renderPassManager->GetGBufferFrameTargetCount() > 0)
				previews.push_back(BuildFrameImagePreviewById(
					*m_EditorPreviewRegistry, device, *renderPassManager, 140));
			const VansGraphics::VansUpscalerRuntimeDiagnostics upscalerDiagnostics =
				device->GetUpscalerDiagnostics();
			if (upscalerDiagnostics.contextReady &&
				upscalerDiagnostics.effective.backend ==
					VansGraphics::VansUpscalerBackend::FSR)
			{
				previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 158, "FSR Reactive Mask", device->GetFSRReactiveMaskImage(), VK_IMAGE_LAYOUT_GENERAL));
				previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 159, "FSR Transparency + Composition", device->GetFSRTransparencyAndCompositionImage(), VK_IMAGE_LAYOUT_GENERAL));
			}

			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			auto* materialManager = scene ? scene->GetMaterialManager() : nullptr;
			if (materialManager)
			{
				// 直接预览现有 AO 纹理，沿用 API 层的句柄缓存和资源失效处理。
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_GTAO_RAW))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 168, "GTAO Raw (Render Resolution)", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_GTAO_RESULT))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 169, "GTAO Denoised (Deferred Input)", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_SSRAA_RESULT))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 141, "SSR Filtered (Deferred Input)", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansVKSSGI::TextureResult))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 142, "SSGI Reconstruct (Raw)", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, true));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansVKSSGI::TextureFilterResult))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 167, "SSGI Filtered (Deferred)", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, true));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 144, "Screen Space Shadow", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_EXPOSURE_LUMINANCE))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 145, "Exposure Luminance", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_EXPOSURE_CURRENT))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 146, "Exposure Current EV", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(
					VansGraphics::VansMaterialManager::RT_UPSCALER_EXPOSURE))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 166, "FSR Exposure Multiplier", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_PREFILTER))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 147, "Bloom Prefilter", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_MIP0))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 148, "Bloom Mip 0", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_MIP1))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 149, "Bloom Mip 1", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_MIP2))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 150, "Bloom Mip 2", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_MIP3))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 151, "Bloom Mip 3", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_UP_MIP2))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 155, "Bloom Upsample Mip 2", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_UP_MIP1))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 156, "Bloom Upsample Mip 1", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_UP_MIP0))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 157, "Bloom Upsample Mip 0", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_BASE))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 154, "Bloom Base", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_BLOOM_RESULT))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 152, "Bloom Result", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
				if (auto* texture = materialManager->GetRuntimeRenderTexture(VansGraphics::VansMaterialManager::RT_DOF_RESULT))
					previews.push_back(BuildImagePreview(*m_EditorPreviewRegistry, device, 153, "Depth of Field Result", texture->GetImage(), VK_IMAGE_LAYOUT_GENERAL));
			}
			return previews;
		}

		if (filter.category == "hair_debug")
		{
            const auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
            if (!device || !scene || !std::any_of(scene->GetHairRenderNodes().begin(), scene->GetHairRenderNodes().end(),
                [](const VansGraphics::VansRenderNode* node) { return node && node->IsEnabled(); }))
                return previews;
            device->RequestHairDebugPreview();
            auto* image = device->GetHairDebugPreview();
            if (!image) return previews;
            const char* names[] = { "Coverage (all fragments)", "Optical depth / 16", "Nearest depth (log distance)",
                "Second depth (log distance)", "Third depth (log distance)", "Near-layer weight / (1 + weight)",
                "Normalized radiance (display mapped)", "Premultiplied color (display mapped)" };
            for (uint32_t i = 0; i < 8; ++i)
                previews.push_back(BuildLayerImagePreview(*m_EditorPreviewRegistry, device, 460 + i,
                    names[i], *image, i, 0, VK_IMAGE_LAYOUT_GENERAL));
			return previews;
		}

		return previews;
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

		auto* materialManager = scene->GetMaterialManager();
		if (!materialManager)
			return snapshot;

		const VansGraphics::VansPunctualShadowDebugSnapshot runtime =
			device->CapturePunctualShadowDebugSnapshot();
		snapshot.available = true;
		snapshot.frameIndex = runtime.frameIndex;
		snapshot.atlasSize = runtime.atlasSize;
		snapshot.atlasCount = runtime.atlasCount;
		snapshot.basePageSize = runtime.basePageSize;
		snapshot.gutter = runtime.gutter;
		snapshot.totalPages = device->GetPunctualShadowTotalAtlasPages();
		snapshot.usedPages = runtime.statistics.usedAtlasPages;
		snapshot.residentLights = runtime.statistics.residentLights;
		snapshot.residentViews = runtime.statistics.residentViews;
		snapshot.renderedViewsThisFrame = runtime.statistics.renderedViews;
		snapshot.fallbackLights = runtime.statistics.fallbackLights;
		snapshot.allocationFailures = runtime.statistics.allocationFailures;
		snapshot.dirtyTexelsThisFrame = runtime.statistics.dirtyTexels;

		const VansGraphics::VansScreenSpacePunctualShadowSettings screenSettings =
			materialManager->GetScreenSpacePunctualShadowSettings();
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

		if (auto* texture = materialManager->GetRuntimeRenderTexture(
			VansGraphics::VansMaterialManager::RT_PUNCTUAL_SHADOW_DEBUG_PREVIEW))
		{
			snapshot.atlasPreview = BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				190,
				"Punctual Shadow Atlas",
				texture->GetImage(),
				VK_IMAGE_LAYOUT_GENERAL);
		}

		if (auto* texture = materialManager->GetRuntimeRenderTexture(
			VansGraphics::VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT))
		{
			snapshot.screenSpacePreview = BuildImagePreview(
				*m_EditorPreviewRegistry,
				device,
				191,
				"Screen-space Shadow Result",
				texture->GetImage(),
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
		auto* materialManager = scene ? scene->GetMaterialManager() : nullptr;
		if (!materialManager)
			return;

		VansGraphics::VansScreenSpacePunctualShadowSettings runtime;
		runtime.maxTraceDistance = settings.maxTraceDistance;
		runtime.thickness = settings.thickness;
		runtime.normalBias = settings.normalBias;
		runtime.maxSteps = settings.maxSteps;
		runtime.strength = settings.strength;
		materialManager->ApplyScreenSpacePunctualShadowSettings(runtime);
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
		if (package.programId.empty() || package.stages.empty())
		{
			result.error = "shader candidate is missing program id or stages";
			return result;
		}

		std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>> stageSpirv;
		for (const ShaderCompiledStagePackage& compiledStage : package.stages)
		{
			VkShaderStageFlagBits stage = static_cast<VkShaderStageFlagBits>(0);
			const auto graphicsIt = VansGraphics::m_ShaderTypeMap.find(compiledStage.stage);
			if (graphicsIt != VansGraphics::m_ShaderTypeMap.end())
			{
				stage = graphicsIt->second;
			}
			else
			{
				const auto rayTracingIt = VansGraphics::m_RayTracingShaderTypeMap.find(compiledStage.stage);
				if (rayTracingIt != VansGraphics::m_RayTracingShaderTypeMap.end())
					stage = rayTracingIt->second;
			}

			if (stage == 0 || compiledStage.spirv.empty())
			{
				result.error = "shader candidate contains an invalid stage: " + compiledStage.stage;
				return result;
			}
			if (!stageSpirv.emplace(stage, compiledStage.spirv).second)
			{
				result.error = "shader candidate contains duplicate stage: " + compiledStage.stage;
				return result;
			}
		}

		if (!m_RenderSystem)
		{
			result.error = "render system is unavailable";
			return result;
		}

		struct ShaderApplyState final
		{
			std::string programId;
			std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>> stages;
			bool applied = false;
			std::string error;
		};
		class ShaderApplyTransaction final
			: public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			explicit ShaderApplyTransaction(std::shared_ptr<ShaderApplyState> state)
				: m_State(std::move(state)) {}

			bool Execute(VansGraphics::VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				if (!m_State || !backend.WaitForIdle())
				{
					if (m_State)
						m_State->error = "render backend failed to become idle";
					return false;
				}
				auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
				if (device && !device->ProjectRenderPassRuntime().ValidateShaderCandidate(
					m_State->programId, m_State->stages, m_State->error)) return false;
				m_State->applied = VansGraphics::VansShaderManager::Get()
					.ApplyCompiledShaderCandidate(
						m_State->programId,
						m_State->stages,
						m_State->error);
				return m_State->applied;
			}

		private:
			std::shared_ptr<ShaderApplyState> m_State;
		};

		auto state = std::make_shared<ShaderApplyState>();
		state->programId = package.programId;
		state->stages = std::move(stageSpirv);
		const bool transactionSucceeded = m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<ShaderApplyTransaction>(state));
		result.applied = transactionSucceeded && state->applied;
		result.error = std::move(state->error);
		if (!result.applied && result.error.empty())
			result.error = "render-thread shader apply transaction failed";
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
		std::shared_ptr<VansRuntime::VansUIDocument> document;
		VansRuntime::VansUIHandleId screenHandle = VansRuntime::kInvalidUIHandle;
		const std::filesystem::path sourcePath(path);
		if (sourcePath.extension() == ".json" && path.find(".vui.") != std::string::npos)
		{
			auto screen = VansRuntime::VansUISystem::Get().LoadScreen(assetGuid);
			if (screen)
			{
				screenHandle = screen->GetHandleId();
				document = screen->GetDocument();
			}
		}
		else
		{
			document = VansRuntime::VansUISystem::Get().LoadDocument(assetGuid);
		}
		if (!document)
		{
			result.error = "Failed to load UI document: " + path;
			return result;
		}

		document->Show();
		result.documentId = m_NextUIDocumentId++;
		result.sourcePath = path;
		result.success = true;
		m_UIDocuments[result.documentId] = std::move(document);
		m_UIDocumentSourcePaths[result.documentId] = path;
		if (screenHandle != VansRuntime::kInvalidUIHandle)
			m_UIScreenPreviewHandles[result.documentId] = screenHandle;
		return result;
	}

	void EngineAPIImpl::CloseUIDocument(UIDocumentId documentId)
	{
		DestroyUIPreviewsForDocument(documentId);

		const auto it = m_UIDocuments.find(documentId);
		if (it == m_UIDocuments.end())
			return;
		const auto screenIt = m_UIScreenPreviewHandles.find(documentId);
		if (screenIt != m_UIScreenPreviewHandles.end())
		{
			VansRuntime::VansUISystem::Get().CloseScreen(screenIt->second);
			m_UIScreenPreviewHandles.erase(screenIt);
		}
		else if (it->second)
		{
			VansRuntime::VansUISystem::Get().UnloadDocument(it->second);
		}
		m_UIDocuments.erase(it);
		m_UIDocumentSourcePaths.erase(documentId);
	}

	void EngineAPIImpl::SetUIDocumentVisible(UIDocumentId documentId, bool visible)
	{
		const auto it = m_UIDocuments.find(documentId);
		if (it == m_UIDocuments.end() || !it->second)
			return;
		if (visible)
			it->second->Show();
		else
			it->second->Hide();
	}

	UIDocumentSnapshot EngineAPIImpl::GetUIDocumentSnapshot(UIDocumentId documentId) const
	{
		UIDocumentSnapshot snapshot{};
		const auto it = m_UIDocuments.find(documentId);
		if (it == m_UIDocuments.end() || !it->second)
			return snapshot;

		snapshot.valid = true;
		snapshot.documentId = documentId;
		const auto sourceIt = m_UIDocumentSourcePaths.find(documentId);
		snapshot.sourcePath = sourceIt != m_UIDocumentSourcePaths.end()
			? sourceIt->second
			: it->second->GetSourcePath();
		snapshot.visible = it->second->IsVisible();
		if (snapshot.sourcePath.find(".vui.") != std::string::npos)
		{
			VansRuntime::VansUIScreenConfig config;
			std::vector<std::string> diagnostics;
			if (ReadEditorUIScreenConfig(snapshot.sourcePath, config, diagnostics))
			{
				snapshot.assetKind = "Screen";
				snapshot.name = config.name;
				snapshot.xamlAssetGuid = config.xamlAssetGuid;
				snapshot.layer = UIScreenLayerToString(config.layer);
				snapshot.zOrder = config.zOrder;
				snapshot.themeAssetGuids = config.themeAssetGuids;
				snapshot.tokenAssetGuids = config.tokenAssetGuids;
				snapshot.localizationAssetGuids = config.localizationAssetGuids;
				snapshot.dependencies = config.dependencies;
				snapshot.performanceBudget.maxDrawCalls = config.performanceBudget.maxDrawCalls;
				snapshot.performanceBudget.maxTextureMemoryMB = config.performanceBudget.maxTextureMemoryMB;
				snapshot.performanceBudget.maxLayoutMs = config.performanceBudget.maxLayoutMs;
				snapshot.performanceBudget.maxBindingUpdatesPerFrame =
					config.performanceBudget.maxBindingUpdatesPerFrame;
				snapshot.performanceBudget.maxAnimations = config.performanceBudget.maxAnimations;
				for (const VansRuntime::VansUIScreenEventBindingConfig& event : config.events)
				{
					snapshot.events.push_back(UIScreenEventSummary{
						event.source,
						event.eventName,
						event.action
					});
				}
			}
		}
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
		diagnostics.messages.push_back("Preview texture: offscreen render target available.");
		AppendScreenConfigDiagnostics(snapshot.sourcePath, diagnostics);
		return diagnostics;
	}

	struct EngineAPIImpl::UIPreviewTransactionState
	{
		enum class Operation
		{
			Render,
			Destroy
		};

		Operation operation = Operation::Render;
		VansEditorPreviewRegistry* previewState = nullptr;
		std::shared_ptr<VansRuntime::VansUIDocument> document;
		UIPreviewGpuResource resource;
		std::string error;
	};

	class EngineAPIImpl::UIPreviewRenderTransaction final
		: public VansGraphics::IVansRenderThreadTransaction
	{
	public:
		explicit UIPreviewRenderTransaction(
			std::shared_ptr<UIPreviewTransactionState> state)
			: m_State(std::move(state))
		{
		}

		bool Execute(VansGraphics::VansGraphicsDevice& backend) override
		{
			VANS_ASSERT_RENDER_THREAD();
			auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
			if (!device || !m_State)
				return false;

			if (m_State->operation == UIPreviewTransactionState::Operation::Destroy)
			{
				if (!backend.WaitForIdle())
				{
					m_State->error = "Failed to idle the render backend before destroying a UI preview.";
					return false;
				}
				DestroyResource(*device, m_State->resource);
				return true;
			}

			return RenderPreview(*device);
		}

	private:
		void DestroyResource(
			VansGraphics::VansVKDevice& device,
			UIPreviewGpuResource& resource)
		{
			if (m_State->previewState)
				m_State->previewState->ReleaseTextureNow(
					resource.textureRegistration);
			resource.texture = nullptr;

			VkDevice logicalDevice = device.GetLogicDevice();
			if (resource.framebuffer != VK_NULL_HANDLE)
			{
				VansGraphics::vkDestroyFramebuffer(
					logicalDevice, resource.framebuffer, nullptr);
				resource.framebuffer = VK_NULL_HANDLE;
			}
			if (resource.renderPass != VK_NULL_HANDLE)
			{
				VansGraphics::vkDestroyRenderPass(
					logicalDevice, resource.renderPass, nullptr);
				resource.renderPass = VK_NULL_HANDLE;
			}
			resource.colorImage.DestroyVulkanImage(logicalDevice);
		}

		bool Fail(
			VansGraphics::VansVKDevice& device,
			std::string message,
			bool resetImmediateCommandBuffer = false)
		{
			if (resetImmediateCommandBuffer)
				device.GetImmediateGraphicsCommandBuffer().ResetCommandBuffer(false);
			m_State->error = std::move(message);
			DestroyResource(device, m_State->resource);
			return false;
		}

		bool RenderPreview(VansGraphics::VansVKDevice& device)
		{
			if (!m_State->document)
			{
				m_State->error = "UI preview document is no longer valid.";
				return false;
			}

			UIPreviewGpuResource& resource = m_State->resource;
			VkDevice logicalDevice = device.GetLogicDevice();
			const VkFormat previewFormat = VK_FORMAT_R8G8B8A8_UNORM;
			VkExtent3D extent{ resource.width, resource.height, 1 };
			if (!resource.colorImage.CreateVulkanImage(
				logicalDevice,
				extent,
				previewFormat,
				1,
				1,
				VK_IMAGE_TYPE_2D,
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
					VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				VK_SAMPLE_COUNT_1_BIT,
				false,
				false,
				true,
				VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
			{
				return Fail(device, "Failed to create UI preview color target.");
			}

			if (!CreateUIPreviewRenderPass(
				logicalDevice, previewFormat, resource.renderPass, m_State->error))
			{
				return Fail(device, std::move(m_State->error));
			}

			VkImageView attachment = resource.colorImage.GetImageView();
			VkFramebufferCreateInfo framebufferInfo{};
			framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			framebufferInfo.renderPass = resource.renderPass;
			framebufferInfo.attachmentCount = 1;
			framebufferInfo.pAttachments = &attachment;
			framebufferInfo.width = resource.width;
			framebufferInfo.height = resource.height;
			framebufferInfo.layers = 1;
			if (VansGraphics::vkCreateFramebuffer(
				logicalDevice, &framebufferInfo, nullptr, &resource.framebuffer) != VK_SUCCESS)
			{
				return Fail(device, "Failed to create UI preview framebuffer.");
			}

			auto& commandBuffer = device.GetImmediateGraphicsCommandBuffer();
			if (!commandBuffer.ResetCommandBuffer(false) ||
				!commandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
			{
				return Fail(device, "Failed to begin UI preview command buffer.");
			}

			VkCommandBuffer rawCmd = commandBuffer.GetVKCommandBuffer();
			RecordPreviewImageBarrier(
				rawCmd,
				resource.colorImage.GetImage(),
				VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				0,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
			resource.colorImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

			if (!VansRuntime::VansUISystem::Get().PrepareDocumentPreview(
				m_State->document,
				static_cast<void*>(rawCmd),
				0.0))
			{
				commandBuffer.EndCommandBufferRecord();
				return Fail(
					device,
					"Failed to prepare the UI document render tree for preview.",
					true);
			}

			VkClearValue clearValue{};
			clearValue.color = { { 0.02f, 0.02f, 0.035f, 1.0f } };
			VkRenderPassBeginInfo beginInfo{};
			beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			beginInfo.renderPass = resource.renderPass;
			beginInfo.framebuffer = resource.framebuffer;
			beginInfo.renderArea.offset = { 0, 0 };
			beginInfo.renderArea.extent = { resource.width, resource.height };
			beginInfo.clearValueCount = 1;
			beginInfo.pClearValues = &clearValue;
			commandBuffer.BeginRenderPass(beginInfo);
			const bool rendered =
				VansRuntime::VansUISystem::Get().RenderDocumentPreviewPass(
					m_State->document,
					static_cast<void*>(resource.renderPass),
					1);
			commandBuffer.EndRenderPass();
			resource.colorImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			if (!rendered || !commandBuffer.EndCommandBufferRecord())
			{
				return Fail(device, "Failed to record UI preview command buffer.", true);
			}

			const bool submitted = VansGraphics::VansVKCommandBuffer::SubmitCommands(
				device.GetGraphicsQueue(),
				logicalDevice,
				{ rawCmd },
				{},
				{},
				commandBuffer.m_CommandBufferFinishSubmitFence);
			commandBuffer.ResetCommandBuffer(false);
			if (!submitted)
				return Fail(device, "Failed to submit UI preview command buffer.");

			if (!m_State->previewState)
				return Fail(device, "Editor preview registry is unavailable.");
			resource.textureRegistration = m_State->previewState->RegisterTexture(
				"ui-document:" + std::to_string(resource.documentId),
				resource.colorImage.GetSampler(),
				resource.colorImage.GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				resource.colorImage.GetImage(),
				resource.texture);
			if (!resource.texture)
				return Fail(device, "Failed to register UI preview texture for editor.");
			return true;
		}

		std::shared_ptr<UIPreviewTransactionState> m_State;
	};

	void EngineAPIImpl::DestroyUIPreviewResource(UIPreviewGpuResource& resource)
	{
		if (resource.colorImage.GetImage() == VK_NULL_HANDLE &&
			resource.framebuffer == VK_NULL_HANDLE &&
			resource.renderPass == VK_NULL_HANDLE && !resource.texture)
		{
			return;
		}
		if (!m_RenderSystem)
		{
			VANS_LOG_ERROR("[UIEditor] Cannot destroy preview without the RenderSystem owner.");
			return;
		}

		auto state = std::make_shared<UIPreviewTransactionState>();
		state->operation = UIPreviewTransactionState::Operation::Destroy;
		state->previewState = m_EditorPreviewRegistry.get();
		state->resource = std::move(resource);
		if (!m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<UIPreviewRenderTransaction>(state)))
		{
			VANS_LOG_ERROR("[UIEditor] " << (state->error.empty()
				? "Render-thread UI preview destruction failed." : state->error));
		}

		resource = {};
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
		m_UIDocuments.clear();
		m_UIDocumentSourcePaths.clear();
		m_UIScreenPreviewHandles.clear();
	}

	UIPreviewResult EngineAPIImpl::RequestUIPreview(const UIPreviewRequest& request)
	{
		UIPreviewResult result{};
		const UIDocumentSnapshot snapshot = GetUIDocumentSnapshot(request.documentId);
		if (!snapshot.valid)
		{
			result.message = "No valid UI document for preview request.";
			return result;
		}

		if (!m_RenderSystem)
		{
			result.message = "Render-system frame execution is not available.";
			return result;
		}

		const auto docIt = m_UIDocuments.find(request.documentId);
		if (docIt == m_UIDocuments.end() || !docIt->second)
		{
			result.message = "UI document handle is no longer valid.";
			return result;
		}

		const std::uint32_t width = std::max<std::uint32_t>(1, request.width);
		const std::uint32_t height = std::max<std::uint32_t>(1, request.height);
		docIt->second->SetSize(width, height);
		// IView layout/update is Main-affine.  The resulting render tree and every
		// Vulkan action below are consumed by the ordered RenderThread transaction.
		docIt->second->Update(0.0);

		auto state = std::make_shared<UIPreviewTransactionState>();
		state->operation = UIPreviewTransactionState::Operation::Render;
		state->previewState = m_EditorPreviewRegistry.get();
		state->document = docIt->second;
		state->resource.documentId = request.documentId;
		state->resource.width = width;
		state->resource.height = height;
		if (!m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<UIPreviewRenderTransaction>(state)))
		{
			result.message = state->error.empty()
				? "Render-thread UI preview transaction failed."
				: state->error;
			return result;
		}

		result.previewId = m_NextUIPreviewId++;
		result.texture = state->resource.texture;
		result.success = true;
		result.message = "Offscreen UI preview rendered.";
		m_UIPreviewResources.emplace(result.previewId, std::move(state->resource));
		return result;
	}

	EditorTextureHandle EngineAPIImpl::GetUIPreviewTexture(UIPreviewId id) const
	{
		const auto it = m_UIPreviewResources.find(id);
		return it != m_UIPreviewResources.end() ? it->second.texture : nullptr;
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

		if (!settings.regions.empty())
		{
			const std::vector<VansGraphics::GIProbeRegionDesc> oldRegions = gi.regions;
			gi.regions.clear();
			gi.regions.reserve(settings.regions.size());
			for (size_t index = 0; index < settings.regions.size(); ++index)
			{
				const VansGraphics::GIProbeRegionDesc fallback =
					index < oldRegions.size() ? oldRegions[index] : VansGraphics::GIProbeRegionDesc{};
				gi.regions.push_back(buildRegion(settings.regions[index], fallback));
			}
			gi.selectedRegionIndex = std::min<std::uint32_t>(
				settings.selectedRegionIndex,
				static_cast<std::uint32_t>(gi.regions.size() - 1u));
		}

        if(settings.mode==VansGIMode::FixedWorldDDGI && settings.regions.empty())gi.regions.clear();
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

		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		VansGraphics::VansMaterialManager* materialManager =
			scene != nullptr ? scene->GetMaterialManager() : nullptr;
		if (materialManager != nullptr)
		{
			const bool partitioned=materialManager->m_SSGI.partitioned;
			if (VansGraphics::VansTexture* cacheRadiance =
				materialManager->GetRuntimeRenderTexture(
					partitioned?VansGraphics::VansVKSSGI::TexturePartitionRadiance:VansGraphics::VansVKSSGI::TextureProbeCacheRadiance))
			{
				previews.push_back(BuildImagePreview(
					*m_EditorPreviewRegistry,
					device,
					static_cast<RenderTextureId>(198u),
					partitioned?"SSGI Screen Probe Radiance (First Angular Leaf)":"SSGI Screen Probe Cache Radiance (1/4)",
					cacheRadiance->GetImage(),
					VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, true));
			}
			if (VansGraphics::VansTexture* cacheSurface =
				materialManager->GetRuntimeRenderTexture(
					VansGraphics::VansVKSSGI::TextureProbeCacheSurface))
			{
				previews.push_back(BuildImagePreview(
					*m_EditorPreviewRegistry,
					device,
					static_cast<RenderTextureId>(199u),
					"SSGI Probe Cache Surface (Normal.xyz + LinearDepth.a)",
					cacheSurface->GetImage(),
					VK_IMAGE_LAYOUT_GENERAL));
			}
		}
		return previews;
	}

	RenderTexturePreview EngineAPIImpl::BuildWaterTexturePreview(RenderTextureFilter filter) const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
		if (!scene || !device)
			return {};

		auto* waterSystem = scene->GetWaterSystem();
		if (!waterSystem)
			return {};

		auto build = [&](RenderTextureId id, const char* name, VansGraphics::VansVKImage& image, std::uint32_t layer)
		{
			return BuildLayerImagePreview(
				*m_EditorPreviewRegistry,
				device,
				id,
				name,
				image,
				layer,
				filter.mipLevel,
				VK_IMAGE_LAYOUT_GENERAL);
		};

		const std::string& textureName = filter.name;
		if (textureName == "displacement")
			return build(200, "Water Displacement", waterSystem->GetDisplacementImage(), filter.layer);
		if (textureName == "derivative")
			return build(201, "Water Derivative / FFT Normal Source", waterSystem->GetDerivativeImage(), filter.layer);
		if (textureName == "flow_map")
			return build(202, "Water Flow Map", waterSystem->GetFlowMapImage(), 0u);
		if (textureName == "reflection")
			return build(203, "Reflection", waterSystem->GetReflectionImage(), 0u);
		if (textureName == "refraction")
			return build(204, "Refraction", waterSystem->GetRefractionImage(), 0u);
		if (textureName == "thickness")
			return build(206, "Thickness", waterSystem->GetThicknessImage(), 0u);
		if (textureName == "background_pyramid")
		{
			auto* renderPassManager = VansGraphics::VansRenderPassManager::GetInstance();
			return renderPassManager
				? BuildLayerImagePreview(
					*m_EditorPreviewRegistry,
					device, 207, "Water Background Pyramid",
					renderPassManager->GetWaterBackgroundPyramid(), 0u,
					filter.mipLevel, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
				: RenderTexturePreview{};
		}
		if (textureName == "detail_normal")
		{
			VansGraphics::VansTexture* detailNormal = waterSystem->GetDetailNormalTexture();
			return detailNormal
				? BuildLayerImagePreview(
					*m_EditorPreviewRegistry,
					device, 208, "Water Detail Wave Normal", detailNormal->GetImage(),
					0u, filter.mipLevel, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
				: RenderTexturePreview{};
		}

		auto* fft = waterSystem->GetFFT();
		if (!fft)
			return {};

		if (textureName == "fft_h0")
			return build(220, "FFT H0 Spectrum", fft->GetH0SpectrumImage(), filter.layer);
		if (textureName == "fft_ping0")
			return build(221, "FFT Ping-Pong 0", fft->GetPingPongImage(0), filter.layer);
		if (textureName == "fft_ping1")
			return build(222, "FFT Ping-Pong 1", fft->GetPingPongImage(1), filter.layer);

		return {};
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

		Vans::VansSerializedValue waterSettings = WaterSerializedValue(nextConfig);
		for (auto& [fieldName, fieldValue] : waterSettings.objectFields)
			CommitScenePropertyValue(
				"/settings/water/" + fieldName,
				std::move(fieldValue));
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
		Vans::VansSceneContentBuildPlan buildPlan;
		if (!Vans::VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(
			entityArray, GetProjectRootPath(),
			[](Vans::VansAssetGuid guid)
			{ return Vans::VansProjectManager::Get().FindAssetRecord(guid); },
			buildPlan, result.message))
		{
			return result;
        }
        VkDevice logicalDevice = device->GetLogicDevice();
		auto batchResult = VansSceneAssembly::CreateEntityBatch(
			*scene, logicalDevice, buildPlan.objects, GetProjectRootPath());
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

		Vans::VansSerializedValue sceneDocument;
		try
		{
			const Vans::SceneJson sceneJson = Vans::SceneJson::parse(request.document.canonicalJson);
			const Vans::SceneDiagnostics diagnostics = Vans::VansSceneSchema::ValidateSceneJson(sceneJson);
			for (const Vans::SceneDiagnostic& diagnostic : diagnostics)
			{
				result.diagnostics.push_back({
					diagnostic.severity == Vans::SceneDiagnosticSeverity::Error
						? "scene_document_invalid"
						: "scene_document_warning",
					diagnostic.propertyPointer.empty()
						? diagnostic.message
						: diagnostic.propertyPointer + ": " + diagnostic.message });
			}
			const bool hasError = std::any_of(
				diagnostics.begin(), diagnostics.end(),
				[](const Vans::SceneDiagnostic& diagnostic)
				{
					return diagnostic.severity == Vans::SceneDiagnosticSeverity::Error;
				});
			if (hasError)
				return result;
			sceneDocument = Vans::DecodeSerializedValueJson(sceneJson);
		}
		catch (const std::exception& error)
		{
			result.diagnostics.push_back({ "scene_document_parse_failed", error.what() });
			return result;
		}

		const std::filesystem::path sceneSourcePath(request.document.sourcePath);
        auto& project = Vans::VansProjectManager::Get();
        std::vector<Vans::VansSceneTextureResourceRequest> textureReadmissions;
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
			if (!scene->LoadProjectAssets(*database, sceneDocument, sceneSourcePath, device))
			{
				result.diagnostics.push_back({ "project_resource_load_failed", "Project resources could not be loaded from the scene snapshot" });
				return result;
			}
		}
        else
        {
            auto* database = project.GetAssetDatabase();
            if (!database || !scene->EnsureProjectAssetDependencies(*database, sceneDocument, sceneSourcePath, textureReadmissions))
            {
                result.diagnostics.push_back({"project_resource_load_failed", "Scene resource dependencies could not be loaded"});
                return result;
            }
        }

        VansGraphics::VansPreparedSceneContent prepared;
        std::string preparationError;
        if(!scene->PrepareSceneForRendering(sceneDocument,sceneSourcePath,prepared,preparationError))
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
		const VansGraphics::VansSceneLoadResult sceneLoad =
			scene->LoadSceneForRendering(prepared, device, runtimeMode);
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
		scene->AdmitResidentTextureStreamsAtIdle(textureReadmissions);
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

		if (!scene->AreResourcesLoaded())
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

	ParticleDebugSnapshot EngineAPIImpl::GetParticleDebugSnapshot() const
	{
		ParticleDebugSnapshot result;
		const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
		if (!scene || !IsRuntimeSceneReady() || IsRuntimeSceneSwitching()) return result;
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
					ownerWorld,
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
			AssetSkeletonBoneSnapshot bone;
			bone.name = skeleton.bones[index].name;
			bone.parentIndex = skeleton.bones[index].parentIndex;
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
				request.animatorAssetGuid, compileSkeleton, !useRetarget, true, false,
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
				if (const auto* finalGraph = selectedAsset->FindFinalCompositionGraph())
				{
					VansGraphics::VansAnimationController validation;
					if (!validation.SetFinalCompositionGraph(finalGraph->Clone(), selectedAssetError))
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
			if (useRetarget)
			{
				auto* targetController = node->GetController();
				if (selectedFinalComposition)
				{
					std::string graphError;
					if (!targetController->SetFinalCompositionGraph(
							std::move(selectedFinalComposition), graphError))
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
			SetSceneAnimationPreviewSpeed(*node, session->speed);
			node->Play(scene->CreateAnimationFrameContext(*node, VansGraphics::VansAnimationEvaluationPurpose::EditorPreview));
			result.success = true;
			result.sessionId = session->id;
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
		VansGraphics::VansAnimatorRuntimeCompileOptions options;
		options.enableTargetPostProcess = !sceneNode;
			options.enableFinalComposition = !sceneNode;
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
			if (const auto* definition = asset.FindTargetPostProcessGraph())
			{
				nlohmann::json json;
				definition->SerializeToJsonObject(json);
				post = VansGraphics::VansAnimGraph::DeserializeFromJsonObject(json);
			}
			if (const auto* definition = asset.FindFinalCompositionGraph())
				composition = definition->Clone();
			// 在独立候选 Controller 上验证目标骨架图，通过后才交换会话实例。
			VansGraphics::VansAnimationController validation;
			const auto* targetRig = target->GetAnimationRig();
			if ((targetRig && (!validation.SetAnimationRig(*targetRig, options.queryProfileResolver, compileError)
				|| !validation.BindAnimationRigSkeleton(sceneNode->GetSkeleton(), compileError)))
				|| (post && !validation.SetTargetPostProcessGraph(std::move(post), compileError))
				|| (composition && !validation.SetFinalCompositionGraph(std::move(composition), compileError)))
			{
				result.message = compileError;
				result.usingLastGoodDefinition = true;
				return result;
			}
			if (auto* current = ResolveAnimationPreviewController(session, scene))
			{
				std::string transferDiagnostic;
				compiled->TransferRuntimeStateFrom(*current, session.skeleton, transferDiagnostic);
			}
			std::unique_ptr<VansGraphics::VansAnimationController> previous;
			if (sceneNode->IsRetargetEnabled())
			{
				target->ReplaceParameterDefinitions(*compiled, true);
				if (!sceneNode->ExchangeRetargetSourceController(std::move(compiled), previous))
				{ result.message = "Source Animator exchange failed"; return result; }
				post = validation.CloneTargetPostProcessGraph();
				if (post) target->SetTargetPostProcessGraph(std::move(post), compileError);
				else target->ClearTargetPostProcessGraph();
				composition = validation.CloneFinalCompositionGraph();
				if (composition) target->SetFinalCompositionGraph(std::move(composition), compileError);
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
				if (composition && !compiled->SetFinalCompositionGraph(std::move(composition), compileError))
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
		if (!AnimationPreviewAdoptService::AdoptScene(
			m_AnimationPreviewSessionOwner->attachmentAuthoring,
			MakeAnimationPreviewWriteToken(session),
			request.expectedAttachmentRevision,
			*scene, request.savedTransformEntities)) return false;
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

	AnimationPreviewRigEditResult EngineAPIImpl::AdoptAnimationPreviewRig(
		const AnimationPreviewRigAdoptRequest& request)
	{
		auto found = m_AnimationPreviewSessionOwner->sessions.find(request.sessionId);
		if (found == m_AnimationPreviewSessionOwner->sessions.end() || !found->second)
			return { false, 0, false, "Animation preview session does not exist" };
		AnimationPreviewSessionState& session = *found->second;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* controller = ResolveAnimationPreviewPoseController(session, scene);
		if (!controller)
			return { false, 0, false, "Animation Rig adoption target is unavailable" };
		AnimationPreviewRigContext context;
		VansGraphics::VansAnimationController* contextController = nullptr;
		const VansGraphics::Skeleton* skeleton = nullptr;
		if (!ResolveAnimationPreviewRigContext(
			session, scene, context, contextController, skeleton))
			return { false, 0, false, "Animation Rig adoption target is unavailable" };
		const AnimationPreviewRigSnapshot snapshot =
			m_AnimationPreviewSessionOwner->rigAuthoring.GetSnapshot(
				context, *contextController, *skeleton);
		if (!snapshot.available || snapshot.rigRevision != request.expectedRigRevision)
		{
			return { false, snapshot.rigRevision, true,
				"Animation Rig adoption revision does not match the preview" };
		}
		if (session.targetKind == AnimationPreviewTargetKind::SceneAnimationComponent
			&& !session.replacedRetargetSourceController
			&& session.originalSceneController)
		{
			const VansGraphics::VansCompiledAnimationRig* savedRig =
				controller->GetAnimationRig();
			std::string error;
			if (!savedRig)
				error = "saved compiled Rig is unavailable";
			if (!savedRig || !session.originalSceneController->ReplaceAnimationRig(
				*savedRig, error))
			{
				return { false, request.expectedRigRevision, true,
					"Saved Animation Rig could not be applied to the suspended Scene controller: "
					+ error };
			}
			session.originalSceneController->SetAnimationRigAssetGuid(
				controller->GetAnimationRigAssetGuid());
		}
		return AnimationPreviewAdoptService::AdoptRig(
			m_AnimationPreviewSessionOwner->rigAuthoring,
			MakeAnimationPreviewWriteToken(session), request, *controller);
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
					if (session.originalSceneController) node->GetController()->ReplaceParameterDefinitions(*session.originalSceneController, false);
					if (session.originalTargetPostProcess)
						node->GetController()->SetTargetPostProcessGraph(std::move(session.originalTargetPostProcess), graphError);
					else node->GetController()->ClearTargetPostProcessGraph();
					if (session.originalFinalComposition)
						node->GetController()->SetFinalCompositionGraph(std::move(session.originalFinalComposition), graphError);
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
		if (m_TerrainAuthoringSession &&
			m_TerrainAuthoringSession->WorkingAsset().sourcePath ==
				terrain->GetAssetSnapshot()->sourcePath)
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
		m_TerrainAuthoringSession = Vans::VansTerrainAuthoringSession::Open(
			*record, asset, std::move(imagePaths),
			project.GetAssetObjectRepository(), error);
		return m_TerrainAuthoringSession;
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

		if (input.phase == TerrainBrushInputPhase::End)
		{
			if (m_TerrainStrokeActive && !session->EndStroke(error))
			{
				result.success = false;
				result.message = std::move(error);
			}
			m_TerrainStrokeActive = false;
			QueueTerrainPixelChange();
			return result;
		}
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
		const Vans::VansAuthoringSaveResult saved = SaveAuthoringDocument(session->Document());
		result.success = saved.success;
		result.message = saved.message;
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
				request.srgb = false;
				request.useCompress = record->textureImport.compressed;
				request.needMip = record->textureImport.mipmapped;
				request.maxResidentDimension = record->textureImport.maxResidentDimension;
				request.precision = record->textureImport.precision;
				request.importChannel = record->textureImport.channelCount;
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
			if (lightApplied)
				CommitRuntimeLighting(scene);
			applied = lightApplied || applied;
			failed = !lightApplied || failed;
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

			for (const RuntimeLocalVolumetricFogEdit& edit :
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
				request.srgb = !record->textureImport.linear;
				request.useCompress = record->textureImport.compressed;
				request.needMip = record->textureImport.mipmapped;
				request.maxResidentDimension = record->textureImport.maxResidentDimension;
				request.precision = record->textureImport.precision;
				request.importChannel = record->textureImport.channelCount;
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
		Vans::VansComponentHandle runtimeComponent;
		bool projectedByRuntime = false;
		bool runtimeEffectiveEnabled = enabled;
		if (auto* runtimeWorld = scene->GetRuntimeWorld())
		{
			const std::uint16_t typeId = Vans::VansRuntimeComponentTypeIdForKey(runtimeKey);
			runtimeComponent = runtimeWorld->FindComponentByGuid(componentGuid, typeId);
			if (runtimeComponent.IsValid())
			{
				runtimeWorld->Commands().SetComponentEnabled(runtimeComponent, enabled);
				runtimeWorld->CommitCommands(
					Vans::VansRuntimeCommandCommitPoint::AuthoringTransaction);
				runtimeEffectiveEnabled = runtimeWorld->IsComponentEffectivelyEnabled(runtimeComponent);
				projectedByRuntime = scene->ApplyRuntimeComponentEnabled(
					runtimeComponent,
					runtimeEffectiveEnabled);
			}
		}

		VansScriptObject* obj = entityGuid.empty() ? nullptr : scene->FindObjectByGuid(entityGuid);
		if (!obj)
			return projectedByRuntime;

		for (auto* comp : obj->GetComponents())
		{
			if (!comp)
				continue;
			if (comp->m_ComponentGuid == componentGuid)
			{
				const std::string componentRuntimeKey =
					Vans::CanonicalRuntimeComponentKeyForName(comp->m_ComponentName);
				if (!runtimeKey.empty() && componentRuntimeKey != runtimeKey)
				{
					VANS_LOG_WARN("[RuntimePreview] Component enabled edit type mismatch: entity='"
						<< entityGuid << "' component='" << componentGuid
						<< "' expected='" << runtimeKey << "' actual='" << componentRuntimeKey << "'");
				}
				if (projectedByRuntime)
				{
					comp->MirrorRuntimeEnabledState(enabled, runtimeEffectiveEnabled);
					if (runtimeComponent.typeId == Vans::VansRuntimeComponentType_UI)
					{
						std::vector<std::uint64_t> openScreens;
						if (scene->CopyRuntimeUIOpenScreens(runtimeComponent, openScreens))
							comp->MirrorRuntimeOpenScreens(openScreens);
					}
				}
				else
				{
					comp->SetEnabled(enabled);
					if (runtimeComponent.IsValid() &&
						runtimeComponent.typeId == Vans::VansRuntimeComponentType_Script)
					{
						if (auto* luaComponent = dynamic_cast<VansLuaScriptComponent*>(comp))
							scene->SyncRuntimeScriptComponentFromFacade(componentGuid, *luaComponent);
					}
				}
				return true;
			}
		}
		return projectedByRuntime;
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
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* materialManager = scene ? scene->GetMaterialManager() : nullptr;
		if (!materialManager)
			return {};

		return ToAPIPostProcessSettings(materialManager->m_PostProcessProfile);
	}

	void EngineAPIImpl::ApplyPostProcessSettings(const PostProcessSettingsSnapshot& settings)
	{
		if (!settings.available)
			return;
		SubmitCommand(std::make_unique<SetPostProcessSettingsCommand>(settings));
	}

	void EngineAPIImpl::CommitPostProcessSettings()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* materialManager = scene ? scene->GetMaterialManager() : nullptr;
		if (!materialManager)
			return;

		CommitScenePropertyValue(
			"/settings/postProcess",
			VansGraphics::VansPostProcessProfileJsonCodec::EncodeSceneSettings(
				materialManager->m_PostProcessProfile));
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
		if (m_PlayState == state)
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

	void EngineAPIImpl::SyncRuntimePhysicsTransforms()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
			return;

		scene->UpdatePhysicsTransforms();
	}

	void EngineAPIImpl::FlushRuntimeCharacterControllerTransforms()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
			return;

		scene->UpdateCharControllerTransforms();
	}

	void EngineAPIImpl::PrepareRuntimeCharacterLocomotion(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady())
			return;
		scene->PrepareCharacterLocomotion(static_cast<float>(deltaSeconds));
	}

	void EngineAPIImpl::UpdateRuntimeNonCameraScripts()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady() || !m_ScriptContext)
			return;

		m_ScriptContext->SetScene(scene);
		m_ScriptContext->VansScriptUpdateNonCameraScripts();
	}

	void EngineAPIImpl::AdvanceCameraRuntime(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->AdvanceCameraRuntime(deltaSeconds);
	}

	void EngineAPIImpl::UpdateRuntimeActionsEarly(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->UpdateActionsEarly(deltaSeconds);
	}

	void EngineAPIImpl::PrepareRuntimeNavigation()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady()) scene->PrepareNavigation();
		TickNavigationAuthoringPreview();
	}
	void EngineAPIImpl::UpdateRuntimeNavigation(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady()) scene->UpdateNavigation(deltaSeconds);
	}

	void EngineAPIImpl::UpdateRuntimeAI(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->UpdateAI(deltaSeconds);
	}

	void EngineAPIImpl::RunRuntimeActionLateContinuation()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->RunActionLateContinuation();
	}

	void EngineAPIImpl::UpdateRuntimeTimelinesPostScript(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->UpdateTimelinesPostScript(deltaSeconds);
	}

	void EngineAPIImpl::UpdateRuntimeCameraScripts()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !scene->IsSceneReady() || !m_ScriptContext)
			return;

		m_ScriptContext->SetScene(scene);
		m_ScriptContext->VansScriptUpdateCameraScripts();
	}

	void EngineAPIImpl::BeginRuntimeCameraControlFrame()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady()) scene->BeginCameraControlFrame();
	}

	void EngineAPIImpl::CaptureRuntimeCameraControlBase()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady()) scene->CaptureCameraControlBase();
	}

	void EngineAPIImpl::UpdateRuntimeTimelinesCamera(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->UpdateTimelinesCamera(deltaSeconds);
	}

	void EngineAPIImpl::UpdateTimelinePreviewsPostScript(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->UpdateTimelinePreviewsPostScript(deltaSeconds);
	}

	void EngineAPIImpl::UpdateTimelinePreviewsCamera(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady())
			scene->UpdateTimelinePreviewsCamera(deltaSeconds);
	}

	void EngineAPIImpl::AdvanceRuntimeCrowd(double deltaSeconds)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady()) scene->AdvanceCrowd(deltaSeconds);
	}

	void EngineAPIImpl::ResolveRuntimeCameraControlFrame()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->IsSceneReady()) scene->ResolveCameraControlFrame();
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
			request.playRate, request.direction, request.loopPlaybackRange))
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
			m_ScriptContext->ReloadAllLuaScripts();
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
