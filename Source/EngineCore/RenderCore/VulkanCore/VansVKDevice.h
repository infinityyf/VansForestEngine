#pragma once
#include "../ShadowCore/VansWorldShadowCache.h"
#include "../VansRenderSettings.h"
#include "../VansShaderPrograms.h"
#include <unordered_set>
#include <unordered_map>
#include <atomic>
#include <optional>
#include "../BRDFData/VansLightCookie.h"
#include "../VansGraphicsDevice.h"
#include "../VansCameraFrameData.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VansDrawSubmission.h"
#include "../../SceneCore/VansSceneRenderSettingsConfig.h"
#include "../TransparencyCore/VansTransparencyCaptureResources.h"
#include "../ShadowCore/VansPunctualShadowFrameState.h"
#include "../ShadowCore/VansSmokeShadowSystem.h"
#include "../VolumeCore/VansVolumeRenderer.h"
#include "vulkan/vulkan.h"
#include "VansVKSurface.h"
#include "VansVKCascadeShadowReuse.h"
#include "VansVKBuffer.h"
#include "VansVKDrawInstanceArena.h"
#include "VansProjectRenderPassRuntime.h"
#include "VansRuntimeRenderTextureCatalog.h"
#include "VansMainCameraVisibilityState.h"
#include "VansVKMainOpaqueDraw.h"
#include "VansVKImage.h"
#include "VansVKReadbackRetirement.h"
#include "VansVKDepthOfField.h"
#include "VansVKGTAO.h"
#include "VansVKHZB.h"
#include "VansVKPunctualShadowPreview.h"
#include "VansVKTileLightLists.h"
#include "VansVKScreenSpaceShadow.h"
#include "VansVKSSR.h"
#include "VansVKTemporalSurface.h"
#include "VansVKBloom.h"
#include "VansVKSSGI.h"
#include "VansVKGIReceiverVisibility.h"
#include "VansVKAmbientSkyCache.h"
#include "VansVKExposure.h"
#include "VansVKHair.h"
#include "VansVKSceneColorSnapshots.h"
#include "VansVKTransmissionGlass.h"
#include "VansVKOpaqueTemporalHints.h"
#include "VansVKFSRCompositionMasks.h"
#include "VansVKCommandBuffer.h"
#include "VansVKSecondaryCommandContext.h"
#include "VansRenderGraph.h"
#include "VansRenderGraphVulkanSync.h"
#include "VansFrameSubmitOrchestrator.h"
#include "VansPipelineCacheService.h"
#include "VansShader.h"
#include "VansVKUIRenderer.h"
#include "../RayTracingCore/VansRayTracing.h"
#include "../RayTracingCore/VansRayTracingGeometry.h"
#include <vector>

#include "../../Util/VansCommonUtils.h"
#include "../FidelityFXCore/VansFSR.h"
#include "../DLSSCore/VansDLSS.h"
#include "../UpscalingCore/VansUpscalerManager.h"
#include "../UpscalingCore/VansUpscaleResolutionPolicy.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include "VansVKGraphicsCheckpoints.h"
namespace Vans { class VansAsyncIO; struct VansReadFileMetadata; }
namespace VansGraphics
{
	class VansReflectionProbePageUpload;
    class VansPathTracer;
	class IVansRenderThreadTransactionExecutor;
	class VansVKTextureStreaming;
	class VansTexture;
	class VansTextureResidencyTicket;
	class IVansTextureViewChangeSink;
	enum class VansTextureResidencyTarget;
	struct VansTextureStreamSource;
    class VansClothRenderBinding;
    struct VansRayTracingGeometryEdits;
    class VansRenderNode;
	struct VansTransparencyFrozenFrame;
	class INativeWindowProvider;
	class VansVKImage;

	struct VansTextureMipChainUpload
	{
		VansVKImage* destImage = nullptr;
		const void* data = nullptr;
		int dataSize = 0;
		std::vector<VkBufferImageCopy> regions;
		VkImageLayout finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	};

	struct VansVKImageUploadUse
	{
		VkImageLayout layout;
		VkPipelineStageFlags stages;
		VkAccessFlags access;
	};

	class VansRenderPassManager;
	class VansMaterialManager;
	struct VansFrameResourceSelection
	{
		std::uint32_t frameSlot = 0;
		std::uint32_t gbufferTargetSlot = 0;
	};
	

	class VansVKDevice: public VansGraphicsDevice
	{
	private :
        // Submission provenance only. A successful diagnostic WaitForIdle is still
        // required before this identity can describe completed GPU contents.
        struct AcceptedGICaptureIdentity
        {
            bool valid = false;
            uint64_t renderFrameSerial = 0, sceneEpoch = 0, featureDescriptorGeneration = 0;
            uint32_t frameSlot = UINT32_MAX, gbufferTargetSlot = UINT32_MAX, historyReadIndex = UINT32_MAX;
            std::uint64_t gbufferTargetGeneration = 0;
            VkBuffer biasBuffer = VK_NULL_HANDLE;
            VkDeviceSize biasBytes = 0;
            bool biasRecorded = false, biasMeasured = false;
            bool queueRecorded = false;
            uint32_t expectedQueueSerial32 = 0;
            VansGIQueueInputWork queueInput{};
            uint64_t biasRecordingSerial = 0, reconstructionFrame = 0, ssgiResourceCommitGeneration = 0;
            uint32_t reconstructionSlot = UINT32_MAX;
            glm::vec2 reconstructionClipPlanes{};
        };
        AcceptedGICaptureIdentity m_AcceptedGICaptureIdentity{};
        struct RecordedGBufferProducer
        {
            const char* submitNode = nullptr;
            std::uint64_t serial = 0;
            std::uint64_t sceneEpoch = 0;
            std::uint64_t targetGeneration = 0;
            std::uint32_t frameSlot = UINT32_MAX;
            std::uint32_t targetSlot = UINT32_MAX;
        };
        RecordedGBufferProducer m_RecordedGBufferProducer;
		VansCameraDataGPU m_CameraData{};
		VansCameraDataGPU m_CameraDataBeforePendingFrame{};
		bool m_CameraFramePendingSubmission = false;
        std::uint64_t m_AcceptedCameraIdentity = 0;
        std::uint64_t m_AcceptedCameraCutSerial = 0;
		bool m_GIReceiverVisibilityFrameRecorded = false;
        // Bias preparation never accepts receiver-visibility history.
        bool m_GIReceiverBiasFrameRecorded = false;
        bool m_GIReceiverBiasMeasured = false;
        uint64_t m_GIReceiverBiasRecordingSerial = 0;
		bool m_NearMediaFrameRecorded = false;
		bool m_CloudFrameRecorded = false;
		bool m_AtmosphereFrameRecorded = false;
		glm::mat4 m_UnjitteredCameraProjection{ 1.0f };
		VansTemporalJitter m_CameraTemporalJitter{};
		glm::vec2 m_TemporalReprojectionJitterUV{0.0f};
        VansGILightingContentChanges m_GILightingContentChanges;
        std::vector<VkDescriptorImageInfo> m_LightCookieDescriptors;
        std::vector<VkDescriptorSet> m_LightCookieDescriptorSets;
        std::unordered_set<std::string> m_InvalidLightCookies;
        bool UploadLightCookies(const VansLightCookieFrame& frame);

		VansVKDrawInstanceArena m_DrawInstanceArena;
		VansProjectRenderPassRuntime m_ProjectRenderPassRuntime;
        std::atomic_bool m_SceneRenderResourcesPrepared{false};
		VansRuntimeRenderTextureCatalog m_RenderTextureCatalog;
		VansVKExposure m_Exposure;
		VansVKDepthOfField m_DepthOfField;
		VansVKGTAO m_GTAO;
		VansVKHZB m_HZB;
		VansVKPunctualShadowPreview m_PunctualShadowPreview;
		VansVKTileLightLists m_TileLightLists;
		VansVKScreenSpaceShadow m_ScreenSpaceShadow;
		VansVKSSR m_SSR;
		VansVKBloom m_Bloom;
		VansVKSSGI m_SSGI;
		VansVKGIReceiverVisibility m_GIReceiverVisibility;
		VansVKAmbientSkyCache m_AmbientSkyCache;
		std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_PostProcessParams;
        static constexpr std::uint32_t RenderTextureCatalogRequested = 1u << 31;
        std::atomic<std::uint32_t> m_RenderTextureCatalogRequested{0};
		std::uint32_t m_CameraRenderFrameIndex = 0;
		std::uint32_t m_CurrentCameraFrameIndex = 0;
		// Backend-owned value copy. Never retain the producer packet or scene pointers
		// across the main-thread -> render-backend boundary.
		VansRenderViewSnapshot m_CurrentRenderView{};
		VansRuntime::VansUIFrameList m_UIFrames;
		VansVKUIRenderer m_UIRenderer;
		VansRenderSceneFrameSnapshot m_CurrentRenderSceneSnapshot{};
		VansCascadeShadowDrawPlan m_CurrentCascadeShadowDrawPlan;
        VansWorldShadowCache m_WorldShadowCache;
        uint64_t m_WorldShadowTerrainRevision=0;
        bool m_WorldShadowWritten=false,m_WorldShadowNeedsDiscard=true;
        void RecordWorldShadowCache(VansRenderPassManager* passes,VansVKCommandBuffer& command);
        VansVKCascadeShadowReuse m_CascadeShadowReuse;
        VansVKCascadeShadowKey m_CascadeShadowContent;
        VansShadowDrawSubmissionList m_CascadeShadowReuseSubmission;
        bool m_CascadeShadowReuseRead=false,m_CascadeShadowReuseWritten=false,m_CascadeShadowReuseNeedsDiscard=true;
        void RecordCascadeShadowLayer(VansRenderPassManager* passes,VansVKCommandBuffer& command,int cascade);
		VansPunctualShadowDrawPlan m_CurrentPunctualShadowDrawPlan;
		VansRenderFrameTimingSnapshot m_CurrentRenderTiming{};
		VansRenderWorld m_RenderWorld;
		std::vector<VansRenderProxyHandle> m_StaticCasterQuery;
		std::vector<std::uint64_t> m_CurrentTransformKeys;
		std::vector<std::uint32_t> m_CurrentTransformIndices;
		VansRenderPublishedArray<VansRenderTransformFrameData> m_IndexedTransformSource;
		std::uint64_t m_IndexedTransformSceneEpoch=0;
        VansShadowCasterStore m_ShadowCasterStore;
		VansPunctualShadowFrameState m_PunctualShadowFrameState;
        VansSmokeShadowSystem m_SmokeShadows;
        VansVolumeRenderer m_Volumes;
		VansMainCameraVisibilityState m_MainCameraVisibilityState;
        VansVKMainOpaqueDraw m_MainOpaqueGpuDraw;
        bool m_MainOpaqueGpuPrepared=false;
        uint64_t m_MainOpaqueGpuPreparedSerial=0,m_MainOpaqueGpuAnnouncedEpoch=0;
        VkCommandBuffer m_MainOpaqueGpuPreparedCommand=VK_NULL_HANDLE;
        bool IsMainOpaqueGpuDrivenEnabled() const;
        bool PrepareMainOpaqueGpuDraw(VansRenderPassManager* passes,VansVKCommandBuffer& command,int framebufferIndex);
		bool m_HasCurrentRenderView = false;

		bool GrowFrameInputsAtIdle(uint32_t count);
		void TrimFrameInputsAtIdle(uint32_t count);
		bool UploadRenderLightFrameData(const VansRenderLightFrameData& frameData);

		//memory update
		VansVKBuffer m_StageBuffer;
		VkDeviceSize m_FrameStageBufferOffset = 0;
		VkDeviceSize m_FrameStageBufferBaseOffset = 0;
		VkDeviceSize m_FrameStageBufferCapacity = 0;

		//梭有cmd都写在这
	public :


		bool SetDeviceImageData(VansVKImage& dest_image, VansVKCommandBuffer& cmd, void* data, int data_offset, int data_size, VkOffset3D image_offset, VkExtent3D image_size, int mip_level, int layer_level);
		bool SetDeviceImageData(VansVKImage& dest_image, VansVKCommandBuffer& cmd, void* data, int data_offset, int data_size, VkOffset3D image_offset, VkExtent3D image_size, int mip_level, int layer_level, VkImageLayout finalLayout);
		bool SubmitTextureMipChainUploadBatch(
			VansVKCommandBuffer& cmd,
			const std::vector<VansTextureMipChainUpload>& uploads);

		// 每帧开始时重置临时上传分配器。该接口只重置 CPU 侧 offset，调用前必须确保上一帧图形提交已完成。
		void ResetFrameStageUploadAllocator();
		// Resource management entry points. Texture consumers use the published texture binding.
		void SetTextureStreamingIO(std::shared_ptr<Vans::VansAsyncIO> io);
        VansVolumeDiagnostics GetVolumeDiagnostics() const { return m_Volumes.Diagnostics(); }
		static std::uint64_t GetTextureStreamHandle(const VansTexture& texture);
		static bool MatchesTextureStreamSampler(const VansTexture& texture, VkSamplerAddressMode addressMode);
		bool RegisterTextureStream(VansTexture& texture, VansTextureStreamSource source,
			bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode,
			IVansTextureViewChangeSink& viewChanges);
		void UnregisterTextureStream(VansTexture& texture);
		bool ReplaceTextureStreamSource(std::uint64_t texture, VansTextureStreamSource source, Vans::VansReadFileMetadata file,
			bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode);
		bool HasTextureStreams() const;
		bool CanKeepStreamedTexture(const VansTexture& texture, const Vans::VansReadFileMetadata& file,
			std::uint32_t maxResidentDimension, bool srgb, bool useCompress, int importChannels,
			VkSamplerAddressMode addressMode) const;
		std::shared_ptr<const VansTextureResidencyTicket> PrepareResidentTexture(const VansTexture* texture,
			VansTextureStreamSource source, const Vans::VansReadFileMetadata& file,
			bool srgb, bool useCompress, int importChannels,
			VkSamplerAddressMode addressMode, VansTextureResidencyTarget target);
		void DiscardPreparedResidentTexture(const VansTextureResidencyTicket& ticket);
		void CommitPreparedResidentTextureAtIdle(VansTexture& texture, const VansTextureResidencyTicket& ticket,
			const Vans::VansReadFileMetadata& file);
		void KeepResidentTextureAtIdle(VansTexture& texture, const Vans::VansReadFileMetadata& file);
		void CommitResidentTextureAtIdle(VansTexture& texture, VansTexture& candidate);
		void ClearTextureStreamingAtIdle();

		// 紧密排列的单个源范围，region.bufferOffset 从 0 起算。调用方声明子资源的提交前后状态。
		// 只写当前槽 staging 并录制命令，布局及完成进度由实际提交结果推进。
		bool RecordFrameImageUpload(VansVKImage& image, VansVKCommandBuffer& command,
			const void* data, VkDeviceSize size, VkBufferImageCopy region,
			VansVKImageUploadUse before, VansVKImageUploadUse after);

		// 将图片数据写入本帧 staging ring，并把 copy/barrier 记录到已 Begin 的 command buffer。
		// 不执行 vkQueueSubmit / fence wait，专用于视频等高频逐帧上传。
		bool RecordDeviceImageData(VansVKImage& destImage,
			VansVKCommandBuffer& cmd,
			const void* data,
			int dataSize,
			VkOffset3D imageOffset,
			VkExtent3D imageSize,
			int mipLevel,
			int layerLevel,
			VkImageLayout finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			VkPipelineStageFlags shaderReadStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

		bool RecordDeviceImageBufferData(VansVKImage& destImage,
			VansVKCommandBuffer& cmd,
			VansVKBuffer& sourceBuffer,
			VkDeviceSize sourceOffset,
			VkOffset3D imageOffset,
			VkExtent3D imageSize,
			int mipLevel,
			int layerLevel,
			VkImageLayout finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

	private:

		VansFSR m_FSRController;
		VansDLSS m_DLSSController;
		VansUpscalerManager m_UpscalerManager;
		VansVKImage m_UpscalerOutputImage{};
		VansVKImage m_FrameGenerationHudless{};
		VansVKImage m_FrameGenerationEncoded{};
		void BlitDisplayColor(VansVKImage& display, VkImage target);
		void RecordHudlessColor(VansVKImage& display);
		void ReleaseFrameGenerationAtIdle();
		VkExtent2D m_UpscalerOutputExtent{ 0, 0 };
		// Renderer-owned target resolution. Editor Scene panels only scale the
		// produced image and must never feed their panel dimensions back here.
		VkExtent2D m_RequestedUpscalerOutputExtent{ 0, 0 };
		bool m_UpscalerConfigDirty = false;
		bool m_FSREnabled = false;
		bool m_DLSSEnabled = false;
		bool m_PresentFinalDisplayToSwapchain = false;
		VansPresentationMode m_PresentationMode = VansPresentationMode::Window;
		bool m_RequirePresentCompletion = false;
		bool m_PresentCompletionEnabled = false;
		std::uint64_t m_RecordedTemporalFrameNumber = 0;

		bool BuildFSRFrameInput(VansFSRFrameInput& output);
		bool BuildDLSSDispatch(VansStreamlineDLSSDispatch& output);
		bool PrepareTemporalUpscaleResources(VansVKCommandBuffer& commandBuffer);
		void RecordFSRMasks(VansVKCommandBuffer& commandBuffer, VansFSRFrameInput& input);
		void RestoreFSRDepthLayout(VansVKCommandBuffer& commandBuffer);
		void RecordTemporalUpscale(VansVKCommandBuffer& command);
		bool CopyNativeOutput(VansVKCommandBuffer& commandBuffer);
		void RecordDisplayPostProcess(VansVKCommandBuffer& commandBuffer);
		void RecordFinalDisplayToSwapchain();
		enum class FrameHistoryOutcome { NotSubmitted, GraphFailed, Accepted };
		void ResolvePreparedFrameHistory(FrameHistoryOutcome outcome);

		bool InitializeFSR();
		bool InitializeDLSS();
		bool EnsureUpscalerOutputImage(const VkExtent2D& outputExtent);
		void CleanupUpscalerOutputImage();

		void CleanupFSR();
		void CleanupDLSS();
		void CleanupUpscalerResources();

		VkExtent2D CalculateUpscalerOutputExtent() const;
		VkExtent2D CalculateUpscalerRenderExtent() const;
		VkExtent2D DisplayInputExtent(VkExtent2D output) const;
		bool MatchesDisplayInput(VkExtent2D output);
		void RecreateSceneResolutionResources(const VkExtent2D& renderExtent);
		bool ProcessPendingUpscalerConfig(std::string& error);
		bool PreparePendingUpscalerConfig(VansVKImage& output, std::string& error);
		void CommitPendingUpscalerConfig(VansVKImage& output);
		void InitializeEffectiveUpscaler();
		bool CreateUpscalerOutputImage(VansVKImage& image, const VkExtent2D& outputExtent);
		struct UpscalerRequestState
		{
			VansUpscalerManager manager;
			VkExtent2D extent;
			bool dirty;
			float sharpness;
			bool debugView;
		};
		UpscalerRequestState CaptureUpscalerRequestState() const;
		void RestoreUpscalerRequestState(UpscalerRequestState state);
		bool StageRenderRuntimeConfig(const VansRenderRuntimeConfig& config,
			VansVKImage* preparedOutput, std::string& error);
		VansUpscalerSelectionChange RequestUpscalerConfig(const VansUpscalerConfig& config,
			const VansRenderOutputConfig& output, const VansRenderRuntimeConfig* project = nullptr);
		bool ApplyCommandRecordingSettings(bool parallelEnabled, uint32_t framesInFlight, bool asyncComputeEnabled);
		bool ApplyTransparencyConfigAtSafePoint(const VansTransparencyConfig& config, std::string& error);
		bool RecoverFailedFSRAtSafePoint(std::string& error);
		void DeactivateFailedFSRContext();
		bool ApplyFrameContextRingStateAtIdle(uint32_t framesInFlight);
		void ApplyAsyncComputeStateAtIdle(bool enabled);

	public:

		void BeginUIRenderPass() override;

		void EndUIRenderPass() override;

		bool CanRecordCurrentFrame() const override { return CurrentFrameContext().frameSubmitSucceeded; }
		bool HasWindowPresentation() const override { return m_PresentationMode == VansPresentationMode::Window; }
		bool HasPresentCompletionFences() const { return m_PresentCompletionEnabled; }
		bool CurrentFrameRequiresSurfaceResize() const override { return CurrentFrameContext().surfaceResizeRequired; }
		bool HasDeviceLost() const override { return m_DeviceLost; }
		VansGpuMemorySnapshot QueryGpuMemorySnapshot() const override;
        bool CaptureGpuMemoryAllocationMap(std::string& json,std::string& error) override;
        bool CaptureFinalDisplay(VansDisplayCapture& capture,std::string& error) override;
        bool CaptureGIViews(const std::string& directory,std::string& error) override;
        bool CapturePathTracing(const std::string& directory, std::string& error) override;
        bool CaptureSkyLighting(const std::string& directory, std::string& error) override;
        bool RequestSkyLightingRebuild(VansScene& scene);
        Vans::VansSkyLightingRebuildState GetSkyLightingRebuildState(std::uint64_t sceneEpoch) const;

		/// 运行时 UI pass（最终显示图像）
		void BeginSceneUIRenderPass();
		void EndSceneUIRenderPass();

		/// 返回 Scene UI pass 的 VkRenderPass 句柄，供界面图形管线使用
		VkRenderPass GetSceneUIRenderPassHandle();

		/// Return the final display-processed image for editor sampling.
		VansVKImage& GetFinalDisplayImage();
        const VansVKTemporalSurface& GetTemporalSurface() const { return m_TemporalSurface; }
		VansVKImage& GetFSRReactiveMaskImage() { return m_FSRController.GetReactiveMaskImage(); }
		VansVKImage& GetFSRTransparencyAndCompositionImage()
		{
			return m_FSRController.GetTransparencyAndCompositionImage();
		}

		bool GetTemporalUpscaleJitterOffset(
			uint32_t frameIndex,
			float& outPixelX,
			float& outPixelY) override;
		float GetTemporalUpscaleMipBias() const override;

		// Startup stages settings before BeforeRendering creates render targets.
		bool ConfigureRenderSettingsForStartup(const VansRenderRuntimeConfig& config, std::string& error);
		VansRenderSettingsResult ApplyRenderSettingsAtSafePoint(const VansRenderSettingsChange& change);
		void RequestUpscalerHistoryReset(VansUpscalerResetReason reason)
		{
			m_UpscalerManager.GetHistory().RequestReset(reason);
		}
		void SetRuntimeSwapchainPresentationEnabled(bool enabled) { m_PresentFinalDisplayToSwapchain = enabled; }
		VansUpscalerRuntimeDiagnostics GetUpscalerDiagnostics() const;
		VansUpscalerCapabilities GetUpscalerCapabilities(VansUpscalerBackend backend) const;
		bool IsParallelCommandRecordingEnabled() const { return m_EnableParallelCommandRecording; }
		uint32_t GetConfiguredFramesInFlight() const { return m_ConfiguredFramesInFlight; }
		uint32_t GetObservedSubmittedFramePeak() const
		{
			return m_ObservedSubmittedFramePeak.load(std::memory_order_acquire);
		}
		uint32_t GetEffectiveFramesInFlight() const
		{
			return IsFrameContextRingActive() ? m_ConfiguredFramesInFlight : 1u;
		}
		bool IsAsyncComputeRequested() const { return m_AsyncComputeRequested; }
		bool IsAsyncComputeEnabled() const { return m_AsyncComputeEnabled; }
		const VansQueueCapabilities& GetQueueCapabilities() const { return m_QueueCapabilities; }
		const VansAtmosphereQualityConfig& GetAtmosphereQualityConfig() const { return m_AtmosphereQualityConfig; }
		const VansNearMediaQualityConfig& GetNearMediaQualityConfig() const { return m_NearMediaQualityConfig; }
		const VansCloudShadowQualityConfig& GetCloudShadowQualityConfig() const { return m_CloudShadowQualityConfig; }
		const VansTransparencyConfig& GetTransparencyConfig() const { return m_TransparencyConfig; }
        bool SupportsSHaRC() const { return m_SharcSupported; }
        VansPathTracingCapabilities GetPathTracingCapabilities() const
        {
            const bool queries = m_ShaderTarget.rayTracing && m_ShaderTarget.screenProbeRayQuery;
            const bool hardware = queries && !m_PathShaderUnavailable;
            const char* reason = !queries ? "The active Vulkan device does not support the required ray queries" :
                m_PathShaderUnavailable ? m_PathShaderUnavailable :
                !m_StartupResources.rayTracing ? "Ray tracing is disabled in the project render settings" :
                "PT currently requires native resolution and supported scene coverage";
            return {hardware, hardware && m_StartupResources.rayTracing, reason, m_NrcUnavailable, m_SharcUnavailable};
        }
        // 帧快照可以早于首个 PT 管线创建，场景重载和尺寸变化也会暂时释放管线。
        bool NeedsPathTracingScene() const { return m_PathTracingRequested.load(std::memory_order_acquire); }
        VansRenderMode GetEffectiveRenderMode() const { return m_EffectiveRenderMode.load(std::memory_order_acquire); }
        VansPathTracingSamplingStatus GetPathTracingSamplingStatus() const
        {
            const auto counts = m_PathTracingSampleCounts.load(std::memory_order_acquire);
            return {std::uint32_t(counts), std::uint32_t(counts >> 32)};
        }
		VkExtent2D GetUpscalerOutputExtent() const { return CalculateUpscalerOutputExtent(); }

		// 窗口大小改变时重建交换链和UI渲染pass
		bool OnWindowResize(uint32_t width, uint32_t height) override;

	public:

		//初始化被渲染的数据
		bool BeforeRendering() override;
		void PrepareRenderingFrame() override;
		VansRenderSubmissionPrepareResult PrepareRenderSubmission(
			VansRenderFrameSubmission& submission) override;

		void Rendering() override;

		void Present() override;
		//释放被渲染数据
		void AfterRendering() override;

		bool WaitForIdle() override { return WaitForDevice(); }
		VansVKBuffer& GetCameraDataBuffer(std::uint32_t slot) { return m_FrameContextRingSlots.at(slot).cameraDataBuffer; }
		VansVKBuffer& GetLightDataBuffer(std::uint32_t slot) { return m_FrameContextRingSlots.at(slot).lightDataBuffer; }
		VansVKBuffer& GetLightCookieDataBuffer(std::uint32_t slot) { return m_FrameContextRingSlots.at(slot).lightCookieDataBuffer; }
		VansVKDrawInstanceArena& GetDrawInstanceArena() { return m_DrawInstanceArena; }
		const VansVKDrawInstanceArena& GetDrawInstanceArena() const { return m_DrawInstanceArena; }
		VansProjectRenderPassRuntime& ProjectRenderPassRuntime() { return m_ProjectRenderPassRuntime; }
		const VansProjectRenderPassRuntime& ProjectRenderPassRuntime() const { return m_ProjectRenderPassRuntime; }
		static bool SubmitShaderUpdate(IVansRenderThreadTransactionExecutor& executor,
            VansShaderUpdate update, std::string& error);
		bool ShouldDrawProjectPassProxy(VansRenderProxyHandle proxy) { return m_MainCameraVisibilityState.ShouldDraw(proxy); }
        VansRuntimeRenderTextureCatalog::BrowserSnapshot QueryRuntimeRenderTextures(std::uint32_t diagnosticGroups = 0)
        {
            m_RenderTextureCatalogRequested.fetch_or(RenderTextureCatalogRequested | diagnosticGroups,
                std::memory_order_release);
            return m_RenderTextureCatalog.CaptureSnapshot();
        }
        VansRuntimeRenderTextureCatalog::BrowserSnapshot PeekRuntimeRenderTextures() const
        { return m_RenderTextureCatalog.CaptureSnapshot(); }
		void RefreshRuntimeRenderTextureCatalog(bool publishBrowserMetadata = true);
		bool RegisterRuntimeRenderTextureSource(VansRuntimeRenderTextureCatalog::Source source, std::string& error)
		{ return m_RenderTextureCatalog.RegisterSource(std::move(source),error); }
		void UnregisterRuntimeRenderTextureSource(const std::string& key) { m_RenderTextureCatalog.UnregisterSource(key); }
		// The caller has quiesced scene recording and GPU consumers.
		void ReleaseSceneRenderResourcesAtIdle();
		VansVKExposureImages GetExposureImages() const { return m_Exposure.Images(); }
		VansVKImage* GetDepthOfFieldResult() const { return m_DepthOfField.Result(); }
		VansVKGTAO::Images GetGTAOImages() const { return m_GTAO.GetImages(); }
		VansVKImage* GetPunctualShadowDebugImage() const { return m_PunctualShadowPreview.Output(); }
		VansVKImage* GetSceneDepthPyramid() const { return m_HZB.SceneDepth(); }
		VansVKImage* GetOcclusionDepthPyramid() const { return m_HZB.OcclusionDepth(); }
		std::uint32_t GetDepthPyramidMipCount() const { return m_HZB.MipCount(); }
		VansVKImage* GetScreenSpaceShadowResult() const { return m_ScreenSpaceShadow.Result(); }
		VansVKImage* GetCascadeShadowMinMax() const { return m_ScreenSpaceShadow.CascadeMinMax(); }
		VkDescriptorBufferInfo GetScreenSpaceShadowParamsBinding() const { return m_ScreenSpaceShadow.ParamsBinding(); }
		void UploadScreenSpaceShadowSettingsAtIdle(const VansScreenSpacePunctualShadowSettings& settings)
		{ m_ScreenSpaceShadow.UploadSettingsAtIdle(settings); }
		VansVKImage* GetSSRHistory() const { return m_SSR.History(m_CurrentCameraFrameIndex); }
		std::array<VansVKSSR::NamedImage, VansVKSSR::TargetCount> GetSSRImages() const { return m_SSR.Images(); }
		VansVKSSGI& GetSSGI() { return m_SSGI; }
		const VansVKSSGI& GetSSGI() const { return m_SSGI; }
		const VansVKGIReceiverVisibility& GetGIReceiverVisibility() const { return m_GIReceiverVisibility; }
		const VansVKAmbientSkyCache& GetAmbientSkyCache() const { return m_AmbientSkyCache; }
		VansVKImage* GetBloomResult() const { return m_Bloom.Image(VansVKBloom::Target::Result); }
		std::array<VansVKBloom::NamedImage, VansVKBloom::TargetCount> GetBloomImages() const { return m_Bloom.Images(); }
		VkDescriptorBufferInfo GetPostProcessParamsBinding(std::uint32_t slot) const
		{
			const auto& buffer = m_PostProcessParams[slot];
			return {buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()};
		}
		VansVKImage* ResolveRuntimeRenderTexture(const std::string& key, std::uint64_t generation, bool previousFrame = false, bool* weightedKaris = nullptr)
		{ return m_RenderTextureCatalog.Resolve(key,generation,GetFrameResourceSlot(),GetCurrentGBufferTargetSlot(),previousFrame,weightedKaris); }
		std::uint64_t GetFrameRecordingSerial() const { return CurrentFrameContext().frameNumber; }
        void RetainOverlayTextureInput(VansVKImage& image)
        { CurrentFrameSlot().textureReaderLeases.push_back(image.RetainNativeResources()); }
		VansResolvedRenderTexture ResolveSampledRenderTexture(const std::string& key)
		{ return m_RenderTextureCatalog.ResolveSampled(key,GetFrameResourceSlot(),GetCurrentGBufferTargetSlot()); }
		bool ShouldDrawMainCameraProxy(VansRenderProxyHandle proxy)
		{
			return m_MainCameraVisibilityState.ShouldDraw(proxy);
		}
		bool IsCurrentRenderProxyEnabled(VansRenderProxyHandle proxy) const
		{
			const VansRenderProxyStaticData* state = m_RenderWorld.Resolve(proxy);
			return state != nullptr && state->enabled;
		}
		const VansRenderTransformFrameData* FindCurrentRenderTransform(
			VansRenderProxyHandle proxy) const;
		const VansRenderShadowCasterInput* FindCurrentShadowCaster(VansRenderProxyHandle proxy) const
		{
			return m_ShadowCasterStore.FindCaster(proxy);
		}
        const VansShadowCasterStore& GetShadowCasterStore() const { return m_ShadowCasterStore; }
		VansRenderMainCameraCullDataView ResolveCurrentMainCameraCullData(
			const VansRenderMainCameraCullInput& input) const
		{
			return m_CurrentRenderSceneSnapshot.ResolveMainCameraCullData(input, m_RenderWorld);
		}
		const VansRenderViewSnapshot& GetCurrentRenderViewSnapshot() const
		{
			return m_CurrentRenderView;
		}
		const VansRenderSceneFrameSnapshot& GetCurrentRenderSceneSnapshot() const
		{
			return m_CurrentRenderSceneSnapshot;
		}
		const VansRenderFrameTimingSnapshot& GetCurrentRenderTimingSnapshot() const
		{
			return m_CurrentRenderTiming;
		}
		VansMainCameraVisibilityDebugSnapshot CaptureMainCameraVisibilityDebugSnapshot(bool includeCulledNodes = true) const
		{
			return m_MainCameraVisibilityState.GetDebugSnapshot(includeCulledNodes);
		}
		const VansCameraDataGPU& GetCameraData() const { return m_CameraData; }
		VansTemporalCameraSnapshot CaptureTemporalCameraSnapshot() const;

		const VansRenderGraphDiagnosticsSnapshot& GetCurrentRenderGraphDiagnostics() const { return m_CurrentRenderGraphDiagnostics; }
		const std::string& GetCurrentRenderGraphDebugSummary() const;
		const VansFrameContext& GetCurrentFrameContext() const { return CurrentFrameContext(); }
		std::uint32_t GetCurrentGBufferTargetSlot() const { return CurrentFrameContext().gbufferTargetSlot; }
		VansFrameResourceSelection GetCurrentFrameResourceSelection() const
		{ return { GetFrameResourceSlot(), GetCurrentGBufferTargetSlot() }; }
		void RecordOverlaySampledImage(VkImage image, VkImageLayout layout,
			VkPipelineStageFlags stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT, bool write = false);
        // 与本帧实际提交槽一致；单帧配置使用槽 0。
        std::uint32_t GetFrameResourceSlot() const
        { return m_ActiveFrameContextSlot ? m_ActiveFrameContextSlot->slotIndex : 0u; }
		void RequestPunctualShadowDebugPreview()
		{
			m_PunctualShadowFrameState.RequestDebugPreview();
		}
        std::shared_ptr<const VansPunctualShadowDebugSnapshot> RequestPunctualShadowDebugSnapshot() const
		{
            return m_PunctualShadowFrameState.RequestDebugSnapshot();
		}
		void EnqueueDeferredDelete(std::function<void()> destroy);
		void RetireAfterCurrentFrame(std::function<void()> destroy) override;
		bool DrainDeferredDeletesAfterDeviceIdle();

		void InitializeGpuProfiler() override;

		void* GetNativeGraphicsDevice() override;

		void* GetNativeCommandBuffer() override;

		bool CreateVKFence(bool signaled, VkFence& fence);

		bool CreateVKSemaphore(VkSemaphore& semaphore);


		void DestroyVKFence(VkFence& fence);

		void DestroyVKSemaphore(VkSemaphore& semaphore);


		//获取physics device
		VkPhysicalDevice GetPhysicalDevice() { return m_VansVKPhysicalDevice; }

		//获取logic device
		VkDevice& GetLogicDevice() { return m_VansVKLogicDevice; }
		VansPipelineCacheService& GetPipelineCacheService() { return m_PipelineCacheService; }

		VkInstance GetInstance() { return m_VansVKInstance; }

		//获取device properties
		VkPhysicalDeviceProperties GetDeviceProperties() { return m_DeviceProperties; }
		const VkPhysicalDeviceFeatures& GetDeviceFeatures() const { return m_EnabledFeatures; }
        const VansShaderTargetCapabilities& GetShaderTarget() const { return m_ShaderTarget; }
        // 编辑器可在同一设备上切换项目。保留设备的着色器能力，场景只使用当前项目允许的子集。
        bool SupportsRayTracing() const { return m_StartupResources.rayTracing && m_ShaderTarget.rayTracing; }
        bool SupportsIndirectRayTracing() const { return SupportsRayTracing() && m_IndirectRayTracing; }
        bool SupportsRayQuery() const { return SupportsRayTracing() && m_ShaderTarget.screenProbeRayQuery; }
        VkPipelineStageFlags GIStages() const
        {
            return VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                (SupportsRayTracing() ? VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR : 0u);
        }

		VkPhysicalDeviceRayTracingPipelinePropertiesKHR GetRayTracingProperties() { return m_RayTracingProperties; }
		VkDeviceSize GetAccelerationStructureScratchAlignment() const
		{
			return m_AccelerationProps.minAccelerationStructureScratchOffsetAlignment > 0
				? m_AccelerationProps.minAccelerationStructureScratchOffsetAlignment
				: 1;
		}

		//获取graphics queue
		void BindResourceSubmission(VansFrameSubmitOrchestrator& graph)
        {
            graph.Bind(m_VansVKLogicDevice, m_VansVKGraphicsQueue, m_VansVKComputeQueue);
            if (m_FrameQueueTimelines.IsReady())
            {
                graph.SetQueueTimelines(&m_FrameQueueTimelines);
                graph.SetCrossFrameResourceLedger(&m_CrossFrameResourceLedger);
            }
        }
        VkQueue& GetGraphicsQueue() { return m_VansVKGraphicsQueue; };
        VansVKGraphicsCheckpoints& GraphicsCheckpoints() { return m_GraphicsCheckpoints; }
        void ReportGraphicsProgress(VkResult result, const char* operation);
        void MarkGraphics(VkCommandBuffer cmd, const char* boundary)
        {
            if (m_GraphicsCheckpoints.Enabled())
                m_GraphicsCheckpoints.Mark(cmd, {GetFrameRecordingSerial(), GetFrameResourceSlot()}, boundary);
        }

		//获取surface
		VansVKSurface& GetSurface() { return m_VansVKSurface; }

		VansVKCommandBuffer& GetCommandBuffer() { return *m_pActiveCommandBuffer; }

		VansVKCommandBuffer& GetImmediateGraphicsCommandBuffer()
        {
            return m_ReadbackRetirement.Borrow(m_ImmediateGraphicsCommandBuffer, m_DeviceLost);
        }
        std::vector<uint8_t> CompleteDiagnosticReadback(VansVKCommandBuffer& command,
            VansVKResourceLifetime::Lease source, VansVKBuffer& buffer, VkDeviceSize bytes);
		VansVKCommandBuffer& GetMaintenanceGraphicsCommandBuffer() { return m_MaintenanceGraphicsCommandBuffer; }


		GlobalStateData& GetGlobalRenderStateData() { return m_globalRenderStateData; }

		uint32_t GetGraphicsQueueFamilyIndex() { return m_GraphicsQueueFamilyIndex; }

		uint32_t GetComputeQueueFamilyIndex() { return m_ComputeQueueFamilyIndex; }


		const std::vector<uint32_t>& GetSharingQueueFamilyIndices() const { return m_SharingQueueFamilyIndices; }

        bool SceneRenderResourcesPrepared() const { return m_SceneRenderResourcesPrepared.load(std::memory_order_acquire); }
		void PrepareRenderingData();
		void PrepareResolutionDependentRenderingData(VansRenderPassManager& passes);
		void PublishGlobalTileLightDescriptors(VansScene& scene);

		// IES profile 纹理数组：在场景加载完成后调用，创建 GPU 资源并上传所有已解析的 IES profile
		void PrepareIESProfileData();

		
		void DrawShadowMap(VansRenderPassManager* renderPassManager, VkCommandBuffer& cmd);

		void DrawSkyMotionVectorPass(VansVKCommandBuffer& commandBuffer);

		void DrawPunctualShadowMap(uint32_t atlasIndex);

		void RecordPreparedSceneGBuffer(VansVKCommandBuffer& commandBuffer,GlobalStateData state,const VansDrawSubmissionList& submission);
		bool RecordSceneGBufferParallel(VansRenderPassManager* renderPassManager,VansVKCommandBuffer& commandBuffer,int framebufferIndex,const VansDrawSubmissionList& submission);
		bool RecordDecalPassParallel(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer, int framebufferIndex);

		// 拆分后的渲染 pass：
		//   DrawSceneTransparentPost — ForwardOpaquePreAtmosphere + Transparent + Particles + PostProcess（读 SceneColor，写 PostProcess 输出）
		// 大气合成随后写 SceneColor，透明、水面和头发只消费合成后的颜色。
		void DrawSceneTransparentPost(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer);
        void PrepareCloudPrefixQueryInputs(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer);
        void RequestHairDebugPreview() { m_Hair.RequestDebugPreview(); }
		VansTransmissionGlassBinding GetTransmissionGlassBinding(std::uint32_t slot) const
		{ return m_TransmissionGlass.Binding(slot); }

		VkDeviceAddress GetAccelerationAddress(VkAccelerationStructureDeviceAddressInfoKHR* addressInfo);


		void GetAccelerationStructureBuildSizes(VkAccelerationStructureBuildGeometryInfoKHR* buildInfo, uint32_t* maxPrimitiveCounts, VkAccelerationStructureBuildSizesInfoKHR* buildSizeInfo);

		void CreateAccelerationStructure(VkAccelerationStructureCreateInfoKHR* createInfo, VkAccelerationStructureKHR* as);
		void DestroyAccelerationStructure(VkAccelerationStructureKHR as);

		static PFN_vkGetDeviceProcAddr GetDeviceProcAddr();
		static double GetTimestampPeriodMs(VkPhysicalDevice physicalDevice);
		static uint32_t GetQueueFamilyTimestampValidBits(
			VkPhysicalDevice physicalDevice,
			uint32_t queueFamilyIndex);
		static bool CreateQueryPool(VkDevice device, const VkQueryPoolCreateInfo& createInfo, VkQueryPool& pool);
		static void DestroyQueryPool(VkDevice device, VkQueryPool& pool);
		static void ResetQueryPool(VkDevice device, VkQueryPool pool, uint32_t firstQuery, uint32_t queryCount);
		static void CmdWriteTimestamp(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage, VkQueryPool pool, uint32_t query);
		static void CmdBeginDebugLabel(VkCommandBuffer commandBuffer, const VkDebugUtilsLabelEXT& labelInfo);
		static void CmdEndDebugLabel(VkCommandBuffer commandBuffer);
		static VkResult GetQueryPoolResults(VkDevice device, VkQueryPool pool, uint32_t firstQuery, uint32_t queryCount, size_t dataSize, void* data, VkDeviceSize stride, VkQueryResultFlags flags);

	public:
		VansRayTracing& GetRayTracingContext() { return rayTracingContext; }
        VansGIFrameWork GetGIFrameWork() const { return m_GIFrameWorkPublication->Read(); }
        VansGIMemorySnapshot GetGIMemorySnapshot() const { return m_GIMemoryPublication->Read(); }
        std::shared_ptr<VansGIMemoryPublication> GetGIMemoryPublication() const { return m_GIMemoryPublication; }
		uint32_t GetAmbientSkyCacheDebugMode() const { return m_AmbientSkyCacheDebugMode; }
		void SetAmbientSkyCacheDebugMode(uint32_t mode) { m_AmbientSkyCacheDebugMode = std::min(mode, 3u); }

		/// 场景卸载时调用：重置所有渲染 Feature 的 descriptor set 一次性写入标记，
		/// 使下次场景加载后重新绑定运行时纹理，避免引用已销毁的 VkImageView。
		void ResetFeatureDescriptorSets()
		{
			++m_FeatureDescriptorGeneration;
            m_AcceptedGICaptureIdentity = {};
            rayTracingContext.InvalidateRecordedGIQueueInput();
            m_GIReceiverBiasFrameRecorded = false;
            m_GIReceiverBiasMeasured = false;
            m_GIReceiverBiasRecordingSerial = 0;
		}

		void UpdateGIData(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd);
        void UpdateGIReceiverBias(VansVKCommandBuffer& command, bool measure = true);
		void UpdateAmbientSkyCache(VansVKCommandBuffer& computeCmd);

		void UpdatePunctualShadowDebugPreview(VansRenderPassManager& passes, VansVKCommandBuffer& commands);

		void UpdateLocalMedia(VansVKCommandBuffer& commandBuffer);
		void RecordSceneMediaBackground(VansRenderPassManager* passes, VansVKCommandBuffer& commandBuffer);
		void UpdateVolumetricCloud(VansVKCommandBuffer& commandBuffer);

		// TileLight Build pass: culls lights per tile each frame

		void ProcessPendingGISettings();
		// 调用方保证位于渲染安全点；结构修改须先等待在途 GPU 工作完成。
		bool ApplyGISettingsAtSafePoint(const VansGISettings& settings,
            const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials, bool forceRebuild = false);
        bool PrepareGIResourceCandidate(const VansGISettings& settings,const VansRayTracingGeometry& geometry,
            const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials);

	private:

        VansVKSceneColorSnapshots m_SceneColorSnapshots;


		uint64_t m_FeatureDescriptorGeneration = 1;
		std::array<uint64_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_GIDataDescSetGeneration{};
		std::array<uint32_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_GIDataGBufferTargetSlot{};
		std::array<VkBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_GIDataReceiverWriteBuffer{};
        std::array<uint64_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_GIReceiverDescSetGeneration{};
        std::array<uint32_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_GIReceiverGBufferTargetSlot{};
        std::array<VkBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_GIReceiverWriteBuffer{};

		VansGraphicsShader* m_SkyMotionVectorShader = nullptr;
		VansVKHair m_Hair;
		VansVKTransmissionGlass m_TransmissionGlass;

		void ConfigureHairLightingAtIdle(VansRenderPassManager& passes);
		void ConfigureTransmissionGlassAtIdle(VansRenderPassManager& passes);
		bool BindFrameOpaqueDepthReaders(VansRenderPassManager* renderPassManager,
			std::uint32_t frameSlot, std::uint32_t gbufferTargetSlot);
		bool PrepareTransparencyFrameResources(VansRenderPassManager* renderPassManager, std::string& error);
        bool ConfigureBoundedTransparencyResources(VansRenderPassManager* passes,VansTransparencyCaptureWorkload&& workload,std::string& error);
        void BindTransparencyWorkspace();
        void BindTransparencyResolveInputs(VansRenderPassManager* passes);
        void MeasureTransparencyFrame(VansRenderPassManager* passes,VansVKCommandBuffer& command);
        void RecordTransparencyWindow(VansRenderPassManager* passes, VansVKCommandBuffer& command, bool raw);
        void PrepareSceneMediaBackgroundResources(VansRenderPassManager* renderPassManager);
		bool ValidateTransparencyConfig(const VansTransparencyConfig& config, std::string& error) const;
		bool QueryTransparencySceneInput(std::uint32_t width, std::uint32_t height,
            VansTransparencyCaptureWorkload& workload, std::string& error);
        bool ValidateTransparencySceneBudget(const VansTransparencyConfig& config,
            std::uint32_t width, std::uint32_t height, std::uint32_t slots,
            std::string& error);
        bool UsesTemporalSurfaceOutputs() const;
        void AppendOpaqueTemporalResources(VansFrameSubmitNode& node,bool gbuffer,bool resolve);

        void RecordPostDepthTransparency(VansRenderPassManager* passes, VansVKCommandBuffer& command);
        void RecordHairMediaPrefix(VansRenderPassManager* passes, VansVKCommandBuffer& command,
            const VansTransparencyCaptureWindow& window, const VansTransparencyResolveParamsGPU& region, bool packed);
		void RecordTransparencyRawCapture(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& command);
		void RecordTransparencyScene(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& command);
        void RecordTransparencyRainSource(VansRenderPassManager* renderPassManager,VansVKCommandBuffer& command);
        void RecordTransparencyRainPrefix(VansRenderPassManager* renderPassManager,VansVKCommandBuffer& command,
            const VansTransparencyCaptureWindow& region);
		void DestroyTransparencyResources();
        void ReleaseTransparencyCaptureResources();
		void AppendTransparencyFrameResources(VansFrameSubmitNode& node);
		void CompleteFrameSubmission(bool submitted);

		bool IsFeatureDescriptorCurrent(uint64_t generation) const
		{
			return generation == m_FeatureDescriptorGeneration;
		}

		void MarkFeatureDescriptorCurrent(uint64_t& generation)
		{
			generation = m_FeatureDescriptorGeneration;
		}

		void UpdateSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd);
		void UpdateSSGIProbeCache(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd);
        void FilterClipmapSSGIDirections(VansVKCommandBuffer& computeCmd);
        void UpdateGIReceiverVisibility(VansVKCommandBuffer& command, const glm::vec2& jitterDelta);


		void TemporalFilterSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd);

		void AtrousFilterSSGI(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& computeCmd);


	private:

		void UpdateGIDataDescriptorSets(VansRenderPassManager* renderPassManager);
        void UpdateGIReceiverDescriptorSet();
		void UploadSSGIParams(const VansGISettings& settings);

		// 后处理 Compute Pass descriptor set 写入（一次性）

	private:

		void UpdateGITrace(VansVKCommandBuffer& computeCmd);
		void UpdateGIProbe(VansVKCommandBuffer& computeCmd);

	public:

		// ── GPU 资源准备方法（场景加载时由 VansScene 调用） ───────────


		void PrepareInstanceTransformData();

		void PrepareRayTracingData();
        void RebuildRayTracingGeometry(const VansRayTracingGeometryEdits& edits={});
        bool ApplyRayTracingMaterialOverridesAtIdle(const VansRayTracingMaterialOverrides& overrides);

	private:

		//记录全局的渲染参数，需要和相机绑定
		GlobalStateData m_globalRenderStateData;


		void PrepareSSGIRenderData();




		// 后处理 Compute Pass RT 与 Shader 准备
		void PreparePostProcessRenderData();
		void ReleasePostProcessRenderDataAtIdle();
		void PrepareAmbientSkyCacheRenderData();

	private:
		static constexpr uint32_t kMaxFrameContextsInFlight = VansCommandRecordingConfig::MaximumFramesInFlight;

		struct VansAsyncFrameCommands
		{
			VansVKCommandBuffer shadowMaps;
			VansVKCommandBuffer gbuffer;
			VansVKCommandBuffer gbufferMaterial;
			VansVKCommandBuffer graphicsSSR;
			VansVKCommandBuffer graphicsScreen;
			VansVKCommandBuffer vegetation;
			VansVKCommandBuffer earlyAux;
			VansVKCommandBuffer asyncAtmosphere;
			VansVKCommandBuffer giTrace;
			VansVKCommandBuffer giProbeUpdate;
			VansVKCommandBuffer giData;
			enum class Requirement { Always, RayTracing, Vegetation, SSGI, SSR };
			struct VansCommandEntry
			{
				VansVKCommandBuffer& buffer;
				VansQueueRole queue;
				const char* createName;
				const char* resetName;
				Requirement requirement = Requirement::Always;
			};
			std::array<VansCommandEntry, 11> Entries()
			{
				return {{
					{ shadowMaps, VansQueueRole::Graphics, "ShadowMaps", "shadow maps" },
					{ gbuffer, VansQueueRole::Graphics, "GBuffer", "GBuffer" },
					{ gbufferMaterial, VansQueueRole::Graphics, "GBufferMaterial", "GBuffer-material" },
					{ graphicsSSR, VansQueueRole::Graphics, "GraphicsSSR", "graphics SSR", Requirement::SSR },
					{ graphicsScreen, VansQueueRole::Graphics, "GraphicsScreen", "graphics-screen" },
					{ vegetation, VansQueueRole::Compute, "Vegetation", "vegetation", Requirement::Vegetation },
					{ earlyAux, VansQueueRole::Compute, "EarlyAux", "early auxiliary" },
					{ asyncAtmosphere, VansQueueRole::Compute, "AsyncAtmosphere", "async atmosphere" },
					{ giTrace, VansQueueRole::Compute, "GITrace", "GI geometry trace", Requirement::RayTracing },
					{ giProbeUpdate, VansQueueRole::Compute, "GIProbeUpdate", "GI probe update", Requirement::RayTracing },
					{ giData, VansQueueRole::Compute, "GIData", "GI-data", Requirement::SSGI }
				}};
			}
		};

		struct VansFrameContextRingSlot
		{
			uint32_t slotIndex = 0;
			VansFrameContext frameContext;
			VansVKBuffer cameraDataBuffer;
			VansVKBuffer lightDataBuffer;
			VansVKBuffer lightCookieDataBuffer;
			VansVKCommandBuffer graphicsCommandBuffer;
			VansVKCommandBuffer projectPreludeCommandBuffer;
			VansFrameSubmitOrchestrator projectPreludeSubmit;
			VansQueueTimelinePoint projectPreludeCompletion;
			VansAsyncFrameCommands asyncCommands;
			std::unique_ptr<VansVKSecondaryCommandContext> gbufferSecondaryCommands;
			std::unique_ptr<VansVKSecondaryCommandContext> decalSecondaryCommands;
			bool gbufferSecondaryNeedsReset = false;
			bool decalSecondaryNeedsReset = false;
			VkSemaphore imageAcquiredSemaphore = VK_NULL_HANDLE;
			bool gpuWorkPending = false;
			std::uint64_t profilerFrameIndex = UINT64_MAX;
            VansGIConsumerFrameWork giConsumerWork;
			bool submittedWithAsyncCompute = false;
			VansFrameSubmitOrchestrator submitGraph;
			VansDeferredDeleteQueue deferredDeletes;
			std::vector<VansVKResourceLifetime::Lease> textureReaderLeases;
		};

		bool IsFrameContextRingActive() const;
		bool EnsureFrameContextRingResources();
		bool RecreateSwapchainPresentSemaphores();
		bool RetireSubmittedFrame();
		void SubmitSkyLightingRebuild();
		bool PublishReadySkyLighting();
		VansFrameSubmitOrchestrator& CurrentFrameSubmitGraph();
        enum class RecordedFrameSubmitPhase { Geometry, Shadows, Final };
        bool SubmitRecordedFrameCommands(VansFrameSubmitOrchestrator& graph, RecordedFrameSubmitPhase phase);
		VansFrameContextRingSlot& CurrentFrameSlot();
		const VansFrameContextRingSlot& CurrentFrameSlot() const;
		VansFrameContext& CurrentFrameContext();
		const VansFrameContext& CurrentFrameContext() const;
		VansAsyncFrameCommands& CurrentAsyncFrameCommands();
		bool CreateAsyncFrameCommands(VansAsyncFrameCommands& commands);
		void DestroyAsyncFrameCommands(VansAsyncFrameCommands& commands);
		bool ResetSubmittedAsyncFrameCommands(VansAsyncFrameCommands& commands);

		// 读取现有领域 owner，向当前提交节点追加资源访问；不持有资源或帧状态。
		void AppendSSGIFrameResources(VansFrameSubmitNode& node, VkPipelineStageFlags stages);
		void AppendVideoResources(VansFrameSubmitNode& node,
			VkPipelineStageFlags stages, bool uploads, bool rectLights = true);

		void AppendTileLightBuffers(VansFrameSubmitNode& node,
			VkPipelineStageFlags stages, VkAccessFlags access, bool write);
		void AppendGIReceiverBuffers(VansFrameSubmitNode& node,
			VkPipelineStageFlags stages, VkAccessFlags access, bool includeBias = true);
        void AppendGIReceiverBiasBuffer(VansFrameSubmitNode& node,
            VkPipelineStageFlags stages, VkAccessFlags access, bool write);
		static void AppendPhysicalImage(VansFrameSubmitNode& node,
			const char* name, VkImage image, VkPipelineStageFlags stages,
			VkAccessFlags access, bool write);
		void AppendSSRResources(
			VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access);
		void AppendNearMediaWrites(
			VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access);
		void AppendNearMediaReads(
			VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access);
		void AppendCloudViewResources(
			VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access);
		void AppendWaterResources(VansFrameSubmitNode& node);
		void AppendOverlaySampledImages(VansFrameSubmitNode& node);
		void AppendPostProcessWrites(VansFrameSubmitNode& node, bool scene, bool display);
		void AppendFSRMaskWrites(VansFrameSubmitNode& node);

		void DestroyFrameContextRingResources();
		bool BeginFrameContextRingFrame();
		bool SubmitProjectRenderPrelude();
		bool WaitForFrameContextRingSlot(VansFrameContextRingSlot& slot);
        void RetireGIConsumerWork(VansFrameContextRingSlot& slot);
		void RecordSubmittedFrameDepth();
		void BindFrameSyncResources(VansFrameContextRingSlot& slot);
		VansVKCommandBuffer& CurrentGraphicsCommandBuffer();
		const VansVKCommandBuffer& CurrentGraphicsCommandBuffer() const;
		VansDeferredDeleteQueue& CurrentDeferredDeleteQueue();

		//用于渲染GPU上进行同步
		uint64_t m_RenderFrameNumber = 0;

		uint32_t m_SwapChainImageIndex;
		enum class SwapchainAcquireState { None, AwaitingGpuWait, GpuWaitSubmitted, RebuildRequired };
		SwapchainAcquireState m_SwapchainAcquireState = SwapchainAcquireState::None;
		uint32_t m_AcquiredFrameContextSlotIndex = 0;

		bool m_AsyncComputeRequested = false;
		VansAtmosphereQualityConfig m_AtmosphereQualityConfig;
		VansNearMediaQualityConfig m_NearMediaQualityConfig;
		VansCloudShadowQualityConfig m_CloudShadowQualityConfig;
		VansRenderStartupResources m_StartupResources;
		VansTransparencyConfig m_TransparencyConfig;
        VansPathTracingConfig m_PathTracingConfig;
        std::atomic<bool> m_PathTracingRequested{false};
        void StorePathTracingConfig(const VansPathTracingConfig& config)
        {
            m_PathTracingConfig = config;
            m_PathTracingRequested.store(config.mode != VansRenderMode::Raster, std::memory_order_release);
        }
        std::unique_ptr<VansPathTracer> m_PathTracer;
        std::atomic<const char*> m_SharcUnavailable{nullptr};
        std::atomic<const char*> m_NrcUnavailable{nullptr};
        std::atomic<VansRenderMode> m_EffectiveRenderMode{VansRenderMode::Raster};
        std::atomic<std::uint64_t> m_PathTracingSampleCounts{0};
        bool ApplyPathTracingConfigAtIdle(const VansPathTracingConfig& config, std::string& error,
            const VansRenderSceneFrameSnapshot* prepared = nullptr);
		VansTransparencyCaptureResources m_TransparencyCapture;
        struct TransparencyResolveResources
        {
            void Ensure(bool capture);
            void Destroy();

            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> sets;
            VkDescriptorSetLayout backgroundLayout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> backgroundSets;
            std::array<VkImage, 6> backgroundImages{};
            bool backgroundRecorded = false;
            VansComputeShader* sceneMediaBackground = nullptr;
            VansComputeShader* surface = nullptr;
            VansComputeShader* cloudSurfacePrefix = nullptr;
            VansComputeShader* cloudHairLightingPrefix = nullptr;
            VansComputeShader* cloudHairPackedLightingPrefix = nullptr;
            VansComputeShader* rainSourceInit = nullptr;
            VansComputeShader* rainBackground = nullptr;
            VansComputeShader* rainBackgroundClear = nullptr;
            VansComputeShader* rainInverseClear = nullptr;
            VansComputeShader* rainPrefix = nullptr;
            VansGraphicsShader* composite = nullptr;
        };
        TransparencyResolveResources m_TransparencyResolve;
        VansVKTemporalSurface m_TemporalSurface;
        VansVKOpaqueTemporalHints m_OpaqueTemporalHints;
        VansVKFSRCompositionMasks m_FSRCompositionMasks;

		std::array<VkDescriptorSet, VansCommandRecordingConfig::MaximumFramesInFlight> m_TransparencyBoundGlobalSets{};
		std::array<VkBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_TransparencyBoundMetadata{};
        std::array<VkBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_TransparencyBoundMeasurement{};
		std::optional<VansTransparencyCaptureWindow> m_TransparencyCaptureRegion;
		std::vector<VansTransparencyCaptureWindow> m_TransparencyRainBackgroundWindows;
		VansTransparencyCaptureWorkload m_TransparencyCaptureWorkload;
        std::shared_ptr<const VansTransparencyFrozenFrame> m_TransparencyFrozenFrame;
		VkBuffer m_TransparencyParticleUpload = VK_NULL_HANDLE;
        VkImage m_TransparencyHairInput = VK_NULL_HANDLE;
        bool m_TransparencyCloudInputsReady = false;
		bool m_TransparencyFrameActive = false;
        bool m_TransparencyFrameRecorded = false;
        bool m_TransparencyRawCaptureRecorded = false;
        bool m_TransparencyRainRecorded = false;
		bool m_AsyncComputeEnabled = false;
		VansQueueCapabilities m_QueueCapabilities;
		bool m_EnableParallelCommandRecording = true;
		bool m_FrameContextRingResourcesReady = false;
        VansVKGraphicsCheckpoints m_GraphicsCheckpoints;
		bool m_DeviceLost = false;
		PFN_vkGetDeviceFaultInfoEXT m_ReadDeviceFault = nullptr;
        std::string m_DeviceFaultDumpPath;
        void ReportDeviceFault(const char* operation, const VansFrameContextRingSlot* failed = nullptr);
		VansDeviceIdleState m_DeviceIdle;
		uint32_t m_ConfiguredFramesInFlight = 1;
		uint32_t m_CurrentFrameContextSlotIndex = 0;
		VansFrameContextRingSlot* m_ActiveFrameContextSlot = nullptr;
		std::array<VansFrameContextRingSlot, kMaxFrameContextsInFlight> m_FrameContextRingSlots;
		struct OverlaySampledImage
		{
			VkImage image = VK_NULL_HANDLE;
			VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
			VkPipelineStageFlags stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT;
			bool write = false;
		};
		std::vector<OverlaySampledImage> m_OverlaySampledImages;
		VansQueueTimelines m_FrameQueueTimelines;
		std::optional<std::uint64_t> m_SkyRebuildRequestEpoch;
		VansQueueTimelinePoint m_SkyLightingPublication;
		std::atomic<std::uint64_t> m_SkyRebuildStateEpoch{0};
		std::atomic<Vans::VansSkyLightingRebuildState> m_SkyRebuildState{Vans::VansSkyLightingRebuildState::Ready};
		std::unique_ptr<VansReflectionProbePageUpload> m_ReflectionProbeUpload;
		friend class VansVKTextureStreaming;
		friend struct VansTextureReaderRetirementGpuContract;
		VansVKTextureStreaming* GetOrCreateTextureStreaming();
		std::shared_ptr<Vans::VansAsyncIO> m_TextureStreamingIO;
		std::unique_ptr<VansVKTextureStreaming> m_TextureStreaming;
		bool CanPublishStreamedTexture() const;
		void ExchangeStreamedTexture(VansTexture& texture, VansVKImage& candidate);
		VansCrossFrameResourceLedger m_CrossFrameResourceLedger;
		std::atomic<uint32_t> m_ObservedSubmittedFramePeak{ 0 };
		std::vector<VkFence> m_SwapchainImageInFlightFences;
		std::vector<VkSemaphore> m_SwapchainImageRenderFinishedSemaphores;
		uint32_t m_ParallelRecordThreadCount = 4;
		uint32_t m_MinDrawsPerSecondary = 32;

		VkPhysicalDeviceProperties m_DeviceProperties;
        bool m_SharcSupported = false;
        const char* m_PathShaderUnavailable = "PT shader capabilities have not been queried";
		bool m_CalibratedTimestampsEnabled = false;
		bool m_MemoryBudgetEnabled = false;
		
        VkPhysicalDeviceFeatures m_EnabledFeatures{};
        VansShaderTargetCapabilities m_ShaderTarget{};
        bool m_IndirectRayTracing = false;
        bool m_HostQueryReset = false;
        bool m_TimelineSemaphore = false;
        VkPhysicalDeviceAccelerationStructurePropertiesKHR m_AccelerationProps{};
        VkPhysicalDeviceRayTracingPipelinePropertiesKHR m_RayTracingProperties{};
		VansVKSurface m_VansVKSurface;

		VkInstance m_VansVKInstance = VK_NULL_HANDLE;

#ifdef _DEBUG
		VkDebugUtilsMessengerEXT m_DebugMessenger = VK_NULL_HANDLE;
#endif

		VkPhysicalDevice m_VansVKPhysicalDevice = VK_NULL_HANDLE;

		VkDevice m_VansVKLogicDevice = VK_NULL_HANDLE;
		VansPipelineCacheService m_PipelineCacheService;

		//queues
		VkQueue m_VansVKGraphicsQueue = VK_NULL_HANDLE;
		VkQueue m_VansVKComputeQueue;

		// Internal synchronous setup/upload work; frame rendering uses the active slot.
		VansVKCommandBuffer m_MaintenanceGraphicsCommandBuffer;

		// Points to the command buffer scene draw calls should record into.
		// Maintenance work outside a frame uses its own command buffer. Rendering
		// binds the active slot and may switch to a pass-specific async buffer.
		VansVKCommandBuffer* m_pActiveCommandBuffer = &m_MaintenanceGraphicsCommandBuffer;
		VansRenderFramePlan m_CurrentFramePlan;
		VansCompiledRenderGraph m_CurrentCompiledRenderGraph;
		VansRenderGraphBarrierPlan m_CurrentBarrierPlan;
		VansVulkanRenderGraphSyncPlan m_CurrentVulkanSyncPlan;
		VansRenderFeatureAuditResult m_CurrentFeatureAudit;
		VansRenderGraphDiagnosticsSnapshot m_CurrentRenderGraphDiagnostics;
		uint64_t m_CurrentRenderGraphTopologyHash = 0;
		uint64_t m_CurrentRenderGraphTopologyRevision = 0;
		bool m_HasCompiledRenderGraphTopology = false;
		mutable std::string m_CurrentRenderGraphDebugSummary;
		mutable uint64_t m_CurrentRenderGraphDebugSummaryRevision = 0;
        std::shared_ptr<VansGIMemoryPublication> m_GIMemoryPublication = std::make_shared<VansGIMemoryPublication>();
        std::shared_ptr<VansGIFrameWorkPublication> m_GIFrameWorkPublication = std::make_shared<VansGIFrameWorkPublication>();
        VansGIConsumerFrameWork m_RecordedGIConsumerWork;
        VansRayTracing rayTracingContext{m_GIMemoryPublication, m_GIFrameWorkPublication};
		uint32_t m_AmbientSkyCacheDebugMode = 0u;
		
		VansVKCommandBuffer m_ImmediateGraphicsCommandBuffer;
        VansVKReadbackRetirement m_ReadbackRetirement;

		INativeWindowProvider* m_NativeWindowProvider = nullptr;
		bool m_VulkanInitialized = false;
		
	private:
		std::vector<uint32_t> m_SharingQueueFamilyIndices;

		//recored all supported queue before device create
		uint32_t m_GraphicsQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		uint32_t m_ComputeQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		uint32_t m_PresentQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;

	private :

		bool PrepareVulkanSurface(bool allowStreamline);

#ifdef _DEBUG
		static VkDebugUtilsMessengerCreateInfoEXT MakeDebugMessengerCreateInfo();
		bool SetupDebugMessenger();
		void DestroyDebugMessenger();
#endif

	private:
		void RequestDeviceQueue(uint32_t queue_family_index, uint32_t queue_index, VkQueue& queue);

		bool CreateVulkanInstance(std::vector<char const*>& desired_extensions);

		bool CreateVulkanLogicDevice(bool& extensionRejected);

		bool InitVulkanLogicDevice();

		bool DestroyVulkanLogicDevice();

		bool DestroyVulkanInstance();

		bool VulkanSetUp();

		bool VulkanDestroy();

		void BuildCurrentRenderFramePlan(VansRenderPassManager* renderPassManager);
		bool InitializeParallelCommandRecording();
		void DestroyParallelCommandRecording();
		bool ResetSecondaryCommandBuffersIfNeeded(VansFrameContextRingSlot& slot);
		void ResetAsyncFrameCommandBuffersAfterFailure();
		void RefreshAsyncComputeState();
		void NotifyPunctualShadowJobsSubmitted();
	public:
		VansVKDevice(VkExtent2D resolution, INativeWindowProvider* nativeWindowProvider = nullptr,
			VansPresentationMode presentationMode = VansPresentationMode::Window,
			bool requirePresentCompletion = false, VkPresentModeKHR presentMode = VK_PRESENT_MODE_MAILBOX_KHR,
			const VansRenderStartupResources& resources = {});
		~VansVKDevice() override;

		bool IsInitialized() const { return m_VulkanInitialized; }

		// vkQueueWaitIdle wait for all command buffer in this queue

		bool WaitForDevice();

		// 渲染分辨率访问器（供 VansWaterSystem 等子系统查询）
		uint32_t GetRenderWidth()  const { return m_RenderWidth; }
		uint32_t GetRenderHeight() const { return m_RenderHeight; }

	};
}
