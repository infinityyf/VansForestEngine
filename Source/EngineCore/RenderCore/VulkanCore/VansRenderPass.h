#pragma once

#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include <array>
#include <memory>
#include <vector>

#include "VansVKImage.h"
#include "VansVKBuffer.h"
#include "VansPipeline.h"
#include "../VansRenderRuntimeConfig.h"
#include "../ShadowCore/VansPunctualShadowTypes.h"
#include "../ShadowCore/VansWorldShadowCache.h"
#include "../VansRenderBootstrapSettings.h"

namespace VansGraphics
{
	//render pass由subpass构成，subpass使用renderpass的部分attachemtn
	struct SubpassParameters 
	{
		VkPipelineBindPoint PipelineType;
		std::vector<VkAttachmentReference> InputAttachments;
		std::vector<VkAttachmentReference> ColorAttachments;
		std::vector<VkAttachmentReference> ResolveAttachments;
		VkAttachmentReference const* DepthStencilAttachment;
		std::vector<uint32_t> PreserveAttachments;
	};

	class VansFrameBuffer
	{
		friend class VansRenderPassManager;
	public:
		void CreateFrameBuffer(VkDevice& logic_device, VkRenderPass& render_pass, const std::vector<VkImageView>& image_views, VkExtent3D framebuffer_size);

		void DestroyFrameBuffer(VkDevice& logic_device);

		VkFramebuffer GetFrameBuffer() const { return m_FrameBuffer; }

	private:
		VkFramebuffer m_FrameBuffer = VK_NULL_HANDLE;
	};

	class VansVKRenderPass
	{
		friend class VansRenderPassManager;
	public:

		void CreateRenderPass(VkDevice& logic_device, std::vector<VkAttachmentDescription>& attachments, std::vector<SubpassParameters>& subpass_params, std::vector<VkSubpassDependency>& subpass_dependency, const VkExtent2D& resolution);

		void DestroyRenderPass(VkDevice& logic_device);

		VkRenderPass GetRenderPass() { return m_RenderPass; }

	private:

		VkViewport m_RenderPassViewport;

		VkRect2D m_RenderPassScissor;

	private:

		std::vector<VansFrameBuffer> m_FrameBuffers;

		std::vector<VkClearValue> m_ClearValues;

	private:
		//attachments
		//render pass 使用的resources 叫做attacments
		std::vector<VkAttachmentDescription> m_AttachmentDescs;

		std::vector<VkSubpassDescription> m_SubpassDescs;

		//类似memory barrier
		//但是由于access,layout已经在subpass desc中设置，只需要这里设置依赖
		std::vector<VkSubpassDependency> m_SubpassDependencies;

		//这里只是记录一些格式上的信息，并不不包含运行时的数据，而framebuffer则是记录运行市的resources
	private:

		VkRenderPass m_RenderPass = VK_NULL_HANDLE;
	};

	class VansVKCommandBuffer;
	class VansVKSurface;
	struct VansRenderPassRuntimeInfo
	{
		VkRenderPass renderPass = VK_NULL_HANDLE;
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		VkViewport viewport = {};
		VkRect2D scissor = {};
		uint32_t subpass = 0;
	};

	class VansRenderPassManager
	{
		friend class VansVKDevice;
	private:
		VansVKImage m_ColorImage;
		// Deferred 与前向不透明只写原始辐亮度；大气合成后才写 m_ColorImage。
		std::array<VansVKImage, VansCommandRecordingConfig::MaximumFramesInFlight> m_RawOpaqueSceneColorImages;
		VkExtent2D m_RawOpaqueSceneColorExtent{};
		std::uint32_t m_RawOpaqueSceneColorTargetCount = 0;

		// Previous frame's diffuse exitant radiance.  This deliberately excludes
		// specular, fog and all later composition so SSGI never feeds the final
		// scene color back into the indirect-light estimate.
		VansVKImage m_DiffuseExitantRadianceHistoryImage;

		// Raw surface radiance used by the existing reflection and temporal inputs.
        // Camera-space query backgrounds are a distinct immutable snapshot.
		std::array<VansVKImage, VansCommandRecordingConfig::MaximumFramesInFlight> m_RawSurfaceRadianceImages;
        std::array<VansVKImage, VansCommandRecordingConfig::MaximumFramesInFlight> m_ViewBackgroundImages;
		VkExtent2D m_SceneColorSnapshotExtent{};
		std::uint32_t m_SceneColorSnapshotMipCount = 0;
		std::uint32_t m_SceneColorSnapshotTargetCount = 0;
		// 水体预计算专用的早期场景色快照。它在水面 GBuffer 之后、透明与水面合成之前生成，
		// 与透明材质使用的最终 OpaqueSceneColor 生命周期严格分离。
		VansVKImage m_WaterBackgroundPyramidImage;

        struct TemporalSurfaceTargets
        {
            VansVKImage depth, motion, coverage, reactive;
        };
        std::array<std::unique_ptr<TemporalSurfaceTargets>,VansCommandRecordingConfig::MaximumFramesInFlight> m_TemporalSurfaceTargets;
        VkExtent2D m_TemporalSurfaceExtent{};
        std::uint32_t m_TemporalSurfaceTargetCount=0;
		struct GBufferFrameTargets
		{
			VansVKImage depth;
			VansVKImage normal;
			VansVKImage gbuffer0; // albedo + roughness
			VansVKImage gbuffer1; // metallic + AO + material ID
			VansVKImage gbuffer2; // world position + linear depth
            VansVKImage opaqueTemporalHints,opaqueTemporalReactive;
			VansVKImage motionVector;
            VansVKImage treeLocalVisibility;
            VansVKImage terrainShadowHeightOffset;
		};
		std::array<GBufferFrameTargets, VansCommandRecordingConfig::MaximumFramesInFlight> m_GBufferFrameTargets;
		VkExtent2D m_GBufferExtent{};
		std::uint32_t m_GBufferFrameTargetCount = 0;
		std::uint64_t m_GBufferFrameTargetGeneration = 0;
		bool CreateGBufferFrameTarget(std::uint32_t slot);
		void DestroyGBufferFrameTarget(std::uint32_t slot);
		void RecordGBufferFrameTargetInitialLayouts(VansVKCommandBuffer& commandBuffer, std::uint32_t slot);

		// Display-resolution result after post-processing the unified HDR upscaler output.
		VansVKImage m_FinalDisplayColorImage;
		VansVKImage m_SceneUIStencilImage;
		VansVKImage* m_DisplayPostProcessInput = nullptr;

		VansVKImage m_ShadowMapImage;

		VansVKImage m_ShadowMapDepthImage;

		// Cascade shadow map (four configuration-sized D32 array layers). The same
		// image is used for the depth test, raw blocker search and comparison PCF.
		VansVKImage m_CascadeShadowMapDepthImage;
		VkImageView m_CascadeDepthLayerViews[LIGHT_CASCADE_COUNT] = {}; // per-layer framebuffer/sample views
		VkImageView m_CascadeShadowArrayView = VK_NULL_HANDLE;
		VkSampler   m_CascadeShadowSampler = VK_NULL_HANDLE;        // raw nearest depth
		VkSampler   m_CascadeShadowCompareSampler = VK_NULL_HANDLE; // linear comparison PCF

		// 两个完全独立的深度 Atlas。逻辑分配器按 page 成本均衡光源，GPU
		// 则可以在两条 graphics-capable queue 上并行写入不同图像。
		std::array<VansVKImage, VANS_PUNCTUAL_SHADOW_ATLAS_COUNT> m_PunctualShadowMapImages;


		struct DecalFrameTargets
		{
			VansVKImage color;
			VansVKImage normal;
			VansVKImage roughness;
		};
		std::array<DecalFrameTargets, VansCommandRecordingConfig::MaximumFramesInFlight> m_DecalFrameTargets;
		VkExtent2D m_DecalExtent{};
        VansVKImage m_EmptyDecalImage;

		struct HairFrameTargets
		{
			VansVKImage opticalDepth;
			VansVKImage layerDepth;
			VansVKImage color;
			VansVKBuffer layerDepthBuffer;
		};
		std::array<HairFrameTargets, VansCommandRecordingConfig::MaximumFramesInFlight> m_HairFrameTargets;
		VkExtent2D m_HairExtent{};
		std::uint32_t m_HairFrameTargetCount = 0;

	private:
		static VansRenderPassManager* instance;

		VansRenderPassManager();

		VansVKRenderPass m_VansGBufferPass;

		VansVKRenderPass m_VansTransparentPass;
		VansVKRenderPass m_TransparencyCapturePass;
		VansVKRenderPass m_VansDisplayPostProcessPass;

		VansVKRenderPass m_VansShadowPass;
        VansVKRenderPass m_VansStaticShadowPass,m_VansShadowLoadPass;
        VansVKImage m_StaticCascadeShadowDepth;
        std::array<VkImageView, LIGHT_CASCADE_COUNT> m_StaticCascadeShadowViews{};
        std::uint64_t m_CascadeShadowReuseGeneration=0;
        bool m_CascadeShadowReuseInitialized=false,m_CascadeShadowReuseAllocationFailed=false;
        VansWorldShadowData m_WorldShadowBuildData;
        VansVKImage m_WorldShadowImage;
        VansVKRenderPass m_WorldShadowPass;
        std::array<VkImageView,2> m_WorldShadowLayerViews{};
        std::array<VansVKBuffer,VansCommandRecordingConfig::MaximumFramesInFlight> m_WorldShadowCastBuffers,m_WorldShadowSampleBuffers;
        VkDescriptorSetLayout m_WorldShadowCastLayout=VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_WorldShadowCastSets;
        uint64_t m_WorldShadowGeneration=0;
        bool m_WorldShadowInitialized=false;

		VansVKRenderPass m_VansPunctualShadowPass;

		VansVKRenderPass m_VansSkyMotionVectorPass;

		VansVKRenderPass m_VansUIPass;

		// Scene UI pass composites Noesis onto FinalDisplayColor.
		// 最终布局为 SHADER_READ_ONLY_OPTIMAL，供 ImGui 场景窗口采样
		VansVKRenderPass m_VansSceneUIPass;

		// 贴花只写独立的 Color / Normal / Roughness 修饰附件。
		VansVKRenderPass m_VansDecalPass;

		// ── 水面 GBuffer pass ─────────────────────────────────────────────
		// 设计文档 Pass 7：在 Deferred 之后、Transparent 之前执行
		// 输出：normal/roughness, scatter/thickness, absorption/foam, world position/depth.
		// 复用主场景深度（只读）：opaque custom 先写入，水面覆盖率随后接受硬件深度测试。
		VansVKRenderPass m_VansWaterGBufferPass;
		VansVKImage m_WaterGBufNormalImage;
		VansVKImage m_WaterGBufScatterImage;
		VansVKImage m_WaterGBufAbsorptionImage;
		VansVKImage m_WaterGBufLinearDepthImage;

		// 原始不透明光照 pass：仅产生未经过大气的 HDR 辐亮度。
		VansVKRenderPass m_VansRawOpaqueLightingPass;

		// and writes only storage images, so it has no framebuffer attachments.

		// Forward opaque pass after deferred lighting and before transparent.
		// RawOpaqueSceneColor 的统一大气前表面目标：Forward Opaque 与 Water
		// Composite 分别开启独立 pass，但共享相同附件契约。
		VansVKRenderPass m_VansPreAtmosphereSurfacePass;

		VansVKRenderPass m_VansHairVisibilityPass;
		VansVKRenderPass m_VansHairDepthResolvePass;
		VansVKRenderPass m_VansHairLightingPass;
        VansVKRenderPass m_VansHairLightingLoadPass;

		VkDevice m_LogicDevice;

	public:
		static VansRenderPassManager* GetInstance();
		static VkImageUsageFlags GetSceneColorImageUsageFlags();

		////framebuffer大小
		//void SetupVansRenderPass(VkDevice& logic_device, VansVKCommandBuffer& command_buffer, VkQueue& queue, VansVKSurface& surrface);

		//延迟渲染资源初始化：拆分为 GBuffer pass + Deferred/PostProcess pass
		void SetupVansDeferredRenderPass(VkDevice& logic_device, VansVKCommandBuffer& command_buffer, VkQueue& queue,
			const VkExtent2D& renderResolution, std::uint32_t frameTargetCount);
		bool SetGBufferFrameTargetCount(std::uint32_t frameTargetCount,
			VansVKCommandBuffer& commandBuffer, VkQueue& queue);
		struct FrameTargetCounts
		{
			std::uint32_t gbuffer = 0;
			std::uint32_t decal = 0;
			std::uint32_t hair = 0;
			std::uint32_t opaqueSceneColor = 0;
			std::uint32_t rawOpaqueSceneColor = 0;
		};
		FrameTargetCounts GetFrameTargetCounts() const;
		bool GrowFrameTargetsAtIdle(std::uint32_t frameTargetCount,
			VansVKCommandBuffer& commandBuffer, VkQueue& queue);
		void ShrinkFrameTargetsAtIdle(const FrameTargetCounts& targetCounts,
			VansVKCommandBuffer& commandBuffer, VkQueue& queue);
		void ShrinkFrameTargetsAtIdle(std::uint32_t frameTargetCount,
			VansVKCommandBuffer& commandBuffer, VkQueue& queue);
		std::uint32_t GetGBufferFrameTargetCount() const { return m_GBufferFrameTargetCount; }
		std::uint64_t GetGBufferFrameTargetGeneration() const { return m_GBufferFrameTargetGeneration; }
		bool SetSceneColorSnapshotTargetCount(std::uint32_t frameTargetCount);
		std::uint32_t GetSceneColorSnapshotTargetCount() const { return m_SceneColorSnapshotTargetCount; }
		bool SetRawOpaqueSceneColorTargetCount(std::uint32_t frameTargetCount,
			VansVKCommandBuffer& commandBuffer, VkQueue& queue);
		std::uint32_t GetRawOpaqueSceneColorTargetCount() const { return m_RawOpaqueSceneColorTargetCount; }

		//阴影渲染
		void SetupVansShadowRenderPass(VkDevice& logic_device, VansVKCommandBuffer& command_buffer, VkQueue& queue);

		//精确阴影渲染
		void SetupVansPunctualShadowRenderPass(VkDevice& logic_device, VansVKCommandBuffer& command_buffer, VkQueue& queue);

		// Sky overlay fills motion only where GBuffer depth remains at the far plane.
		void SetupVansSkyMotionVectorRenderPass(VkDevice& logicDevice, const VkExtent2D& renderResolution);

		//uipass（ImGui 编辑器面板 → swapchain）
		void SetupVansUIRenderPass(VkDevice& logic_device, VansVKCommandBuffer& command_buffer, VkQueue& queue, VansVKSurface& surface, const VkExtent2D& renderResolution);

		static VkFormat ChooseUIStencilFormat(VkPhysicalDevice physicalDevice);
		void SetupVansSceneUIRenderPass(
			VkDevice& logicDevice,
			VkPhysicalDevice physicalDevice,
			VkImageView finalDisplayImageView,
			const VkExtent2D& displayExtent);
		void DestroySceneUIRenderPass();
		void SetupVansDisplayPostProcessPass(
			VkDevice& logic_device,
			VansVKImage& hdrInput,
			const VkExtent2D& displayExtent);
		void DestroyDisplayPostProcessPass();
		bool HasDisplayRenderPasses() const;

		// 与主渲染分辨率一起创建、销毁；空纹理仅在创建时清零。
        void SetupVansDecalRenderPass(VkDevice& logic_device, VansVKCommandBuffer& commandBuffer,
            VkQueue& queue, const VkExtent2D& renderResolution, std::uint32_t frameTargetCount);
		bool SetDecalFrameTargetCount(std::uint32_t frameTargetCount);
		std::uint32_t GetDecalFrameTargetCount() const
		{ return static_cast<std::uint32_t>(m_VansDecalPass.m_FrameBuffers.size()); }
		VansVKImage& GetDecalColor(std::uint32_t slot) { return m_DecalFrameTargets.at(slot).color; }
		VansVKImage& GetDecalNormal(std::uint32_t slot) { return m_DecalFrameTargets.at(slot).normal; }
		VansVKImage& GetDecalRoughness(std::uint32_t slot) { return m_DecalFrameTargets.at(slot).roughness; }
        VansVKImage& GetEmptyDecal() { return m_EmptyDecalImage; }

		// ── 水面 GBuffer pass ──────────────────────────────────────────────
		// 须在 SetupVansDeferredRenderPass 之后调用（依赖已创建的主深度图像）
		void SetupVansWaterGBufferPass(VkDevice& logic_device, VansVKCommandBuffer& commandBuffer,
            VkQueue& queue, const VkExtent2D& renderResolution);
		void SetupVansHairVisibilityPass(VkDevice& logic_device, VkPhysicalDevice physicalDevice,
			const VkExtent2D& renderResolution);
		bool SetHairFrameTargetCount(std::uint32_t frameTargetCount);
		std::uint32_t GetHairFrameTargetCount() const { return m_HairFrameTargetCount; }
		void SetupVansHairDepthResolvePass(VkDevice& logic_device, const VkExtent2D& renderResolution);
		void SetupVansHairLightingPass(VkDevice& logic_device, const VkExtent2D& renderResolution,
			std::uint32_t frameTargetCount);

		// 水面 GBuffer 纹理访问器（供 VansWaterSystem / 描述符写入使用）
		VansVKImage& GetWaterGBufNormal()      { return m_WaterGBufNormalImage; }
		VansVKImage& GetWaterGBufScatter()     { return m_WaterGBufScatterImage; }
		VansVKImage& GetWaterGBufAbsorption()  { return m_WaterGBufAbsorptionImage; }
		VansVKImage& GetWaterGBufLinearDepth() { return m_WaterGBufLinearDepthImage; }

		VansVKRenderPass& GetVansRawOpaqueLightingPass() { return m_VansRawOpaqueLightingPass; }

		VansVKRenderPass& GetVansPreAtmosphereSurfacePass() { return m_VansPreAtmosphereSurfacePass; }
		VansVKRenderPass& GetVansHairVisibilityPass() { return m_VansHairVisibilityPass; }
		VansVKRenderPass& GetVansHairDepthResolvePass() { return m_VansHairDepthResolvePass; }
		VansVKRenderPass& GetVansHairLightingPass() { return m_VansHairLightingPass; }
        VansVKRenderPass& GetVansHairLightingLoadPass() { return m_VansHairLightingLoadPass; }
		VansVKImage& GetHairColor(std::uint32_t slot) { return m_HairFrameTargets.at(slot).color; }
		VansVKImage& GetHairOpticalDepth(std::uint32_t slot) { return m_HairFrameTargets.at(slot).opticalDepth; }
		VansVKBuffer& GetHairLayerDepthBuffer(std::uint32_t slot) { return m_HairFrameTargets.at(slot).layerDepthBuffer; }

		// Water GBuffer pass 访问器
		VansVKRenderPass& GetVansWaterGBufferPass() { return m_VansWaterGBufferPass; }

		// 销毁UI pass（用于窗口resize）
		void DestroyUIRenderPass();

		// 重建 UI pass（resize后调用）
		bool RecreateUIRenderPass(VansVKCommandBuffer& command_buffer, VkQueue& queue, VansVKSurface& surface, const VkExtent2D& renderResolution);

		//渲染区域大小
        bool EnsureWorldShadowResources();
        bool PrepareWorldShadowImage(VansVKCommandBuffer& command);
        void BeginWorldShadowTile(VansVKCommandBuffer& command,GlobalStateData& state,uint32_t layer,uint32_t tile);
        void WriteWorldShadowData(uint32_t slot,const VansWorldShadowData& build,const VansWorldShadowData& sample);
        void DestroyWorldShadowResources();
        void DiscardWorldShadowImage();
        VansVKImage& GetWorldShadowImage() { return m_WorldShadowImage; }
        VansVKBuffer& GetWorldShadowSampleBuffer(uint32_t slot) { return m_WorldShadowSampleBuffers.at(slot); }
        const VansWorldShadowData& GetWorldShadowBuildData() const { return m_WorldShadowBuildData; }
        VkDescriptorSetLayout GetWorldShadowCastLayout() const { return m_WorldShadowCastLayout; }
        VkDescriptorSet GetWorldShadowCastSet(uint32_t slot) const { return m_WorldShadowCastSets.at(slot); }
        uint64_t GetWorldShadowGeneration() const { return m_WorldShadowGeneration; }
        bool EnsureCascadeShadowReuseResources(bool& created);
        void DestroyCascadeShadowReuseResources();
        void DiscardCascadeShadowReuseImage();
        void PrepareCascadeShadowReuseImage(VansVKCommandBuffer& command);
        void CopyCascadeShadowReuseDepth(VansVKCommandBuffer& command,std::uint32_t layer);
        VkImage GetCascadeShadowReuseImage() { return m_StaticCascadeShadowDepth.GetImage(); }
        std::uint64_t GetCascadeShadowReuseGeneration() const { return m_CascadeShadowReuseGeneration; }
		VansRenderPassRuntimeInfo GetRenderPassRuntimeInfo(VansVKRenderPass& renderPass, int swap_chain_index = 0, uint32_t subpass = 0);

		void BeginRenderPass(VansVKRenderPass& renderPass, VansVKCommandBuffer& command_buffer, GlobalStateData& global_state_data, int swap_chain_index = 0);
		void BeginRenderPass(VansVKRenderPass& renderPass, VansVKCommandBuffer& command_buffer, GlobalStateData& global_state_data, int swap_chain_index, VkSubpassContents contents);

		void EndRenderPass(VansVKCommandBuffer& command_buffer, GlobalStateData& global_state_data);

		void DestroyRenderPass();
		void DestroySceneResolutionRenderPasses();

		void RecordFrameBufferImageLayoutReset(VansVKCommandBuffer& command_buffer,
			std::uint32_t gbufferTargetSlot);

		VansVKRenderPass& GetVansGBufferPass() { return m_VansGBufferPass; }
		VansVKRenderPass& GetVansUIRenderPass() { return m_VansUIPass; }

		VansVKImage& GetShadowMap() { return m_CascadeShadowMapDepthImage; }
		VkImage GetPunctualShadowAtlasImage(std::uint32_t atlasIndex)
		{
			return m_PunctualShadowMapImages.at(atlasIndex).GetImage();
		}

		VkImageView GetCascadeShadowArrayView() { return m_CascadeShadowArrayView; }

		VkSampler GetCascadeShadowSampler() { return m_CascadeShadowSampler; }
		VkSampler GetCascadeShadowCompareSampler() { return m_CascadeShadowCompareSampler; }

		VkImageView GetCascadeShadowLayerView(int layer) { return m_CascadeDepthLayerViews[layer]; }

		std::vector<VkDescriptorImageInfo> GetPunctualShadowDescriptorInfos(
			VkImageLayout layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
		std::vector<VkDescriptorImageInfo> GetPunctualShadowRawDescriptorInfos(
			VkSampler rawSampler,
			VkImageLayout layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);

		VansVKImage& GetColor() { return m_ColorImage; }
		VansVKImage& GetRawOpaqueSceneColor(std::uint32_t slot) { return m_RawOpaqueSceneColorImages.at(slot); }

		VansVKImage& GetDiffuseExitantRadianceHistory() { return m_DiffuseExitantRadianceHistoryImage; }

		VansVKImage& GetRawSurfaceRadianceSnapshot(std::uint32_t slot) { return m_RawSurfaceRadianceImages.at(slot); }
        VansVKImage& GetViewBackground(std::uint32_t slot) { return m_ViewBackgroundImages.at(slot); }
		VansVKImage& GetWaterBackgroundPyramid() { return m_WaterBackgroundPyramidImage; }

		VansVKImage& GetDepth(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).depth; }

		VansVKImage& GetMotionVector(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).motionVector; }
        VansVKImage& GetTreeLocalVisibility(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).treeLocalVisibility; }
        VansVKImage& GetTerrainShadowHeightOffset(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).terrainShadowHeightOffset; }
        bool HasTemporalSurfaceTargets(VkExtent2D extent,std::uint32_t slots) const;
        bool ConfigureTemporalSurfaceTargetsAtIdle(VkExtent2D extent,std::uint32_t slots);
        void DestroyTemporalSurfaceTargetsAtIdle();
        std::uint32_t GetTemporalSurfaceTargetCount() const { return m_TemporalSurfaceTargetCount; }
        VansVKImage& GetTemporalSurfaceDepth(std::uint32_t slot) { return m_TemporalSurfaceTargets.at(slot)->depth; }
        VansVKImage& GetTemporalSurfaceMotion(std::uint32_t slot) { return m_TemporalSurfaceTargets.at(slot)->motion; }
        VansVKImage& GetTemporalSurfaceCoverage(std::uint32_t slot) { return m_TemporalSurfaceTargets.at(slot)->coverage; }
        VansVKImage& GetTemporalSurfaceReactive(std::uint32_t slot) { return m_TemporalSurfaceTargets.at(slot)->reactive; }


		VansVKImage& GetFinalDisplayColor() { return m_FinalDisplayColorImage; }
		VansVKImage* GetDisplayPostProcessInput() const { return m_DisplayPostProcessInput; }

		VansVKImage& GetNormal(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).normal; }
        VansVKImage& GetOpaqueTemporalHints(std::uint32_t slot){return m_GBufferFrameTargets.at(slot).opaqueTemporalHints;}
        VansVKImage& GetOpaqueTemporalReactive(std::uint32_t slot){return m_GBufferFrameTargets.at(slot).opaqueTemporalReactive;}

		VansVKImage& GetGbuffer0(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).gbuffer0; }

		VansVKImage& GetGbuffer1(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).gbuffer1; }

		VansVKImage& GetGbuffer2(std::uint32_t slot) { return m_GBufferFrameTargets.at(slot).gbuffer2; }

		VansVKRenderPass& GetVansDecalPass() { return m_VansDecalPass; }

	};
}
