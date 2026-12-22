#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansSkyLighting.h"
#include "../AtmosphereCore/VansAtmosphereSystem.h"
#include "../CloudCore/VansVolumetricCloudSystem.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../VansShaderManager.h"
#include "../../SceneCore/VansSceneRenderSettingsConfig.h"
#include "../../Util/VansLog.h"

#include <cstring>
#include <sstream>

namespace VansGraphics
{
    namespace
    {
        constexpr VkPipelineStageFlags Readers = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        constexpr uint32_t MaxMipDescriptors = 12;
        constexpr VkFormat SkyFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

        struct SkySetup
        {
            VkDevice device;
            std::array<VansVKBuffer, 4> buffers;
            std::array<VkDescriptorSetLayout, 3> layouts{};
            std::array<std::vector<VkDescriptorSet>, 3> sets;
            VkImageView captureView = VK_NULL_HANDLE;

            ~SkySetup()
            {
                auto* descriptors = VansVKDescriptorManager::GetInstance();
                for (size_t i = 0; i < layouts.size(); ++i)
                {
                    if (!sets[i].empty()) descriptors->DestroyDescriptorSet(sets[i]);
                    if (layouts[i]) descriptors->ReleaseDescriptorSetLayout(layouts[i]);
                }
                VansVKImage::DestroyImageView(device, captureView);
                for (auto& buffer : buffers) buffer.DestroyVulkanBuffer(device);
            }

            template<class T>
            bool Upload(size_t index, const T& data)
            {
                auto& buffer = buffers[index];
                return buffer.CreatVulkanBuffer(device, sizeof(T), VK_FORMAT_R32_UINT,
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                    buffer.SetBufferData(&data, 0, sizeof(T));
            }

            VkDescriptorBufferInfo Buffer(size_t index) const
            {
                return {buffers[index].GetNativeBuffer(), 0, buffers[index].GetBufferSize()};
            }
        };

        void Transition(VansVKCommandBuffer& command, VansVKImage& image,
            VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
            VkAccessFlags srcAccess, VkAccessFlags dstAccess, VkImageLayout layout)
        {
            image.SetImageMemoryBarrier(command, srcStage, dstStage,
                {image.GetImage(), srcAccess, dstAccess, image.GetImageLayout(), layout,
                 VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
        }

        template<class T>
        void Hash(uint64_t& hash, const T& data)
        {
            const auto* bytes = reinterpret_cast<const unsigned char*>(&data);
            for (size_t i = 0; i < sizeof(data); ++i)
            {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
        }

        uint64_t CaptureSettingsKey(const Vans::VansSceneSkyLightingSettingsConfig& settings)
        {
            const auto& capture = settings.capture;
            uint64_t key = 14695981039346656037ull;
            const std::array<uint32_t, 4> filter{capture.resolution, capture.mipCount,
                capture.diffuseSamples, capture.specularSamples};
            Hash(key, filter);
            Hash(key, capture.diffuseResolution);
            Hash(key, settings.enabled);
            Hash(key, capture.referencePosition);
            Hash(key, capture.groundRadianceLimit);
            return key;
        }

        bool AllocateCube(VkDevice device, VansTexture& texture, uint32_t size, uint32_t mipCount)
        {
            return texture.GetImage().CreateVulkanImage(device, {size, size, 1}, SkyFormat,
                mipCount, 1, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_SAMPLE_COUNT_1_BIT, true, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        }
    }

    struct VansSkyLighting::CaptureInputs
    {
        VansAtmosphereSystem::SkyCaptureInputs atmosphere{};
        VansVolumetricCloudRuntimeParamsGPU cloud{};
        VansVolumetricCloudSystem::SamplingResources noise{};
        decltype(VansShaderManager::Get().FindComputeShader("")) captureShader = nullptr;
        decltype(captureShader) diffuseShader = nullptr;
        decltype(captureShader) specularShader = nullptr;
        uint64_t sourceHash = 0;
    };

    struct VansSkyLighting::CaptureWork
    {
        explicit CaptureWork(VkDevice logicalDevice) : device(logicalDevice), setup{logicalDevice} {}
        ~CaptureWork()
        {
            submission.Shutdown();
            if (command.m_CommandBufferFinishSubmitFence)
                vkDestroyFence(device, command.m_CommandBufferFinishSubmitFence, nullptr);
            command.DestroyVulkanCommandBuffer(device);
        }

        VkDevice device;
        std::unique_ptr<Resources> outputs;
        SkySetup setup;
        VansVKCommandBuffer command;
        VansFrameSubmitOrchestrator submission;
        VansQueueTimelinePoint completion;
    };

    VansSkyLighting::VansSkyLighting() = default;
    VansSkyLighting::~VansSkyLighting() = default;

    VansSkyLighting::Resources::~Resources()
    {
        for (auto* texture : {radiance.get(), diffuse.get(), specular.get()})
            if (texture) texture->GetImage().DestroyVulkanImage(device);
        sh.DestroyVulkanBuffer(device);
    }

    bool VansSkyLighting::Initialize(VansVKDevice& device, VansVKCommandBuffer& command,
        VansAtmosphereSystem& atmosphere, VansVolumetricCloudSystem* clouds,
        const Vans::VansSceneSkyLightingSettingsConfig& settings,
        const VansAtmosphereLightingFrame& lighting)
    {
        if (m_Resources || m_Pending) return false;
        auto logicalDevice = device.GetLogicDevice();
        CaptureWork work(logicalDevice);
        for (auto& buffer : m_Parameters)
            if (!buffer.CreatVulkanBuffer(logicalDevice, sizeof(glm::vec4), VK_FORMAT_R32_SFLOAT,
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) return false;

        CaptureInputs inputs;
        if (!PrepareCaptureInputs(device, atmosphere, clouds, settings, lighting, inputs)) return false;
        const bool submitted = RecordCapture(command, inputs, settings, work) &&
            VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), logicalDevice,
                {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence);
        if (!command.ResetCommandBuffer(false) || !submitted) return false;
        const auto frame = BuildSkyLightingFrame(settings.intensity, settings.enabled);
        for (uint32_t slot = 0; slot < m_Parameters.size(); ++slot)
            if (!UploadFrame(frame, slot)) return false;
        m_Resources = std::move(work.outputs);
        LogPublication(frame.intensity);
        return true;
    }

    bool VansSkyLighting::PrepareCaptureInputs(VansVKDevice& device,
        VansAtmosphereSystem& atmosphere, VansVolumetricCloudSystem* clouds,
        const Vans::VansSceneSkyLightingSettingsConfig& settings,
        const VansAtmosphereLightingFrame& lighting, CaptureInputs& inputs) const
    {
        inputs.sourceHash = CaptureSettingsKey(settings);
        if (!settings.enabled) return true;

        auto& shaders = VansShaderManager::Get();
        inputs.captureShader = shaders.FindComputeShader("SkyEnvironmentCapture");
        inputs.diffuseShader = shaders.FindComputeShader("PreConDiffuseEnvironment");
        inputs.specularShader = shaders.FindComputeShader("PreConSpecularEnvironment");
        const auto& position = settings.capture.referencePosition;
        if (clouds)
        {
            inputs.cloud = clouds->BuildRuntimeParameters();
            inputs.noise = clouds->GetSamplingResources(device.GetFrameResourceSlot());
        }
        else
        {
            inputs.cloud.medium.density = 0;
            inputs.noise.mainNoise = inputs.noise.detailNoise = atmosphere.GetNeutralLocalMediaDescriptor();
        }
        if (!inputs.captureShader || !inputs.diffuseShader || !inputs.specularShader ||
            !atmosphere.GetSkyCaptureInputs({position[0], position[1], position[2]}, lighting, inputs.atmosphere) ||
            !inputs.noise.mainNoise.imageView || !inputs.noise.detailNoise.imageView) return false;

        // Only hash inputs used by the cubemap, independently of the view and exposure.
        auto& hash = inputs.sourceHash;
        const auto& medium = inputs.atmosphere.atmosphere;
        const auto& frame = inputs.atmosphere.frame;
        Hash(hash, medium.planetRadiiMeters);
        Hash(hash, medium.rayleighScatteringAndScaleHeight);
        Hash(hash, medium.mieScatteringAndScaleHeight);
        Hash(hash, medium.mieAbsorptionAndAnisotropy);
        Hash(hash, medium.ozoneAbsorptionAndCenterAltitude);
        Hash(hash, medium.ozoneHalfWidthAndGroundAlbedo);
        Hash(hash, medium.aerialPerspectiveAndVolumetricLighting.y);
        Hash(hash, medium.featureFlags.x);
        Hash(hash, glm::uvec2(medium.lutSampleCounts));
        Hash(hash, medium.lutDimensions);
        Hash(hash, frame.planetCenterRelativeToCameraMeters);
        for (const auto& body : frame.lighting.celestialBodies)
        {
            Hash(hash, body.directionAndValidity);
            Hash(hash, body.topOfAtmosphereIrradiance);
        }
        Hash(hash, inputs.cloud.medium.density);
        if (inputs.cloud.medium.density > 1e-7f)
        {
            Hash(hash, inputs.cloud.medium);
            Hash(hash, inputs.cloud.shadowRayMarchParameters.z);
            Hash(hash, frame.lighting.preparedMainLightDirectionAndValidity);
            Hash(hash, frame.lighting.preparedMainLightColorAndIntensity);
        }
        for (const auto* shader : {inputs.captureShader, inputs.diffuseShader, inputs.specularShader})
            Hash(hash, shader->GetShaderBinaryHash());
        return true;
    }

    bool VansSkyLighting::RecordCapture(VansVKCommandBuffer& command, const CaptureInputs& inputs,
        const Vans::VansSceneSkyLightingSettingsConfig& settings, CaptureWork& work)
    {
        const auto& config = settings.capture;
        auto logicalDevice = work.device;
        auto& next = work.outputs;
        next = std::make_unique<Resources>();
        next->device = logicalDevice;
        next->radiance = std::make_unique<VansTexture>();
        next->diffuse = std::make_unique<VansTexture>();
        next->specular = std::make_unique<VansTexture>();
        next->sourceHash = inputs.sourceHash;
        const std::array<float, 27> zeroSH{};
        const uint32_t size = settings.enabled ? config.resolution : 1u;
        if (!AllocateCube(logicalDevice, *next->radiance, size, 1) ||
            !AllocateCube(logicalDevice, *next->diffuse, settings.enabled ? config.diffuseResolution : 1u, 1) ||
            !AllocateCube(logicalDevice, *next->specular, size, settings.enabled ? config.mipCount : 1u) ||
            !next->sh.CreatVulkanBuffer(logicalDevice, sizeof(zeroSH), VK_FORMAT_R32_SFLOAT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
            !next->sh.SetBufferData(zeroSH.data(), 0, sizeof(zeroSH))) return false;

        next->radiance->GetImage().SetAllocationDiagnosticName("Environment/Sky/Radiance");
        next->diffuse->GetImage().SetAllocationDiagnosticName("Environment/Sky/Diffuse");
        next->specular->GetImage().SetAllocationDiagnosticName("Environment/Sky/Specular");
        next->sh.SetAllocationDiagnosticName("Environment/Sky/SH");
        const auto& ground = config.groundRadianceLimit;
        next->captureInfo.enabled = settings.enabled;
        next->captureInfo.groundRadianceLimit = ground;
        const CapturePushConstants push{{ground[0], ground[1], ground[2], 0.0f}};
        const std::array<uint32_t, 4> filter{config.resolution, config.mipCount, config.diffuseSamples, config.specularSamples};

        auto& raw = next->radiance->GetImage();
        auto& diffuse = next->diffuse->GetImage();
        auto& specular = next->specular->GetImage();
        auto* captureShader = inputs.captureShader;
        auto* diffuseShader = inputs.diffuseShader;
        auto* specularShader = inputs.specularShader;

        auto& setup = work.setup;
        if (settings.enabled)
        {
            const auto& input = inputs.atmosphere;
            const auto& noise = inputs.noise;
            if (!setup.Upload(0, input.atmosphere) || !setup.Upload(1, input.frame) ||
                !setup.Upload(2, inputs.cloud) || !setup.Upload(3, filter)) return false;

            const auto& center = input.frame.planetCenterRelativeToCameraMeters;
            next->captureInfo.planetCenterRelativeToCaptureMeters = {center.x, center.y, center.z};
            next->captureInfo.planetBottomRadiusMeters = input.atmosphere.planetRadiiMeters.x;

            constexpr auto Compute = VK_SHADER_STAGE_COMPUTE_BIT;
            constexpr auto Uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            constexpr auto Storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            constexpr auto Sampler = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            const auto allocate = [&](size_t index, const std::vector<VkDescriptorSetLayoutBinding>& bindings)
            {
                return VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
                    bindings, setup.layouts[index], setup.sets[index]) && setup.sets[index].size() == 1;
            };
            if (!allocate(0, {{20, Uniform, 1, Compute, nullptr}, {21, Uniform, 1, Compute, nullptr},
                    {22, Sampler, 1, Compute, nullptr}, {23, Sampler, 1, Compute, nullptr},
                    {33, Uniform, 1, Compute, nullptr}}) ||
                !allocate(1, {{0, Storage, 1, Compute, nullptr}, {2, Uniform, 1, Compute, nullptr},
                    {3, Sampler, 1, Compute, nullptr}, {4, Sampler, 1, Compute, nullptr}}) ||
                !allocate(2, {{0, Sampler, 1, Compute, nullptr}, {1, Storage, 1, Compute, nullptr},
                    {2, Storage, MaxMipDescriptors, Compute, nullptr}, {3, Uniform, 1, Compute, nullptr},
                    {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, Compute, nullptr}})) return false;
            setup.captureView = raw.CreateMipArrayView(logicalDevice, 0);
            if (!setup.captureView) return false;
            std::vector<VkDescriptorImageInfo> mipViews;
            for (uint32_t mip = 0; mip < MaxMipDescriptors; ++mip)
            {
                const auto view = specular.GetImageMipView((std::min)(mip, config.mipCount - 1u));
                if (!view) return false;
                mipViews.push_back({VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL});
            }
            const auto a = setup.sets[0][0];
            const auto c = setup.sets[1][0];
            const auto f = setup.sets[2][0];
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteBufferDescriptor(a, 20, Uniform, {setup.Buffer(0)});
            descriptors->WriteBufferDescriptor(a, 21, Uniform, {setup.Buffer(1)});
            descriptors->WriteImageDescriptor(a, 22, Sampler, {input.transmittance});
            descriptors->WriteImageDescriptor(a, 23, Sampler, {input.multiScattering});
            descriptors->WriteBufferDescriptor(a, 33, Uniform, {setup.Buffer(2)});
            descriptors->WriteImageDescriptor(c, 0, Storage, {{VK_NULL_HANDLE, setup.captureView, VK_IMAGE_LAYOUT_GENERAL}});
            descriptors->WriteBufferDescriptor(c, 2, Uniform, {setup.Buffer(2)});
            descriptors->WriteImageDescriptor(c, 3, Sampler, {noise.mainNoise});
            descriptors->WriteImageDescriptor(c, 4, Sampler, {noise.detailNoise});
            descriptors->WriteImageDescriptor(f, 0, Sampler,
                {{raw.GetSampler(), raw.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
            descriptors->WriteImageDescriptor(f, 1, Storage, {{VK_NULL_HANDLE, diffuse.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
            descriptors->WriteImageDescriptor(f, 2, Storage, mipViews);
            descriptors->WriteBufferDescriptor(f, 3, Uniform, {setup.Buffer(3)});
            descriptors->WriteBufferDescriptor(f, 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{next->sh.GetNativeBuffer(), 0, sizeof(zeroSH)}});
            descriptors->CommitDescriptorUpdates();
        }

        if (!command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)) return false;
        constexpr auto Top = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        constexpr auto Transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
        constexpr auto Compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (settings.enabled)
        {
            Transition(command, raw, Top, Compute, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
            command.EnsureComputeShader(*captureShader, {setup.layouts[0], setup.layouts[1]});
            const uint32_t captureGroups = (config.resolution + 7) / 8;
            command.DispatchCompute(*captureShader, captureGroups, captureGroups, 6,
                {setup.sets[0][0], setup.sets[1][0]}, &push, sizeof(push));

            Transition(command, raw, Compute, Transfer, VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            Transition(command, specular, Top, Transfer, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkImageCopy base{};
            base.srcSubresource = base.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6};
            base.extent = {config.resolution, config.resolution, 1};
            command.CopyImageRegions(raw, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                specular, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, {base});
            Transition(command, raw, Transfer | Compute, Readers, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT, Read);
            Transition(command, specular, Transfer, Compute, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
            Transition(command, diffuse, Top, Compute, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);

            const uint32_t diffuseGroups = (config.diffuseResolution + 7) / 8;
            const uint32_t specularGroups = ((config.resolution >> 1) + 7) / 8;
            command.EnsureComputeShader(*diffuseShader, {setup.layouts[2]});
            command.DispatchCompute(*diffuseShader, diffuseGroups, diffuseGroups, 6, setup.sets[2]);
            command.EnsureComputeShader(*specularShader, {setup.layouts[2]});
            command.DispatchCompute(*specularShader, specularGroups, specularGroups, 6 * (config.mipCount - 1), setup.sets[2]);
            Transition(command, diffuse, Compute, Readers, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, Read);
            Transition(command, specular, Transfer | Compute, Readers,
                VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, Read);
            next->sh.SetBufferMemoryBarrier(command, Compute, Readers,
                {next->sh.GetNativeBuffer(), VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                 VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED});
        }
        else
        {
            const VkClearColorValue zero{};
            for (auto* image : {&raw, &diffuse, &specular})
            {
                Transition(command, *image, Top, Transfer, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                command.ClearColorImage(*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    zero, 6, image->GetImageCreateInfo().mipLevels);
                Transition(command, *image, Transfer, Readers, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, Read);
            }
        }

        return command.EndCommandBufferRecord();
    }

    VansSkyLighting::RebuildResult VansSkyLighting::BeginRebuild(VansVKDevice& device, VansAtmosphereSystem& atmosphere,
        VansVolumetricCloudSystem* clouds, const Vans::VansSceneSkyLightingSettingsConfig& settings,
        VansQueueTimelines& timelines, VansCrossFrameResourceLedger* ledger,
        const VansQueueTimelinePoint& inputsReady, bool force,
        const VansAtmosphereLightingFrame& lighting)
    {
        if (!m_Resources || m_Pending || !timelines.IsReady() || (settings.enabled && !inputsReady))
            return RebuildResult::Failed;
        const auto now = std::chrono::steady_clock::now();
        if (!force && now < m_NextAutomaticCheck) return RebuildResult::Unchanged;
        m_NextAutomaticCheck = now + std::chrono::milliseconds(250);

        CaptureInputs inputs;
        if (!PrepareCaptureInputs(device, atmosphere, clouds, settings, lighting, inputs)) return RebuildResult::Failed;
        if (!force && inputs.sourceHash == ContentIdentity()) return RebuildResult::Unchanged;

        auto next = std::make_unique<CaptureWork>(device.GetLogicDevice());
        CommandBufferCreateParams commandInfo{VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
            VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (!next->command.CreateVulkanCommandBuffer(device, device.GetGraphicsQueueFamilyIndex(), commandInfo) ||
            !device.CreateVKFence(false, next->command.m_CommandBufferFinishSubmitFence) ||
            !RecordCapture(next->command, inputs, settings, *next)) return RebuildResult::Failed;

        auto& graph = next->submission;
        graph.Bind(next->device, device.GetGraphicsQueue(), VK_NULL_HANDLE);
        graph.SetQueueTimelines(&timelines);
        graph.SetCrossFrameResourceLedger(ledger);
        VansFrameSubmitNode capture;
        capture.name = "SkyLighting.Rebuild";
        capture.commandBuffers = {next->command.GetVKCommandBuffer()};
        capture.fence = next->command.m_CommandBufferFinishSubmitFence;
        const auto images = atmosphere.GetResourceImages();
        if (settings.enabled && images.transmittance)
        {
            capture.resources = {
                {"AtmosphereTransmittance", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, VansPhysicalResourceIdentity::ForImage(images.transmittance)},
                {"AtmosphereMultiScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, VansPhysicalResourceIdentity::ForImage(images.multiScattering)}
            };
        }
        graph.AddNode(std::move(capture));
        graph.AddExternalPrerequisite(inputsReady);
        if (!graph.Execute())
        {
            VANS_LOG_ERROR("[SkyLighting] Candidate submission failed: " << graph.GetLastError());
            return RebuildResult::Failed;
        }
        const auto completion = graph.GetSubmittedTimelinePoint("SkyLighting.Rebuild");
        if (!completion) return RebuildResult::Failed;
        next->completion = *completion;
        m_Pending = std::move(next);
        return RebuildResult::Submitted;
    }

    VkResult VansSkyLighting::PollRebuild()
    {
        return m_Pending ? m_Pending->submission.PollCompletion() : VK_NOT_READY;
    }

    VansQueueTimelinePoint VansSkyLighting::RebuildCompletion() const
    {
        return m_Pending ? m_Pending->completion : VansQueueTimelinePoint{};
    }

    VansQueueTimelinePoint VansSkyLighting::PublishRebuild(float intensity)
    {
        if (PollRebuild() != VK_SUCCESS) return {};
        const auto completion = m_Pending->completion;
        m_Resources = std::move(m_Pending->outputs);
        m_Pending.reset();
        LogPublication(intensity);
        return completion;
    }

    void VansSkyLighting::DiscardRebuild()
    {
        m_Pending.reset();
    }

    void VansSkyLighting::LogPublication(float intensity) const
    {
        const auto specular = m_Resources->specular->GetImage().GetImageCreateInfo();
        const auto diffuse = m_Resources->diffuse->GetImage().GetImageCreateInfo();
        VANS_LOG("[SkyLighting] Shared environment ready: enabled=" << m_Resources->captureInfo.enabled
            << " specular=" << specular.extent.width << 'x' << specular.extent.height << " mips=" << specular.mipLevels
            << " diffuse=" << diffuse.extent.width << " sourceKey=" << CaptureSourceKey(intensity));
    }

    VansSkyLightingFrame VansSkyLighting::ResolveFrame(float intensity) const
    {
        auto frame = BuildSkyLightingFrame(intensity, m_Resources && m_Resources->captureInfo.enabled);
        frame.contentIdentity = ContentIdentity();
        return frame;
    }

    std::string VansSkyLighting::CaptureSourceKey(float authoredIntensity) const
    {
        uint32_t intensityBits = 0;
        std::memcpy(&intensityBits, &authoredIntensity, sizeof(intensityBits));
        std::ostringstream key;
        key << std::hex << (m_Resources ? m_Resources->sourceHash : 0u) << '-' << intensityBits;
        return key.str();
    }

    bool VansSkyLighting::UploadFrame(const VansSkyLightingFrame& frame, uint32_t slot)
    {
        const glm::vec4 data(frame.radianceScale, 0.0f, 0.0f, 0.0f);
        return slot < m_Parameters.size() && m_Parameters[slot].GetNativeBuffer() &&
            m_Parameters[slot].SetBufferData(&data, 0, sizeof(data));
    }

    void VansSkyLighting::Destroy(VkDevice device)
    {
        DiscardRebuild();
        m_Resources.reset();
        m_NextAutomaticCheck = {};
        for (auto& buffer : m_Parameters) buffer.DestroyVulkanBuffer(device);
    }
}
