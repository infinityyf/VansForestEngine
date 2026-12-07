#pragma once

#include "VansVKBuffer.h"
#include "../GICore/VansSSGIHistory.h"
#include "../GICore/VansSSGIParameters.h"
#include "../GICore/VansGIFrameWork.h"
#include "../VansRenderRuntimeConfig.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIClipmapLayout.h"
#include <array>
#include <cstddef>
#include <vector>
#include <memory>

namespace VansGraphics
{
    class VansComputeShader;
    class VansGIMemoryPublication;
    class VansVKDevice;
    class VansTexture;
    class VansVKImage;

    // SSGI owns its resolution-dependent images, buffers, and history.
    struct VansVKSSGI
    {
        enum class Image : std::size_t
        {
            Result, SplitReferenceRaw, ProbeCacheRadiance, DirectionalRadianceB, DirectionalIdentityA, DirectionalIdentityB,
            PartitionRadiance, PartitionLeaves, ProbeCacheSurface, FilterResult, TemporalA,
            TemporalB, SurfaceHistoryA, SurfaceHistoryB, AtrousA,
            ClipmapDirectionA, ClipmapDirectionB, ClipmapFilteredDirections, ClipmapBaseline, Count
        };

        VansVKSSGI();
        ~VansVKSSGI();
        VansVKImage* GetImage(Image image) const;
        VansVKImage* RecordedLightingImage() const;
        VansVKImage* PublishedLightingImage() const;
        static const char* ImageName(Image image);

        struct ProgramSelection
        {
            VansComputeShader* shader=nullptr;
            VansComputeShader* referenceReconstructShader=nullptr;
            bool irradianceWorldFallback=false;
        };
        ProgramSelection PrepareProgramSelection(const VansGISettings& settings) const;
        void CommitProgramSelection(const ProgramSelection& selection) noexcept;

        void Initialize(VansVKDevice& device, VansVKCommandBuffer& command,
            const VansGISettings& gi, uint32_t width, uint32_t height, bool publishMemory = true);
        void CommitReplacement(VansVKDevice& device, VansVKSSGI& candidate);
        void Destroy(VkDevice device);
        static glm::uvec2 SplitReconstructGroups(uint32_t width,uint32_t height);
        static VkDeviceSize SplitReconstructMaskBytes(uint32_t width,uint32_t height);
        void BeginSamplingStats(uint32_t slot, uint64_t serial);
        void ReadSamplingStats(uint32_t slot, uint64_t serial, VansSSGIFrameWork& work);
        void RecordLightingHistory(VansVKCommandBuffer& command, uint32_t slot,
            const VansSSGIHistoryFrameInput& input, const VansVKBuffer& probeLighting);
        // FixedWorld stores directional history here; Clipmap stores its DDGI baseline.
        // Clipmap angular observations are owned by ClipmapDirectionImage.
        Image ProbeHistoryImage(uint32_t index) const
        { return !directional?Image::ClipmapBaseline:index?Image::DirectionalRadianceB:Image::ProbeCacheRadiance; }
        static Image IdentityImage(uint32_t index)
        { return index ? Image::DirectionalIdentityB : Image::DirectionalIdentityA; }
        static Image SurfaceHistoryImage(uint32_t index)
        { return index ? Image::SurfaceHistoryB : Image::SurfaceHistoryA; }
        static Image ClipmapDirectionImage(uint32_t index)
        { return index ? Image::ClipmapDirectionB : Image::ClipmapDirectionA; }

        static constexpr uint32_t DirectionalTileSize=16u, DirectionalCount=64u;
        static constexpr VkDeviceSize WorldDemandHeaderBytes=4u*sizeof(uint32_t);
        static constexpr VkDeviceSize WorldDemandIndirectOffset=sizeof(uint32_t);
        static constexpr uint32_t GuideRootCount=16u;
        static constexpr uint32_t DirectionalStatisticsWordCount=16u;
        static constexpr uint32_t ClipmapStatisticsWordCount=SSGI_CLIPMAP_STATISTICS_WORDS;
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
        bool irradianceWorldFallback=false;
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
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> clipmapStats;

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
        VansComputeShader* clipmapFilterShader = nullptr;
        VansComputeShader* filteredCoverageShader = nullptr;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkDescriptorSetLayout probeCacheLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout temporalLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout atrousLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout clipmapFilterLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> sets;
        std::vector<VkDescriptorSet> splitReferenceSets;
        // Cache/Temporal/Atrous 都按 frame slot * 2 + 写入目标索引。
        std::vector<VkDescriptorSet> probeCacheSets;
        std::vector<VkDescriptorSet> temporalSets;
        std::vector<VkDescriptorSet> atrousSets;
        std::vector<VkDescriptorSet> clipmapFilterSets;
    private:
        VansVKSSGI& operator=(VansVKSSGI&&);

        std::array<std::unique_ptr<VansTexture>, static_cast<std::size_t>(Image::Count)> m_Images;
        void RefreshMemory() const;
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
