#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "VansRenderPass.h"
#include "VansDescriptorSetLayouts.h"
#include "VansVKDescriptorManager.h"
#include "VansRenderGraphVulkanSync.h"
#include "../VansShaderManager.h"
#include <stdexcept>

namespace VansGraphics
{
void VansVKDevice::ClearOpaqueTemporalHints(VansRenderPassManager& passes,VansVKCommandBuffer& command)
{
    auto& hints=passes.GetOpaqueTemporalHints(GetCurrentGBufferTargetSlot());
    const auto previous=hints.GetImageLayout();const bool fresh=previous==VK_IMAGE_LAYOUT_UNDEFINED;
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,hints,
        fresh?VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT:VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
        fresh?0u:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
        previous,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkClearColorValue zero{};command.ClearColorImage(hints,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,zero);
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,hints,VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL);
    m_OpaqueTemporalClearedFrame=GetFrameRecordingSerial();
}
void VansVKDevice::ResolveOpaqueTemporalHints(VansRenderPassManager& passes,VansVKCommandBuffer& command)
{
    if(m_OpaqueTemporalResolvedFrame==GetFrameRecordingSerial())return;
    if(m_OpaqueTemporalClearedFrame!=GetFrameRecordingSerial())throw std::runtime_error("Opaque temporal hints were not produced by this frame.");
    if(!m_OpaqueTemporalLayout)
    {
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_OpaqueTemporalLayout,m_OpaqueTemporalSets,
            VansCommandRecordingConfig::MaximumFramesInFlight))throw std::runtime_error("Cannot allocate opaque temporal descriptors.");
    }
    auto& hints=passes.GetOpaqueTemporalHints(GetCurrentGBufferTargetSlot());
    auto& reactive=passes.GetOpaqueTemporalReactive(GetCurrentGBufferTargetSlot());
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,hints,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL);
    const auto previous=reactive.GetImageLayout();const bool fresh=previous==VK_IMAGE_LAYOUT_UNDEFINED;
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,reactive,
        fresh?VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT:VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        fresh?0u:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_SHADER_WRITE_BIT,previous,VK_IMAGE_LAYOUT_GENERAL);
    const bool transparent=UsesTemporalSurfaceOutputs();
    if(transparent&&!m_TemporalSurfaceOutputsRecorded)throw std::runtime_error("Transparent temporal inputs were not published.");
    auto* descriptors=VansVKDescriptorManager::GetInstance();const auto set=m_OpaqueTemporalSets.at(GetFrameResourceSlot());
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(set,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,hints.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,reactive.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    if(transparent)
    {
        auto& source=passes.GetTemporalSurfaceReactive(GetFrameResourceSlot());
        descriptors->WriteImageDescriptor(set,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{source.GetSampler(),source.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    }
    descriptors->CommitDescriptorUpdates();
    auto* shader=VansShaderManager::Get().FindComputeShader(transparent?"ComposeOpaqueTemporalHints":"ResolveOpaqueTemporalHints");
    if(!shader)throw std::runtime_error("Opaque temporal resolver is unavailable.");
    const uint32_t extent[]{m_RenderWidth,m_RenderHeight};
    command.EnsureComputeShader(*shader,{m_OpaqueTemporalLayout});
    command.DispatchCompute(*shader,(m_RenderWidth+7)/8,(m_RenderHeight+7)/8,1,{set},extent,sizeof(extent));
    // GENERAL is also the FSR GENERIC_READ layout (which includes COPY_SRC).
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,reactive,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL);
    m_OpaqueTemporalResolvedFrame=GetFrameRecordingSerial();
}
void VansVKDevice::MergeOpaqueFSRReactiveMask(VansVKCommandBuffer& command)
{
    if(m_OpaqueTemporalResolvedFrame!=GetFrameRecordingSerial())throw std::runtime_error("Cannot merge stale opaque temporal hints.");
    if(!m_OpaqueFsrMergeLayout)
    {
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_OpaqueFsrMergeLayout,m_OpaqueFsrMergeSets,
            VansCommandRecordingConfig::MaximumFramesInFlight))throw std::runtime_error("Cannot allocate opaque FSR mask descriptors.");
    }
    auto& target=m_FSRController.GetReactiveMaskImage();
    auto& source=VansRenderPassManager::GetInstance()->GetOpaqueTemporalReactive(GetCurrentGBufferTargetSlot());
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,target,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,target.GetImageLayout(),VK_IMAGE_LAYOUT_GENERAL);
    auto* descriptors=VansVKDescriptorManager::GetInstance();const auto set=m_OpaqueFsrMergeSets.at(GetFrameResourceSlot());
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(set,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,target.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{source.GetSampler(),source.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    descriptors->CommitDescriptorUpdates();
    auto* shader=VansShaderManager::Get().FindComputeShader("MergeOpaqueFSRMask");
    if(!shader)throw std::runtime_error("Opaque FSR mask merger is unavailable.");
    const uint32_t extent[]{m_RenderWidth,m_RenderHeight};command.EnsureComputeShader(*shader,{m_OpaqueFsrMergeLayout});
    command.DispatchCompute(*shader,(m_RenderWidth+7)/8,(m_RenderHeight+7)/8,1,{set},extent,sizeof(extent));
    VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command,target,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL);
}
void VansVKDevice::AppendOpaqueTemporalResources(VansFrameSubmitNode& node,bool gbuffer,bool resolve)
{
    auto* passes=VansRenderPassManager::GetInstance();
    if(!passes || (!gbuffer&&!resolve))return;
    const auto slot=GetCurrentGBufferTargetSlot();
    const auto stages=(gbuffer?VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:0u)|
        (resolve?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:0u);
    const auto access=(gbuffer?VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:0u)|
        (resolve?VK_ACCESS_SHADER_READ_BIT:0u);
    node.resources.push_back({"OpaqueTemporalHints",stages,access,VK_IMAGE_LAYOUT_GENERAL,true,gbuffer,true,false,
        VansPhysicalResourceIdentity::ForImage(passes->GetOpaqueTemporalHints(slot).GetImage())});
    if(resolve)node.resources.push_back({"OpaqueTemporalReactive",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,true,true,false,false,
        VansPhysicalResourceIdentity::ForImage(passes->GetOpaqueTemporalReactive(slot).GetImage())});
}
void VansVKDevice::CleanupOpaqueTemporalDescriptors()
{
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    if(!m_OpaqueTemporalSets.empty())descriptors->DestroyDescriptorSet(m_OpaqueTemporalSets);
    if(!m_OpaqueFsrMergeSets.empty())descriptors->DestroyDescriptorSet(m_OpaqueFsrMergeSets);
    if(m_OpaqueTemporalLayout)descriptors->ReleaseDescriptorSetLayout(m_OpaqueTemporalLayout);
    if(m_OpaqueFsrMergeLayout)descriptors->ReleaseDescriptorSetLayout(m_OpaqueFsrMergeLayout);
    m_OpaqueTemporalLayout=m_OpaqueFsrMergeLayout=VK_NULL_HANDLE;
    m_OpaqueTemporalClearedFrame=m_OpaqueTemporalResolvedFrame=~uint64_t{0};
}
}
