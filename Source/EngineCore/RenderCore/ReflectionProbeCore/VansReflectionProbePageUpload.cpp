#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansReflectionProbePageUpload.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKMemoryManager.h"
#include "../VulkanCore/VansVKSampler.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <cstring>

namespace VansGraphics
{
    struct VansReflectionProbePageSampler
    {
        VkDevice device = VK_NULL_HANDLE;
        VkSampler handle = VK_NULL_HANDLE;
        ~VansReflectionProbePageSampler()
        {
            if (handle) vkDestroySampler(device, handle, nullptr);
        }
    };

    VansReflectionProbeStreamPage::~VansReflectionProbeStreamPage()
    {
        for (auto& view : m_PreviewViews) VansVKImage::DestroyImageView(m_Device, view);
        if (m_Image.HasResources()) m_Image.DestroyVulkanImage(m_Device);
        if (m_Allocation)
        {
            m_Allocation->released.store(true, std::memory_order_release);
            // Observing the byte change also observes that the retired slot is reusable.
            m_Allocation->totalBytes->fetch_sub(m_Allocation->bytes, std::memory_order_release);
        }
    }

    VkImageView VansReflectionProbeStreamPage::PreviewFaceView(uint32_t layer, uint32_t mip)
    {
        if (!m_Ready) return VK_NULL_HANDLE;
        const auto& image = m_Image.GetImageCreateInfo();
        if (layer >= image.arrayLayers || mip >= image.mipLevels) return VK_NULL_HANDLE;
        const size_t key = layer * image.mipLevels + mip;
        if (m_PreviewViews.size() <= key) m_PreviewViews.resize(key + 1, VK_NULL_HANDLE);
        auto& view = m_PreviewViews[key];
        if (!view) view = m_Image.CreateLayerMipView(m_Device, layer, mip);
        return view;
    }

    bool VansReflectionProbeStreamPage::AcceptCube(uint32_t layer, VansReflectionProbeReadResult&& content)
    {
        if (m_Cancelled || m_Ready || layer < m_Cursor.cube || layer >= m_Cubes.size() ||
            m_Cubes[layer] || content.status != VansReflectionProbeReadStatus::Ready || !content.buffer ||
            content.cube.resolution != m_Image.GetImageDimension().width ||
            content.cube.mipCount != m_Image.GetImageCreateInfo().mipLevels ||
            content.buffer.Size() != m_CubeBytes + VansReflectionProbeCache::HeaderBytes ||
            content.cube.texels.size() != m_CubeBytes ||
            content.cube.texels.data() != content.buffer.Data() + VansReflectionProbeCache::HeaderBytes)
            return false;
        m_Cubes[layer] = std::move(content.buffer);
        content.cube = {};
        return true;
    }

    void VansReflectionProbeStreamPage::Cancel()
    {
        if (m_Ready) return;
        m_Cancelled = true;
        m_Cubes.clear();
    }

    VkDescriptorImageInfo VansReflectionProbeStreamPage::Descriptor()
    {
        if (!m_Ready) return {};
        return {m_Sampler->handle, m_Image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }

    VansReflectionProbePageUpload::~VansReflectionProbePageUpload()
    {
        // 此对象随设备关闭。切场或取消只撤销请求，仍由后续 Poll 退役在途页。
        if (m_InFlight)
        {
            vkWaitForFences(m_Device.GetLogicDevice(), 1, &m_Fence, VK_TRUE, UINT64_MAX);
            m_InFlight.reset();
        }
        ReleaseScratch();
    }

    std::shared_ptr<VansReflectionProbePageSampler> VansReflectionProbePageUpload::GetSampler(uint32_t mipCount)
    {
        if (auto existing = m_Samplers[mipCount].lock()) return existing;
        auto sampler = std::make_shared<VansReflectionProbePageSampler>();
        sampler->device = m_Device.GetLogicDevice();
        if (!VansVKSampler::CreateSampler(sampler->device, sampler->handle,
            VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0.0f, VK_FALSE, 0.0f, VK_FALSE,
            VK_COMPARE_OP_NEVER, 0.0f, static_cast<float>(mipCount - 1u),
            VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK, VK_FALSE)) return {};
        m_Samplers[mipCount] = sampler;
        return sampler;
    }

    std::shared_ptr<VansReflectionProbeStreamPage> VansReflectionProbePageUpload::Allocate(
        uint32_t resolution, uint32_t cubeCount, VkDeviceSize availableBytes, VkDeviceSize& requiredBytes)
    {
        VANS_PROFILE_SCOPE("Vulkan::ReflectionProbePageAllocate", Vans::ProfileCategory::VulkanSubmit);
        requiredBytes = 0;
        if (!cubeCount || cubeCount > MaximumCubes ||
            cubeCount > m_Device.GetDeviceProperties().limits.maxImageArrayLayers / 6u)
            return {};
        auto page = std::shared_ptr<VansReflectionProbeStreamPage>(
            new VansReflectionProbeStreamPage(m_Device.GetLogicDevice()));
        std::string error;
        uint32_t mipCount = 0;
        uint64_t cubeBytes = 0;
        if (!VansReflectionProbeCache::Describe(resolution, page->m_Surfaces, cubeBytes, mipCount, error) ||
            (cubeCount > 1 && cubeCount * cubeBytes > TargetPageBytes)) return {};
        page->m_CubeBytes = cubeBytes;
        page->m_Cubes.resize(cubeCount);
        VansVKImageCreationOptions options;
        options.createMipViews = false;
        options.dedicatedAllocation = true;
        options.allocationLimit = availableBytes;
        options.requiredAllocationBytes = &requiredBytes;
        if (!page->m_Image.CreateVulkanImage(m_Device.GetLogicDevice(), {resolution, resolution, 1u},
            VK_FORMAT_R16G16B16A16_SFLOAT, mipCount, cubeCount, VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT,
            true, false, false, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, false, VK_COMPARE_OP_NEVER,
            VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, options)) return {};
        page->m_Sampler = GetSampler(mipCount);
        if (!page->m_Sampler) return {};
        page->m_Allocation = std::make_shared<VansReflectionProbePageAllocation>();
        page->m_Allocation->bytes = page->m_Image.GetAllocationSize();
        page->m_Allocation->totalBytes = m_AllocatedPageBytes;
        m_AllocatedPageBytes->fetch_add(page->m_Allocation->bytes, std::memory_order_release);
        return page;
    }

    bool VansReflectionProbePageUpload::PrepareScratch()
    {
        if (m_Fence) return true;
        CommandBufferCreateParams params{VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
            VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (m_Stage.CreatVulkanBuffer(m_Device.GetLogicDevice(), BatchBytes, VK_FORMAT_R16_UINT,
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            m_Stage.PersistentMap() &&
            m_Command.CreateVulkanCommandBuffer(m_Device, m_Device.GetGraphicsQueueFamilyIndex(), params) &&
            m_Device.CreateVKFence(false, m_Fence)) return true;
        ReleaseScratch();
        return false;
    }

    VansReflectionProbePageUpload::SubmitStatus VansReflectionProbePageUpload::SubmitNext(
        const std::shared_ptr<VansReflectionProbeStreamPage>& page, VansQueueTimelinePoint completion)
    {
        if (m_InFlight) return SubmitStatus::Busy;
        if (!page || page->m_Cancelled || page->m_Ready || page->m_Cursor.cube >= page->m_Cubes.size() ||
            !page->m_Cubes[page->m_Cursor.cube]) return SubmitStatus::NoWork;
        VANS_PROFILE_SCOPE("Vulkan::ReflectionProbeTailUpload", Vans::ProfileCategory::VulkanSubmit);
        m_LastSubmitResult = VK_SUCCESS;
        const auto fail = [&]()
        {
            page->Cancel();
            if (m_LastSubmitResult == VK_SUCCESS) m_LastSubmitResult = VK_ERROR_INITIALIZATION_FAILED;
            return SubmitStatus::Failed;
        };
        if (!PrepareScratch()) return fail();

        // 以整行切分同一面/mip。RGBA16F 每像素 8 字节，所有 offset 自然满足 copy 对齐。
        std::vector<VkBufferImageCopy> regions;
        regions.reserve(page->m_Surfaces.size());
        VkDeviceSize bytes = 0;
        auto cursor = page->m_Cursor;
        auto* mapped = static_cast<char*>(m_Stage.GetMappedPtr());
        while (cursor.cube < page->m_Cubes.size() && page->m_Cubes[cursor.cube])
        {
            const auto& surface = page->m_Surfaces[cursor.surface];
            const auto rowBytes = surface.bytes / surface.size;
            const auto rows = static_cast<uint32_t>(std::min<uint64_t>(surface.size - cursor.row,
                (BatchBytes - bytes) / rowBytes));
            if (!rows) break;
            const auto* source = page->m_Cubes[cursor.cube].Data() + VansReflectionProbeCache::HeaderBytes +
                surface.offset + cursor.row * rowBytes;
            const auto copyBytes = rows * rowBytes;
            std::memcpy(mapped + bytes, source, static_cast<size_t>(copyBytes));
            VkBufferImageCopy copy{};
            copy.bufferOffset = bytes;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, surface.mip, cursor.cube * 6u + surface.face, 1u};
            copy.imageOffset.y = static_cast<int32_t>(cursor.row);
            copy.imageExtent = {surface.size, rows, 1u};
            regions.push_back(copy);
            bytes += copyBytes;
            cursor.row += rows;
            if (cursor.row != surface.size) break;
            cursor.row = 0;
            if (++cursor.surface == page->m_Surfaces.size())
            {
                cursor.surface = 0;
                ++cursor.cube;
            }
        }
        if (!bytes) return fail();
        m_Stage.FlushMappedRange(0, bytes);
        m_LastSubmitResult = vkResetFences(m_Device.GetLogicDevice(), 1, &m_Fence);
        if (m_LastSubmitResult != VK_SUCCESS || !m_Command.ResetCommandBuffer(false) ||
            !m_Command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
            return fail();

        const bool final = cursor.cube == page->m_Cubes.size();
        auto& image = page->m_Image;
        VkImageMemoryBarrier transition{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        transition.image = image.GetImage();
        transition.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        transition.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        transition.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image.GetImageCreateInfo().mipLevels,
            0, image.GetImageCreateInfo().arrayLayers};
        if (!page->m_SubmittedBytes)
        {
            transition.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            transition.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            transition.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            m_Command.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {transition});
        }
        VansVKMemoryManager::CopyBufferToImage(m_Command, m_Stage, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regions);
        if (final)
        {
            transition.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            transition.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            transition.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            transition.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            m_Command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {}, {}, {transition});
        }
        if (!m_Command.EndCommandBufferRecord()) return fail();
        std::vector<SignalSemaphoreInfo> signals;
        if (completion) signals.push_back({completion.semaphore, completion.value, true});
        if (!VansVKCommandBuffer::SubmitCommands(m_Device.GetGraphicsQueue(), m_Device.GetLogicDevice(),
            {m_Command.GetVKCommandBuffer()}, {}, signals, m_Fence, false, &m_LastSubmitResult)) return fail();

        m_InFlight = page;
        m_Signal = completion;
        page->m_SubmittedBytes += bytes;
        for (auto cube = page->m_Cursor.cube; cube < cursor.cube; ++cube) page->m_Cubes[cube] = {};
        page->m_Cursor = cursor;
        image.SetTrackedImageLayout(final ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        return SubmitStatus::Submitted;
    }

    VkResult VansReflectionProbePageUpload::Poll()
    {
        if (!m_InFlight) return VK_SUCCESS;
        const VkResult result = vkGetFenceStatus(m_Device.GetLogicDevice(), m_Fence);
        if (result == VK_SUCCESS)
        {
            if (!m_InFlight->m_Cancelled && m_InFlight->m_Cursor.cube == m_InFlight->m_Cubes.size())
            {
                m_InFlight->m_CompletionPoint = m_Signal;
                m_InFlight->m_Ready = true;
            }
            m_InFlight.reset();
            m_Signal = {};
        }
        else if (result == VK_ERROR_DEVICE_LOST)
        {
            m_InFlight->Cancel();
            m_InFlight.reset();
            m_Signal = {};
        }
        return result;
    }

    bool VansReflectionProbePageUpload::ReleaseScratch()
    {
        if (m_InFlight) return false;
        m_Device.DestroyVKFence(m_Fence);
        m_Command.DestroyVulkanCommandBuffer(m_Device.GetLogicDevice());
        m_Stage.DestroyVulkanBuffer(m_Device.GetLogicDevice());
        return true;
    }
}
