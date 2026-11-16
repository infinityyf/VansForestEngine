#include "../../SceneCore/VansSceneReflectionProbeConfigReader.h"
#include "EngineAPIImpl.h"
#include "VansEditorPreviewRegistry.h"
#include "VansEditorValueConversions.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/VansRenderSystem.h"
#include "../../RenderCore/ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace Vans::EditorAPI
{
	namespace
	{
		using Detail::ToEditorVec3;
		using Detail::ToRuntimeVec3;


        class ReflectionFrameBinding final : public VansGraphics::IVansRenderFrameTextureBinding,
            public std::enable_shared_from_this<ReflectionFrameBinding>
        {
        public:
            using Page = VansGraphics::VansReflectionProbeStreamPage;
            ReflectionFrameBinding(std::weak_ptr<Page> page, uint32_t layer, uint32_t mip,
                const std::shared_ptr<VansEditorPreviewRegistry>& registry)
                : m_Page(std::move(page)), m_Layer(layer), m_Mip(mip), m_Registry(registry) {}
            ~ReflectionFrameBinding() override
            {
                if (auto registry = m_Registry.lock()) registry->RetireTexture(m_Registration, m_Device);
            }
            bool Matches(const std::shared_ptr<Page>& page, uint32_t layer, uint32_t mip) const
            {
                return m_Page.lock() == page && m_Layer == layer && m_Mip == mip;
            }
            void* Resolve(VansGraphics::VansGraphicsDevice& backend) override
            {
                auto page = m_Page.lock();
                auto registry = m_Registry.lock();
                if (!page || !registry) return nullptr;
                m_Device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
                if (!m_Device) return nullptr;
                if (!m_Texture)
                {
                    const auto view = page->PreviewFaceView(m_Layer, m_Mip);
                    auto* image = page->ReadyImage();
                    if (!view || !image) return nullptr;
                    m_Registration = registry->RegisterTexture("reflection-probe", page->Descriptor().sampler, view,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, image->GetImage(), m_Texture);
                }
                if (m_Texture)
                    m_Device->RetireAfterCurrentFrame([binding = shared_from_this(), page] {});
                return m_Texture;
            }
        private:
            std::weak_ptr<Page> m_Page;
            uint32_t m_Layer, m_Mip;
            std::weak_ptr<VansEditorPreviewRegistry> m_Registry;
            VansGraphics::VansVKDevice* m_Device = nullptr;
            EditorTextureHandle m_Texture = nullptr;
            VansEditorPreviewRegistry::RegistrationId m_Registration = 0;
        };

		ReflectionProbeSettingsSnapshot ToReflectionProbeSettings(VansGraphics::VansReflectionProbeSystem& source)
		{
			ReflectionProbeSettingsSnapshot settings;
			settings.available = true;
			settings.scenePath = source.GetScenePath();
			settings.receiverCount = source.GetPlacementResult().receiverCount;
			settings.coveredReceiverCount = source.GetPlacementResult().coveredReceiverCount;
			settings.coveredSurfaceFraction = source.GetPlacementResult().coveredSurfaceFraction;
			settings.reachableSurfaceFraction = source.GetPlacementResult().reachableSurfaceFraction;
			settings.placementError = source.GetPlacementError();
			const auto runtime = source.GetEditorSnapshot();
			settings.texturePageCount = runtime ? runtime->pageCount : 0;
			settings.hasPlacementPreview = source.HasPlacementPreview();
			settings.residentTextureBytes = runtime ? runtime->bytes : 0;

			const auto& editor = source.GetEditorState();
			settings.editor.selectedProbeIndex = editor.selectedProbeIndex;
			settings.editor.showProbeGizmos = editor.showProbeGizmos;
			settings.editor.showInfluenceVolumes = editor.showInfluenceVolumes;
			settings.editor.showBlendVolumes = editor.showBlendVolumes;
			settings.editor.showPlacementGrid = editor.showPlacementGrid;
			settings.editor.showRegions = editor.showRegions;
			settings.editor.previewCubemap = editor.previewCubemap;
			settings.editor.previewFace = editor.previewFace;
			settings.editor.previewRoughness = editor.previewRoughness;
			settings.editor.debugView = static_cast<int>(editor.debugView);
			settings.editor.debugRoughness = editor.debugRoughness;
			settings.editor.debugExposureEV = editor.debugExposureEV;

			const auto& placement = source.GetPlacementSettings();
			settings.placement.enabled = placement.enabled;
			settings.placement.cellSize = placement.cellSize;
			settings.placement.minCaptureClearance = placement.minCaptureClearance;
			settings.placement.indoorSpacing = placement.indoorSpacing;
			settings.placement.corridorSpacing = placement.corridorSpacing;
			settings.placement.outdoorSpacing = placement.outdoorSpacing;
			settings.placement.refinementThreshold = placement.refinementThreshold;
			settings.placement.volumeMin = ToEditorVec3(placement.volumeMin);
			settings.placement.volumeMax = ToEditorVec3(placement.volumeMax);
			settings.placement.uniformSpacing = placement.uniformSpacing;
			settings.placement.uniformBoxSizeScale = placement.uniformBoxSizeScale;
			settings.placement.uniformProbeResolution = placement.uniformProbeResolution;
			settings.placement.maxProbeCount = placement.maxProbeCount;

			const auto& lighting = source.GetLightingSettings();
			settings.lighting.maxBlendCount = lighting.maxBlendCount;
			settings.lighting.ssrRoughnessFadeStart = lighting.ssrRoughnessFadeStart;
			settings.lighting.ssrRoughnessFadeEnd = lighting.ssrRoughnessFadeEnd;


			const auto& probes = source.GetProbes();
			settings.probes.reserve(probes.size());
			for (std::size_t i = 0; i < probes.size(); ++i)
			{
				const auto& probe = probes[i];
				ReflectionProbeEntrySnapshot entry;
				entry.name = probe.name;
				entry.partitionName = source.GetPartitionName(probe.partitionId);
				entry.partitionGuid = probe.partitionId.ToString();
				entry.shape = static_cast<int>(probe.shape);
				entry.position = ToEditorVec3(probe.position);
				entry.capturePosition = ToEditorVec3(probe.capturePosition);
				entry.nearPlane = probe.nearPlane;
				entry.farPlane = probe.farPlane;
				entry.boxMin = ToEditorVec3(probe.boxMin);
				entry.boxMax = ToEditorVec3(probe.boxMax);
				entry.radius = probe.radius;
				entry.blendDistance = probe.blendDistance;
				entry.priority = probe.priority;
				entry.intensity = probe.intensity;
				entry.specularIntensity = probe.specularIntensity;
				entry.enabled = probe.enabled;
				entry.boxProjection = probe.boxProjection;
				entry.pinned = probe.pinned;
				entry.partitionEnabled = probe.partitionEnabled;
				entry.textureResolution = source.GetProbeResolution(i);
				entry.mipCount = source.GetProbeMipCount(i);
				entry.bakeStatus = runtime && i < runtime->results.size() ? runtime->results[i].status : "No bake result";
				entry.textureReady = runtime && i < runtime->results.size() && runtime->results[i].valid;
				settings.probes.push_back(entry);
			}

			settings.validationErrors = source.ValidatePlacement();
			return settings;
		}

		bool ApplyReflectionProbeSettingsToSystem(
			const ReflectionProbeSettingsSnapshot& settings,
			VansGraphics::VansReflectionProbeSystem& destination, const VansGraphics::VansScene& scene,
			VansGraphics::VansVKDevice& device)
		{
			auto editor = destination.GetEditorState();
			editor.selectedProbeIndex = settings.editor.selectedProbeIndex;
			editor.showProbeGizmos = settings.editor.showProbeGizmos;
			editor.showInfluenceVolumes = settings.editor.showInfluenceVolumes;
			editor.showBlendVolumes = settings.editor.showBlendVolumes;
			editor.showPlacementGrid = settings.editor.showPlacementGrid;
			editor.showRegions = settings.editor.showRegions;
			editor.previewCubemap = settings.editor.previewCubemap;
			editor.previewFace = std::clamp(settings.editor.previewFace, 0, 5);
			editor.previewRoughness = std::clamp(settings.editor.previewRoughness, 0.0f, 1.0f);
			editor.debugView = static_cast<VansGraphics::ReflectionProbeDebugView>(std::clamp(settings.editor.debugView, 0,
				static_cast<int>(VansGraphics::ReflectionProbeDebugView::DirectLightingContribution)));
			editor.debugRoughness = std::isfinite(settings.editor.debugRoughness) ? std::clamp(settings.editor.debugRoughness, 0.0f, 1.0f) : 0.0f;
			editor.debugExposureEV = std::isfinite(settings.editor.debugExposureEV) ? std::clamp(settings.editor.debugExposureEV, -10.0f, 10.0f) : 0.0f;

			auto placement = destination.GetPlacementSettings();
			placement.enabled = settings.placement.enabled;
			placement.cellSize = std::max(settings.placement.cellSize, 0.05f);
			placement.minCaptureClearance = std::max(settings.placement.minCaptureClearance, 0.001f);
			placement.indoorSpacing = std::max(settings.placement.indoorSpacing, placement.cellSize);
			placement.corridorSpacing = std::max(settings.placement.corridorSpacing, placement.cellSize);
			placement.outdoorSpacing = std::max(settings.placement.outdoorSpacing, placement.cellSize);
			placement.refinementThreshold = std::isfinite(settings.placement.refinementThreshold)
				? std::clamp(settings.placement.refinementThreshold, 0.0f, 0.1f) : placement.refinementThreshold;
			placement.volumeMin = ToRuntimeVec3(settings.placement.volumeMin);
			placement.volumeMax = ToRuntimeVec3(settings.placement.volumeMax);
			placement.uniformSpacing = settings.placement.uniformSpacing;
			placement.uniformBoxSizeScale = settings.placement.uniformBoxSizeScale;
			if (Vans::ReflectionProbeMipCount(settings.placement.uniformProbeResolution))
				placement.uniformProbeResolution = settings.placement.uniformProbeResolution;
			placement.maxProbeCount = std::clamp(settings.placement.maxProbeCount, 1u, 4096u);

			auto lighting = destination.GetLightingSettings();
			lighting.maxBlendCount = std::clamp(settings.lighting.maxBlendCount, 1u, 4u);
			lighting.ssrRoughnessFadeStart = settings.lighting.ssrRoughnessFadeStart;
			lighting.ssrRoughnessFadeEnd = settings.lighting.ssrRoughnessFadeEnd;


			auto probes = destination.GetProbes();
			const std::size_t probeCount = std::min(probes.size(), settings.probes.size());
			for (std::size_t i = 0; i < probeCount; ++i)
			{
				auto& probe = probes[i];
				const ReflectionProbeEntrySnapshot& entry = settings.probes[i];
				if (!std::isfinite(entry.farPlane) || entry.farPlane <= probe.nearPlane) return false;
				probe.position = ToRuntimeVec3(entry.position);
				probe.capturePosition = ToRuntimeVec3(entry.capturePosition);
				probe.farPlane = entry.farPlane;
				probe.boxMin = ToRuntimeVec3(entry.boxMin);
				probe.boxMax = ToRuntimeVec3(entry.boxMax);
				probe.radius = entry.radius;
				probe.blendDistance = entry.blendDistance;
				probe.priority = entry.priority;
				probe.intensity = entry.intensity;
				probe.specularIntensity = entry.specularIntensity;
				probe.enabled = entry.enabled;
				probe.boxProjection = entry.boxProjection;
			}

			return destination.ApplySettings(scene, device, placement, lighting, editor, probes, false);
		}

		enum class ReflectionLayoutAction { Generate, DiscardPreview, AdoptPreview, Pin };
		class ReflectionLayoutTransaction final : public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			ReflectionLayoutTransaction(VansGraphics::VansScene& scene, ReflectionLayoutAction action, size_t index = 0)
				: m_Scene(scene), m_Action(action), m_Index(index) {}
			bool Execute(VansGraphics::VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
				auto* probes = m_Scene.GetReflectionProbeSystem();
				if (!device || !probes || m_Scene.GetLoadMode() != VansGraphics::VansSceneLoadMode::Editor) return false;
				if (m_Action == ReflectionLayoutAction::Generate)
				{
					if (!probes->GenerateAutoProbes(m_Scene, *device)) return false;
				}
				else if (m_Action == ReflectionLayoutAction::DiscardPreview)
				{
					if (!probes->ClearAutoProbes(m_Scene, *device)) return false;
				}
				else if (m_Action == ReflectionLayoutAction::AdoptPreview)
					return probes->AdoptAutoProbes(m_Scene, *device);
				else probes->ConvertToManual(m_Index);
				return true;
			}
		private:
			VansGraphics::VansScene& m_Scene;
			ReflectionLayoutAction m_Action;
			size_t m_Index;
		};

        class ReflectionBakeTransaction final : public VansGraphics::IVansRenderThreadTransaction
        {
        public:
            ReflectionBakeTransaction(VansGraphics::VansScene& scene, std::optional<size_t> index)
                : m_Scene(scene), m_Index(index), m_LightSlots(scene.CollectReflectionBakeLightSlots()) {}

            bool Execute(VansGraphics::VansGraphicsDevice& backend) override
            {
                VANS_ASSERT_RENDER_THREAD();
                auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
                return device && m_Scene.GetReflectionProbeSystem()->BakePartitions(
                    m_Scene, *device, device->GetImmediateGraphicsCommandBuffer(), m_Index, m_LightSlots);
            }

        private:
            VansGraphics::VansScene& m_Scene;
            std::optional<size_t> m_Index;
            std::vector<uint32_t> m_LightSlots;
        };
    }

    void EngineAPIImpl::AdoptReflectionProbePlacement()
    {
        auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
        if (scene && m_RenderSystem && m_PlayState == EnginePlayState::Edit &&
            m_RenderSystem->ExecuteRenderThreadTransaction(
                std::make_unique<ReflectionLayoutTransaction>(*scene, ReflectionLayoutAction::AdoptPreview)))
            SaveReflectionProbeConfiguration();
    }

	RenderTexturePreview EngineAPIImpl::BuildReflectionProbePreview(RenderTextureFilter filter) const
	{
		RenderTexturePreview preview;
		preview.name = "Reflection Probe";
		if (!m_Scene || !m_GUIBackEnd || !m_EditorPreviewRegistry) return preview;
		auto* probes = static_cast<VansGraphics::VansScene*>(m_Scene)->GetReflectionProbeSystem();
		auto& binding = m_EditorPreviewRegistry->reflectionProbeBinding;
		const auto clear = [&]
		{
			if (binding) m_GUIBackEnd->UnregisterFrameTextureBinding(binding.get());
			binding.reset();
		};
		const auto runtime = probes->GetEditorSnapshot();
		const auto index = static_cast<size_t>(filter.probeIndex);
		if (!runtime || index >= runtime->results.size()) { clear(); return preview; }
		const auto& result = runtime->results[index];
		if (!result.valid || result.texturePage >= runtime->pages.size()) { clear(); return preview; }
		auto page = runtime->pages[result.texturePage].lock();
		if (!page) { clear(); return preview; }

		const auto face = std::min(filter.face, 5u);
		const auto mip = static_cast<uint32_t>(std::round(std::clamp(filter.roughness, 0.0f, 1.0f) *
			float(std::max(1u, result.mipCount) - 1)));
		const auto layer = result.arrayLayer * 6u + face;
		const auto previous = std::static_pointer_cast<ReflectionFrameBinding>(binding);
		if (!previous || !previous->Matches(page, layer, mip))
		{
			clear();
			auto next = std::make_shared<ReflectionFrameBinding>(page, layer, mip, m_EditorPreviewRegistry);
			if (!m_GUIBackEnd->RegisterFrameTextureBinding(next.get(), next)) return preview;
			binding = std::move(next);
		}
		preview.texture = binding.get();
		preview.width = preview.height = std::max(1u, probes->GetProbeResolution(index) >> mip);
		return preview;
	}

	ReflectionProbeSettingsSnapshot EngineAPIImpl::GetReflectionProbeSettings() const
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return {};

		auto* probes = scene->GetReflectionProbeSystem();
		if (!probes)
			return {};

		return ToReflectionProbeSettings(*probes);
	}

	bool EngineAPIImpl::ApplyReflectionProbeSettings(const ReflectionProbeSettingsSnapshot& settings)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !settings.available || !m_RenderSystem)
			return false;

		class ApplyReflectionProbeTransaction final : public VansGraphics::IVansRenderThreadTransaction
		{
		public:
			ApplyReflectionProbeTransaction(VansGraphics::VansScene& scene, ReflectionProbeSettingsSnapshot settings)
				: m_Scene(scene), m_Settings(std::move(settings)) {}
			bool Execute(VansGraphics::VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				auto* probes = m_Scene.GetReflectionProbeSystem();
				auto* device = dynamic_cast<VansGraphics::VansVKDevice*>(&backend);
				if (!device || !probes || !backend.WaitForIdle()) return false;
				// 元数据与候选索引一起发布，避免未完成的帧使用旧资源地址。
				return ApplyReflectionProbeSettingsToSystem(m_Settings, *probes, m_Scene, *device);
			}
		private:
			VansGraphics::VansScene& m_Scene;
			ReflectionProbeSettingsSnapshot m_Settings;
		};
		if (!m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<ApplyReflectionProbeTransaction>(*scene, settings)))
		{
			auto* probes = scene->GetReflectionProbeSystem();
			VANS_LOG_ERROR("[ReflectionProbe] Render-thread settings update failed: "
				<< (probes ? probes->GetPlacementError() : "Probe system unavailable"));
			return false;
		}
		return true;
	}

	void EngineAPIImpl::GenerateAutoReflectionProbes()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && m_RenderSystem && m_PlayState == EnginePlayState::Edit)
			m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<ReflectionLayoutTransaction>(*scene, ReflectionLayoutAction::Generate));
	}

	void EngineAPIImpl::ClearAutoReflectionProbes()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && m_RenderSystem && m_PlayState == EnginePlayState::Edit)
			m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<ReflectionLayoutTransaction>(*scene, ReflectionLayoutAction::DiscardPreview));
	}

	bool EngineAPIImpl::BakeReflectionSelection(std::optional<size_t> selection)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene || !m_RenderSystem || m_PlayState != EnginePlayState::Edit || !scene->IsSceneReady())
			return false;
		return m_RenderSystem->ExecuteRenderThreadTransaction(
			std::make_unique<ReflectionBakeTransaction>(*scene, selection));
	}

	bool EngineAPIImpl::BakeReflectionPartitions()
	{
		return BakeReflectionSelection(std::nullopt);
	}

	bool EngineAPIImpl::BakeSelectedReflectionPartition(std::uint32_t probeIndex)
	{
		return BakeReflectionSelection(probeIndex);
	}

	void EngineAPIImpl::SaveReflectionProbeConfiguration()
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* probes = scene ? scene->GetReflectionProbeSystem() : nullptr;
		if (!probes)
			return;

		CommitScenePropertyValue(
			"/settings/reflectionProbes",
			Vans::VansSceneReflectionProbeConfigReader::Write(probes->BuildAuthoringConfig()));
	}

	void EngineAPIImpl::PinReflectionProbe(std::uint32_t probeIndex)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && m_RenderSystem && m_PlayState == EnginePlayState::Edit)
			m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<ReflectionLayoutTransaction>(*scene, ReflectionLayoutAction::Pin, probeIndex));
	}

}
