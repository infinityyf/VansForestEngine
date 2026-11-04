#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "VansRenderPass.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderGraphVulkanSync.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include <stdexcept>

namespace VansGraphics
{
namespace
{
std::array<VansVKImage*,4> TemporalImages(VansRenderPassManager& passes,std::uint32_t slot)
{
    return {&passes.GetTemporalSurfaceDepth(slot),&passes.GetTemporalSurfaceMotion(slot),
        &passes.GetTemporalSurfaceCoverage(slot),&passes.GetTemporalSurfaceReactive(slot)};
}
}
bool VansVKDevice::UsesTemporalSurfaceOutputs() const
{
    const auto backend=m_UpscalerManager.GetEffectiveConfig().backend;
    return m_TransparencyConfig.enabled && m_TransparencyCaptureWorkload.HasRasterCoverage() &&
        (backend==VansUpscalerBackend::FSR || backend==VansUpscalerBackend::DLSS);
}
bool VansVKDevice::EnsureTemporalSurfaceOutputDescriptors(std::string& error)
{
    if(m_TemporalSurfaceOutputLayout) return true;
    const auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
    const std::vector<VkDescriptorSetLayoutBinding> bindings{
        {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr},
        {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr},
        {3,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr},
        {4,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr},
        {5,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr}};
    if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_TemporalSurfaceOutputLayout,
        m_TemporalSurfaceOutputSets,VansCommandRecordingConfig::MaximumFramesInFlight))
    { error="Cannot allocate temporal surface output descriptors";return false; }
    return true;
}
void VansVKDevice::RecordTemporalSurfaceOutputs(VansRenderPassManager* passes,VansVKCommandBuffer& command,
    const VansTransparencyResolveParamsGPU& region,bool initialize)
{
    if(!UsesTemporalSurfaceOutputs()) return;
    const auto slot=GetFrameResourceSlot();
    auto images=TemporalImages(*passes,slot);
    if(initialize)
    {
        for(auto* image:images)
        {
            const auto previous=image->GetImageLayout();
            const bool fresh=previous==VK_IMAGE_LAYOUT_UNDEFINED;
            VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,*image,
                fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,fresh ? 0u : VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL);
            // The complete image is overwritten. Discard also covers a previous
            // recorded frame whose command buffer was never submitted.
        }
        const auto sourceSlot=GetCurrentGBufferTargetSlot();
        auto& depth=passes->GetDepth(sourceSlot);auto& motion=passes->GetMotionVector(sourceSlot);
        for(auto* input:{&depth,&motion})
        {
            const auto layout=input==&depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,*input,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT,layout,layout);
        }
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        const auto set=m_TemporalSurfaceOutputSets.at(slot);
        descriptors->WriteImageDescriptor(set,0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{depth.GetSampler(),depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
        descriptors->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{motion.GetSampler(),motion.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        for(std::uint32_t i=0;i<images.size();++i)
            descriptors->WriteImageDescriptor(set,i+2u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{VK_NULL_HANDLE,images[i]->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();
    }
    auto* shader=VansShaderManager::Get().FindComputeShader("TransparencyTemporalOutput");
    if(!shader) throw std::runtime_error("Missing temporal surface output program");
    auto output=region;
    output.compositionMode=initialize ? VANS_TRANSPARENCY_OUTPUT_TEMPORAL_INITIALIZE : VANS_TRANSPARENCY_OUTPUT_TEMPORAL_PUBLISH;
    command.EnsureComputeShader(*shader,{m_Scene->GetGlobalDescriptorSetLayout(),m_TemporalSurfaceOutputLayout});
    command.DispatchCompute(*shader,(output.width+7u)/8u,(output.height+7u)/8u,1u,
        {m_Scene->GetGlobalDescriptorSet(),m_TemporalSurfaceOutputSets.at(slot)},&output,sizeof(output));
    VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    visible.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;visible.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{visible});
}
void VansVKDevice::CompleteTemporalSurfaceOutputs(VansRenderPassManager* passes,VansVKCommandBuffer& command)
{
    if(!UsesTemporalSurfaceOutputs()) return;
    for(auto* image:TemporalImages(*passes,GetFrameResourceSlot()))
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,*image,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m_TemporalSurfaceOutputsRecorded=true;
}
void VansVKDevice::MergeTemporalUpscalerMasks(VansVKCommandBuffer& command)
{
    if(!UsesTemporalSurfaceOutputs() || !m_TemporalSurfaceOutputsRecorded)
        throw std::runtime_error("Cannot merge unpublished temporal surface masks");
    if(!m_TemporalMaskMergeLayout)
    {
        const auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr},
            {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr},
            {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr}};
        if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_TemporalMaskMergeLayout,
            m_TemporalMaskMergeSets,VansCommandRecordingConfig::MaximumFramesInFlight))
            throw std::runtime_error("Cannot allocate temporal mask consumer descriptors");
    }
    auto* passes=VansRenderPassManager::GetInstance();const auto slot=GetFrameResourceSlot();
    auto& reactive=m_FSRController.GetReactiveMaskImage();
    auto& composition=m_FSRController.GetTransparencyAndCompositionImage();
    for(auto* image:{&reactive,&composition})
    {
        const auto previous=image->GetImageLayout();const bool fresh=previous==VK_IMAGE_LAYOUT_UNDEFINED;
        const bool preserve=image==&reactive;
        if(preserve && fresh) throw std::runtime_error("Cannot merge an uninitialized FSR reactive mask");
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,*image,
            fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            fresh ? 0u : VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
            preserve ? previous : VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL);
        // reactive 读取本帧 FSR 自动遮罩后取并集，必须保持已有像素；
        // composition 完整覆盖写入，才允许丢弃先前内容。
    }
    auto* descriptors=VansVKDescriptorManager::GetInstance();const auto set=m_TemporalMaskMergeSets.at(slot);
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(set,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,reactive.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,composition.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    auto& coverage=passes->GetTemporalSurfaceCoverage(slot);
    auto& unstable=passes->GetOpaqueTemporalReactive(GetCurrentGBufferTargetSlot());
    descriptors->WriteImageDescriptor(set,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{coverage.GetSampler(),coverage.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->WriteImageDescriptor(set,3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{unstable.GetSampler(),unstable.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->CommitDescriptorUpdates();
    auto* shader=VansShaderManager::Get().FindComputeShader("TemporalCompositionMasks");
    if(!shader) throw std::runtime_error("Missing temporal composition mask consumer program");
    const std::uint32_t extent[2]{m_RenderWidth,m_RenderHeight};
    command.EnsureComputeShader(*shader,{m_TemporalMaskMergeLayout});
    command.DispatchCompute(*shader,(m_RenderWidth+7u)/8u,(m_RenderHeight+7u)/8u,1u,{set},extent,sizeof(extent));
    for(auto* image:{&reactive,&composition})
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,*image,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
            // FSR's optional GENERIC_READ inputs include COPY_SRC and expect GENERAL.
            VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL);
}

}
