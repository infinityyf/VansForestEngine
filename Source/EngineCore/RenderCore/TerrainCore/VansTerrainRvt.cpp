#include "VansTerrainRvt.h"

#include "VansTerrainRvtFeedback.h"
#include "../VansShaderManager.h"
#include "../UpscalingCore/VansTemporalJitterSequence.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../Util/VansProfiler.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../../../EngineAssets/Shaders/Terrain/TerrainRvtLayout.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <unordered_map>

namespace VansGraphics
{
    namespace
    {
        constexpr uint32_t PhysicalPageCapacity = 256;
        constexpr uint32_t BuildBudget = 8;
        constexpr VkFormat PageFormat = VK_FORMAT_R8G8B8A8_UNORM;
        using TableHeader = std::array<uint32_t, 4>;

        struct BakePage
        {
            glm::vec2 uvOrigin;
            float uvStep;
            uint32_t slot;
        };
        static_assert(sizeof(BakePage) == 16);

        uint32_t PageOffset(uint32_t baseAxis, uint32_t axis)
        {
            return (baseAxis * baseAxis - axis * axis) * 4 / 3;
        }
    }

    VansTerrainRvt::~VansTerrainRvt()
    {
        if (!m_Device)
            return;
        ReleasePool();
        VkDevice device = m_Device->GetLogicDevice();
        for (auto& frame : m_Frames)
            frame.table.DestroyVulkanBuffer(device);
        VansVKImage::DestroyImageView(device, m_NeutralView);
        m_NeutralLease.reset();
    }

    bool VansTerrainRvt::Initialize(VansVKDevice& device, VkDescriptorSetLayout terrainLayout,
        const std::vector<VkDescriptorSet>& terrainSets, const Vans::VansTerrainAsset& asset,
        VansVKImage& placeholder)
    {
        m_Device = &device;
        m_Asset = &asset;
        m_Requested = asset.settings.rvt;
        m_TerrainLayout = terrainLayout;
        VkDevice logical = device.GetLogicDevice();
        if (placeholder.GetImage() == VK_NULL_HANDLE || placeholder.GetSampler() == VK_NULL_HANDLE ||
            placeholder.GetImageLayout() != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            return false;
        // Disabled tables never sample the cache. A view of the ready height
        // image keeps their array descriptors valid without another GPU submit.
        m_NeutralView = placeholder.CreateMipArrayView(logical, 0);
        if (m_NeutralView == VK_NULL_HANDLE)
            return false;
        m_NeutralSampler = placeholder.GetSampler();
        m_NeutralLease = placeholder.RetainNativeResources();

        m_Frames.resize(terrainSets.size());
        for (std::size_t i = 0; i < m_Frames.size(); ++i)
        {
            auto& frame = m_Frames[i];
            frame.terrainSet = terrainSets[i];
            if (!AllocateTable(frame, 0))
                return false;
            BindFrame(frame, false);
            const TableHeader disabled{};
            frame.table.UpdateMapped(disabled.data(), 0, sizeof(disabled));
        }
        return true;
    }

    void VansTerrainRvt::RequestSettings(const Vans::VansTerrainRvtSettings& settings)
    {
        std::lock_guard<std::mutex> lock(m_SettingsMutex);
        m_Requested = settings;
    }

    std::shared_ptr<const TerrainRvtDiagnostics> VansTerrainRvt::GetDiagnostics() const
    {
        return std::atomic_load(&m_Diagnostics);
    }

    bool VansTerrainRvt::AllocateTable(Frame& frame, std::size_t entries)
    {
        const VkDeviceSize bytes = sizeof(TableHeader) + entries * sizeof(uint32_t);
        if (frame.table.GetNativeBuffer() != VK_NULL_HANDLE && frame.table.GetBufferSize() >= bytes)
            return true;
        // 只有已退役的帧槽可以更换 descriptor 及其缓冲。
        VkDevice device = m_Device->GetLogicDevice();
        VansVKBuffer replacement;
        if (!replacement.CreatVulkanBuffer(device, bytes, VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
            !replacement.PersistentMap())
        {
            replacement.DestroyVulkanBuffer(device);
            return false;
        }
        frame.table.DestroyVulkanBuffer(device);
        frame.table = std::move(replacement);
        frame.tableRevision = 0;
        return true;
    }

    void VansTerrainRvt::BindFrame(Frame& frame, bool usePool)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const auto layout = usePool ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(frame.terrainSet, TERRAIN_RVT_ALBEDO_BINDING,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{usePool ? m_Albedo.GetSampler() : m_NeutralSampler,
                usePool ? m_Albedo.GetImageView() : m_NeutralView, layout}});
        descriptors->WriteImageDescriptor(frame.terrainSet, TERRAIN_RVT_SURFACE_BINDING,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{usePool ? m_Surface.GetSampler() : m_NeutralSampler,
                usePool ? m_Surface.GetImageView() : m_NeutralView, layout}});
        descriptors->WriteBufferDescriptor(frame.terrainSet, TERRAIN_RVT_PAGE_TABLE_BINDING,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{frame.table.GetNativeBuffer(), 0, frame.table.GetBufferSize()}});
        descriptors->CommitDescriptorUpdates();
        frame.bindsPool = usePool;
    }

    void VansTerrainRvt::ReleasePool()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_BakeSets);
        if (m_BakeLayout != VK_NULL_HANDLE)
        {
            descriptors->ReleaseDescriptorSetLayout(m_BakeLayout);
            m_BakeLayout = VK_NULL_HANDLE;
        }
        VkDevice device = m_Device->GetLogicDevice();
        m_Surface.DestroyVulkanImage(device);
        m_Albedo.DestroyVulkanImage(device);
    }

    bool VansTerrainRvt::AllocatePool()
    {
        if (!m_Slots.empty())
            return true;
        if (m_PoolAllocationFailed)
            return false;
        // 失败后保持直接路径，直到地形重建。连续帧不反复分配失败资源。
        m_PoolAllocationFailed = true;
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(m_Device->GetPhysicalDevice(), PageFormat, &properties);
        constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((properties.optimalTilingFeatures & required) != required)
            return false;

        VkDevice device = m_Device->GetLogicDevice();
        auto create = [&](VansVKImage& image)
        {
            return image.CreateVulkanImage(device, {TERRAIN_RVT_PAGE_EXTENT, TERRAIN_RVT_PAGE_EXTENT, 1},
                PageFormat, 1, PhysicalPageCapacity, VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_SAMPLE_COUNT_1_BIT,
                false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        };
        if (!create(m_Albedo) || !create(m_Surface))
        {
            ReleasePool();
            return false;
        }
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
        };
        m_Bake = VansShaderManager::Get().FindComputeShader("TerrainRvtBake");
        if (!m_Bake ||
            !descriptors->CreateDesciptorSetLayout(bindings, m_BakeLayout) ||
            !descriptors->AllocateDescriptorSet({m_BakeLayout}, m_BakeSets, VansDescriptorLifetimeRole::ScenePersistent) ||
            !m_Bake->GetComputePipeline(device, {m_BakeLayout, m_TerrainLayout}))
        {
            ReleasePool();
            return false;
        }
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(m_BakeSets.front(), 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE, m_Albedo.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->WriteImageDescriptor(m_BakeSets.front(), 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE, m_Surface.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();
        m_Slots.resize(PhysicalPageCapacity);
        m_PoolAllocationFailed = false;
        return true;
    }

    void VansTerrainRvt::Configure(float texelsPerMeter)
    {
        const float requested = m_Asset->settings.terrainSize * texelsPerMeter / TERRAIN_RVT_PAGE_SIZE;
        uint32_t axis = 1;
        uint32_t mipCount = 1;
        while (axis < requested && axis < TERRAIN_RVT_MAX_BASE_AXIS)
        {
            axis *= 2;
            ++mipCount;
        }
        if (axis == m_BaseAxis)
            return;
        m_BaseAxis = axis;
        m_MipCount = mipCount;
        m_Table.resize(PageOffset(axis, 1) + 1);
        ResetMappings();
    }

    void VansTerrainRvt::ResetMappings()
    {
        std::fill(m_Table.begin(), m_Table.end(), 0u);
        std::fill(m_Slots.begin(), m_Slots.end(), Slot{});
        ++m_Revision;
        ++m_Generation;
    }

    void VansTerrainRvt::BeginFrame(uint32_t slot)
    {
        FinishFrame(false);
        auto& frame = m_Frames.at(slot);
        if (frame.bindsPool && !m_PoolReady)
            BindFrame(frame, false);
        const TableHeader disabled{};
        frame.table.UpdateMapped(disabled.data(), 0, sizeof(disabled));
    }

    void VansTerrainRvt::InvalidateWeights(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
    {
        const glm::vec2 sourceSize(m_Asset->width, m_Asset->height);
        const glm::vec2 low = (glm::vec2(x, y) - glm::vec2(1.0f)) / sourceSize;
        const glm::vec2 high = (glm::vec2(x + width, y + height) + glm::vec2(1.0f)) / sourceSize;
        bool changed = false;
        for (auto& slot : m_Slots)
        {
            if (!slot.occupied)
                continue;
            const Page& page = slot.page;
            const float axis = static_cast<float>(m_BaseAxis >> page.mip);
            const float guard = static_cast<float>(TERRAIN_RVT_GUARD_SIZE) / TERRAIN_RVT_PAGE_SIZE;
            const glm::vec2 origin(page.x, page.z);
            const glm::vec2 minUv = (origin - glm::vec2(guard)) / axis;
            const glm::vec2 maxUv = (origin + glm::vec2(1.0f + guard)) / axis;
            if (minUv.x >= high.x || maxUv.x <= low.x || minUv.y >= high.y || maxUv.y <= low.y)
                continue;
            m_Table[page.index] = 0;
            slot.occupied = false;
            changed = true;
        }
        if (changed)
            ++m_Revision;
    }

    std::vector<VansTerrainRvt::Request> VansTerrainRvt::PrioritizeRequests(
        const VansTerrainRvtDemand& demand) const
    {
        VANS_PROFILE_SCOPE("Terrain RVT::BaseRequests", Vans::ProfileCategory::RenderPrepare);
        std::unordered_map<uint32_t, Request> requested;
        const auto request = [&](uint32_t mip, uint32_t x, uint32_t z, uint32_t pixels)
        {
            if (mip >= m_MipCount || pixels == 0)
                return;
            const uint32_t axis = m_BaseAxis >> mip;
            if (x >= axis || z >= axis)
                return;
            const uint32_t index = PageOffset(m_BaseAxis, axis) + z * axis + x;
            auto [entry, inserted] = requested.try_emplace(index, Request{{index, mip, x, z}, pixels});
            if (!inserted)
                entry->second.pixels = std::max(entry->second.pixels, pixels);
        };
        // Keep a whole-terrain fallback through cold starts and feedback latency.
        request(m_MipCount - 1, 0, 0, (std::numeric_limits<uint32_t>::max)());
        if (demand.axis == m_BaseAxis)
            for (const auto& page : demand.Pages())
                request(page.mip, page.x, page.z, page.pixels);
        std::vector<Request> result;
        result.reserve(requested.size());
        for (const auto& entry : requested)
            result.push_back(entry.second);
        const auto count = std::min(result.size(), m_Slots.size());
        std::partial_sort(result.begin(), result.begin() + count, result.end(), [](const Request& a, const Request& b)
        {
            return a.pixels != b.pixels ? a.pixels > b.pixels : a.page.index < b.page.index;
        });
        result.resize(count);
        return result;
    }

    void VansTerrainRvt::WriteTable(Frame& frame)
    {
        if (frame.tableRevision != m_Revision)
        {
            frame.table.UpdateMapped(m_Table.data(), sizeof(TableHeader),
                m_Table.size() * sizeof(uint32_t));
            frame.tableRevision = m_Revision;
        }
        const TableHeader header{m_BaseAxis, m_MipCount, 0, 0};
        frame.table.UpdateMapped(header.data(), 0, sizeof(header));
    }

    void VansTerrainRvt::Record(VansVKCommandBuffer& command, uint32_t slot,
        const VansTerrainRvtDemand& demand)
    {
        Vans::VansTerrainRvtSettings settings;
        {
            std::lock_guard<std::mutex> lock(m_SettingsMutex);
            settings = m_Requested;
        }
        auto& frame = m_Frames.at(slot);
        auto diagnostics = std::make_shared<TerrainRvtDiagnostics>();
        diagnostics->frameIndex = m_Device->GetFrameRecordingSerial();
        diagnostics->worldSize = m_Asset->settings.terrainSize;
        diagnostics->requested = settings.enabled;
        m_PendingDiagnostics = diagnostics;
        if (!settings.enabled)
            return;
        if (!Vans::ValidateTerrainRvtSettings(settings) || !AllocatePool())
        {
            diagnostics->message = "Terrain RVT resources or settings are unavailable. Using direct material evaluation.";
            return;
        }
        Configure(settings.texelsPerMeter);
        const auto oldBuffer = frame.table.GetNativeBuffer();
        if (!AllocateTable(frame, m_Table.size()))
        {
            diagnostics->message = "Terrain RVT page table allocation failed. Using direct material evaluation.";
            return;
        }
        if (!frame.bindsPool || frame.table.GetNativeBuffer() != oldBuffer)
            BindFrame(frame, true);

        const auto requests = PrioritizeRequests(demand);
        const uint64_t frameIndex = diagnostics->frameIndex;
        const uint64_t retentionFrames = std::max(1, VansTemporalJitterSequence::CalculatePhaseCount(
            m_Device->GetRenderWidth(), m_Device->GetUpscalerOutputExtent().width)) +
            m_Device->GetConfiguredFramesInFlight();
        for (const auto& request : requests)
        {
            const uint32_t slotPlusOne = m_Table[request.page.index];
            if (slotPlusOne)
            {
                auto& physical = m_Slots[slotPlusOne - 1];
                physical.lastRequested = frameIndex;
                physical.latestPixels = request.pixels;
                if (request.pixels >= physical.peakPixels || frameIndex - physical.peakFrame >= retentionFrames)
                {
                    physical.peakPixels = request.pixels;
                    physical.peakFrame = frameIndex;
                }
            }
        }
        const auto recentBenefit = [&](const Slot& physical)
        {
            if (frameIndex - physical.lastRequested >= retentionFrames)
                return 0u;
            return frameIndex - physical.peakFrame < retentionFrames
                ? physical.peakPixels : physical.latestPixels;
        };

        std::vector<BakePage> builds;
        builds.reserve(BuildBudget);
        for (const auto& request : requests)
        {
            const Page& page = request.page;
            if (m_Table[page.index])
                continue;
            if (builds.size() == BuildBudget)
            {
                diagnostics->pages.push_back({page.mip, page.x, page.z, 0, TerrainRvtPageState::Queued, true});
                ++diagnostics->queued;
                continue;
            }
            auto chosen = std::min_element(m_Slots.begin(), m_Slots.end(), [&](const Slot& a, const Slot& b)
            {
                if (a.occupied != b.occupied)
                    return !a.occupied;
                const bool pinnedA = a.occupied && a.lastRequested == frameIndex;
                const bool pinnedB = b.occupied && b.lastRequested == frameIndex;
                if (pinnedA != pinnedB)
                    return !pinnedA;
                if (recentBenefit(a) != recentBenefit(b))
                    return recentBenefit(a) < recentBenefit(b);
                return a.lastRequested < b.lastRequested;
            });
            if (chosen->occupied && chosen->lastRequested == frameIndex)
                break;
            // A full cache admits only a stronger measured demand. Keep equal
            // transient requests from cycling through the temporal-jitter
            // footprint. Expired pages remain immediately replaceable, while
            // rejected Base requests retain the existing direct-material path.
            if (chosen->occupied && request.pixels <= recentBenefit(*chosen))
            {
                diagnostics->pages.push_back({page.mip, page.x, page.z, 0, TerrainRvtPageState::Queued, true});
                ++diagnostics->queued;
                continue;
            }
            const auto physicalSlot = static_cast<uint32_t>(chosen - m_Slots.begin());
            if (chosen->occupied)
            {
                m_Table[chosen->page.index] = 0;
                ++diagnostics->evicted;
            }
            *chosen = {page, frameIndex, true, request.pixels, request.pixels, frameIndex};
            m_Table[page.index] = physicalSlot + 1;
            const float axis = static_cast<float>(m_BaseAxis >> page.mip);
            builds.push_back({glm::vec2(page.x, page.z) / axis,
                1.0f / (axis * TERRAIN_RVT_PAGE_SIZE), physicalSlot});
        }
        if (!builds.empty())
        {
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Terrain RVT Bake");
            ++m_Revision;
            for (auto* image : {&m_Albedo, &m_Surface})
            {
                if (!m_PoolReady)
                {
                    image->SetImageMemoryBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        {image->GetImage(), 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
                    command.ClearColorImage(*image, VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{}, PhysicalPageCapacity);
                }
                const VkAccessFlags priorAccess = m_PoolReady
                    ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
                image->SetImageMemoryBarrier(command,
                    m_PoolReady ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    {image->GetImage(), priorAccess,
                        VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
            }
            m_TransitionRecorded = true;
            const std::vector<VkDescriptorSet> sets{m_BakeSets.front(), frame.terrainSet};
            constexpr uint32_t groups = (TERRAIN_RVT_PAGE_EXTENT + 7) / 8;
            for (const auto& bake : builds)
                command.DispatchCompute(*m_Bake, groups, groups, 1, sets, &bake, sizeof(bake));

            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT |
                (m_PoolReady ? 0u : VK_ACCESS_TRANSFER_WRITE_BIT);
            ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                (m_PoolReady ? 0u : VK_PIPELINE_STAGE_TRANSFER_BIT),
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {ready}, {}, {});
        }
        WriteTable(frame);
        diagnostics->effective = true;
        diagnostics->built = static_cast<uint32_t>(builds.size());
        diagnostics->generation = m_Generation;
        diagnostics->basePagesPerAxis = m_BaseAxis;
        diagnostics->mipCount = m_MipCount;
        diagnostics->capacity = static_cast<uint32_t>(m_Slots.size());
        diagnostics->allocatedBytes = m_Albedo.GetAllocationSize() + m_Surface.GetAllocationSize();
        for (const auto& table : m_Frames)
            diagnostics->allocatedBytes += table.table.GetAllocationSize();
        for (uint32_t physicalSlot = 0; physicalSlot < m_Slots.size(); ++physicalSlot)
        {
            const auto& page = m_Slots[physicalSlot];
            if (page.occupied)
                diagnostics->pages.push_back({page.page.mip, page.page.x, page.page.z,
                    physicalSlot, TerrainRvtPageState::Ready, page.lastRequested == frameIndex, true});
        }
    }

    void VansTerrainRvt::DisableForFrame(uint32_t slot, const char* message)
    {
        auto& frame = m_Frames.at(slot);
        const TableHeader disabled{};
        frame.table.UpdateMapped(disabled.data(), 0, sizeof(disabled));
        frame.tableRevision = 0;
        if (frame.bindsPool)
            BindFrame(frame, false);
        if (m_PendingDiagnostics)
        {
            m_PendingDiagnostics->effective = false;
            m_PendingDiagnostics->message = message;
        }
        // Already recorded bakes still finish normally. Only this frame's
        // consumer is disabled; its resource lifetime and cache remain valid.
    }

    void VansTerrainRvt::FinishFrame(bool accepted)
    {
        if (!m_PendingDiagnostics)
            return;
        if (accepted)
        {
            m_PoolReady = m_PoolReady || m_TransitionRecorded;
            std::atomic_store(&m_Diagnostics, std::shared_ptr<const TerrainRvtDiagnostics>(m_PendingDiagnostics));
        }
        else if (m_TransitionRecorded)
        {
            // 部分提交失败时无法安全复用旧内容。下一帧按空缓存重新发布。
            m_PoolReady = false;
            ResetMappings();
        }
        m_PendingDiagnostics.reset();
        m_TransitionRecorded = false;
    }
}
