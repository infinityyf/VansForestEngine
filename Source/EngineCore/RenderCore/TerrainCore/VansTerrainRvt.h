#pragma once

#include "VansTerrainRvtDiagnostics.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"
#include "../../TerrainCore/VansTerrainAsset.h"

#include <cstddef>
#include <memory>
#include <mutex>

namespace VansGraphics
{
    class VansComputeShader;
    class VansVKCommandBuffer;
    class VansVKDevice;
    struct VansTerrainRvtDemand;

    class VansTerrainRvt final
    {
    public:
        VansTerrainRvt() = default;
        ~VansTerrainRvt();
        VansTerrainRvt(const VansTerrainRvt&) = delete;
        VansTerrainRvt& operator=(const VansTerrainRvt&) = delete;

        bool Initialize(VansVKDevice& device, VkDescriptorSetLayout terrainLayout,
            const std::vector<VkDescriptorSet>& terrainSets, const Vans::VansTerrainAsset& asset,
            VansVKImage& placeholder);
        void RequestSettings(const Vans::VansTerrainRvtSettings& settings);
        std::shared_ptr<const TerrainRvtDiagnostics> GetDiagnostics() const;

        void BeginFrame(uint32_t slot);
        void InvalidateWeights(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
        void Record(VansVKCommandBuffer& command, uint32_t slot, const VansTerrainRvtDemand& demand);
        void DisableForFrame(uint32_t slot, const char* message);
        void FinishFrame(bool accepted);
        TerrainRvtDiagnostics* PendingDiagnostics() { return m_PendingDiagnostics.get(); }
        VansVKImage* GetPhysicalImage(bool surface)
        {
            return m_PoolReady ? (surface ? &m_Surface : &m_Albedo) : nullptr;
        }

    private:
        struct Frame
        {
            VkDescriptorSet terrainSet = VK_NULL_HANDLE;
            VansVKBuffer table;
            uint64_t tableRevision = 0;
            bool bindsPool = false;
        };

        struct Page
        {
            uint32_t index;
            uint32_t mip;
            uint32_t x;
            uint32_t z;
        };

        struct Slot
        {
            Page page{};
            uint64_t lastRequested = 0;
            bool occupied = false;
            uint32_t latestPixels = 0;
            uint32_t peakPixels = 0;
            uint64_t peakFrame = 0;
        };

        struct Request
        {
            Page page;
            uint32_t pixels;
        };

        bool AllocateTable(Frame& frame, std::size_t entries);
        void BindFrame(Frame& frame, bool usePool);
        bool AllocatePool();
        void ReleasePool();
        void Configure(float texelsPerMeter);
        void ResetMappings();
        std::vector<Request> PrioritizeRequests(const VansTerrainRvtDemand& demand) const;
        void WriteTable(Frame& frame);

        VansVKDevice* m_Device = nullptr;
        const Vans::VansTerrainAsset* m_Asset = nullptr;
        VkDescriptorSetLayout m_TerrainLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_BakeLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_BakeSets;
        VansComputeShader* m_Bake = nullptr;
        std::vector<Frame> m_Frames;
        VkImageView m_NeutralView = VK_NULL_HANDLE;
        VkSampler m_NeutralSampler = VK_NULL_HANDLE;
        VansVKResourceLifetime::Lease m_NeutralLease;
        VansVKImage m_Albedo;
        VansVKImage m_Surface;
        std::vector<Slot> m_Slots;
        std::vector<uint32_t> m_Table;
        uint32_t m_BaseAxis = 0;
        uint32_t m_MipCount = 0;
        uint64_t m_Revision = 1;
        uint64_t m_Generation = 0;
        bool m_PoolReady = false;
        bool m_TransitionRecorded = false;
        bool m_PoolAllocationFailed = false;
        std::mutex m_SettingsMutex;
        Vans::VansTerrainRvtSettings m_Requested;
        std::shared_ptr<TerrainRvtDiagnostics> m_PendingDiagnostics;
        std::shared_ptr<const TerrainRvtDiagnostics> m_Diagnostics;
    };
}
