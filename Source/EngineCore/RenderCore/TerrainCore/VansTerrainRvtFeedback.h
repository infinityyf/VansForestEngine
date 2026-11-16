#pragma once

#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"

#include <cstdint>
#include <vector>

namespace VansGraphics
{
    class VansVKCommandBuffer;
    class VansVKDevice;
    class VansComputeShader;
    struct TerrainRvtDiagnostics;

    struct VansTerrainRvtRequest
    {
        uint32_t mip, x, z, pixels;
    };

    struct VansTerrainRvtDemand
    {
        uint32_t axis = 0;
        const std::vector<VansTerrainRvtRequest>* pages = nullptr;
        const std::vector<VansTerrainRvtRequest>& Pages() const
        {
            static const std::vector<VansTerrainRvtRequest> empty;
            return pages ? *pages : empty;
        }
    };

    // The frame-context ring owns GPU completion. A request slot is read only
    // when that context retires, never by waiting for the feedback dispatch.
    class VansTerrainRvtFeedback final
    {
    public:
        explicit VansTerrainRvtFeedback(VansVKDevice& device);
        ~VansTerrainRvtFeedback();
        VansTerrainRvtFeedback(const VansTerrainRvtFeedback&) = delete;
        VansTerrainRvtFeedback& operator=(const VansTerrainRvtFeedback&) = delete;

        void ConsumeRetired(uint32_t slot, uint64_t sceneEpoch);
        bool Prepare(VansVKCommandBuffer& command, uint32_t slot, VansVKImage& receiver,
            VansVKImage& position, VkDeviceSize coverageBytes);
        void Record(VansVKCommandBuffer& command, uint32_t slot, VansVKImage& receiver,
            VansVKImage& position, float worldSize, float inverseFocal, float baseMipBias,
            uint32_t baseAxis, uint32_t pcgAxis, const std::vector<uint32_t>& pcgCoverage,
            uint64_t coverageGeneration, uint64_t sceneEpoch);
        void FinishFrame(uint32_t slot, bool accepted);
        void ResetDemand();
        void AppendDiagnostics(TerrainRvtDiagnostics& diagnostics) const;
        VansTerrainRvtDemand BaseDemand() const { return {m_BaseAxis, &m_Base}; }
        VansTerrainRvtDemand PcgDemand(uint32_t axis, uint64_t generation) const
        {
            return axis == m_PcgAxis && generation == m_CoverageGeneration
                ? VansTerrainRvtDemand{m_PcgAxis, &m_Pcg} : VansTerrainRvtDemand{};
        }
        std::vector<VansVKImage*> PreviewImages();

    private:
        struct Frame
        {
            VansVKBuffer output;
            VansVKBuffer readback;
            VansVKBuffer coverage;
            VansVKImage preview;
            uint64_t serial = 0;
            uint64_t sceneEpoch = 0;
            uint64_t coverageGeneration = 0;
            uint64_t uploadedCoverageGeneration = UINT64_MAX;
            uint64_t preparedSerial = 0;
            VkExtent3D sourceExtent{};
            uint32_t baseAxis = 0;
            uint32_t pcgAxis = 0;
            bool recorded = false;
            bool submitted = false;
            bool previewReady = false;
        };

        VansVKDevice& m_Device;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        VansComputeShader* m_Shader = nullptr;
        std::vector<VkDescriptorSet> m_Sets;
        std::vector<Frame> m_Frames;
        std::vector<VansTerrainRvtRequest> m_Base;
        std::vector<VansTerrainRvtRequest> m_Pcg;
        uint64_t m_LatestSerial = 0;
        uint64_t m_CoverageGeneration = 0;
        uint32_t m_BaseAxis = 0;
        uint32_t m_PcgAxis = 0;
        uint32_t m_BaseDropped = 0;
        uint32_t m_PcgDropped = 0;
        bool m_HasPreview = false;
    };
}
