#include "AnimationRenderBindingContractTests.h"
#include "MeshGeometryGpuContractTests.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/AssetCore/Importers/VansStaticMeshSource.h"
#include "../EngineCore/AssetCore/Importers/VansTextureArtifact.h"
#include "../EngineCore/IOCore/VansAsyncIO.h"
#include "../EngineCore/RenderCore/GeometryCore/VansMeshGeometryReadback.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VulkanCore/VansTexture.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKSampler.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKMemoryAllocator.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKTextureStreaming.h"
#include "../EngineCore/RenderCore/WaterCore/VansWaterGeometryClipmap.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <crtdbg.h>

void TestEditorScenePickingGpu(VansGraphics::VansVKDevice& device, VansGraphics::VansMesh& imported);

namespace
{
    using namespace VansGraphics;
    uint32_t errors = 0;
    void Check(bool value, const std::string& message)
    {
        if (!value) { std::cerr << "[MeshGeometryGPU] check failed: " << message << std::endl; throw std::runtime_error(message); }
    }
    struct Window final : INativeWindowProvider
    {
        GLFWwindow* handle = nullptr;
        ~Window() { if (handle) glfwDestroyWindow(handle); glfwTerminate(); }
        void* GetNativeWindowHandle() const override { return handle; }
    };
    struct Messenger
    {
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT handle = VK_NULL_HANDLE;
        PFN_vkDestroyDebugUtilsMessengerEXT destroy = nullptr;
        ~Messenger() { if (handle && destroy) destroy(instance, handle, nullptr); }
    };
    VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void*)
    {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        { ++errors; std::cerr << "[MeshGeometryGPU validation] " << message->pMessage << '\n'; }
        return VK_FALSE;
    }
    struct InputFile
    {
        std::filesystem::path path;
        ~InputFile() { std::error_code error; if (!path.empty()) std::filesystem::remove(path, error); }
    };

    void CheckImageSamplerSharing(VansVKDevice& device)
    {
        auto native=device.GetLogicDevice();
        struct OwnedSamplers
        {
            VkDevice device;std::vector<VkSampler> values;
            ~OwnedSamplers(){for(auto& sampler:values)VansVKSampler::DestroySampler(device,sampler);}
        } owners{native};
        owners.values.resize(5000,VK_NULL_HANDLE);
        for(auto& sampler:owners.values)
            Check(VansVKSampler::CreateImageSampler(native,sampler,VK_SAMPLER_ADDRESS_MODE_REPEAT,8),"Shared image sampler creation failed");
        Check(std::all_of(owners.values.begin(),owners.values.end(),[&](auto sampler){return sampler==owners.values.front();}),
            "Identical image states did not share one sampler");
        const auto shared=owners.values.back();
        for(size_t i=0;i<owners.values.size()/2;++i)VansVKSampler::DestroySampler(native,owners.values[i]);
        Check(owners.values.back()==shared,"Partial sampler release changed another image's handle");
        owners.values.push_back(VK_NULL_HANDLE);
        Check(VansVKSampler::CreateSampler(native,owners.values.back(),VK_FILTER_LINEAR,VK_FILTER_LINEAR,
            VK_SAMPLER_MIPMAP_MODE_LINEAR,VK_SAMPLER_ADDRESS_MODE_REPEAT,VK_SAMPLER_ADDRESS_MODE_REPEAT,VK_SAMPLER_ADDRESS_MODE_REPEAT,
            0,VK_FALSE,0,VK_FALSE,VK_COMPARE_OP_NEVER,0,7,VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,VK_FALSE) && owners.values.back()==shared,
            "Generic and image sampler creation did not share ownership");
        owners.values.push_back(VK_NULL_HANDLE);
        Check(VansVKSampler::CreateImageSampler(native,owners.values.back(),VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,1) &&
            owners.values.back()!=shared,"Different image sampler states were aliased");
        std::cout<<"[ImageSamplerGPU] PASS references=5000 shared=one partialRelease=stable genericOwner=shared distinctState=separate"<<std::endl;
    }

    void CheckBufferRecreation(VansVKDevice& device)
    {
        struct OwnedBuffer
        {
            VkDevice device;
            VansVKBuffer buffer;
            ~OwnedBuffer() { buffer.DestroyVulkanBuffer(device); }
        } owned{device.GetLogicDevice()};
        // 复现索引随布局缩小、恢复和扩容；只用真实 VMA 分配和写入检查生命周期。
        for (const uint32_t size : {4096u, 256u, 4096u, 8192u})
        {
            Check(owned.buffer.GetNativeBuffer() == VK_NULL_HANDLE && owned.buffer.GetBufferSize() == 0 &&
                owned.buffer.GetNativeAllocation() == nullptr && !owned.buffer.IsMapped(), "Destroyed buffer retained live capacity or mapping");
            Check(owned.buffer.CreatVulkanBuffer(owned.device, size, VK_FORMAT_R32_UINT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT), "Buffer recreation allocation failed");
            std::vector<uint8_t> bytes(size, static_cast<uint8_t>(size / 256u));
            Check(owned.buffer.SetBufferData(bytes.data(), 0, bytes.size()), "Recreated buffer upload failed");
            Check(owned.buffer.IsMapped() && std::memcmp(owned.buffer.GetMappedPtr(), bytes.data(), size) == 0,
                "Recreated buffer did not retain uploaded data");
            owned.buffer.DestroyVulkanBuffer(owned.device);
            owned.buffer.DestroyVulkanBuffer(owned.device);
            Check(!owned.buffer.SetBufferData(bytes.data(), 0, bytes.size()), "Destroyed buffer accepted an upload");
        }
        Check(owned.buffer.GetBufferSize() == 0, "Final buffer destruction retained capacity");
        std::cout << "[BufferLifetimeGPU] PASS: 4096 -> 256 -> 4096 -> 8192 bytes, writes, double destruction, empty capacity" << std::endl;
    }
}

namespace VansGraphics
{
struct VansTextureReaderRetirementGpuContract
{
    static void VerifyStreamingUploads(VansVKDevice& device)
    {
        namespace Artifact = Vans::VansTextureArtifact;
        constexpr std::array<uint8_t, 4> rgba{41, 129, 211, 255};
        Artifact::Header header;
        header.format = Vans::VansCookedTextureFormat::RGBA8;
        header.width = header.height = 4;
        header.mipCount = 3;
        header.tableOffset = Artifact::HeaderBytes;
        header.dataOffset = header.tableOffset + header.mipCount * Artifact::MipEntryBytes;
        header.dataSize = 84;
        std::string cooked;
        Artifact::AppendMetadata(cooked, header, {{4, 4, 0, 64}, {2, 2, 64, 16}, {1, 1, 80, 4}});
        for (std::size_t pixel = 0; pixel < header.dataSize / rgba.size(); ++pixel)
            cooked.append(reinterpret_cast<const char*>(rgba.data()), rgba.size());
        const auto path = std::filesystem::temp_directory_path() /
            ("ForestTextureStreamingGpuContract_" + std::to_string(GetCurrentProcessId()) + ".vtex");
        Check(!std::filesystem::exists(path), "Streaming fixture must own a fresh temporary vtex");
        InputFile input{path};
        {
            std::ofstream file(input.path, std::ios::binary);
            file.write(cooked.data(), cooked.size());
            Check(bool(file), "Write native streaming vtex input");
        }

        Vans::VansDirectoryMount mount;
        Vans::VansContentLocator locator;
        Vans::VansReadFileLease file;
        Check(!Vans::VansMountDirectory(input.path.parent_path(), mount) &&
            !mount.Locate(input.path.filename(), locator) &&
            !Vans::VansOpenRead(locator, file), "Open native streaming vtex through IOCore");
        const auto metadata = file.Metadata();
        file = {};
        const VansTextureStreamSource source{locator, input.path};
        Vans::VansAsyncIO io;
        VansVKTextureStreaming stream(device, io, 16 * 1024 * 1024);
        VansTexture target;
        auto& native = device.GetLogicDevice();
        auto& command = device.GetImmediateGraphicsCommandBuffer();
        struct RetireCommand
        {
            VansVKDevice& device;
            VansVKCommandBuffer& command;
            VansTexture& target;
            ~RetireCommand()
            {
                device.WaitForIdle();
                command.ResetCommandBuffer(false);
                target.GetImage().DestroyVulkanImage(device.GetLogicDevice());
            }
        } retireCommand{device, command, target};
        Check(target.GetImage().CreateVulkanImage(native, {1, 1, 1}, VK_FORMAT_R8G8B8A8_UNORM, 1, 1,
            VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT), "Allocate current texture view");
        const auto original = target.GetImage().GetImageView();
        const auto initial = device.QueryGpuMemorySnapshot();
        Check(initial.available, "Streaming allocation statistics available");

        constexpr uint32_t uploadSlot = 1;
        const auto prepare = [&](VansVKTextureStreaming& owner) {
            auto ticket = owner.PrepareResident(nullptr, source, metadata, false, false, 4,
                VK_SAMPLER_ADDRESS_MODE_REPEAT, VansTextureResidencyTarget::StreamTail);
            Check(bool(ticket), "Queue real resident mip-tail ticket");
            return ticket;
        };
        const auto record = [&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline)
            {
                stream.PrepareFrame({}, 0.0);
                device.ResetFrameStageUploadAllocator();
                const auto start = device.m_FrameStageBufferOffset;
                Check(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
                    "Begin streaming upload command");
                stream.RecordUploads(command, uploadSlot);
                Check(command.EndCommandBufferRecord(), "Finish recording streaming upload");
                if (device.m_FrameStageBufferOffset != start)
                {
                    const auto end = device.m_FrameStageBufferOffset;
                    const auto* staged = static_cast<const uint8_t*>(device.m_StageBuffer.GetMappedPtr()) + end - rgba.size();
                    Check(end - start >= header.dataSize && std::memcmp(staged, rgba.data(), rgba.size()) == 0,
                        "Physical Vulkan staging did not contain the complete mip batch and final cooked pixel");
                    return;
                }
                Check(command.ResetCommandBuffer(false), "Reset empty streaming command");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            Check(false, "Vulkan streaming owner did not record a copy");
        };
        const auto submit = [&] {
            Check(VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), native,
                {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence, false),
                "Submit actual Vulkan upload");
            stream.ResolveUploads(uploadSlot, true, {});
        };
        const auto retire = [&] {
            Check(VansVKCommandBuffer::WaitForFence(native, command.m_CommandBufferFinishSubmitFence) &&
                command.ResetCommandBuffer(false), "Wait for native stream upload retirement");
            stream.RetireFrameSlot(uploadSlot);
            stream.PrepareFrame({}, 0.0);
        };
        const auto ticket = prepare(stream);
        record();
        const auto allocated = device.QueryGpuMemorySnapshot();
        Check(allocated.allocationCount == initial.allocationCount + 1 &&
            allocated.allocationBytes > initial.allocationBytes, "Recorded candidate owns a real Vulkan allocation");
        Check(command.ResetCommandBuffer(false), "Discard recorded command without submitting it");
        stream.ResolveUploads(uploadSlot, false, {});
        stream.RetireFrameSlot(uploadSlot);
        stream.PrepareFrame({}, 0.0);
        Check(ticket->Status() == VansTextureResidencyStatus::Preparing && target.GetImage().GetImageView() == original,
            "Cancelled copy must preserve the active view and leave the ticket preparing");

        record();
        submit();
        stream.RetireFrameSlot(0);
        stream.PrepareFrame({}, 0.0);
        Check(ticket->Status() == VansTextureResidencyStatus::Preparing && target.GetImage().GetImageView() == original,
            "Retiring another slot must not publish the candidate");
        retire();
        Check(ticket->Status() == VansTextureResidencyStatus::Ready && target.GetImage().GetImageView() == original,
            "Completed candidate must remain private until committed");
        stream.CommitPreparedResidentAtIdle(target, *ticket, metadata);
        const auto published = target.GetImage().GetImageView();
        Check(published && published != original, "Commit the completed replacement view");

        const auto baseline = device.QueryGpuMemorySnapshot();
        const auto discarded = prepare(stream);
        record();
        submit();
        stream.DiscardPreparedResident(*discarded);
        stream.PrepareFrame({}, 0.0);
        const auto pending = device.QueryGpuMemorySnapshot();
        Check(discarded->Status() == VansTextureResidencyStatus::Failed &&
            pending.allocationCount == baseline.allocationCount + 1 && pending.allocationBytes > baseline.allocationBytes,
            "Discard must keep a submitted native allocation until its slot retires");
        retire();
        const auto retired = device.QueryGpuMemorySnapshot();
        Check(retired.allocationCount == baseline.allocationCount && retired.allocationBytes == baseline.allocationBytes &&
            target.GetImage().GetImageView() == published, "Retire discarded candidate without changing the active view");

        // One byte admits the request but is below the physical RGBA8 allocation.
        VansVKTextureStreaming constrained(device, io, 1);
        const auto denied = prepare(constrained);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (denied->Status() == VansTextureResidencyStatus::Preparing && std::chrono::steady_clock::now() < deadline)
        {
            constrained.PrepareFrame({}, 0.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto afterDenial = device.QueryGpuMemorySnapshot();
        Check(denied->Status() == VansTextureResidencyStatus::BudgetDenied &&
            afterDenial.allocationCount == baseline.allocationCount && afterDenial.allocationBytes == baseline.allocationBytes &&
            target.GetImage().GetImageView() == published, "Vulkan budget denial must retain the old allocation and view");
        constrained.DiscardPreparedResident(*denied);
        std::cout << "TEXTURE_STREAMING_UPLOAD_GPU_PASS cancelledCopy=1 retriedBytes=" << header.dataSize
            << " wrongSlotPreserved=1 submittedDiscardRetired=1 allocationBudgetDenied=1" << std::endl;
    }

    static void Run(VansVKDevice& device)
    {
        VANS_INIT_RENDER_THREAD();
        struct RestoreThreadRole { ~RestoreThreadRole() { VANS_CLEAR_THREAD_ROLE(); } } restoreThread;
        Check(device.ApplyCommandRecordingSettings(false, 2, false), "Configure two native frame slots");
        VerifyStreamingUploads(device);
        auto& native = device.GetLogicDevice();

        struct Resources
        {
            VansVKDevice& device;
            VkDevice native;
            PFN_vkSignalSemaphore signal;
            VkSemaphore gate = VK_NULL_HANDLE;
            std::uint64_t released = 0;
            VansTexture texture;
            VansVKImage candidate;
            std::array<VansVKBuffer, 2> readback;

            bool Release(std::uint64_t value)
            {
                const VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, gate, value};
                if (signal(native, &info) != VK_SUCCESS)
                    return false;
                released = value;
                return true;
            }

            ~Resources()
            {
                if (gate)
                {
                    if (released < 2)
                        Release(2);
                    device.WaitForIdle();
                    vkDestroySemaphore(native, gate, nullptr);
                }
                for (auto& buffer : readback)
                    buffer.DestroyVulkanBuffer(native);
                candidate.DestroyVulkanImage(native);
                texture.GetImage().DestroyVulkanImage(native);
            }
        } resources{device, native, reinterpret_cast<PFN_vkSignalSemaphore>(
            vkGetDeviceProcAddr(native, "vkSignalSemaphore"))};
        Check(resources.signal != nullptr, "Host timeline semaphore signal is unavailable");
        const VkSemaphoreTypeCreateInfo timeline{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr,
            VK_SEMAPHORE_TYPE_TIMELINE, 0};
        const VkSemaphoreCreateInfo createGate{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &timeline};
        Check(vkCreateSemaphore(native, &createGate, nullptr, &resources.gate) == VK_SUCCESS,
            "Create reader test timeline");

        constexpr VkExtent3D extent{1, 1, 1};
        constexpr auto usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        auto& original = resources.texture.GetImage();
        Check(original.CreateVulkanImage(native, extent, VK_FORMAT_R8G8B8A8_UNORM, 1, 1,
            VK_IMAGE_TYPE_2D, usage, VK_SAMPLE_COUNT_1_BIT), "Allocate old physical texture");
        Check(resources.candidate.CreateVulkanImage(native, {2, 2, 1}, VK_FORMAT_R8G8B8A8_UNORM, 1, 1,
            VK_IMAGE_TYPE_2D, usage, VK_SAMPLE_COUNT_1_BIT), "Allocate replacement physical texture");
        const VkImage oldImage = original.GetImage();
        const VkImage newImage = resources.candidate.GetImage();
        const VkDeviceSize oldBytes = original.GetAllocationSize();
        const std::weak_ptr<const VansVKResourceLifetime> lifetime = original.RetainNativeResources();
        Check(oldImage && newImage && oldImage != newImage && oldBytes != 0, "Distinct allocated physical images");

        auto& initialize = device.GetImmediateGraphicsCommandBuffer();
        Check(initialize.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Record old texture clear");
        VkImageMemoryBarrier transition{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        transition.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transition.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.srcQueueFamilyIndex = transition.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        transition.image = oldImage;
        transition.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        initialize.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {transition});
        const VkClearColorValue clear{{1.f, 0.f, 1.f, 1.f}};
        initialize.ClearColorImage(original, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, clear);
        transition.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transition.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        transition.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        initialize.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {transition});
        Check(initialize.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
            native, {initialize.GetVKCommandBuffer()}, {}, {}, initialize.m_CommandBufferFinishSubmitFence) &&
            initialize.ResetCommandBuffer(false), "Initialize old texture bytes on the graphics queue");

        constexpr std::array<std::uint8_t, 4> expected{255, 0, 255, 255};
        constexpr std::array<std::uint64_t, 2> serials{701, 702};
        const VkBufferImageCopy copy{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, extent};
        auto& slots = device.m_FrameContextRingSlots;
        for (std::uint32_t index = 0; index < serials.size(); ++index)
        {
            auto& result = resources.readback[index];
            Check(result.CreatVulkanBuffer(native, expected.size(), VK_FORMAT_R8_UINT, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
                result.PersistentMap(), "Allocate mapped reader output");

            auto& slot = slots[index];
            auto& command = slot.graphicsCommandBuffer;
            Check(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Record frame slot texture read");
            vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(), oldImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                result.GetNativeBuffer(), 1, &copy);
            const VkMemoryBarrier hostRead{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {hostRead});
            Check(command.EndCommandBufferRecord(), "Finish frame slot texture read commands");

            slot.frameContext.frameNumber = serials[index];
            VansFrameSubmitNode node;
            node.name = "StreamedTextureReader";
            node.commandBuffers.push_back(command.GetVKCommandBuffer());
            node.externalWaits.push_back({resources.gate, VK_PIPELINE_STAGE_TRANSFER_BIT, index + 1u, true});
            node.fence = command.m_CommandBufferFinishSubmitFence;
            Check(vkResetFences(native, 1, &node.fence) == VK_SUCCESS, "Reset unused frame-slot fence");
            slot.submitGraph.Bind(native, device.GetGraphicsQueue(), device.GetGraphicsQueue());
            slot.submitGraph.SetQueueTimelines(&device.m_FrameQueueTimelines);
            slot.submitGraph.AddNode(std::move(node));
            Check(slot.submitGraph.Execute(), slot.submitGraph.GetLastError());
            slot.gpuWorkPending = true;
        }

        auto& allocator = VansVKMemoryAllocator::Get();
        const auto before = allocator.QueryMemorySnapshot();
        Check(before.available, "VMA allocation snapshot available");
        const auto fenceStatus = [&](std::uint32_t slot) {
            return vkGetFenceStatus(native, slots[slot].graphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
        };
        Check(fenceStatus(0) == VK_NOT_READY && fenceStatus(1) == VK_NOT_READY, "Both recorded GPU readers must be pending before exchange");
        device.ExchangeStreamedTexture(resources.texture, resources.candidate);
        Check(resources.texture.GetImage().GetImage() == newImage && resources.candidate.GetImage() == oldImage,
            "Production streaming exchange did not replace the native image");
        resources.candidate.DestroyVulkanImage(native);
        const auto retained = allocator.QueryMemorySnapshot();
        Check(lifetime.use_count() == 2 && slots[0].textureReaderLeases.size() == 1 &&
            slots[1].textureReaderLeases.size() == 1 && retained.allocationCount == before.allocationCount &&
            retained.allocationBytes == before.allocationBytes, "Both slots must retain the retired physical image after its wrapper is destroyed");
        std::cout << "[TextureReaderGPU] exchanged oldImage=" << oldImage << " newImage=" << newImage
            << " oldBytes=" << oldBytes << " pending=0:" << serials[0] << ",1:" << serials[1]
            << " leases=" << lifetime.use_count() << std::endl;

        for (std::uint32_t index = 0; index < serials.size(); ++index)
        {
            Check(resources.Release(index + 1u), "Release only the current reader timeline value");
            Check(device.WaitForFrameContextRingSlot(slots[index]), "Retire native frame slot through the production completion path");
            auto& readback = resources.readback[index];
            readback.InvalidateMappedRange(0, expected.size());
            Check(std::memcmp(readback.GetMappedPtr(), expected.data(), expected.size()) == 0, "Retired GPU reader returned different old-image RGBA");
            Check(slots[index].textureReaderLeases.empty(), "Completed frame slot still holds the old image lease");
            const auto memory = allocator.QueryMemorySnapshot();
            if (index == 0)
                Check(lifetime.use_count() == 1 && fenceStatus(1) == VK_NOT_READY &&
                    memory.allocationCount == before.allocationCount && memory.allocationBytes == before.allocationBytes,
                    "First completed slot must keep the allocation alive for the pending second reader");
            else
                Check(lifetime.expired() && memory.allocationCount + 1 == before.allocationCount &&
                    memory.allocationBytes + oldBytes == before.allocationBytes,
                    "Last completed slot did not release the old physical image allocation");
            std::cout << "[TextureReaderGPU] retired slot=" << index << " serial=" << serials[index]
                << " rgba=255,0,255,255 leases=" << lifetime.use_count() << " allocatedBytes="
                << memory.allocationBytes << std::endl;
        }
        std::cout << "TEXTURE_READER_RETIREMENT_GPU_PASS slots=2 nativeOldImageReaders=2 oldImageReleased=1" << std::endl;
    }
};
}

void TestTextureReaderRetirementGpu(VansGraphics::VansVKDevice& device)
{
    VansGraphics::VansTextureReaderRetirementGpuContract::Run(device);
}

void TestWaterMeshResidencyGpu(VansGraphics::VansVKDevice& device, int meshDim)
{
    using namespace VansGraphics;
    Check(meshDim >= 17 && meshDim <= 257 && (meshDim & 1) != 0,
        "Residency diagnostic requires the actual odd mesh dimension in [17,257]");
    auto& allocator = VansVKMemoryAllocator::Get();
    const auto before = allocator.QueryMemorySnapshot();
    Check(before.available, "VMA allocation statistics unavailable");
    struct OwnedClipmap
    {
        VkDevice device;
        VansWaterGeometryClipmap mesh;
        ~OwnedClipmap() { mesh.Shutdown(device); }
    } owned{device.GetLogicDevice()};
    VansWaterGeometryConfig config;
    config.m_MeshDim = meshDim;
    Check(owned.mesh.Initialize(&device, config), "Real water mesh initialization failed");
    Check(owned.mesh.GetMeshDim() == meshDim, "Diagnostic mesh dimension was clamped");
    const auto during = allocator.QueryMemorySnapshot();
    Check(during.allocationCount == before.allocationCount + 2,
        "Water VB/IB measurement contains unexpected allocations");
    const auto bytes = during.allocationBytes - before.allocationBytes;
    const auto localBytes = during.deviceLocalAllocationBytes - before.deviceLocalAllocationBytes;
    const uint64_t requested = uint64_t(meshDim) * meshDim * sizeof(glm::vec2) +
        uint64_t(meshDim - 1) * (meshDim - 1) * 6 * sizeof(uint32_t);
    Check(bytes >= requested, "Allocation statistics omitted water mesh storage");
    std::cout << "WATER_MESH_RESIDENCY meshDim=" << meshDim
        << " allocations=2 requestedBytes=" << requested << " allocatedBytes=" << bytes
        << " deviceLocalBytes=" << localBytes << " allDeviceLocal=" << (bytes == localBytes)
        << std::endl;
    owned.mesh.Shutdown(owned.device);
    const auto after = allocator.QueryMemorySnapshot();
    Check(after.allocationCount == before.allocationCount &&
        after.allocationBytes == before.allocationBytes &&
        after.deviceLocalAllocationBytes == before.deviceLocalAllocationBytes,
        "Water mesh residency diagnostic leaked allocations");
    std::cout << "WATER_MESH_RESIDENCY_PASS allocationLifecycle=restored" << std::endl;
}

bool TestMeshGeometryGpuContract(bool deviceOnly,
    const std::function<void(VansGraphics::VansVKDevice&)>& additionalChecks, unsigned viewportSize)
{
    return TestMeshGeometryGpuContract(deviceOnly, additionalChecks, viewportSize,
        VansGraphics::VansPresentationMode::Window);
}

bool TestMeshGeometryGpuContract(bool deviceOnly,
    const std::function<void(VansGraphics::VansVKDevice&)>& additionalChecks, unsigned viewportSize,
    VansGraphics::VansPresentationMode presentationMode)
{
    try
    {
        // Release 同样暴露 debug-utils；下面仍强制验证层和真实 messenger，不能仅按配置拒绝。
        errors = 0;
        std::cout << "[MeshGeometryGPU] PID=" << GetCurrentProcessId() << " deviceOnly=" << deviceOnly
            << " presentation=" << (presentationMode==VansPresentationMode::Offscreen ? "Offscreen" : "Window") << std::endl;
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(layers && std::string(layers).find("VK_LAYER_KHRONOS_validation") != std::string::npos,
            "Run this contract with VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation");
        Window window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        Check(viewportSize >= 64 && viewportSize <= 2048, "Invalid fixture viewport size");
        window.handle = glfwCreateWindow(viewportSize, viewportSize, "Forest mesh geometry contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Hidden Vulkan window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{viewportSize, viewportSize}, &window, presentationMode);
        Check(device->IsInitialized(), "Native engine Vulkan device initialization failed");
        Messenger messenger{device->GetInstance()};
        const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(messenger.instance, "vkCreateDebugUtilsMessengerEXT"));
        messenger.destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(messenger.instance, "vkDestroyDebugUtilsMessengerEXT"));
        Check(createMessenger && messenger.destroy, "Vulkan debug-utils extension is unavailable");
        VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        info.pfnUserCallback = Validation;
        Check(createMessenger(messenger.instance, &info, nullptr, &messenger.handle) == VK_SUCCESS, "Validation messenger creation failed");
        CheckImageSamplerSharing(*device);
        CheckBufferRecreation(*device);
        TestAnimationRenderBindingGpu(*device);
        if (additionalChecks) additionalChecks(*device);
        if (!deviceOnly)
        {
            struct Vertex { glm::vec3 position, normal; };
            std::array<Vertex, 3> vertices{{{{-2, -12, -2}, {0, 1, 0}}, {{2, -12, -2}, {0, 1, 0}}, {{-2, -12, 2}, {0, 1, 0}}}};
            const std::array<uint32_t, 3> indices{{0, 1, 2}};
            VansMesh procedural;
            procedural.InitFromRawData(device->GetLogicDevice(), vertices.data(), 3, sizeof(Vertex), indices.data(), 3,
                {{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX}},
                {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)}});

            InputFile input;
            input.path = std::filesystem::temp_directory_path() / ("ForestGeometryContract_" + std::to_string(GetCurrentProcessId()) + ".obj");
            { std::ofstream file(input.path); file << "v -2 -12 -2\nv 2 -12 -2\nv -2 -12 2\nvn 0 1 0\nf 1//1 2//1 3//1\n"; Check(bool(file), "Mesh test input write failed"); }
            VansMesh imported(false, false);
            imported.LoadMesh(device->GetLogicDevice(), device->GetGraphicsQueue(), &device->GetImmediateGraphicsCommandBuffer(), input.path.string());
            std::cerr << "[MeshGeometryGPU] Native mesh upload finished" << std::endl;
            Check(!imported.HasCPUPlacementData(), "Imported mesh unexpectedly retained CPU placement data");
            Check(imported.GetDrawGeometry().indexType == VK_INDEX_TYPE_UINT16, "Imported mesh must exercise 16-bit indices");
            Check(device->WaitForIdle(), "GPU idle failed");
            std::cerr << "[MeshGeometryGPU] Device idle finished" << std::endl;
            TestEditorScenePickingGpu(*device, imported);
            std::vector<VansMeshGeometryData> output;
            std::string error;
            Check(VansMeshGeometryReadback::Read(*device, {&procedural, &imported}, output, error), error);
            std::cerr << "[MeshGeometryGPU] Batched readback finished" << std::endl;
            Check(output.size() == 2, "Batch readback lost a mesh");
            Vans::VansTriangleMeshData cpuMesh;
            Check(Vans::ReadStaticMeshTriangles(input.path, false, 1.0f, cpuMesh, error), error);
            Check(cpuMesh.indices == output[1].indices && cpuMesh.VertexCount() == output[1].positions.size(),
                "CPU-only import and Vulkan upload disagreed on vertex or index ordering");
            for (std::size_t vertex = 0; vertex < cpuMesh.VertexCount(); ++vertex)
            {
                const auto offset = vertex * 3u;
                const glm::vec3 position(cpuMesh.positions[offset],
                    cpuMesh.positions[offset + 1], cpuMesh.positions[offset + 2]);
                Check(position == output[1].positions[vertex],
                    "CPU-only import and Vulkan upload disagreed on vertex position");
            }
            for (const auto& mesh : output)
            {
                Check(mesh.positions.size() == 3 && mesh.normals.size() == 3 && mesh.indices.size() == 3, "Readback geometry sizes");
                for (uint32_t i = 0; i < 3; ++i)
                {
                    Check(glm::length(mesh.positions[mesh.indices[i]] - vertices[i].position) < 0.0001f, "Decoded position/index mismatch");
                    Check(glm::length(mesh.normals[mesh.indices[i]] - vertices[i].normal) < 0.0001f, "Decoded normal mismatch");
                }
            }
            const auto withNormals=output;
            Check(VansMeshGeometryReadback::Read(*device,{&procedural,&imported},output,error,{false,false}),error);
            for(size_t i=0;i<output.size();++i)
                Check(output[i].normals.empty()&&output[i].texcoords.empty()&&output[i].positions==withNormals[i].positions&&
                    output[i].indices==withNormals[i].indices,"Attribute selection changed geometry or retained unused attributes");
            // 再次读取必须反映当前 GPU 内容，不可使用先前导入数据冒充有效快照。
            vertices[0].position.x = -3.0f;
            Check(VansVKMemoryAllocator::Get().WriteToAllocation(procedural.GetGpuBuffers().vertices.GetNativeAllocation(),
                0, sizeof(vertices), vertices.data()), "GPU vertex mutation failed");
            Check(VansMeshGeometryReadback::Read(*device, {&procedural}, output, error), error);
            Check(output[0].positions[0].x == -3.0f, "Readback did not observe current GPU data");
            procedural.m_VertexInputAttributeDescriptions[0].format = VK_FORMAT_R8G8B8_UNORM;
            Check(!VansMeshGeometryReadback::Read(*device, {&procedural}, output, error) && output.empty() && !error.empty(), "Unsupported geometry must fail atomically");
        }
        Check(errors == 0, "Vulkan validation errors observed during geometry readback");
        std::cout << (deviceOnly ? "[MeshGeometryGPU] DEVICE BASELINE READY: validationErrors=0"
            : "[MeshGeometryGPU] PASS: native mesh upload/readback, float16/float32 vertices, uint16/uint32 indices, no retained CPU data, changed GPU contents, atomic failure, validationErrors=0") << std::endl;
        return true;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "[MeshGeometryGPU] FAIL: " << exception.what() << '\n';
        return false;
    }
}
