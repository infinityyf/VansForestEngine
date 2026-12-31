#pragma once
#include "../../RenderCore/VolumeCore/VansVolumeQuality.h"

#include "EngineDTOs.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace Vans
{
    struct SceneDocumentSnapshot;
    struct VansSceneAuthoringResult;
}

namespace Vans::EditorAPI
{
	class IRenderEditorAPI
	{
	public:
		virtual ~IRenderEditorAPI() = default;
		virtual RenderTexturePreview GetViewportPreview(ViewportId id) const = 0;
		virtual UpscalerSettingsSnapshot GetUpscalerSettings() const = 0;
		virtual std::vector<UpscalerCapabilitiesSnapshot> GetUpscalerCapabilities() const = 0;
		virtual ApplyUpscalerSettingsResult ApplyUpscalerSettings(
			const UpscalerSettingsSnapshot& settings) = 0;
		virtual CommandRecordingSettingsSnapshot GetCommandRecordingSettings() const = 0;
        virtual VansGraphics::VansSparseVolumeQuality GetVolumeQuality() const = 0;
        virtual bool ApplyVolumeQuality(const VansGraphics::VansSparseVolumeQuality& quality, std::string& message) = 0;
		virtual TransparencySettingsSnapshot GetTransparencySettings() const = 0;
		virtual ApplyTransparencySettingsResult ApplyTransparencySettings(const TransparencySettingsSnapshot& settings) = 0;
        virtual PathTracingSettingsSnapshot GetPathTracingSettings() const = 0;
        virtual ApplyPathTracingSettingsResult ApplyPathTracingSettings(const VansGraphics::VansPathTracingConfig& settings) = 0;
        virtual ProjectRenderResourceSettingsSnapshot GetProjectRenderResourceSettings() const = 0;
        virtual void ApplyProjectRenderPassSettings(const std::vector<std::string>& assetGuids) = 0;
        virtual void ApplyTextureStreamingMode(VansTextureStreamingMode mode) = 0;
        virtual VansSceneAuthoringResult PrepareSceneRenderResourceEdit(const SceneDocumentSnapshot& candidate,
            VansAuthoringPublication publication, const std::string& materialOverrideEntity = {}) = 0;
        virtual std::optional<AssetDocumentEditResult> PrepareMaterialAssetEdit(
            const std::filesystem::path& sourcePath, const VansSerializedValue& before, const VansSerializedValue& after,
            VansAuthoringPublication publication) = 0;
        virtual void ProcessPendingRenderResourceChanges() = 0;
		virtual ApplyCommandRecordingSettingsResult SetCommandRecordingSettings(
			const CommandRecordingSettingsSnapshot& settings) = 0;
        virtual std::vector<RenderTexturePreview> QueryRenderTextureDiagnostics(RenderTextureDiagnosticGroup group,
            std::string_view resourceKey = {}, std::uint32_t layer = 0, std::uint32_t mip = 0) const = 0;
        virtual void FinishRenderTextureDiagnostics() = 0;
        virtual RenderTexturePreview QueryReflectionProbePreview(ReflectionProbePreviewRequest request) const = 0;
        virtual std::vector<RenderTextureSourceInfo> QueryAvailableRenderTextures(RenderTextureSearch search) const = 0;
		virtual RenderTexturePreviewRegistrationResult RegisterRenderTexturePreview(const std::string& resourceKey, const RenderTexturePreviewViewSpec& view) = 0;
		virtual void UnregisterRenderTexturePreview(std::uint64_t registration) = 0;
		virtual std::vector<RenderTexturePreview> QueryRegisteredRenderTexturePreviews() const = 0;
		virtual std::uint32_t GetAmbientSkyCacheDebugMode() const = 0;
		virtual void SetAmbientSkyCacheDebugMode(std::uint32_t mode) = 0;
		virtual void RequestPunctualShadowDebugPreview() = 0;
        // 请求下一份诊断并读取最近的不可变发布；首次准备前 available 为 false。
		virtual PunctualShadowDebugSnapshot GetPunctualShadowDebugSnapshot() const = 0;
		virtual void ApplyPunctualScreenSpaceShadowSettings(
			const PunctualScreenSpaceShadowSettingsSnapshot& settings) = 0;
		virtual RenderBackendDiagnostics GetRenderBackendDiagnostics(
			bool includeRenderGraphSummary = false) const = 0;
		virtual PipelineRegistryStatsSnapshot GetPipelineRegistryStats() const = 0;
		virtual RenderDocStatusSnapshot GetRenderDocStatus() const = 0;
		virtual void SetRenderDocAPIValidationEnabled(bool enabled) = 0;
		virtual void SetRenderDocReferenceAllResources(bool enabled) = 0;
		virtual void CaptureNextRenderDocFrame() = 0;
		virtual void OpenRenderDocUI() = 0;
		virtual MainCameraHiZCullDebugSnapshot GetMainCameraHiZCullDebugSnapshot() const = 0;
	};
}
