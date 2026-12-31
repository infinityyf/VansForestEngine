#pragma once
#include <vulkan/vulkan.h>
#include "VansGIFrameAccess.h"
#include "../VansRenderRuntimeConfig.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <vector>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <string>
#include "../../RenderCore/VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKBindlessTextureTable.h"
#include "../../RenderCore/VulkanCore/VansShader.h"
#include "../../RenderCore/GICore/VansGISettings.h"
#include "../GICore/VansGIProbeDispatchParameters.h"
#include "../GICore/VansGIProbeAtlasResidency.h"
#include "../GICore/VansGIMemoryPublication.h"
#include "../GICore/VansGIFrameWorkPublication.h"
#include "../../RenderCore/GICore/VansGIInstanceMaterial.h"
#include "../../RenderCore/GICore/VansGIProbeWork.h"
#include "../GICore/VansGIProbeQueue.h"
#include "../../RenderCore/GICore/VansGILightingChangeTracker.h"
#include "../../RenderCore/GICore/VansGIProbeLayout.h"
#include "../../RenderCore/GICore/VansGIWorld.h"
#include "../../RenderCore/GICore/VansGIProbeClipmap.h"
#include "../../Util/VansCommonUtils.h"
namespace VansGraphics
{
    class VansRayTracingGeometry;
    struct VansRayTracingMaterialBindings;
    struct VansRayTracingEmission;
    class VansGIOffscreenBake;
	inline constexpr uint32_t GIRTPreviewModeCount = 12u;

	class VansScene;
	class VansMaterialManager;
	class VansSSGIHistory;
	struct VansRenderLightFrameData;
	struct VansRenderMaterialFrameData;
    struct VansFrameSubmitNode;

}
namespace VansGraphics
{
	class VansVKCommandBuffer;
	class VansVKDevice;
	class VansMesh;
	class VansRayTracingShader;
	class VansTexture;
	struct alignas(16) GIRTPreviewPushConstant
	{
		glm::vec4 gridParams;       // xyz = grid dimensions, w = rays per probe
		glm::vec4 selectionParams;  // x = mode, y = z slice, z = ray index, w = exposure
		glm::vec4 displayParams;    // x = signed world-position scale
		glm::vec4 updateParams;     // x = update frame, yz = reserved, w = rays per complete probe
	};
	static_assert(sizeof(GIRTPreviewPushConstant) == 64, "GI RT preview push constant layout must match GLSL");

    // 既有 GI owner 的借用绑定数据；逻辑区域数仍由实际资源发布决定。
    struct VansGIConsumerDescriptors
    {
        std::vector<VkDescriptorImageInfo> irradiance;
        std::vector<VkDescriptorImageInfo> radiance;
        std::vector<VkDescriptorImageInfo> visibility;
        std::vector<VkDescriptorBufferInfo> probeState;
        std::vector<VkDescriptorBufferInfo> previousProbeState;
        std::vector<VkDescriptorBufferInfo> layout;
        std::vector<VkDescriptorBufferInfo> scheduleControls;
        VkDescriptorBufferInfo queueInput{};
    };

	class VansRayTracing
	{
        friend class VansGIOffscreenBake;
		//由于和正常shader流程差异较大，这里重新做一份shader的解析，编译和管线创建

	private:



	public:
		void RefreshSkyLightingBinding();

		void PrepareGIProbeUpdate(
			const VansRenderLightFrameData& lightFrame,
			VansSSGIHistory& ssgiHistory, VkFence completionFence,
            const VansGILightingContentChanges& contentChanges, uint64_t ownerRenderFrameSerial);
        uint32_t GetAcceptedProbeLightingSlot() const { return m_State->m_AcceptedProbeLightingSlot; }
        const VansVKBuffer& GetProbeLightingFeedback() const { return m_State->m_QueueLightingFeedback; }
        // 提交接受确认 CPU 输入，GPU 统计由帧槽单独退役。
        void AcceptGIProbeUpdate(uint64_t ownerRenderFrameSerial);
        // 调用点必须已通过现有提交 fence 确认 GPU 完成；这些函数不会新增等待。
        void CompleteGIProbeUpdate(VkFence completionFence);
        // 只取消显式帧所有者；维护录制的 serial=0 有效，是否在途由 fence 判定。
        void DiscardGIProbeUpdate(uint64_t ownerRenderFrameSerial);
        void SetProbeViewPrediction(const glm::mat4& viewProjection,glm::vec3 position,glm::vec2 temporalJitterNdc);
        VansRayTracing(std::shared_ptr<VansGIMemoryPublication> memory,
            std::shared_ptr<VansGIFrameWorkPublication> work)
            : m_MemoryPublication(std::move(memory)), m_WorkPublication(std::move(work)) {}

		void DispatchRayTracing(VansVKDevice* device, VansVKCommandBuffer* commandBuffer, VansScene* scene);
        void AppendFrameResources(VansFrameSubmitNode& node, VkPipelineStageFlags stages,
            VansGIFrameAccess access) const;
		bool PrepareClothMaterialUpdates(const VansRenderMaterialFrameData& frame);
		bool ApplyEmissionAtIdle(const VansRayTracingEmission& lighting);
		bool ApplyInstanceMaterialsAtIdle(VansMaterialManager& manager, const VansRayTracingGeometry& current,
			VansRayTracingMaterialBindings& candidate);
		void InvalidateClothTextureDescriptors(VansScene& scene,
			const std::vector<VansMaterialTextureBinding>& bindings);
		bool SamplesImage(VansScene& scene, VkImageView image) const;
		
		bool CreateRayTracingResource(VansVKDevice* device, VansVKCommandBuffer* commandBuffer,
			VansScene* scene, const VansRayTracingGeometry& geometry, const VansGISettings& settings, const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials);
		const std::string& GetResourceError() const { return m_ResourceError; }
		const VansGISettings& GetAppliedSettings() const { return m_State->settings; }

		// 场景切换时清理与当前场景绑定的 RT 资源（descriptor set、buffer 等）
		// BLAS 由 mesh 管理，不在此处释放。
		void CleanupSceneResources(VkDevice device);
        // 组合根显式选择 CPU 布局复用；默认关闭，场景 GPU 状态始终重新创建。
        void SetFixedWorldLayoutReuse(bool enabled);

		void UpdateGIProbe(
			VansVKDevice* device,
			VansVKCommandBuffer* commandBuffer,
			VansMaterialManager* materialManager);

		void UpdateGISettings(VansVKDevice* device, VansVKCommandBuffer* commandBuffer, const VansGISettings& settings);

		bool IsReady() const { return m_State->m_RTResourcesReady; }
		void InvalidateWorldSources() { if(m_State->world)m_State->world->InvalidateSources(); }
        bool QueueWorldSourceChanges(GIVoxelSourceChanges changes);
        bool NeedsResourceRebuild() const
        { return GIProbeQueueSerialExhausted(m_State->m_QueueSerial) || (m_State->world && m_State->world->SourcesDirty()); }
        GIWorldSourceUpdateStats GetWorldSourceUpdateStats() const { return m_State->world?m_State->world->SourceUpdateStats():GIWorldSourceUpdateStats{}; }
        void PrepareWorldUpdates();
        // Synchronous publication also feeds offscreen previews without a probe shading queue.
        void RecordGIProbeInputs(VansVKDevice* device, VansVKCommandBuffer* commandBuffer);
        bool HasPendingWorldUpdates() const { return m_State->world && m_State->world->HasPendingUpdates(); }
        void InvalidateWorldGeometry(const GIWorldDirtyRegions& changed);
        void InvalidateSceneGeometry(const GIWorldDirtyRegions& changed);
        bool ApplyWorldHeightPatch(uint32_t x,uint32_t z,uint32_t w,uint32_t h,
            const std::vector<uint8_t>& pixels, bool retainFixedProbeLayout);
        bool ApplyWorldColorPatch(uint32_t map,uint32_t x,uint32_t y,uint32_t w,uint32_t h,
            const std::vector<uint8_t>& pixels);
        void SetWorldViewCenter(glm::vec3 center);
		VansGIWorldQueryPublication GetWorldQueryPublication() const
        { return m_State->world ? m_State->world->QueryPublication() : VansGIWorldQueryPublication{}; }
		VansGIWorld* GetGIWorld() const { return m_State->world.get(); }

		void RequestGIRTPreviews(uint32_t zSlice, uint32_t rayIndex, float exposure, float positionScale);
		void DispatchGIRTPreview(VansVKCommandBuffer* commandBuffer, VansMaterialManager* materialManager);
		VansTexture* GetGIRTPreviewTexture(uint32_t mode) const
		{
			return m_State->m_GIRTPreviewTextures[std::min(mode, GIRTPreviewModeCount - 1u)];
		}
        std::optional<VansGIConsumerDescriptors> BuildGIConsumerDescriptors() const;
        bool DispatchScreenProbeNearTrace(VansVKDevice& device, VansVKCommandBuffer& command,
            VansScene& scene, VansComputeShader& shader, VkDescriptorSetLayout cacheLayout,
            VkDescriptorSet cacheSet, uint32_t width, uint32_t height, uint32_t preparedSurface);
		uint32_t GetGIRegionCount() const { return static_cast<uint32_t>(m_State->m_GIRegions.size()); }
		VansTexture* GetGIRegionIrradianceAtlas(uint32_t regionIndex) const;
		VansTexture* GetGIRegionVisibilityAtlas(uint32_t regionIndex) const;
        // Raster/receiver consumers observe the last complete GI update publication.
		const VansVKBuffer* GetGIRegionProbeStateBuffer(uint32_t regionIndex) const;
        const VansVKBuffer* GetGIRegionWorkingProbeStateBuffer(uint32_t regionIndex) const;
        const VansVKBuffer& GetGIWorkingProbeLayoutBuffer() const { return m_State->m_ProbeLayoutBuffer; }
        const VansVKBuffer& GetGIProbeTopologyBuffer() const { return m_State->m_ProbeTopologyBuffer; }
        // 仅返回指定后端帧实际完成队列命令录制的 CPU 输入，不代表提交或 GPU 完成。
        bool GetRecordedGIQueueInput(uint64_t renderFrameSerial,VansGIQueueInputWork& input) const
        {
            input={};
            const auto& recorded=m_State->m_RecordedGIFrameWork.queueInput;
            if(!m_State->m_QueueRecordedInputAvailable || !recorded.available || !renderFrameSerial ||
                recorded.renderFrameSerial!=renderFrameSerial || !recorded.queueInputSerial32)return false;
            input=recorded;return true;
        }
        bool HasRecordedUniformProbeSurface(uint64_t renderFrameSerial) const
        {
            const auto& input=m_State->m_RecordedGIFrameWork.queueInput;
            return m_State->m_QueueRecordedInputAvailable && input.renderFrameSerial==renderFrameSerial &&
                input.visibleDemandRecorded && input.visibleDemandPush.z>0.5f;
        }
        // 撤销当前捕获入口，保留尚待原 fence 退役的批次值，避免清掉 N−2 的统计来源。
        void InvalidateRecordedGIQueueInput() { m_State->m_QueueRecordedInputAvailable=false; }
        VansTexture* GetGIRegionRadianceAtlas(uint32_t regionIndex) const;
        const VansVKBuffer* GetGIRegionPreviousProbeStateBuffer(uint32_t regionIndex) const;
        uint64_t CopyPublishedProbeStateHistory(VansVKCommandBuffer& command);
        bool DispatchReceiverBias(VansVKDevice* device, VansVKCommandBuffer& command,
            VansScene* scene, VkDescriptorSetLayout layout, VkDescriptorSet descriptor, uint32_t width, uint32_t height, VansGIReceiverFrameWork& work);
        bool DispatchReceiverVisibility(VansVKDevice* device, VansVKCommandBuffer& command,
            VansScene* scene, VkDescriptorSetLayout layout, VkDescriptorSet descriptor, VansGIReceiverFrameWork& work);

		
		const VansVKBuffer& GetGIProbeLayoutBuffer() const { return m_State->m_SamplingProbeLayoutBuffer; }
		uint32_t GetGIRegionPhysicalProbeCount(uint32_t index) const
		{ return index < m_State->m_GIRegions.size() ? m_State->m_GIRegions[index].physicalProbeCount : 0u; }
		bool UsesSparseGI() const { return m_State->m_HasAdaptiveRegions; }
        const GIResolvedRegion* GetGIRegionResolved(uint32_t index) const
        { return index < m_State->m_GIRegions.size() ? &m_State->m_GIRegions[index].resolved : nullptr; }
		std::shared_ptr<const GIProbeLayoutSnapshot> GetGIProbeLayoutSnapshot() const
		{ return std::atomic_load(&m_PublishedGIProbeLayout); }
	private:
		struct GIRTPreviewRequest
		{
			uint32_t zSlice, rayIndex;
			float exposure, positionScale;
		};
		std::mutex m_PreviewRequestMutex;
		std::optional<GIRTPreviewRequest> m_PendingPreviewRequest;
		void ApplyGIRTPreviewRequest(const GIRTPreviewRequest& request);

        void RecordWorldProbeInvalidation(VansVKCommandBuffer& command);
        void QueueLayoutParameters(const std::vector<GIResolvedRegion>& resolved);
		std::shared_ptr<const GIProbeLayoutSnapshot> m_PublishedGIProbeLayout;
		uint64_t m_WorldLayoutEpoch = 0;
        std::shared_ptr<VansGIFixedWorldLayoutCache> m_FixedWorldLayoutCache;
        std::unique_ptr<VansGIFixedWorldLayoutInputs> m_PendingFixedWorldLayoutInputs;
        std::shared_ptr<VansGIFrameWorkPublication> m_WorkPublication;
        // 候选及退役对象共享设备发布器；回调不捕获已可能销毁的设备/RT 对象。
        std::shared_ptr<VansGIMemoryPublication> m_MemoryPublication;
        VansGIProbeMemory CaptureMemorySnapshot() const;
		struct GIRegionRuntime
		{
			GIResolvedRegion resolved;
            uint32_t clipmapLevel = UINT32_MAX;
			glm::uvec3 storageDimensions{1u};
			uint32_t physicalProbeCount = 0u;
			VansGIProbeDispatchParameters constants{};

			VansTexture* rayTracingResult = nullptr;
			VansTexture* irradianceAtlas = nullptr;
            VansTexture* radianceAtlas = nullptr;
			VansTexture* visibilityAtlas = nullptr;

            VansVKBuffer lightingWorkMetadata;

            VansVKBuffer geometryIdentities, geometryHitCache, geometryMaterialCache, geometryScatterCache;
			VansVKBuffer probeStateBuffer;
            VansVKBuffer samplingProbeStateBuffer;
			VansVKBuffer previousProbeStateBuffer;
			VansVKBuffer workBuffer;
            VansVKBuffer queueControl;
            std::vector<uint32_t> placedProbes;
            uint32_t workCapacity=0,directionStride=400;
            VansVKBuffer feedbackBuffer;
            std::vector<uint32_t> pendingStateClears;
            std::vector<uint32_t> pendingSlotClears;
            bool samplingStatePendingHistory = true;

			std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> rayTracingDescriptorSetIsDirty{{true,true}};
			bool giPointLightDescriptorSetIsDirty = true;
			bool giVisibilityDescriptorSetIsDirty = true;
			bool giProbeStateDescriptorSetIsDirty = true;
			uint32_t giUpdateFrameIndex = 0;
		};

		struct RuntimeState
		{
			std::unique_ptr<VansGIWorld> world;
			bool hasHardwareGeometry = false;
			std::vector<GIRegionRuntime> m_GIRegions;
			VansGIProbeClipmap m_Clipmap;
            VansVKDevice* queueDevice=nullptr;
            GIProbeQueueFrame m_QueueFrame;
            std::vector<uint8_t> m_QueueInputData;
            std::vector<GIProbeQueueEvent> m_QueueEvents;
            VansVKBuffer m_QueueInput,m_QueueStorage,m_QueueStats,m_QueueLightingFeedback;
            // Transient slot-availability hierarchy; never copied into sampling.
            VansVKBuffer m_QueueAvailability;
            // Per-dispatch node/precision demand union; queue-owned, not published.
            VansVKBuffer m_DemandNodeLevels;
            std::array<VansComputeShader*,5> m_QueueShaders{};
            VansComputeShader* m_QueueRetireShader=nullptr;
            VansComputeShader* m_WorldDemandShader=nullptr;
            VansComputeShader* m_UniformProbeSurfaceShader=nullptr;
            VansComputeShader* m_WorldDemandCollectShader=nullptr;
            VansComputeShader* m_WorldDemandIndirectShader=nullptr;
            VansComputeShader* m_WorldDemandSparseShader=nullptr;
            VansComputeShader* m_WorldAllocateShader=nullptr;
            VansComputeShader* m_WorldAllocatePrepareShader=nullptr;
            VkDescriptorSetLayout m_QueueLayout=VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> m_QueueSets;
            struct QueueReadback
            {
                VansVKBuffer buffer;
                VkFence fence=VK_NULL_HANDLE;
                uint32_t serial=0;
                VansGIProbeFrameWork work;
            };
            struct RecordedQueueRequests
            {
                std::vector<GIProbeQueueEvent> events;
                // 已录制的物理状态清理：成功提交消费，取消时退回原 owner。
                std::array<std::vector<uint32_t>, kGIMaximumRegionCount> stateClears;
                uint32_t regionResets = 0;
                uint32_t sourceMask = 0;
                bool worldResidencyRefresh = false;
            };
            std::vector<QueueReadback> m_QueueReadbacks;
            RecordedQueueRequests m_RecordedQueueRequests;
            uint32_t m_QueueSlot=0,m_QueueSerial=0,m_QueueGlobalLighting=0;
            bool m_QueueRecordedInputAvailable=false;
            uint32_t m_PendingQueueCpuEventSourceMask=0,m_QueueGlobalLightingSourceMask=0;
            uint32_t m_AcceptedProbeLightingSlot=0,m_LastLightingInputFrame=0;
			VansGIProbeLayout m_ProbeLayout;
            VansGIProbeAtlasResidency m_AtlasResidency;
            std::vector<glm::uvec4> m_PendingResidencyData;
            uint32_t m_ResidencyDataOffset=0, m_ResidencyDataWords=0;
            uint32_t m_DependencyDataOffset=0,m_DependencyDataWords=0;
            bool m_ResidencyChanged=false;
			VansVKBuffer m_ProbeLayoutBuffer;
            VansVKBuffer m_SamplingProbeLayoutBuffer;
            VansVKBuffer m_ProbeTopologyBuffer;
            VansVKBuffer m_ProbeAdmission;
            // One bounded frame arena. Region headers carry disjoint ray/order ranges.
            struct ProbeScratch
            {
                VansVKBuffer hitPositionResult, hitNormalResult, hitAlbedoRoughnessResult;
                VansVKBuffer hitEmissionResult, hitRadianceBuffer, lightingWorkOrder;
            } m_ProbeScratch;
            VansTexture* m_EmptyGIIrradiance = nullptr;
            VansTexture* m_EmptyGIVisibility = nullptr;
            VansVKBuffer m_EmptyGIProbeState;
			std::vector<glm::uvec4> m_PendingLayoutRegionData;
            std::vector<glm::uvec4> m_PendingScrollData;
            uint32_t m_ScrollDataOffset = 0;
            bool m_FullSamplingPublication = true, m_LayoutParametersChanged = false;
			bool m_HasAdaptiveRegions = false;
			VkFence m_GIRecordingFence = VK_NULL_HANDLE;
            uint64_t m_GIRecordingOwner = 0;
            VansGIProbeFrameWork m_RecordedGIFrameWork;
            bool m_GIFrameWorkComplete = false;
			uint32_t m_MaxComputeGroupsX = 65535u;


			std::array<VansTexture*, GIRTPreviewModeCount> m_GIRTPreviewTextures{};

			VansRayTracingShader* m_VansRayTracingShader = nullptr;
			VansRayTracingShader* m_ReceiverVisibilityShader = nullptr;
            VansRayTracingShader* m_ReceiverBiasShader = nullptr;
            VansVKBuffer m_TraceGeometryData;

			VkDescriptorSetLayout m_RayTracingSetLayout = VK_NULL_HANDLE;
			std::vector<VkDescriptorSet> m_RayTracingDescriptorSets;
			std::shared_ptr<VansVKBindlessTextureTable> m_RayTextureTable;
			std::vector<std::shared_ptr<VansVKBindlessTextureTable::Replica>> m_RayTextureReplicas;


			//GI采样点着色
			VkDescriptorSetLayout m_GISamplePositionLightSetLayout = VK_NULL_HANDLE;
			std::vector<VkDescriptorSet> m_GISamplePositionLightDescriptorSets;

			VkDescriptorSetLayout m_GIVisibilityUpdateSetLayout = VK_NULL_HANDLE;
			std::vector<VkDescriptorSet> m_GIVisibilityUpdateDescriptorSets;

			VkDescriptorSetLayout m_GIProbeStateSetLayout = VK_NULL_HANDLE;
			std::vector<VkDescriptorSet> m_GIProbeStateDescriptorSets;

			VkDescriptorSetLayout m_GIRTPreviewSetLayout = VK_NULL_HANDLE;
			std::vector<VkDescriptorSet> m_GIRTPreviewDescriptorSets;

			VansVKBuffer m_BLASInstanceBuffer;
			VansVKBuffer m_TLASInstanceMaterialBuffer;
			struct ClothInstanceUpdate
			{
				uint32_t instanceIndex;
				GIInstanceMaterialGPU material;
			};
			std::vector<ClothInstanceUpdate> m_ClothInstanceUpdates;
			bool m_ClothLightingChanged = false;
            uint32_t m_PendingQueryRegionResets = 0;
            bool m_PendingWorldResidencyRefresh = false;
			VansVKBuffer m_TLASInstanceGIEmissionBuffer;

			VansComputeShader* m_RayTracingPointLighting = nullptr;
            VansComputeShader* m_ProbeGeometryShader = nullptr;
            std::array<VansComputeShader*, 3> m_GILightingWorkShaders{};

			VansComputeShader* m_GIVisibilityUpdateShader = nullptr;
			VansComputeShader* m_GIProbeStateShader = nullptr;

			VansComputeShader* m_GIRTPreviewShader = nullptr;
			VansComputeShader* m_GIWorldPreviewShader = nullptr;
			std::array<GIRTPreviewPushConstant, GIRTPreviewModeCount> m_GIRTPreviewConstants{};
			uint32_t m_GIRTPreviewRequestFrames = 0;
            bool m_GIRTPreviewRecorded = false;
			bool m_GIRTPreviewDescriptorSetIsDirty = true;

			//GI 可见度计算

			VansGILightingChangeTracker m_LightingChanges;

			// True after CreateRayTracingResource succeeds (scene has RT geometry).
			bool m_RTResourcesReady = false;
			VansGISettings settings;
		};
		std::unique_ptr<RuntimeState> m_State = std::make_unique<RuntimeState>();
        VansRayTracingGeometry* m_OffscreenGeometry = nullptr;
        std::shared_ptr<VansVKRayTracingPipeline> m_OffscreenRayPipeline;
        VansComputeShader* m_OffscreenLighting = nullptr;
        VkDescriptorSetLayout m_OffscreenLightLayout = VK_NULL_HANDLE;
        VkDescriptorSet m_OffscreenLightSet = VK_NULL_HANDLE;
		std::string m_ResourceError;
        void InitializeEmptyGIResources(VansVKDevice& device, VansVKCommandBuffer& command);
        void InitializeProbeQueue(VansVKDevice& device,VansVKCommandBuffer& command);
        void DestroyProbeQueue(VkDevice device);
        void RecordProbeQueue(VansVKCommandBuffer& command);
        void RecordProbeQueueRetirement(VansVKCommandBuffer& command);
        void PrepareProbeQueueInput(VkFence completionFence);
        bool ApplyProbePlacements(std::vector<GIProbePlacementUpdate> updates,std::string& error);
        bool ApplyPlacedProbes(size_t region,std::vector<uint32_t> probes,const std::vector<uint32_t>& dirty,
            std::string& error,const std::vector<uint32_t>& recycled={});
        void QueueProbeGeometryReset(uint32_t source,uint32_t regions=~0u)
        {m_State->m_PendingQueryRegionResets|=regions;m_State->m_PendingQueueCpuEventSourceMask|=source;}
        void MarkGIQueueGlobalLighting(uint32_t source);
		void InitializeSceneResources(VansVKDevice* device, VansVKCommandBuffer* commandBuffer,
			VansScene* scene, const VansRayTracingGeometry& geometry, const VansGISettings& settings,
            const std::shared_ptr<const VansGIVoxelMaterialInputs>& materials, const GIWorldBakeScope* bakeScope = nullptr);
		void ReleaseSceneResources(VkDevice device, bool releaseSharedPipeline);

		void CreateRayTraceDescriptorSets(VansVKDevice* device, int blasMeshCount);

		void CreateGIPointLightDescriptorSets(VansVKDevice* device);

		void CreateGIVisibilityUpdateDescriptorSets(VansVKDevice* device);
		void CreateGIProbeStateDescriptorSets(VansVKDevice* device);

		void CreateGIRTPreviewDescriptorSets(VansVKDevice* device);


		//绑定数据
		bool BindRayTracingData(VansVKDevice* device, VansScene* scene, uint32_t regionIndex);

		void BindGIPointLightData(uint32_t regionIndex);
        void DispatchProbeGeometryCache(VansVKCommandBuffer& command, VansScene& scene, uint32_t region, bool commit);

		void BindGIVisibilityData(VansMaterialManager* materialManager, uint32_t regionIndex);
		void BindGIProbeStateData(uint32_t regionIndex);

		void BindGIRTPreviewData(VansMaterialManager* materialManager);

		void InvalidateLocalLighting(const VansGILightingBounds& bounds, float changeAmount, bool worldOnly);

        void UpdateAtlasResidency(glm::vec3 center);
        void PublishGISamplingState(VansVKDevice* device, VansVKCommandBuffer& command);
        std::vector<VkDescriptorBufferInfo> ProbeLayoutDescriptors(const VansVKBuffer& state) const;
		void DestroyRegionRuntime(VkDevice device, GIRegionRuntime& region);
		const GIRegionRuntime* GetPreviewRegion(const VansGISettings& settings) const;


	};
}
