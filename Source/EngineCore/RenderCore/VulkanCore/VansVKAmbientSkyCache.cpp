#include "VansVKAmbientSkyCache.h"
#include "../GICore/VansGIMemoryPublication.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansTexture.h"
#include "../VansShaderManager.h"
#include "../GICore/VansGISettings.h"
#include "../GICore/VansGIWorld.h"
#include "../GICore/VansGIFrameWork.h"
#include "../GICore/VansGIFrameCost.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"

VansGraphics::VansVKAmbientSkyCache::VansVKAmbientSkyCache() = default;
VansGraphics::VansVKAmbientSkyCache::~VansVKAmbientSkyCache() = default;

std::array<VansGraphics::VansVKImage*, 3> VansGraphics::VansVKAmbientSkyCache::GetImages() const
{
    std::array<VansVKImage*, 3> images{};
    for (std::size_t axis = 0; axis < images.size(); ++axis)
        if (m_Images[axis])
            images[axis] = &m_Images[axis]->GetImage();
    return images;
}

void VansGraphics::VansVKAmbientSkyCache::Invalidate()
{
    initialized = false;
    frameOffset = 0u;
}

void VansGraphics::VansVKAmbientSkyCache::ResolveRecordedFrame(bool submitted)
{
    // A failed submit may have written part of the cache. Clear it before using the recorded ring cursor.
    if (m_FrameRecorded && !submitted) Invalidate();
    m_FrameRecorded = false;
}

void VansGraphics::VansVKAmbientSkyCache::Initialize(VansVKDevice& device, VansVKCommandBuffer& command,
    const GIAmbientSkyCacheSettings& settings, const glm::vec3& cameraPosition, bool hasWorld)
{
    m_MemoryPublication = device.GetGIMemoryPublication();
    auto& cache = *this;
    VkDevice logicalDevice = device.GetLogicDevice();
    const bool cacheEnabled = settings.enabled && hasWorld;
    VANS_LOG("[AmbientSkyCache] prepare enabled=" << (cacheEnabled ? 1 : 0)
        << " spacing=" << settings.gridSpacing << " cellUpdatesPerFrame=" << settings.cellUpdatesPerFrame);

    const uint32_t gridX = cacheEnabled ? 16u : 1u;
    const uint32_t gridY = cacheEnabled ? 8u : 1u;
    const uint32_t gridZ = cacheEnabled ? 16u : 1u;
    const float spacing = settings.gridSpacing;
    const glm::vec3 snapped = glm::floor(cameraPosition / spacing) * spacing;
    cache.origin = cacheEnabled
        ? snapped - glm::vec3(gridX, gridY, gridZ) * spacing * 0.5f
        : cameraPosition;
    cache.ringOffset = glm::ivec3(0);
    cache.initialized = cacheEnabled;
    cache.frameOffset = 0u;

    for (auto& image : m_Images)
    {
        auto texture = std::make_unique<VansTexture>();
        if (texture->InitTextureWithoutData(command, gridX, gridY, gridZ,
            VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_3D, false, true,
            VK_SAMPLER_ADDRESS_MODE_REPEAT))
            image = std::move(texture);
    }
    if (!m_Images[0] || !m_Images[1] || !m_Images[2])
    {
        RefreshMemory();
        return;
    }

    if (command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
    {
        const VkClearColorValue unknown{};
        for (const auto& image : m_Images)
            command.ClearColorImage(image->GetImage(), VK_IMAGE_LAYOUT_GENERAL, unknown);
        command.EndCommandBufferRecord();
        VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), logicalDevice,
            { command.GetVKCommandBuffer() }, {}, {}, command.m_CommandBufferFinishSubmitFence);
        command.ResetCommandBuffer(false);
    }

    VansAmbientSkyCacheParameters info{};
    info.originAndSpacing = glm::vec4(cache.origin, spacing);
    info.gridAndQuery = glm::uvec4(gridX, gridY, gridZ, 0u);
    info.ringOffset = glm::ivec4(cache.ringOffset, 0);
    for (VansVKBuffer& buffer : cache.info)
    {
        buffer.CreatVulkanBuffer(
            logicalDevice, sizeof(info), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        buffer.SetBufferData(&info, 0, sizeof(info));
    }

    if (!cacheEnabled)
    {
        RefreshMemory();
        return;
    }

    cache.shader = VansGraphics::VansShaderManager::Get().FindComputeShader("AmbientSkyTransmittance");
    VansDescriptorSetLayoutFactory::CreateAndAllocate_AmbientSkyCache(
        cache.layout, cache.sets,
        VansCommandRecordingConfig::MaximumFramesInFlight);
    VansAmbientSkyCacheParameters params{};
    params.originAndSpacing = glm::vec4(cache.origin, spacing);
    params.ringOffset = glm::ivec4(cache.ringOffset, 0);
    const uint32_t cellQueries = settings.cellUpdatesPerFrame;
    params.gridAndQuery = glm::uvec4(gridX, gridY, gridZ, cellQueries);
    for (VansVKBuffer& buffer : cache.params)
    {
        buffer.CreatVulkanBuffer(
            logicalDevice, sizeof(params), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        buffer.SetBufferData(&params, 0, sizeof(params));
    }
    RefreshMemory();
}

void VansGraphics::VansVKAmbientSkyCache::Destroy(VkDevice device)
{
    auto& cache = *this;
    for (auto& image : m_Images) image.reset();
    for (VansVKBuffer& buffer : cache.params)
        buffer.DestroyVulkanBuffer(device);
    for (VansVKBuffer& buffer : cache.info)
        buffer.DestroyVulkanBuffer(device);
    if (auto* descriptorManager = VansVKDescriptorManager::GetInstance())
    {
        descriptorManager->DestroyDescriptorSet(cache.sets);
        descriptorManager->ReleaseDescriptorSetLayout(cache.layout);
    }
    cache.shader = nullptr;
    cache.origin = glm::vec3(0.0f);
    cache.ringOffset = glm::ivec3(0);
    Invalidate();
    m_FrameRecorded = false;
    RefreshMemory();
    m_MemoryPublication.reset();
}

void VansGraphics::VansVKAmbientSkyCache::RefreshMemory() const
{
    if (!m_MemoryPublication) return;
    VansGIMemoryUsage usage;
    std::size_t diagnosticIndex = 0;
    for (const auto& texture : m_Images)
        if (texture)
        {
            texture->GetImage().SetAllocationDiagnosticName(("GI/AmbientSky/Image/" + std::to_string(diagnosticIndex++)).c_str(), false);
            usage.imageAllocationBytes += texture->GetImage().GetAllocationSize();
        }
    for (const auto* buffers : {&params, &info})
        for (const auto& buffer : *buffers)
        {
            buffer.SetAllocationDiagnosticName(("GI/AmbientSky/Buffer/" + std::to_string(diagnosticIndex++)).c_str(), false);
            usage.bufferCapacityBytes += buffer.GetBufferSize();
            usage.bufferAllocationBytes += buffer.GetAllocationSize();
        }
    m_MemoryPublication->PublishConsumer(&VansGIMemorySnapshot::ambientSky, usage);
}

void VansGraphics::VansVKAmbientSkyCache::RecordUpdate(VansVKCommandBuffer& computeCmd,
    const FrameInput& input, VansAmbientSkyFrameWork& work)
{
    const auto& settings = input.settings;
    const uint32_t frameSlot = input.slot;
    if (!settings.enabled || shader == nullptr || frameSlot >= sets.size() ||
        params[frameSlot].GetNativeBuffer() == VK_NULL_HANDLE)
        return;
    const VkDescriptorSet cacheSet = sets[frameSlot];
    auto [cacheX, cacheY, cacheZ] = GetImages();
    if (!cacheX || !cacheY || !cacheZ || !input.world) return;

    m_FrameRecorded = true;
    VANS_GPU_SCOPE_LANE(computeCmd.GetVKCommandBuffer(), GIProfileScope(GICostStage::AmbientSky),
        input.asyncCompute ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);

    auto recordCacheBarrier = [&computeCmd]()
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        computeCmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier});
    };

    constexpr uint32_t gridX = 16u, gridY = 8u, gridZ = 16u;
    const float spacing = settings.gridSpacing;
    const glm::vec3 cameraPosition = input.cameraPosition;
    const glm::vec3 cacheDimensions = glm::vec3(gridX, gridY, gridZ);
    const glm::vec3 cacheSize = cacheDimensions * spacing;
    const glm::vec3 cacheMin = origin;
    // Keep the current logical grid while the camera remains in its inner
    // half.  This avoids re-centering on ordinary camera jitter and preserves
    // all already queried cells when a real shift is needed.
    const bool forceFullClear = !initialized;
    const bool outsideInnerCache =
        forceFullClear ||
        glm::any(glm::lessThan(cameraPosition, cacheMin + cacheSize * 0.25f)) ||
        glm::any(glm::greaterThanEqual(cameraPosition, cacheMin + cacheSize * 0.75f));
    const glm::vec3 previousOrigin = origin;
    bool recentered = false;
    if (outsideInnerCache)
    {
        const glm::vec3 snapped = glm::floor(cameraPosition / spacing) * spacing;
        const glm::vec3 newOrigin = snapped - cacheSize * 0.5f;
        const glm::ivec3 deltaCells = glm::ivec3(glm::round((newOrigin - previousOrigin) / spacing));
        auto wrap = [](int value, int dimension)
        {
            const int remainder = value % dimension;
            return remainder < 0 ? remainder + dimension : remainder;
        };
        ringOffset = forceFullClear
            ? glm::ivec3(0)
            : glm::ivec3(
                wrap(ringOffset.x + deltaCells.x, static_cast<int>(gridX)),
                wrap(ringOffset.y + deltaCells.y, static_cast<int>(gridY)),
                wrap(ringOffset.z + deltaCells.z, static_cast<int>(gridZ)));
        origin = newOrigin;
        frameOffset = 0u;
        initialized = true;
        recentered = glm::dot(newOrigin - previousOrigin, newOrigin - previousOrigin) > 1e-6f;
        if (recentered)
        {
            VANS_LOG("[AmbientSkyCache] recenter origin=(" << newOrigin.x << "," << newOrigin.y << "," << newOrigin.z
                << ") ring=(" << ringOffset.x << ","
                << ringOffset.y << "," << ringOffset.z << ")");
        }
    }

    VansAmbientSkyCacheParameters cacheParams{};
    cacheParams.originAndSpacing = glm::vec4(origin, spacing);
    cacheParams.ringOffset = glm::ivec4(ringOffset, 0);
    // One complete cell evaluates six directions. Settings are already normalized
    // by the GI owner; dispatch and rotation consume the same authored work unit.
    const uint32_t cellQueries = settings.cellUpdatesPerFrame;
    cacheParams.gridAndQuery = glm::uvec4(gridX, gridY, gridZ, cellQueries);
    params[frameSlot].SetBufferData(&cacheParams, 0, sizeof(cacheParams));
    VansAmbientSkyCacheParameters cacheInfo = cacheParams;
    cacheInfo.gridAndQuery.w = input.debugMode;
    info[frameSlot].SetBufferData(&cacheInfo, 0, sizeof(cacheInfo));

    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(cacheSet, AMBIENT_SKY_CACHE_OUTPUT_X,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ cacheX->GetSampler(), cacheX->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
    descriptors->WriteImageDescriptor(cacheSet, AMBIENT_SKY_CACHE_OUTPUT_Y,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ cacheY->GetSampler(), cacheY->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
    descriptors->WriteImageDescriptor(cacheSet, AMBIENT_SKY_CACHE_OUTPUT_Z,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {{ cacheZ->GetSampler(), cacheZ->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
    descriptors->WriteBufferDescriptor(cacheSet, AMBIENT_SKY_CACHE_PARAMS,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{ params[frameSlot].GetNativeBuffer(), 0,
            params[frameSlot].GetBufferSize() }});
    descriptors->CommitDescriptorUpdates();

    computeCmd.EnsureComputeShader(*shader,
        { input.globalLayout, layout, input.world->Layout() });
    if (recentered || forceFullClear)
    {
        VansAmbientSkyCachePushConstants clearPush{};
        clearPush.control = glm::uvec4(0u, 1u, 0u, 0u);
        // A disjoint previous grid makes the existing kernel clear every cell
        // when a failed submit invalidated the cache.
        clearPush.previousOriginAndSpacing = glm::vec4(
            forceFullClear ? origin + cacheSize : previousOrigin,
            spacing);
        computeCmd.DispatchCompute(*shader,
            (gridX * gridY * gridZ + 63u) / 64u, 1u, 1u,
            { input.globalSet, cacheSet, input.world->Descriptor() },
            &clearPush, sizeof(clearPush));
        work.clearTestCells += gridX * gridY * gridZ;
        recordCacheBarrier();
    }

    const uint32_t firstCell = frameOffset;
    frameOffset = (firstCell + cellQueries) % (gridX * gridY * gridZ);
    if (input.logUpdate)
    {
        VANS_LOG("[AmbientSkyCache] update cells=" << cellQueries << " giTraces=" << (cellQueries * 6u)
            << " dispatchGroups=" << ((cellQueries + 63u) / 64u));
    }
    VansAmbientSkyCachePushConstants updatePush{};
    updatePush.control = glm::uvec4(firstCell, 0u, 0u, 0u);
    computeCmd.DispatchCompute(*shader,
        (cellQueries + 63u) / 64u, 1u, 1u,
        { input.globalSet, cacheSet, input.world->Descriptor() },
        &updatePush, sizeof(updatePush));
    work.updatedCells += cellQueries;
    recordCacheBarrier();
}
