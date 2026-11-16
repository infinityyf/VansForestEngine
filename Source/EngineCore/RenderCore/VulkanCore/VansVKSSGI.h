#pragma once

#include "VansVKBuffer.h"
#include "../GICore/VansSSGIHistory.h"
#include "../GICore/VansSSGIParameters.h"
#include "../GICore/VansGIFrameWork.h"
#include "../VansRenderRuntimeConfig.h"
#include <array>
#include <vector>
#include <memory>

namespace VansGraphics
{
    class VansComputeShader;
    class VansGIMemoryPublication;
    class VansVKDevice;
    class VansRuntimeRenderTextureManager;

    // SSGI 的分辨率相关资源和历史；纹理分配仍归既有运行时注册表所有。
    struct VansVKSSGI
    {
        static constexpr const char* TextureResult = "Runtime.SSGI.Result";
        static constexpr const char* TextureSplitReferenceRaw = "Runtime.SSGI.SplitReferenceRaw";
        static constexpr const char* TextureProbeCacheRadiance = "Runtime.SSGI.ProbeCacheRadiance";
        static constexpr const char* TextureDirectionalRadianceB = "Runtime.SSGI.DirectionalRadianceB";
        static constexpr const char* TextureDirectionalIdentityA = "Runtime.SSGI.DirectionalIdentityA";
        static constexpr const char* TextureDirectionalIdentityB = "Runtime.SSGI.DirectionalIdentityB";
        static constexpr const char* TexturePartitionRadiance = "Runtime.SSGI.PartitionRadiance";
        static constexpr const char* TexturePartitionLeaves = "Runtime.SSGI.PartitionLeaves";
        static constexpr const char* TextureProbeCacheSurface = "Runtime.SSGI.ProbeCacheSurface";
        static constexpr const char* TextureFilterResult = "Runtime.SSGI.FilterResult";
        static constexpr const char* TextureTemporalA = "Runtime.SSGI.TemporalA";
        static constexpr const char* TextureTemporalB = "Runtime.SSGI.TemporalB";
        static constexpr const char* TextureMomentsA = "Runtime.SSGI.MomentsA";
        static constexpr const char* TextureMomentsB = "Runtime.SSGI.MomentsB";
        static constexpr const char* TextureSurfaceHistoryA = "Runtime.SSGI.SurfaceHistoryA";
        static constexpr const char* TextureSurfaceHistoryB = "Runtime.SSGI.SurfaceHistoryB";
        static constexpr const char* TextureAtrousA = "Runtime.SSGI.AtrousA";

        void Initialize(VansVKDevice& device, VansVKCommandBuffer& command,
            VansRuntimeRenderTextureManager& textures, const VansGISettings& gi, uint32_t width, uint32_t height,
            bool publishMemory=true);
        void CommitReplacement(VkDevice device,VansVKSSGI& candidate,
            VansRuntimeRenderTextureManager& candidateTextures,VansRuntimeRenderTextureManager& textures);
        void Destroy(VkDevice device, VansRuntimeRenderTextureManager& textures);
        void RefreshMemory(const VansRuntimeRenderTextureManager& textures) const;
        static glm::uvec2 SplitReconstructGroups(uint32_t width,uint32_t height);
        static VkDeviceSize SplitReconstructMaskBytes(uint32_t width,uint32_t height);
        void BeginDirectionalStats(uint32_t slot, uint64_t serial);
        void ReadDirectionalStats(uint32_t slot, uint64_t serial, VansSSGIFrameWork& work);
        void RecordLightingHistory(VansVKCommandBuffer& command, uint32_t slot,
            const VansSSGIHistoryFrameInput& input, const VansVKBuffer& probeLighting);
        // These slots hold either full directional radiance or partition guide luminance.
        const char* ProbeHistoryTexture(uint32_t index) const
        { return directional && index ? TextureDirectionalRadianceB : TextureProbeCacheRadiance; }
        static const char* IdentityTexture(uint32_t index)
        { return index ? TextureDirectionalIdentityB : TextureDirectionalIdentityA; }
        static const char* SurfaceHistoryTexture(uint32_t index)
        { return index ? TextureSurfaceHistoryB : TextureSurfaceHistoryA; }

        static constexpr uint32_t DirectionalTileSize=16u, DirectionalCount=64u;
        static constexpr VkDeviceSize WorldDemandHeaderBytes=4u*sizeof(uint32_t);
        static constexpr VkDeviceSize WorldDemandIndirectOffset=sizeof(uint32_t);
        static constexpr uint32_t GuideRootCount=16u;
        static constexpr uint32_t DirectionalStatisticsWordCount=16u;
        static constexpr uint32_t ComparisonWordCount=16u;
        struct ReconstructionComparisonTotals
        {
            uint64_t resourceCommitGeneration=0,retiredFrames=0,frames=0,firstFrameSerial=0,lastFrameSerial=0;
            std::array<uint64_t,4> pixelChecks{},statMismatch{};
            uint64_t identityMismatchFrames=0,incompleteFrames=0;
            float maximumRGBAbsoluteError=0.f;
            uint32_t maximumRGBHalfUlp=0,maximumPositiveConfidenceHalfUlp=0;
        };
        const ReconstructionComparisonTotals& GetReconstructionComparisonTotals() const { return m_ComparisonTotals; }
        bool directional=false;
        bool partitioned=false;
        bool splitReconstruction=false,splitValidationEnabled=false;
        glm::uvec2 splitReconstructGroups{};
        VkDeviceSize splitReconstructMaskBytes=0;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> splitFallbackMasks,splitReferenceStats;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> splitComparisonStats;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> worldDemandLists;
        uint64_t reconstructionRecordedFrame=0;
        uint32_t reconstructionRecordedSlot=UINT32_MAX;
        VkSampler directionalIdentitySampler=VK_NULL_HANDLE;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> directionalStats;

        VansSSGIHistory history;
        VansVKBuffer params;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> temporalParams;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> lightingInputs;
        std::array<VansVKBuffer, 2> lightingResponses;
        VansComputeShader* shader = nullptr;
        VansComputeShader* worldFallbackShader = nullptr;
        VansComputeShader* referenceReconstructShader = nullptr;
        VansComputeShader* reconstructCompareShader = nullptr;
        VkDescriptorSetLayout reconstructCompareLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> reconstructCompareSets;
        VansComputeShader* probeCacheShader = nullptr;
        VansComputeShader* nearTraceShader = nullptr;
        VansComputeShader* temporalShader = nullptr;
        VansComputeShader* atrousShader = nullptr;
        VansComputeShader* filteredCoverageShader = nullptr;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkDescriptorSetLayout probeCacheLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout temporalLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout atrousLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> sets;
        std::vector<VkDescriptorSet> splitReferenceSets;
        // Cache/Temporal/Atrous 都按 frame slot * 2 + 写入目标索引。
        std::vector<VkDescriptorSet> probeCacheSets;
        std::vector<VkDescriptorSet> temporalSets;
        std::vector<VkDescriptorSet> atrousSets;
    private:
        VansComputeShader* m_LightingHistoryShader = nullptr;
        VkDescriptorSetLayout m_LightingHistoryLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_LightingHistorySets;
        void RetireReconstructionComparison(uint32_t slot,uint64_t serial,const VansSSGIFrameWork& work);
        ReconstructionComparisonTotals m_ComparisonTotals;
        glm::uvec2 m_ComparisonExtent{};
        std::array<uint64_t,VansCommandRecordingConfig::MaximumFramesInFlight> m_ComparisonConsumedSerial{};
        std::array<bool,VansCommandRecordingConfig::MaximumFramesInFlight> m_ComparisonHasConsumed{};
        std::shared_ptr<VansGIMemoryPublication> m_MemoryPublication;
    };
}
