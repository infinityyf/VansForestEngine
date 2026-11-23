#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKMemoryAllocator.h"
#include "../EngineCore/RenderCore/VulkanCore/VansTexture.h"
#include "../EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansShader.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include <glm/gtc/matrix_transform.hpp>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include "../EngineCore/RenderCore/ReflectionProbeCore/VansReflectionProbeCache.h"
#include "../EngineCore/RenderCore/ReflectionProbeCore/VansReflectionProbePartitionStorage.h"
#include "../EngineCore/RenderCore/ReflectionProbeCore/VansReflectionProbePageUpload.h"
#include <glm/gtc/packing.hpp>
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <crtdbg.h>

namespace
{
    using namespace VansGraphics;
    uint32_t errors = 0, candidateViews = 0, injectedFailures = 0;
    PFN_vkCreateImageView originalCreateView = nullptr;
    PFN_vkCreateSampler originalCreateSampler = nullptr;
    PFN_vkWaitForFences originalFenceWait = nullptr;
    uint32_t fenceWaits = 0;
    void Check(bool valid, const std::string& message)
    {
        if (!valid) throw std::runtime_error(message);
    }
    VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void*)
    {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        { ++errors; std::cerr << "[ReflectionResourcesGPU validation] " << message->pMessage << std::endl; }
        return VK_FALSE;
    }
    VKAPI_ATTR VkResult VKAPI_CALL CountCreateView(VkDevice device, const VkImageViewCreateInfo* info,
        const VkAllocationCallbacks* allocator, VkImageView* view)
    {
        const auto result = originalCreateView(device, info, allocator, view);
        if (result == VK_SUCCESS) ++candidateViews;
        return result;
    }
    VKAPI_ATTR VkResult VKAPI_CALL FailCreateSampler(VkDevice, const VkSamplerCreateInfo*,
        const VkAllocationCallbacks*, VkSampler* sampler)
    {
        ++injectedFailures;
        *sampler = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    struct LateAllocationFailure
    {
        LateAllocationFailure()
        {
            candidateViews = injectedFailures = 0;
            originalCreateView = vkCreateImageView;
            originalCreateSampler = vkCreateSampler;
            vkCreateImageView = CountCreateView;
            // 在候选页已经拥有 VkImage、内存和视图后注入失败。
            vkCreateSampler = FailCreateSampler;
        }
        ~LateAllocationFailure()
        { vkCreateImageView = originalCreateView; vkCreateSampler = originalCreateSampler; }
    };
    VKAPI_ATTR VkResult VKAPI_CALL ObserveFenceWait(VkDevice device, uint32_t count,
        const VkFence* fences, VkBool32 all, uint64_t timeout)
    {
        ++fenceWaits;
        return originalFenceWait(device, count, fences, all, timeout);
    }
    struct FenceWaitObservation
    {
        FenceWaitObservation()
        {
            fenceWaits = 0;
            originalFenceWait = vkWaitForFences;
            vkWaitForFences = ObserveFenceWait;
        }
        ~FenceWaitObservation() { vkWaitForFences = originalFenceWait; }
    };
    struct Window final : INativeWindowProvider
    {
        GLFWwindow* handle = nullptr;
        ~Window() { if (handle) glfwDestroyWindow(handle); glfwTerminate(); }
        void* GetNativeWindowHandle() const override { return handle; }
    };

    struct ValidationMessenger
    {
        VkInstance instance;
        PFN_vkDestroyDebugUtilsMessengerEXT destroy;
        VkDebugUtilsMessengerEXT handle = VK_NULL_HANDLE;
        ~ValidationMessenger() { Reset(); }
        void Reset()
        {
            if (handle) destroy(instance, handle, nullptr);
            handle = VK_NULL_HANDLE;
        }
    };

    glm::vec4 StreamColor(uint32_t ordinal, uint32_t face, uint32_t mip, bool bottom)
    {
        return {float(ordinal + 1u) / 8.0f, float(face) / 8.0f,
            float(mip) / 32.0f + (bottom ? 0.5f : 0.0f), 1.0f};
    }

    void CheckPageSamples(VansVKDevice& device, VansReflectionProbeStreamPage& page,
        uint32_t resolution, uint32_t mipCount, uint32_t cubeCount, uint32_t firstOrdinal)
    {
        struct Resources
        {
            VkDevice device;
            VansVKBuffer output;
            VansComputeShader shader;
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> sets;
            ~Resources()
            {
                shader.TriggerReCreateComputePipeline();
                auto* descriptors = VansVKDescriptorManager::GetInstance();
                if (!sets.empty()) descriptors->DestroyDescriptorSet(sets);
                if (layout) descriptors->ReleaseDescriptorSetLayout(layout);
                output.DestroyVulkanBuffer(device);
            }
        } resources{device.GetLogicDevice()};
        const uint32_t sampleCount = cubeCount * 6u * mipCount * 2u;
        Check(resources.output.CreatVulkanBuffer(resources.device, sampleCount * sizeof(glm::vec4),
            VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            resources.output.PersistentMap(), "Stream sample output buffer allocation failed");
        Check(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}},
            resources.layout, resources.sets, 1), "Stream sample descriptors unavailable");
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(resources.sets[0], 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {page.Descriptor()});
        descriptors->WriteBufferDescriptor(resources.sets[0], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{resources.output.GetNativeBuffer(), 0, resources.output.GetBufferSize()}});
        descriptors->CommitDescriptorUpdates();
        const uint32_t push[]{mipCount, cubeCount};
        resources.shader.SetArtifactRoot(std::filesystem::current_path() / "Library/Artifacts/Shaders");
        Check(resources.shader.InitShader(resources.device, "Source/Tests/Fixtures/ReflectionProbe",
            {{VK_SHADER_STAGE_COMPUTE_BIT, "ReflectionProbeStreamSample.comp"}}), "Stream sample shader load failed");
        resources.shader.SetPushConstant(sizeof(push));
        auto& command = device.GetImmediateGraphicsCommandBuffer();
        Check(command.ResetCommandBuffer(false) && command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
            "Stream sample begin failed");
        command.EnsureComputeShader(resources.shader, {resources.layout});
        command.DispatchCompute(resources.shader, (sampleCount + 63u) / 64u, 1, 1, resources.sets, push, sizeof(push));
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {host});
        Check(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(
            device.GetGraphicsQueue(), resources.device, {command.GetVKCommandBuffer()}, {}, {},
            command.m_CommandBufferFinishSubmitFence), "Stream sample submit failed");
        resources.output.InvalidateMappedRange(0, resources.output.GetBufferSize());
        const auto* results = static_cast<const glm::vec4*>(resources.output.GetMappedPtr());
        uint32_t index = 0;
        for (uint32_t cube = 0; cube < cubeCount; ++cube)
            for (uint32_t face = 0; face < 6; ++face)
                for (uint32_t mip = 0; mip < mipCount; ++mip)
                    for (uint32_t half = 0; half < 2; ++half)
                    {
                        const auto actual = results[index++];
                        const auto expected = StreamColor(firstOrdinal + cube, face, mip, half && (resolution >> mip) > 1);
                        if (glm::all(glm::lessThanEqual(glm::abs(actual - expected), glm::vec4(0.0001f)))) continue;
                        std::cerr << "[ReflectionStreamGPU] sample mismatch size=" << resolution << " cube=" << cube
                            << " face=" << face << " mip=" << mip << " half=" << half
                            << " actual=" << actual.r << ',' << actual.g << ',' << actual.b << ',' << actual.a
                            << " expected=" << expected.r << ',' << expected.g << ',' << expected.b << ',' << expected.a << '\n';
                        Check(false, "Stream GPU samples do not match the DDS face, mip, row or layer");
                    }
    }

    void CheckAsyncPageUpload(VansVKDevice& device)
    {
        namespace fs = std::filesystem;
        using Clock = std::chrono::steady_clock;
        using Status = VansReflectionProbePageUpload::SubmitStatus;
        using Guid = Vans::VansAssetGuid;
        struct Output
        {
            const fs::path path = fs::current_path() / "LOG" / ("RU-" + std::to_string(GetCurrentProcessId()));
            Output()
            {
                fs::create_directories(path.parent_path());
                Check(fs::create_directory(path), "Stream upload fixture already exists");
            }
            ~Output() { std::error_code error; fs::remove_all(path, error); }
        } root;
        Vans::VansSceneReflectionProbeConfig config;
        config.sceneGuid = Guid::FromStableName("ReflectionUpload", "scene");
        auto& partition = config.partitions.emplace_back();
        partition.id = Guid::FromStableName("ReflectionUpload", "partition");
        VansReflectionProbePartitionManifest manifest;
        manifest.sceneGuid = config.sceneGuid;
        manifest.partitionGuid = partition.id;
        std::array<std::string, 3> files;
        std::array<uint64_t, 3> sizes{};
        std::string error;
        for (uint32_t i = 0; i < files.size(); ++i)
        {
            auto& authored = partition.probes.emplace_back();
            authored.id = Guid::FromStableName("ReflectionUpload", std::to_string(i));
            authored.resolution = i == 2 ? 512 : 64;
            VansReflectionProbeCacheData dds;
            dds.resolution = authored.resolution;
            std::vector<VansReflectionProbeCacheSurface> surfaces;
            Check(VansReflectionProbeCache::Describe(dds.resolution, surfaces, sizes[i], dds.mipCount, error), error);
            authored.mipCount = dds.mipCount;
            dds.texels.resize(static_cast<size_t>(sizes[i]));
            for (const auto& surface : surfaces)
                for (uint32_t row = 0; row < surface.size; ++row)
                {
                    const auto color = StreamColor(i, surface.face, surface.mip, row * 2u >= surface.size);
                    const uint16_t half[]{glm::packHalf1x16(color.r), glm::packHalf1x16(color.g),
                        glm::packHalf1x16(color.b), glm::packHalf1x16(color.a)};
                    for (uint32_t x = 0; x < surface.size; ++x)
                        std::memcpy(dds.texels.data() + surface.offset +
                            (uint64_t(row) * surface.size + x) * sizeof(half), half, sizeof(half));
                }
            Check(VansReflectionProbeCache::Encode(dds, files[i], error), error);
            manifest.probes.push_back({authored.id, authored.capturePosition, authored.nearPlane,
                authored.farPlane, authored.cullingMask, authored.resolution, authored.mipCount, 128u,
                files[i].size(), {}});
        }
        VansReflectionProbeBakeStorage writer;
        Check(writer.Prepare(root.path, manifest, error) && writer.DeletePrevious(error), error);
        for (size_t i = 0; i < files.size(); ++i)
            Check(writer.StageCube(partition.probes[i].id, files[i], error), error);
        Check(writer.Commit(error), error);
        Vans::VansDirectoryMount mount;
        Check(!Vans::VansMountDirectory(root.path, mount), "Stream upload fixture mount failed");
        Vans::VansAsyncIO io;
        VansReflectionProbeReadQueue reader(io, mount, config);
        for (uint32_t i = 0; i < files.size(); ++i)
            Check(reader.Request(i + 1, partition.id, partition.probes[i].id, Vans::VansIOPriority::High),
                "Could not request fixture cube");
        const auto wait = [&](const auto& ready, const char* message)
        {
            const auto deadline = Clock::now() + std::chrono::seconds(15);
            while (!ready())
            {
                Check(Clock::now() < deadline, message);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        };
        const auto read = [&]
        {
            VansReflectionProbeReadResult result;
            wait([&] { reader.Pump(); return reader.TryPop(result); }, "Stream read timed out");
            Check(result.status == VansReflectionProbeReadStatus::Ready, result.error);
            return result;
        };
        std::array<VansReflectionProbeReadResult, 3> contents;
        for (uint32_t i = 0; i < contents.size(); ++i)
        {
            auto result = read();
            contents.at(result.request - 1) = std::move(result);
        }

        auto& allocator = VansVKMemoryAllocator::Get();
        const auto baseline = allocator.QueryMemorySnapshot().allocationCount;
        struct Timelines
        {
            VansQueueTimelines queue;
            ~Timelines() { queue.Shutdown(); }
        } signals;
        VansReflectionProbePageUpload upload(device);
        VkDeviceSize required = 0;
        Check(!upload.Allocate(64, 1, 1, required) && required > 1 &&
            allocator.QueryMemorySnapshot().allocationCount == baseline,
            "Over-budget page increased physical allocations");
        Check(!upload.Allocate(512, 2, VK_WHOLE_SIZE, required) && !required, "Large cubes were combined into a page");
        auto compactPage = upload.Allocate(64, 2, 4u * 1024u * 1024u, required);
        auto largePage = upload.Allocate(512, 1, 24u * 1024u * 1024u, required);
        Check(compactPage && largePage && compactPage->AllocationBytes() >= sizes[0] + sizes[1] && largePage->AllocationBytes() >= sizes[2],
            "Independent streamed images failed allocation");
        Check(compactPage->AcceptCube(1, std::move(contents[1])) && upload.SubmitNext(compactPage) == Status::NoWork &&
            upload.StagingAllocationBytes() == 0 && compactPage->Descriptor().imageView == VK_NULL_HANDLE,
            "A page missing its first layer was submitted");
        Check(compactPage->AcceptCube(0, std::move(contents[0])) && largePage->AcceptCube(0, std::move(contents[2])),
            "Verified VFS bytes failed the page upload handoff");

        Check(signals.queue.Initialize(device.GetLogicDevice(), device.GetGraphicsQueue(), device.GetGraphicsQueue()),
            "Stream upload timeline fixture unavailable");
        const auto complete = [&]
        {
            FenceWaitObservation waits;
            wait([&] { const auto value = upload.Poll(); Check(value == VK_SUCCESS || value == VK_NOT_READY,
                "Vulkan stream fence query failed"); return value == VK_SUCCESS; }, "Stream upload did not retire");
            Check(fenceWaits == 0, "Stream poll waited on a fence");
        };
        const auto submit = [&](const auto& page)
        {
            FenceWaitObservation waits;
            const auto signal = signals.queue.NextSignal(device.GetGraphicsQueue());
            const auto previous = page->SubmittedBytes();
            Check(upload.SubmitNext(page, signal) == Status::Submitted, "Stream tail batch submit failed");
            signals.queue.CommitSignal(device.GetGraphicsQueue(), signal.value);
            Check(page->SubmittedBytes() > previous && page->SubmittedBytes() - previous <= upload.BatchBytes &&
                upload.HasInFlightWork() && upload.SubmitNext(page) == Status::Busy && !upload.ReleaseScratch() &&
                !page->IsReady() && page->Descriptor().imageView == VK_NULL_HANDLE,
                "Page was published or scratch reused before polling the submitted fence");
            Check(fenceWaits == 0, "Stream submission waited on a fence");
            return signal;
        };
        auto completion = submit(compactPage);
        complete();
        Check(compactPage->IsReady() && compactPage->SubmittedBytes() == sizes[0] + sizes[1] &&
            compactPage->CompletionPoint().value == completion.value, "Small page did not publish its full payload and completion point");
        uint32_t largeBatches = 0;
        while (!largePage->IsReady())
        {
            Check(largeBatches++ < 32, "Large DDS upload did not converge");
            completion = submit(largePage);
            complete();
        }
        Check(largeBatches > 1 && largePage->SubmittedBytes() == sizes[2] &&
            largePage->CompletionPoint().value == completion.value && io.Stats().bufferBytes == 0,
            "Large page did not split to the cap or release the VFS leases");
        CheckPageSamples(device, *compactPage, 64, 7, 2, 0);
        CheckPageSamples(device, *largePage, 512, 10, 1, 2);

        auto cancelled = upload.Allocate(64, 1, VK_WHOLE_SIZE, required);
        Check(cancelled && reader.Request(4, partition.id, partition.probes[0].id, Vans::VansIOPriority::High) &&
            cancelled->AcceptCube(0, read()), "Could not prepare cancellation fixture");
        submit(cancelled);
        const auto live = allocator.QueryMemorySnapshot().allocationCount;
        cancelled->Cancel();
        std::weak_ptr<VansReflectionProbeStreamPage> retired = cancelled;
        cancelled.reset();
        Check(!retired.expired() && allocator.QueryMemorySnapshot().allocationCount == live,
            "Cancellation freed a page still referenced by the GPU upload");
        complete();
        Check(retired.expired() && allocator.QueryMemorySnapshot().allocationCount + 1 == live,
            "Cancelled page did not return its VMA allocation after the fence");
        auto oldSlot = compactPage;
        compactPage.reset();
        Check(allocator.QueryMemorySnapshot().allocationCount + 1 == live, "Slot lost a page it still references");
        oldSlot.reset();
        largePage.reset();
        Check(upload.ReleaseScratch() && upload.AllocatedPageBytes() == 0 &&
            allocator.QueryMemorySnapshot().allocationCount == baseline,
            "Stream page or staging allocation remained after the final owners retired");
        std::cout << "[ReflectionStreamGPU] PASS largeBatches=" << largeBatches
            << " maxBatchBytes=" << upload.BatchBytes << " sampled=288 budget=1 cancellation=1 allocationsReturned=1 fenceWaits=0\n";
    }
}

bool TestReflectionProbeResourcesGpuContract()
{
    try
    {
#ifndef _DEBUG
        Check(false, "This native Vulkan validation contract requires a Debug build");
#endif
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
        std::cout << "[ReflectionResourcesGPU] PID=" << GetCurrentProcessId() << std::endl;
        errors = 0;
        Check(m_GraphicsDevice == nullptr, "Fixture requires a separate native process");
        { VansTexture empty; Check(!empty.GetImage().HasResources(), "Default texture unexpectedly owns resources"); }
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(layers && std::string(layers).find("VK_LAYER_KHRONOS_validation") != std::string::npos,
            "VK_LAYER_KHRONOS_validation must be explicitly enabled");
        Window window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(64, 64, "Reflection resources contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Hidden window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{64, 64}, &window);
        Check(device->IsInitialized(), "Engine Vulkan device initialization failed");
        m_GraphicsDevice = device.get();
        const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(device->GetInstance(), "vkCreateDebugUtilsMessengerEXT"));
        const auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(device->GetInstance(), "vkDestroyDebugUtilsMessengerEXT"));
        Check(createMessenger && destroyMessenger, "Vulkan debug-utils extension is unavailable");
        VkDebugUtilsMessengerCreateInfoEXT messengerInfo{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        messengerInfo.pfnUserCallback = Validation;
        ValidationMessenger messenger{device->GetInstance(), destroyMessenger};
        Check(createMessenger(device->GetInstance(), &messengerInfo, nullptr, &messenger.handle) == VK_SUCCESS,
            "Validation messenger creation failed");
        auto& shaders = VansShaderManager::Get();
        shaders.RegisterComputeShader("ReflectionProbePrefilter", "EngineAssets/Shaders/ReflectionProbePrefilter",
            sizeof(VansReflectionProbeSystem::PrefilterPushConstants));
        Check(shaders.LoadAll(std::filesystem::current_path().generic_string() + "/",
            std::filesystem::current_path()/"Library/Artifacts/Shaders", device->GetLogicDevice()),
            "Production prefilter shader load failed");
        CheckAsyncPageUpload(*device);
        {
            const auto cacheRoot = std::filesystem::temp_directory_path() /
                ("ForestSkySourceCache-" + std::to_string(GetCurrentProcessId()));
            Check(std::filesystem::create_directory(cacheRoot), "Sky cache fixture path already exists");
            VansReflectionProbeCacheData data;
            data.resolution = 32;
            std::vector<VansReflectionProbeCacheSurface> surfaces;
            uint64_t bytes = 0;
            std::string cacheError, encoded;
            Check(VansReflectionProbeCache::Describe(32, surfaces, bytes, data.mipCount, cacheError), cacheError);
            data.texels.resize(size_t(bytes), 0);
            Check(VansReflectionProbeCache::Encode(data, encoded, cacheError), cacheError);

            Vans::VansSceneReflectionProbeConfig config;
            config.sceneGuid = Vans::VansAssetGuid::FromStableName("ReflectionResources", "Scene");
            auto& partition = config.partitions.emplace_back();
            partition.id = Vans::VansAssetGuid::FromStableName("ReflectionResources", "Partition");
            auto& authored = partition.probes.emplace_back();
            authored.id = Vans::VansAssetGuid::FromStableName("ReflectionResources", "Probe");
            authored.name = "SkyCacheProbe";
            authored.resolution = 32;
            authored.mipCount = data.mipCount;

            VansReflectionProbePartitionManifest manifest;
            manifest.sceneGuid = config.sceneGuid;
            manifest.partitionGuid = partition.id;
            manifest.probes.push_back({authored.id, authored.capturePosition, authored.nearPlane,
                authored.farPlane, authored.cullingMask, authored.resolution, authored.mipCount, 128u,
                encoded.size(), {}});
            {
                VansReflectionProbeBakeStorage bake;
                Check(bake.Prepare(cacheRoot, manifest, cacheError) && bake.DeletePrevious(cacheError) &&
                    bake.StageCube(authored.id, encoded, cacheError) && bake.Commit(cacheError), cacheError);
            }
            struct Jobs
            {
                Jobs() { Vans::VansJobSystem::Get().Initialize(2); }
                ~Jobs() { Vans::VansJobSystem::Get().Shutdown(); }
            } jobs;
            auto io = std::make_shared<Vans::VansAsyncIO>();
            VansReflectionProbePageUpload upload(*device);
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> sets;
            Check(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
                {GLOBAL_BINDING_REFLECTION_PROBE_SPECULAR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ReflectionProbeMaxTexturePages, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                {GLOBAL_BINDING_REFLECTION_PROBE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                {GLOBAL_BINDING_REFLECTION_PROBE_INDEX, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}}, layout, sets, 2),
                "Reflection descriptor allocation failed");
            const auto prepare = [&](VansReflectionProbeSystem& probes, const auto& source)
            {
                probes.SetContentIO(io);
                probes.LoadFromSceneConfig(source, "SkyCacheContract.json", cacheRoot);
                Check(probes.CreateGPUResources(*device, device->GetImmediateGraphicsCommandBuffer()), probes.GetPlacementError());
                probes.UpdateGlobalDescriptors(sets);
                const auto snapshot = probes.GetEditorSnapshot();
                Check(snapshot && !snapshot->results[0].valid && snapshot->bytes == 0,
                    "Scene resource creation eagerly loaded a reflection page");
            };
            VansRenderViewSnapshot view;
            view.cameraIdentity = 1;
            const auto frame = [&](VansReflectionProbeSystem& probes, uint32_t slot, double now, uint32_t activeSlots = 2)
            {
                const auto completed = upload.Poll();
                Check(completed == VK_SUCCESS || completed == VK_NOT_READY, "Reflection tail poll failed");
                Check(probes.PrepareStreamingFrame(upload, view, now, slot, activeSlots), "Reflection slot publication failed");
                probes.SubmitStreamingTail(upload);
            };
            const auto wait = [&](VansReflectionProbeSystem& probes, const auto& ready, double now = 0.0)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                uint32_t tick = 0;
                while (!ready())
                {
                    Check(std::chrono::steady_clock::now() < deadline, "Camera reflection streaming timed out");
                    frame(probes, tick % 2, now);
                    ++tick;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            };
            for (const bool retainPreview : {false, true})
            {
                VansReflectionProbeSystem probes;
                view = {};
                view.cameraIdentity = 1;
                prepare(probes, config);
                wait(probes, [&] { return probes.GetEditorSnapshot()->results[0].valid; });
                Check(probes.GetEditorSnapshot()->results[0].status == "Resident", "Published probe has no resident state");
                frame(probes, 0, 5.0);
                frame(probes, 1, 5.0);
                const auto resident = probes.GetEditorSnapshot();
                auto page = resident->pages[resident->results[0].texturePage];
                Check(!page.expired(), "Published probe has no page lease");
                view.position = {1000,0,0};
                view.view = glm::lookAt(view.position, view.position + view.forward, view.up);
                ++view.cameraCutSerial;
                frame(probes, 0, 10.0);
                frame(probes, 0, 17.0);
                Check(!probes.GetEditorSnapshot()->results[0].valid && !page.expired(),
                    "Withdrawal must preserve the old frame-slot page until that slot retires");
                auto previewLease = retainPreview ? page.lock() : nullptr;
                frame(probes, 1, 18.0);
                if (!previewLease)
                {
                    Check(page.expired() && upload.AllocatedPageBytes() == 0,
                        "Both frame slots retired without returning the page budget");
                    // The editor snapshot samples the budget before publishing the frame slot.
                    frame(probes, 0, 18.0);
                    Check(probes.GetEditorSnapshot()->bytes == 0,
                        "The next streaming tick failed to publish the returned page budget");
                }
                probes.Clear(device->GetLogicDevice());
                if (previewLease)
                {
                    Check(upload.AllocatedPageBytes() == previewLease->AllocationBytes(),
                        "A retained preview from the old scene escaped the device page budget");
                    previewLease.reset();
                    Check(page.expired() && upload.AllocatedPageBytes() == 0,
                        "Physical page budget was not returned after the last preview");
                }
            }
            auto mismatched = config;
            mismatched.partitions[0].probes[0].capturePosition[0] += 1.0f;
            VansReflectionProbeSystem probes;
            view = {};
            view.cameraIdentity = 1;
            prepare(probes, mismatched);
            wait(probes, [&] { return probes.GetEditorSnapshot()->results[0].status == "Capture mismatch"; });
            Check(!probes.GetEditorSnapshot()->results[0].valid, "A different capture position reused an old cube");
            probes.Clear(device->GetLogicDevice());

            constexpr uint64_t MiB = 1024u * 1024u;
            VkDeviceSize cubeBytes = 0;
            Check(!upload.Allocate(128, 1, 1, cubeBytes) && cubeBytes >= MiB,
                "Fixture requires an actual 128-face image requirement");
            auto pressure = config;
            pressure.partitions.clear();
            pressure.streaming.gpuBudgetMiB = uint32_t((3 * cubeBytes + MiB - 1) / MiB);
            const uint64_t pressureBudget = pressure.streaming.gpuBudgetMiB * MiB;
            Check(3 * cubeBytes >= 3 * pressureBudget / 4 && 2 * cubeBytes > pressureBudget / 2,
                "Fixture cannot exercise both watermarks on this device");
            data.resolution = 128;
            Check(VansReflectionProbeCache::Describe(128, surfaces, bytes, data.mipCount, cacheError), cacheError);
            data.texels.resize(size_t(bytes), 0);
            std::string pressureDDS;
            Check(VansReflectionProbeCache::Encode(data, pressureDDS, cacheError), cacheError);
            std::vector<VansReflectionProbePartitionManifest> pressureManifests;
            for (const float x : {0.0f, 20.0f, 31.0f})
            {
                auto& zone = pressure.partitions.emplace_back();
                zone.name = "Pressure " + std::to_string(pressure.partitions.size());
                zone.id = Vans::VansAssetGuid::FromStableName("ReflectionResources", zone.name);
                auto& point = zone.probes.emplace_back();
                point.id = Vans::VansAssetGuid::FromStableName("ReflectionResources", zone.name + " Probe");
                point.position = point.capturePosition = {x, 0.0f, 0.0f};
                point.boxMin = {x - 1.0f, -1.0f, -1.0f};
                point.boxMax = {x + 1.0f, 1.0f, 1.0f};
                point.blendDistance = 0.25f;
                auto& record = pressureManifests.emplace_back();
                record.sceneGuid = pressure.sceneGuid;
                record.partitionGuid = zone.id;
                record.probes.push_back({point.id, point.capturePosition, point.nearPlane, point.farPlane,
                    point.cullingMask, point.resolution, point.mipCount, 128u, pressureDDS.size(), {}});
                VansReflectionProbeBakeStorage stage;
                Check(stage.Prepare(cacheRoot, record, cacheError) && stage.DeletePrevious(cacheError) &&
                    stage.StageCube(point.id, pressureDDS, cacheError) && stage.Commit(cacheError), cacheError);
            }
            const auto cameraX = [&](float x)
            {
                view.position = {x, 0.0f, 0.0f};
                view.view = glm::lookAt(view.position, view.position + view.forward, view.up);
            };
            const auto result = [&](size_t index) { return probes.GetEditorSnapshot()->results.at(index); };
            view = {};
            view.cameraIdentity = 1;
            cameraX(20.0f);
            prepare(probes, pressure);
            wait(probes, [&] { return result(0).valid && result(1).valid && result(2).valid; });
            frame(probes, 0, 5.0);
            frame(probes, 1, 5.0);
            Check(upload.AllocatedPageBytes() == 3 * cubeBytes, "Pressure fixture did not start above the high watermark");
            auto farPreview = probes.GetEditorSnapshot()->pages.at(result(2).texturePage).lock();
            Check(bool(farPreview), "Pressure fixture did not retain the far preview");
            cameraX(-20.0f);
            ++view.cameraCutSerial;
            frame(probes, 0, 5.1);
            Check(result(0).valid && result(1).valid && !result(2).valid &&
                result(2).status == "Evicted by high water" && upload.AllocatedPageBytes() == 3 * cubeBytes,
                "High-water withdrawal must evict the farthest cold page and retain its physical lease");
            frame(probes, 1, 5.2);
            Check(result(0).valid && !result(1).valid && result(1).status == "Evicted by high water",
                "Watermark hysteresis stopped before reaching the low target");
            frame(probes, 0, 5.3);
            Check(upload.AllocatedPageBytes() == 2 * cubeBytes, "A retired slot freed the wrong physical allocation");
            farPreview.reset();
            Check(upload.AllocatedPageBytes() == cubeBytes && cubeBytes <= pressureBudget / 2,
                "The last preview lease did not return the high-water page budget");
            probes.Clear(device->GetLogicDevice());

            cameraX(20.0f);
            ++view.cameraCutSerial;
            prepare(probes, pressure);
            wait(probes, [&] { return result(0).valid && result(1).valid && result(2).valid; });
            cameraX(-20.0f);
            ++view.cameraCutSerial;
            frame(probes, 0, 5.1, 1);
            Check(!result(2).valid && result(1).valid && upload.AllocatedPageBytes() == 2 * cubeBytes &&
                2 * cubeBytes < 3 * pressureBudget / 4, "Fixture did not reach the band below high water");
            frame(probes, 0, 5.2, 1);
            Check(result(0).valid && !result(1).valid && upload.AllocatedPageBytes() == cubeBytes,
                "Reclamation did not continue across the hysteresis band");
            probes.Clear(device->GetLogicDevice());

            auto prediction = pressure;
            prediction.partitions.resize(1);
            prediction.partitions[0].probes[0].residencyClass = Vans::VansReflectionProbeResidencyClass::Detail;
            prediction.streaming.releaseDistanceMeters = 50.0f;
            view = {};
            view.cameraIdentity = 1;
            cameraX(-64.0f);
            prepare(probes, prediction);
            frame(probes, 0, 0.0);
            cameraX(-59.0f);
            wait(probes, [&] { return result(0).valid; }, 0.2);
            Check(upload.AllocatedPageBytes() <= pressureBudget / 2, "Prefetch crossed the physical low watermark");
            frame(probes, 0, 2.0);
            frame(probes, 1, 8.1);
            Check(!result(0).valid && result(0).status == "Cold", "Stopped camera retained an expired velocity prediction");
            probes.Clear(device->GetLogicDevice());

            prediction.streaming.gpuBudgetMiB = uint32_t((cubeBytes + MiB - 1) / MiB);
            view = {};
            view.cameraIdentity = 1;
            cameraX(-64.0f);
            prepare(probes, prediction);
            frame(probes, 0, 0.0);
            cameraX(-59.0f);
            frame(probes, 1, 0.2);
            Check(upload.AllocatedPageBytes() == 0, "Prefetch admitted a page larger than the entire low-water cap");
            cameraX(0.0f);
            ++view.cameraCutSerial;
            wait(probes, [&] { return result(0).valid; }, 0.4);
            probes.Clear(device->GetLogicDevice());

            auto limited = config;
            limited.streaming.gpuBudgetMiB = 1;
            auto tooLarge = pressure.partitions.front();
            tooLarge.probes.front().resolution = 512;
            tooLarge.probes.front().mipCount = 10;
            limited.partitions.insert(limited.partitions.begin(), std::move(tooLarge));
            view = {};
            view.cameraIdentity = 1;
            prepare(probes, limited);
            wait(probes, [&] { return result(1).valid; });
            Check(!result(0).valid && result(0).status == "Page exceeds budget" &&
                upload.AllocatedPageBytes() <= MiB, "Oversized coverage blocked admissible coverage");
            probes.Clear(device->GetLogicDevice());
            Check(upload.AllocatedPageBytes() == 0, "Pressure fixtures left physical page bytes");
            for (const auto& record : pressureManifests)
            {
                VansReflectionProbeBakeStorage cleanup;
                Check(cleanup.Prepare(cacheRoot, record, cacheError) && cleanup.DeletePrevious(cacheError), cacheError);
            }
            std::cout << "[ReflectionPressureGPU] PASS pageBytes=" << cubeBytes << " budgetBytes=" << pressureBudget
                << " highWater=1 lowWater=1 belowHighHysteresis=1 prefetchCap=1 previewAccounting=1 stoppedPrediction=1 oversizedSkipped=1\n";

            VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(sets);
            VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);

            VansReflectionProbeBakeStorage cleanup;
            Check(cleanup.Prepare(cacheRoot, manifest, cacheError) && cleanup.DeletePrevious(cacheError), cacheError);
            std::cout << "[ReflectionPartitionGPU] PASS: camera demand, cold bootstrap, slot publication, physical retirement, cross-scene preview budget, capture mismatch" << std::endl;
        }
        {
            auto scene = std::make_unique<VansScene>();
            VansReflectionProbeSystem probes;
            Vans::VansSceneReflectionProbeConfig config;
            config.sceneGuid = Vans::VansAssetGuid::FromStableName("ReflectionResources", "GpuScene");
            auto& partition = config.partitions.emplace_back();
            partition.id = Vans::VansAssetGuid::FromStableName("ReflectionResources", "GpuPartition");
            auto& authored = partition.probes.emplace_back();
            authored.id = Vans::VansAssetGuid::FromStableName("ReflectionResources", "GpuProbe");
            authored.name = "ResourceContractProbe";
            authored.resolution = 32;
            authored.mipCount = 6;
            authored.position = {0, 2, 0};
            authored.boxMin = {-4, 0, -4};
            authored.boxMax = {4, 4, 4};
            probes.LoadFromSceneConfig(config, "ReflectionResourcesContract.json");
            auto& command = device->GetImmediateGraphicsCommandBuffer();
            auto& allocator = VansVKMemoryAllocator::Get();
            const auto beforeCreate = allocator.QueryMemorySnapshot().allocationCount;
            Check(probes.CreateGPUResources(*device, command), probes.GetPlacementError());
            Check(allocator.QueryMemorySnapshot().allocationCount == beforeCreate + 5,
                "Cold reflection allocation must be one neutral cube and two slots of metadata");
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> sets;
            Check(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
                {GLOBAL_BINDING_REFLECTION_PROBE_SPECULAR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ReflectionProbeMaxTexturePages, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                {GLOBAL_BINDING_REFLECTION_PROBE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                {GLOBAL_BINDING_REFLECTION_PROBE_INDEX, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}}, layout, sets, 2),
                "Reflection descriptor allocation failed");
            Check(sets.size() == 2, "Both reflection frame descriptor sets must be allocated");
            probes.UpdateGlobalDescriptors(sets);
            const auto originalCount = probes.GetProbes().size();
            Check(probes.GetEditorSnapshot()->bytes == 0, "Cold scene has a local page");
            auto resized = probes.GetProbes();
            resized[0].resolution = 64; resized[0].mipCount = 7;
            for (uint32_t attempt = 0; attempt != 3; ++attempt)
            {
                {
                    LateAllocationFailure failure;
                    const bool applied = attempt == 0 ? probes.CreateGPUResources(*device, command) :
                        probes.ApplySettings(*scene, *device, probes.GetPlacementSettings(), probes.GetLightingSettings(),
                            probes.GetEditorState(), resized, false);
                    Check(!applied, "Late allocation failure was not reported");
                }
                Check(candidateViews >= 1 && injectedFailures == 1, "Failure did not occur after candidate image allocation");
                Check(probes.GetProbes().size() == originalCount && probes.GetEditorSnapshot()->bytes == 0 &&
                    probes.GetProbes()[0].resolution == 32 && probes.BuildAuthoringConfig().partitions[0].probes[0].resolution == 32,
                    "Failed rebuild replaced the authored layout or cold residency");
                Check(!probes.GetPlacementError().empty(), "Failure reason was lost");
            }
            auto edits = probes.GetProbes();
            edits[0].position.x = 1.0f; edits[0].intensity = 0.75f;
            Check(probes.ApplySettings(*scene, *device, probes.GetPlacementSettings(), probes.GetLightingSettings(),
                probes.GetEditorState(), edits, false), probes.GetPlacementError());
            Check(probes.GetGPUProbes()[0].positionAndRadius.x == 1.0f &&
                probes.GetGPUProbes()[0].fadeAndIntensity.y == 0.75f && probes.GetGPUProbes()[0].specularAndMip.z == 5.0f,
                "Metadata-only edit lost influence, intensity or mip");
            edits[0].resolution = 64; edits[0].mipCount = 7;
            Check(probes.ApplySettings(*scene, *device, probes.GetPlacementSettings(), probes.GetLightingSettings(),
                probes.GetEditorState(), edits, false), probes.GetPlacementError());
            Check(probes.GetProbeResolution(0) == 64 &&
                probes.BuildAuthoringConfig().partitions[0].probes[0].resolution == 64 && probes.GetPlacementError().empty(),
                "Successful rebuild did not publish new author configuration and clear the error");
            Check(device->WaitForIdle(), "GPU idle failed before fixture cleanup");
            VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(sets);
            VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);
            probes.Clear(device->GetLogicDevice());
        }
        Check(errors == 0, "Vulkan validation errors during resource transaction checks");
        std::cout << "[ReflectionResourcesGPU] CHECKS PASS: no startup capture workspace; three late allocation failures preserve resources; metadata edits; full rebuild; validationErrors=0" << std::endl;
        messenger.Reset();
        device.reset();
        m_GraphicsDevice = nullptr;
        { VansTexture empty; }
        std::cout << "[ReflectionResourcesGPU] PASS: device teardown completed" << std::endl;
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "[ReflectionResourcesGPU] FAIL: " << error.what() << std::endl;
        return false;
    }
}
