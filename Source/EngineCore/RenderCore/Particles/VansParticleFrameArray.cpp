#include "VansParticleFrameArray.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKSampler.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <algorithm>

namespace VansGraphics
{
std::shared_ptr<VansParticleFrameArray> VansParticleFrameArray::Acquire(Cache& cache, VansVKDevice& device,
    VansVKImage& source, uint32_t columns, uint32_t rows, bool mesh, VansParticleFrameRequest request)
{
    const auto& info = source.GetImageCreateInfo();
    if (!source.GetImageView() || !source.GetSampler() || !columns || !rows ||
        info.imageType != VK_IMAGE_TYPE_2D || info.arrayLayers != 1 ||
        info.extent.width % columns || info.extent.height % rows ||
        uint64_t(columns) * rows > device.GetDeviceProperties().limits.maxImageArrayLayers)
    {
        VANS_LOG_ERROR("[Particle] Invalid frame array " << columns << "x" << rows
            << " for " << info.extent.width << "x" << info.extent.height);
        return {};
    }
    for (auto it = cache.begin(); it != cache.end();)
    {
        auto array = it->lock();
        if (!array) { it = cache.erase(it); continue; }
        if (array->Matches(source) && array->m_Columns == columns && array->m_Rows == rows &&
            array->m_Mesh == mesh && array->Request(request)) return array;
        ++it;
    }
    auto array = std::shared_ptr<VansParticleFrameArray>(new VansParticleFrameArray());
    array->m_Device = device.GetLogicDevice();
    array->m_SourceRevision = source.GetAllocationRevision();
    array->m_Columns = columns;
    array->m_Rows = rows;
    array->m_Mesh = mesh;
    array->m_Layers = request.layers ? request.layers : columns*rows;
    array->m_Wanted = request.mask;
    if (!array->Initialize(device, source)) return {};
    cache.emplace_back(array);
    return array;
}

bool VansParticleFrameArray::Request(VansParticleFrameRequest request)
{
    if (m_Layers!=(request.layers ? request.layers : m_Columns*m_Rows)) return false;
    m_Wanted=request.mask;
    return true;
}

VansParticleFrameArray::~VansParticleFrameArray()
{
    if (!m_Sets.empty()) VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(m_Sets);
    if (m_Layout) VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(m_Layout);
    if (m_Array.HasResources()) m_Array.DestroyVulkanImage(m_Device);
    if (m_SingleView) VansVKImage::DestroyImageView(m_Device,m_SingleView);
    if (m_Clamp) VansVKSampler::DestroySampler(m_Device,m_Clamp);
}

bool VansParticleFrameArray::Initialize(VansVKDevice& device, VansVKImage& source)
{
    const auto& info = source.GetImageCreateInfo();
    m_SourceLease = source.RetainNativeResources();
    const uint32_t count = m_Columns*m_Rows;
    if (count == 1)
    {
        m_SingleView = source.CreateMipArrayView(m_Device,0,info.mipLevels);
        if (!m_SingleView || (!m_Mesh && !VansVKSampler::CreateImageSampler(m_Device,m_Clamp,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,info.mipLevels))) return false;
        m_Descriptor = {m_Mesh ? source.GetSampler() : m_Clamp,m_SingleView,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        m_Ready = true;
        return true;
    }
    // 源图可能为 BC 压缩。只取第零级，避免预先合成的图集 mip 污染边界。
    const bool linear8 = info.format == VK_FORMAT_R8G8B8A8_UNORM ||
        info.format == VK_FORMAT_BC3_UNORM_BLOCK || info.format == VK_FORMAT_BC1_RGB_UNORM_BLOCK;
    const VkFormat format = linear8 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkExtent3D extent{info.extent.width/m_Columns,info.extent.height/m_Rows,1};
    uint32_t levels = 1;
    for (uint32_t dim = std::max(extent.width,extent.height); dim > 1; dim >>= 1) ++levels;
    if (!m_Array.CreateVulkanImage(m_Device,extent,format,levels,m_Layers,VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
        return false;
    m_Array.SetAllocationDiagnosticName("Particle/FrameArray");
    VANS_LOG("[ParticleAtlas] frames=" << count << " residentLayers=" << m_Layers
        << " size=" << extent.width << 'x' << extent.height << " mips=" << levels << " format=" << format);
    m_Descriptor = {m_Array.GetSampler(),m_Array.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const auto base = m_Array.GetImageMipView(0);
    if (!base || !VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
        {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}},m_Layout,m_Sets)) return false;
    m_Split = VansShaderManager::Get().FindComputeShader(linear8 ? "ParticleFrameArray" : "ParticleFrameArrayHigh");
    if (!m_Split || !m_Split->GetComputePipeline(device.GetLogicDevice(),{m_Layout})) return false;
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(m_Sets[0],0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{source.GetSampler(),source.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->WriteImageDescriptor(m_Sets[0],1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        {{VK_NULL_HANDLE,base,VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->CommitDescriptorUpdates();
    return true;
}

void VansParticleFrameArray::Record(VansVKCommandBuffer& cmd)
{
    const uint32_t count=m_Columns*m_Rows;
    const bool compact=m_Layers<count;
    const uint64_t missing=m_Wanted & ~m_Resident;
    if (m_Recorded || (compact ? !missing : m_Ready)) return;
    VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(),"Particle Frame Array");
    const auto& info = m_Array.GetImageCreateInfo();
    const auto transition = [&](uint32_t mip, VkImageLayout from, VkImageLayout to,
        VkPipelineStageFlags producer, VkAccessFlags written, VkPipelineStageFlags consumer, VkAccessFlags read)
    {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.srcAccessMask = written;
        b.dstAccessMask = read;
        b.oldLayout = from;
        b.newLayout = to;
        b.image = m_Array.GetImage();
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,mip,1,0,info.arrayLayers};
        cmd.PipelineBarrier(producer,consumer,{},{},{b});
    };
    constexpr auto shaderRead = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    // Preserve untouched slices. Before recycling a layer wait for readers
    // from earlier draws and the smoke-shadow compute pass on this queue.
    const auto old=m_Ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
    const auto prior=m_Ready ? shaderRead : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    const auto access=m_Ready ? VK_ACCESS_SHADER_READ_BIT : 0;
    transition(0,old,VK_IMAGE_LAYOUT_GENERAL,prior,access,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT);
    std::vector<VkImageBlit> blits;
    m_Pending=m_Resident;
    for (uint32_t first=0;first<count;)
    {
        if (compact && !(missing&(uint64_t(1)<<first))) { ++first; continue; }
        const uint32_t dst=first%m_Layers;
        uint32_t n=1;
        if (compact)
        {
            while (first+n<count && dst+n<m_Layers && (missing&(uint64_t(1)<<(first+n)))) ++n;
            const auto mask=(uint64_t(1)<<n)-1;
            for (uint32_t layer=dst;layer<count;layer+=m_Layers) m_Pending&=~(mask<<layer);
            m_Pending|=mask<<first;
        }
        else n=count;
        const uint32_t offset[]={first,dst};
        cmd.DispatchCompute(*m_Split,(info.extent.width+7)/8,(info.extent.height+7)/8,n,m_Sets,offset,sizeof(offset));
        VkImageBlit blit{};
        blit.srcSubresource=blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,dst,n};
        blits.push_back(blit);
        first+=n;
    }
    VkOffset3D size{int(info.extent.width),int(info.extent.height),1};
    for (uint32_t mip = 0; mip < info.mipLevels; ++mip)
    {
        const bool last = mip+1 == info.mipLevels;
        transition(mip,mip ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL,
            last ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            mip ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            mip ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT,
            last ? shaderRead : VK_PIPELINE_STAGE_TRANSFER_BIT,last ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT);
        if (last) break;
        transition(mip+1,old,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            prior,access,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkOffset3D next{std::max(1,size.x/2),std::max(1,size.y/2),1};
        for (auto& blit:blits)
        {
            blit.srcSubresource.mipLevel=mip;
            blit.srcOffsets[1]=size;
            blit.dstSubresource.mipLevel=mip+1;
            blit.dstOffsets[1]=next;
        }
        size=next;
        cmd.BlitImageRegions(m_Array,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            m_Array,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,blits);
        transition(mip,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,shaderRead,VK_ACCESS_SHADER_READ_BIT);
    }
    m_Recorded = true;
}

void VansParticleFrameArray::Resolve(bool accepted)
{
    m_Wanted=0;
    if (!m_Recorded) return;
    m_Recorded = false;
    // A cancelled submission never overwrote the previous layers or layout.
    if (!accepted) return;
    m_Resident=m_Pending;
    m_Ready = true;
    m_Array.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
}
