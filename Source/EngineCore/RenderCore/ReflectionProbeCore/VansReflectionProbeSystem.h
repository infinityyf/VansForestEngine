#pragma once

#include "VansReflectionProbe.h"
#include "VansReflectionProbePageLayout.h"
#include "VansReflectionProbeSpatialIndex.h"
#include "VansReflectionProbePlacement.h"
#include "VansReflectionProbeStreaming.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"
#include "../../SceneCore/VansSceneReflectionProbeConfig.h"
#include "../../IOCore/VansReadFile.h"
#include <memory>
#include <optional>


namespace VansGraphics
{
	class VansScene;
	class VansRenderNode;
	class VansRenderBoundsIndex;
	class VansReflectionProbeLightCapture;
	class VansReflectionProbeTerrainDecals;
	class VansReflectionProbeGrassCapture;
	class VansTexture;
	class VansVKDevice;
	class VansVKCommandBuffer;
	class VansComputeShader;
	class VansGraphicsShader;
	struct VansReflectionTreeBatch;

	class VansReflectionProbeSystem
	{
	public:
		struct PrefilterPushConstants
		{
			float roughness;
			uint32_t outputSize;
			uint32_t cubeCount;
			uint32_t sampleCount;
			uint32_t baseCube;
		};

		VansReflectionProbeSystem();
		~VansReflectionProbeSystem();

		void LoadFromSceneConfig(const Vans::VansSceneReflectionProbeConfig& config, const std::string& scenePath,
			const std::filesystem::path& projectRoot = {});
		Vans::VansSceneReflectionProbeConfig BuildAuthoringConfig() const;
		void SetPackagedContentMount(const Vans::VansDirectoryMount& mount) { m_PackagedContentMount = mount; }
		void SetContentIO(std::shared_ptr<Vans::VansAsyncIO> io) { m_ContentIO = std::move(io); }
		void Clear(VkDevice device);

		bool GenerateAutoProbes(const VansScene& scene, VansVKDevice& device);
		bool AdoptAutoProbes(const VansScene& scene, VansVKDevice& device);
		bool ApplySettings(const VansScene& scene, VansVKDevice& device,
			const ReflectionProbePlacementSettings& placement, const ReflectionProbeLightingSettings& lighting,
			const ReflectionProbeEditorState& editor, const std::vector<VansReflectionProbeDesc>& edits,
			bool forceRegenerate);
		bool ClearAutoProbes(const VansScene& scene, VansVKDevice& device);
		void ConvertToManual(size_t index);
		std::vector<std::string> ValidatePlacement() const;

		bool CreateGPUResources(VansVKDevice& device, VansVKCommandBuffer& commandBuffer);
		void UpdateGlobalDescriptors(const std::vector<VkDescriptorSet>& globalSets);
		bool PrepareStreamingFrame(VansReflectionProbePageUpload& upload, const VansRenderViewSnapshot& view,
			double now, uint32_t slot, uint32_t activeSlots);
		void SubmitStreamingTail(VansReflectionProbePageUpload& upload);
		// GI 资源退役前由渲染事务调用；不更改 Reflection 排布、开关或缓存内容。
		void ReleaseGILightingBindings() { DestroyCaptureResources(); }
		bool BakePartitions(VansScene& scene, VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
			std::optional<size_t> selection, const std::vector<uint32_t>& lightSlots);

		const std::vector<VansReflectionProbeDesc>& GetProbes() const { return m_State->config.m_Probes; }
		bool HasPlacementPreview() const { return m_State->config.m_PreviewPartition.id.IsValid(); }
		std::string GetPartitionName(Vans::VansAssetGuid id) const;
		const VansReflectionProbePlacementResult& GetPlacementResult() const { return m_State->config.m_PlacementResult; }
		const std::string& GetPlacementError() const { return m_State->m_PlacementError; }
		const std::vector<VansReflectionProbeGPU>& GetGPUProbes() const { return m_State->m_GPUProbes; }
		struct EditorSnapshot
		{
			std::vector<ReflectionProbeBakeResult> results;
			std::array<std::weak_ptr<VansReflectionProbeStreamPage>, ReflectionProbeMaxTexturePages> pages;
			uint64_t bytes = 0;
			uint32_t pageCount = 0;
		};
		std::shared_ptr<const EditorSnapshot> GetEditorSnapshot() const;
		const ReflectionProbePlacementSettings& GetPlacementSettings() const { return m_State->config.m_PlacementSettings; }
		ReflectionProbeLightingSettings& GetLightingSettings() { return m_State->config.m_LightingSettings; }
		const ReflectionProbeLightingSettings& GetLightingSettings() const { return m_State->config.m_LightingSettings; }
		ReflectionProbeEditorState& GetEditorState() { return m_State->config.m_EditorState; }
		const ReflectionProbeEditorState& GetEditorState() const { return m_State->config.m_EditorState; }
		uint32_t GetProbeResolution(size_t probeIndex) const;
		uint32_t GetProbeMipCount(size_t probeIndex) const;
		const std::string& GetScenePath() const { return m_State->config.m_ScenePath; }
		const ReflectionProbePlacementGrid& GetPlacementGrid() const { return m_State->config.m_PlacementGrid; }
		const std::vector<GeometryRegion>& GetRegions() const { return m_State->config.m_Regions; }
		const std::vector<ProbeGeometryError>& GetGeometryErrors() const { return m_State->config.m_GeometryErrors; }

	private:
		bool PrepareSettings(const VansScene& scene, VansVKDevice& device,
			const ReflectionProbePlacementSettings& placement, const ReflectionProbeLightingSettings& lighting,
			const ReflectionProbeEditorState& editor, const std::vector<VansReflectionProbeDesc>& edits,
			bool forceRegenerate, bool& rebuildResources);
		void CopyConfigurationTo(VansReflectionProbeSystem& pending) const;
		bool InitializeGPUResources(VansVKDevice& device, VansVKCommandBuffer& commandBuffer);
		bool InitializeMetadataResources(VansVKDevice& device);
		void CommitResources(VansVKDevice& device, const std::shared_ptr<VansReflectionProbeSystem>& pending);
		bool PublishSlot(uint32_t slot, const VansReflectionProbeStreaming::Pages& pages);
		void RefreshMetadata();
		void PublishEditorSnapshot();
		void BuildGPUData();
		void RefreshLightingParams();
		bool EnsureCaptureResources(VansScene& scene, VansVKDevice& device, VansReflectionProbeLightCapture& lights);
		bool PrepareCaptureTarget(uint32_t baseMip);
		void DestroyCaptureResources();
		void DestroyCaptureWorkspace();
		bool CaptureFaceGPU(VansScene& scene, VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
			const VansReflectionProbeDesc& probe, size_t probeIndex, uint32_t face,
			const std::vector<VansRenderNode*>& nodes, const VansRenderBoundsIndex& meshBounds,
			const std::vector<VansReflectionTreeBatch>& treeBatches, const VansReflectionProbeTerrainDecals& terrainDecals,
			VansReflectionProbeGrassCapture& grass);
		bool ReadbackBakedProbe(VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
			size_t probeIndex, std::string& dds, std::string& error);
		bool CreatePrefilterResources(VansVKDevice& device);
		bool RecordPrefilterCapture(VansVKCommandBuffer& commandBuffer, uint32_t baseMip);
		// 作者配置与其派生 GPU 数据属于同一次发布；结构切换只交换完整状态。
		struct Configuration
		{
			std::vector<VansReflectionProbeDesc> m_Probes;
			Vans::VansAssetGuid m_SceneGuid;
			Vans::VansSceneReflectionProbeStreamingConfig m_Streaming;
			std::vector<Vans::VansSceneReflectionProbePartitionSettings> m_Partitions;
			Vans::VansSceneReflectionProbePartitionSettings m_PreviewPartition;
			std::filesystem::path m_ProjectRoot;
			Vans::VansDirectoryMount m_ContentMount;
			VansReflectionProbePlacementResult m_PlacementResult;
			ReflectionProbePlacementSettings m_PlacementSettings;
			ReflectionProbeLightingSettings m_LightingSettings;
			ReflectionProbeEditorState m_EditorState;
			ReflectionProbePlacementGrid m_PlacementGrid;
			std::vector<GeometryRegion> m_Regions;
			std::vector<ProbeGeometryError> m_GeometryErrors;
			std::string m_ScenePath;
		};
		struct RuntimeState
		{
			Configuration config;
			std::string m_PlacementError;
			std::vector<VansReflectionProbeGPU> m_GPUProbes;
			std::vector<ReflectionProbeBakeResult> m_BakeResults;
			ReflectionProbeBufferHeader m_Header;
			VansReflectionProbeSpatialIndex m_SpatialIndex;
			struct Slot
			{
				VansVKBuffer metadata, index;
				VansReflectionProbeStreaming::Pages pages;
				std::vector<uint32_t> indexWords;
				uint64_t revision = 0;
			};
			std::array<Slot, 2> m_Slots;
			uint64_t m_MetadataRevision = 0;
			uint64_t m_StreamPublication = 0;
			std::vector<VkDescriptorSet> m_GlobalDescriptorSets;
			std::shared_ptr<VansTexture> m_Neutral;
			std::unique_ptr<VansReflectionProbeStreaming> m_Streaming;
			std::unique_ptr<VansTexture> m_CaptureTexture;
			VkDevice m_Device = VK_NULL_HANDLE;
			VansComputeShader* m_PrefilterShader = nullptr;
			VkDescriptorSetLayout m_PrefilterLayout = VK_NULL_HANDLE;
			std::vector<VkDescriptorSet> m_PrefilterSets;
			std::vector<VkImageView> m_PrefilterMipViews;
			std::vector<VkImageView> m_PrefilterSourceViews;
			std::vector<uint32_t> m_PrefilterOffsets;
			VansGraphicsShader* m_CaptureGeometryShader = nullptr;
			VansGraphicsShader* m_CaptureClothShader = nullptr;
			VansGraphicsShader* m_CaptureTerrainShader = nullptr;
			VansGraphicsShader* m_CaptureTreeShader = nullptr;
			VansGraphicsShader* m_CaptureTreeBillboardShader = nullptr;
			VansGraphicsShader* m_CaptureGrassShader = nullptr;
			VansGraphicsShader* m_CaptureSkyShader = nullptr;
			VansVKImage m_CaptureDepthImage;
			VansVKBuffer m_CaptureCameraBuffer;
			VkDescriptorSetLayout m_CaptureDescriptorLayout = VK_NULL_HANDLE;
			VkDescriptorSet m_CaptureDescriptorSet = VK_NULL_HANDLE;
			VansVKRenderPass m_CaptureRenderPass;
			bool m_CaptureRenderPassCreated = false;
			std::vector<VkImageView> m_CaptureFaceViews;
			std::vector<VansFrameBuffer> m_CaptureFramebuffers;
			bool m_CaptureDepthCreated = false;
			bool m_CaptureCameraBufferCreated = false;
			uint32_t m_CaptureResolution = 1;
			uint32_t m_CaptureMipCount = 1;
		};
		std::unique_ptr<RuntimeState> m_State;
		std::shared_ptr<const EditorSnapshot> m_EditorSnapshot;
		std::shared_ptr<Vans::VansAsyncIO> m_ContentIO;
		Vans::VansDirectoryMount m_PackagedContentMount;
	};
}
