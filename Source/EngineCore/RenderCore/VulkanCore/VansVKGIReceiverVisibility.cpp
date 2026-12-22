#include "VansVKGIReceiverVisibility.h"
#include "../GICore/VansGIMemoryPublication.h"
#include "../GICore/VansGISettings.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "../VansShaderManager.h"
#include "../../Util/VansLog.h"
#include "../VansRenderDiagnostics.h"
#include <cstring>
#include <stdexcept>

void VansGraphics::VansVKGIReceiverVisibility::Initialize(VansVKDevice& device, VansVKCommandBuffer& command, uint32_t width, uint32_t height)
{
    m_MemoryPublication = device.GetGIMemoryPublication();
    auto& receiver = *this;
    const bool screen = device.GetShaderTarget().features.ssgi;
    const bool trace = screen && device.SupportsRayTracing();
    VkDevice logicalDevice = device.GetLogicDevice();
    const auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    const char* alternate = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GI_ALTERNATE_RECEIVER");
    const bool alternateEnabled = trace && alternate && std::strcmp(alternate, "1") == 0;
    receiver.alternateShader = alternateEnabled ?
        VansShaderManager::Get().FindComputeShader("GIReceiverVisibilityAlternate") : nullptr;
    if (alternateEnabled && !receiver.alternateShader)
        throw std::runtime_error("GI alternate receiver visibility shader is unavailable");
    const VkDeviceSize recordCount = VkDeviceSize(width) * height +
        (alternateEnabled ? VansGIReceiverVisibility::AlternateRecords : 0u);
    const VkDeviceSize bytes = 16 + recordCount * sizeof(VansGIReceiverVisibility::Record);
    if (!command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
        throw std::runtime_error("Failed to begin GI receiver visibility initialization");
    for (auto* buffer : {&m_Visibility[0], &m_Visibility[1], &receiver.bias})
    {
        if (!screen && buffer != &receiver.bias) continue;
        const VkDeviceSize allocation = !trace ? 16 : buffer == &receiver.bias ? 16 + VkDeviceSize(width) * height * 32 : bytes;
        if (!buffer->CreatVulkanBuffer(logicalDevice, allocation, VK_FORMAT_R32_UINT, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            throw std::runtime_error("Failed to allocate GI receiver visibility history");
        command.FillBuffer(buffer->GetNativeBuffer(), 0, allocation, 0u);
    }
    VkMemoryBarrier initialized{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    initialized.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    initialized.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        device.GIStages() | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        {initialized});
    if (!command.EndCommandBufferRecord() ||
        !VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), logicalDevice,
            {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence) ||
        !command.ResetCommandBuffer(false))
        throw std::runtime_error("Failed to initialize GI receiver visibility history");
    receiver.state = {};
    receiver.enabled = trace && VansGraphics::RenderDiagnosticOption("FOREST_DISABLE_GI_RECEIVER_VISIBILITY") == nullptr;
    // SSGI 仍读取已清零的可见性与偏移头。没有硬件路径时无需追踪工作区和管线。
    if (!trace)
    {
        RefreshMemory();
        return;
    }
    const VkDeviceSize workBytes = VansGIReceiverVisibility::WorkBytes + (alternateEnabled ? sizeof(glm::uvec4) : 0u);
    if (!receiver.work.CreatVulkanBuffer(logicalDevice, workBytes, VK_FORMAT_R32_UINT,
        usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) throw std::runtime_error("Failed to allocate GI receiver visibility work");
    if (!receiver.anchors.CreatVulkanBuffer(logicalDevice, VkDeviceSize(width) * height * 4, VK_FORMAT_R32_UINT,
        usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        throw std::runtime_error("Failed to allocate GI receiver visibility cache indices");
    const VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (uint32_t i = 0; i < 4; ++i) bindings.push_back({i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stages, nullptr});
    bindings.push_back({4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stages, nullptr});
    bindings.push_back({16, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, stages, nullptr});
    for (uint32_t i : {6u, 7u, 8u, 9u, 10u, 11u, 12u, 15u})
        bindings.push_back({i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, i==6u?GI_PROBE_LAYOUT_BUFFER_COUNT:
            (i == 7u || i == 8u) ? kGIMaximumRegionCount : 1u, stages, nullptr});
	if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
		bindings, receiver.layout, receiver.sets, VansCommandRecordingConfig::MaximumFramesInFlight))
        throw std::runtime_error("Failed to create GI receiver visibility descriptors");
    receiver.prepareShader = VansShaderManager::Get().FindComputeShader("GIReceiverVisibilityPrepare");
    receiver.reprojectShader = VansShaderManager::Get().FindComputeShader("GIReceiverVisibilityReproject");
    receiver.invalidateShader = VansShaderManager::Get().FindComputeShader("GIReceiverVisibilityInvalidate");
    if (!receiver.prepareShader || !receiver.reprojectShader || !receiver.invalidateShader)
        throw std::runtime_error("GI receiver visibility shaders are unavailable");
    VANS_LOG("[GIReceiverVisibility] cache=" << width << "x" << height << ", rayBudget=" << VansGIReceiverVisibility::RayBudget
        << ", historyBytes=" << bytes * 2
        << ", anchorBytes=" << receiver.anchors.GetBufferSize() << ", enabled=" << receiver.enabled);
    RefreshMemory();
}

void VansGraphics::VansVKGIReceiverVisibility::Destroy(VkDevice device)
{
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->DestroyDescriptorSet(sets);
    descriptors->ReleaseDescriptorSetLayout(layout);
    for (auto* buffer : {&bias, &m_Visibility[0], &m_Visibility[1], &work, &anchors})
        buffer->DestroyVulkanBuffer(device);
    state = {};
    prepareShader = nullptr;
    alternateShader = nullptr;
    reprojectShader = nullptr;
    invalidateShader = nullptr;
    RefreshMemory();
    m_MemoryPublication.reset();
}

void VansGraphics::VansVKGIReceiverVisibility::RefreshMemory() const
{
    if (!m_MemoryPublication) return;
    VansGIMemoryUsage usage;
    std::size_t diagnosticIndex = 0;
    for (const auto* buffer : {&bias, &m_Visibility[0], &m_Visibility[1], &work, &anchors})
    {
        buffer->SetAllocationDiagnosticName(("GI/Receiver/Buffer/" + std::to_string(diagnosticIndex++)).c_str(), false);
        usage.bufferCapacityBytes += buffer->GetBufferSize();
        usage.bufferAllocationBytes += buffer->GetAllocationSize();
    }
    m_MemoryPublication->PublishConsumer(&VansGIMemorySnapshot::receiver, usage);
}
