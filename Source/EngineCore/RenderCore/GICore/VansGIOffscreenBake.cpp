#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansGIOffscreenBake.h"
#include "VansSSGIHistory.h"
#include "../RayTracingCore/VansRayTracingGeometry.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../Util/VansLog.h"
#include <chrono>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace VansGraphics
{
    namespace
    {
        // Ten fully pinned pages per region fit the temporary 128 MiB atlas,
        // including the existing complete-direction geometry history.
        constexpr uint32_t MaxRegionProbes = 10 * VansGIProbeAtlasResidency::ProbesPerPage;
        constexpr float MaxTransportDistance = 64.0f;

        void Require(bool ok, const char* message)
        {
            if (!ok) throw std::runtime_error(message);
        }

        GIProbeRegionDesc MakeRegion(GIProbeRegionDesc region, const VansRenderAABB& bounds,
            uint32_t id, const char* name, float minimumSpacing)
        {
            const glm::vec3 size = bounds.max - bounds.min;
            Require(bounds.IsValid() && std::isfinite(size.x) && std::isfinite(size.y) &&
                std::isfinite(size.z), "Invalid reflection GI region bounds");
            region.stableId = id;
            region.name = name;
            region.mode = GIProbeRegionMode::RegularGrid;
            region.followView = false;
            region.center = bounds.min + size * 0.5f;
            region.probeSpacing = std::max(region.probeSpacing, minimumSpacing);
            region.overrideGridDimensions = true;
            for (;; region.probeSpacing *= 1.25f)
            {
                // Padding encloses the domain with sample centers on both sides.
                const glm::vec3 dims = glm::ceil(size / region.probeSpacing) + glm::vec3(2.0f);
                if (dims.x * dims.y * dims.z <= float(MaxRegionProbes))
                {
                    region.gridDimensions = glm::uvec3(dims);
                    break;
                }
            }
            region.raysPerProbe = GI_PROBE_STARTUP_RAYS;
            region.volumeFadeDistance = region.probeSpacing;
            region.priority = float(id - 1u);
            return region;
        }

        void Submit(VansVKDevice& device, VansVKCommandBuffer& command)
        {
            Require(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(
                device.GetGraphicsQueue(), device.GetLogicDevice(), {command.GetVKCommandBuffer()}, {}, {},
                command.m_CommandBufferFinishSubmitFence), "Reflection GI command submission failed");
        }

        void Barrier(VansVKCommandBuffer& command, VkPipelineStageFlags source, VkPipelineStageFlags destination,
            VkAccessFlags sourceAccess, VkAccessFlags destinationAccess)
        {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = sourceAccess;
            barrier.dstAccessMask = destinationAccess;
            command.PipelineBarrier(source, destination, {barrier});
        }

        struct alignas(16) ProbeState
        {
            glm::vec4 relocationAndConfidence;
            glm::vec4 traceOffsetAndBackface;
            glm::uvec4 metadata;
        };
        static_assert(sizeof(ProbeState) == 48);
    }

    VansGIOffscreenBake::VansGIOffscreenBake(VansVKDevice& device)
        : m_Device(device), m_Probes(std::make_shared<VansGIMemoryPublication>(),
            std::make_shared<VansGIFrameWorkPublication>())
    {
    }

    VansGIOffscreenBake::~VansGIOffscreenBake()
    {
        m_Probes.ReleaseSceneResources(m_Device.GetLogicDevice(), false);
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_LightSets);
        descriptors->ReleaseDescriptorSetLayout(m_LightLayout);
    }

    std::optional<VansGIConsumerDescriptors> VansGIOffscreenBake::Descriptors() const
    {
        return m_Probes.BuildGIConsumerDescriptors();
    }

    bool VansGIOffscreenBake::Prepare(VansScene& scene, VansVKCommandBuffer& command,
        const std::vector<VansRenderNode*>& staticNodes, uint32_t mask, const VansRenderAABB& capture,
        const VansRenderAABB& detail, const VansGIOffscreenLightInputs& lights,
        const PrepareLights& prepareLights, std::string& error)
    {
        VansVKBuffer readback;
        const auto releaseReadback = [this](VansVKBuffer* buffer) {
            if (buffer->GetNativeBuffer()) buffer->DestroyVulkanBuffer(m_Device.GetLogicDevice());
        };
        const std::unique_ptr<VansVKBuffer, decltype(releaseReadback)> readbackLifetime(&readback, releaseReadback);
        try
        {
            auto settings = scene.GetGISettings();
            const auto sourceRegions = BuildActiveGIRegionOrder(settings);
            const bool fixed = settings.mode == VansGIMode::FixedWorldDDGI;
            if (!fixed && sourceRegions.empty())
            {
                m_Probes.InitializeEmptyGIResources(m_Device, command);
                return true;
            }

            GIProbeRegionDesc source = sourceRegions.empty() ? GIProbeRegionDesc{} : *sourceRegions.front();
            if (fixed)
            {
                source.trace = settings.fixedWorld.trace;
                source.probeSpacing = settings.fixedWorld.minProbeSpacing;
                source.normalBias = settings.fixedWorld.normalBias;
            }
            source.trace.maxDistance = std::min(source.trace.maxDistance, MaxTransportDistance);
            const bool terrain = (mask & TERRAIN_NODE) && scene.GetReflectionBakeTerrain();
            const bool vegetation = (mask & VEGETATION_NODE) && scene.GetReflectionBakeVegetation();
            settings.world.enabled = settings.world.enabled && (terrain || vegetation);
            source.worldOnly = settings.world.enabled;
            settings.mode = VansGIMode::ClipmapDDGI;
            settings.regions = {MakeRegion(source, capture, 1, "Reflection capture", 2.0f),
                MakeRegion(source, detail, 2, "Reflection detail", 0.75f)};
            settings.placement.maxProbeUpdatesPerFrame = 256;
            settings.placement.maxRaysPerFrame = settings.placement.maxProbeUpdatesPerFrame * GI_PROBE_STARTUP_RAYS;
            settings.placement.residentAtlasMiB = 128;

            const auto outer = ResolveGIRegion(settings.regions.front());
            const auto inner = ResolveGIRegion(settings.regions.back());
            const glm::vec3 halo(source.trace.maxDistance + std::max(outer.probeSpacing, inner.probeSpacing));
            const GIWorldBakeScope scope{{glm::min(outer.volumeMin, inner.volumeMin) - halo,
                glm::max(outer.volumeMin + outer.volumeSize, inner.volumeMin + inner.volumeSize) + halo},
                terrain, vegetation};
            const auto& bounds = scope.bounds;
            const glm::vec3 center = (bounds.minimum + bounds.maximum) * 0.5f;
            settings.world.coverageDistance = glm::length(bounds.maximum - center);

            std::unordered_set<const VansRenderNode*> admitted;
            for (auto* node : staticNodes)
            {
                if (!(mask & uint32_t(node->GetNodeType()))) continue;
                const auto& mesh = *node->m_Mesh;
                const auto aabb = MakeRenderBoundsFromLocalAABB(
                    mesh.GetLocalBoundsMin(), mesh.GetLocalBoundsMax(), node->m_ModelData.ModelMatrix).aabb;
                if (!mesh.HasLocalBounds() || !aabb.IsValid() ||
                    (glm::all(glm::lessThanEqual(aabb.min, bounds.maximum)) &&
                        glm::all(glm::greaterThanEqual(aabb.max, bounds.minimum))))
                    admitted.insert(node);
            }
            VansRayTracingGeometryEdits edits;
            for (const auto* node : scene.GetOpaqueRenderNodes())
                if (node && admitted.count(node) == 0) edits.removedNodes.insert(node);
            Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
                "Could not record reflection GI geometry");
            m_Geometry = scene.PrepareRayTracingGeometry(&m_Device, &command, edits);
            Submit(m_Device, command);
            Require(command.ResetCommandBuffer(false), "Could not reset reflection GI geometry command");
            m_Probes.m_OffscreenGeometry = m_Geometry.get();
            m_Probes.m_WorldLayoutEpoch = 1;
            auto* materials = scene.GetMaterialManager();
            m_Probes.InitializeSceneResources(&m_Device, &command, &scene, *m_Geometry, settings,
                materials->GetGIVoxelMaterialInputs(), &scope);
            if (!m_Probes.IsReady())
            {
                // A scene with no eligible transport inputs has an empty GI publication.
                Require(!settings.world.enabled && m_Geometry->instanceGeometry.empty(),
                    "Reflection GI resources did not initialize");
                return true;
            }

            Require(prepareLights({bounds.minimum, bounds.maximum}, detail), "Could not render reflection GI shadows");
            constexpr VkShaderStageFlags compute = VK_SHADER_STAGE_COMPUTE_BIT;
            Require(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
                {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute, nullptr},
                {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, compute, nullptr},
                {8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute, nullptr},
                {9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, nullptr},
                {10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute, nullptr},
                {11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute, nullptr}},
                m_LightLayout, m_LightSets), "Could not allocate reflection GI light descriptors");
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            const auto set = m_LightSets.front();
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteImageDescriptor(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {lights.sunDepth});
            descriptors->WriteBufferDescriptor(set, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {lights.sun});
            descriptors->WriteImageDescriptor(set, 8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {lights.punctualDepth});
            descriptors->WriteBufferDescriptor(set, 9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {lights.punctual});
            descriptors->WriteImageDescriptor(set, 10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {lights.ies});
            descriptors->WriteImageDescriptor(set, 11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {lights.rectEmission});
            descriptors->CommitDescriptorUpdates();

            auto* base = VansShaderManager::Get().FindComputeShader("GIPointLight");
            Require(base != nullptr, "GI point-light shader is unavailable");
            const std::string name = settings.world.enabled ? "GIOffscreenWorldLighting" : "GIOffscreenLighting";
            VansPipelineProgramDesc program{};
            program.name = name;
            program.shaderPath = base->GetShaderFolder();
            program.kind = VansPipelineProgramKind::Compute;
            program.pushConstantSize = sizeof(VansGIProbeDispatchParameters);
            m_Lighting.SetName(name);
            m_Lighting.SetArtifactRoot(base->GetArtifactRoot());
            Require(m_Lighting.InitShader(m_Device.GetLogicDevice(), program.shaderPath,
                {{VK_SHADER_STAGE_COMPUTE_BIT, name + ".comp"}}), "Could not load offscreen GI lighting shader");
            m_Lighting.SetPipelineProgramDesc(program);
            m_Lighting.SetPushConstant(program.pushConstantSize);
            m_Probes.m_OffscreenLighting = &m_Lighting;
            m_Probes.m_OffscreenLightLayout = m_LightLayout;
            m_Probes.m_OffscreenLightSet = set;
            m_Probes.SetWorldViewCenter(center);
            const glm::vec3 extent = bounds.maximum - bounds.minimum;
            const glm::vec3 scale = glm::vec3(2.0f, 2.0f, 1.0f) / extent;
            glm::mat4 worldToDomain(1.0f);
            worldToDomain[0][0] = scale.x;
            worldToDomain[1][1] = scale.y;
            worldToDomain[2][2] = scale.z;
            worldToDomain[3] = glm::vec4(glm::vec3(-1.0f, -1.0f, 0.0f) - bounds.minimum * scale, 1.0f);
            m_Probes.SetProbeViewPrediction(worldToDomain, center, glm::vec2(0.0f));

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(5);
            if (auto* world = m_Probes.GetGIWorld())
            {
                while (world->HasPendingUpdates())
                {
                    m_Probes.PrepareWorldUpdates();
                    Require(!world->SourcesDirty(), "Reflection GI world source preparation failed");
                    Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
                        "Could not record reflection GI world upload");
                    world->RecordUpdates(command);
                    Submit(m_Device, command);
                    Require(command.ResetCommandBuffer(false), "Could not reset reflection GI world upload command");
                    Require(std::chrono::steady_clock::now() < deadline, "Reflection GI world did not become ready");
                    if (world->HasPendingUpdates()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            }

            const auto& regions = m_Probes.m_State->m_GIRegions;
            VkDeviceSize size = 0;
            uint32_t expected = 0;
            for (const auto& region : regions)
            {
                size += region.samplingProbeStateBuffer.GetBufferSize();
                expected += uint32_t(region.placedProbes.size());
            }
            Require(expected != 0, "No reflection GI probes can be placed in the capture region");
            Require(readback.CreatVulkanBuffer(m_Device.GetLogicDevice(), size, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && readback.PersistentMap(),
                "Could not allocate reflection GI publication readback");

            const auto& lightFrame = m_Device.GetCurrentRenderSceneSnapshot().light;
            const auto fence = command.m_CommandBufferFinishSubmitFence;
            VansSSGIHistory history;
            uint32_t published = 0;
            uint32_t contributing = 0;
            do
            {
                m_Probes.PrepareGIProbeUpdate(lightFrame, history, fence, {}, 0);
                Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
                    "Could not record reflection GI update");
                m_Probes.DispatchRayTracing(&m_Device, &command, &scene);
                Barrier(command, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
                m_Probes.UpdateGIProbe(&m_Device, &command, materials);
                Barrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                VkDeviceSize offset = 0;
                for (const auto& region : regions)
                {
                    const auto& buffer = region.samplingProbeStateBuffer;
                    command.CopyBuffer(buffer.GetNativeBuffer(), readback.GetNativeBuffer(), 0, offset, buffer.GetBufferSize());
                    offset += buffer.GetBufferSize();
                }
                Barrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
                Submit(m_Device, command);
                m_Probes.CompleteGIProbeUpdate(fence);
                Require(command.ResetCommandBuffer(false), "Could not reset reflection GI update command");
                readback.InvalidateMappedRange(0, size);

                published = contributing = 0;
                auto* state = static_cast<const ProbeState*>(readback.GetMappedPtr());
                for (const auto& region : regions)
                {
                    for (const uint32_t probe : region.placedProbes)
                    {
                        if (state[probe].metadata.x != 1u || state[probe].metadata.z < GI_PROBE_STARTUP_RAYS) continue;
                        ++published;
                        if (state[probe].relocationAndConfidence.w > 0.0f) ++contributing;
                    }
                    state += region.samplingProbeStateBuffer.GetBufferSize() / sizeof(ProbeState);
                }
                if (const auto* world = m_Probes.GetGIWorld())
                    Require(!world->SourcesDirty(), "Reflection GI world source preparation failed");
                if (!m_Probes.HasPendingWorldUpdates() && published == expected && contributing != 0)
                {
                    VANS_LOG("[ReflectionProbe] Offscreen GI ready: regions=" << regions.size()
                        << " published=" << published << " contributing=" << contributing);
                    return true;
                }
            } while (std::chrono::steady_clock::now() < deadline);
            error = "Reflection GI did not publish usable samples for the capture region (" +
                std::to_string(published) + "/" + std::to_string(expected) + ")";
            return false;
        }
        catch (const std::exception& failure)
        {
            command.ResetCommandBuffer(false);
            error = failure.what();
            return false;
        }
    }
}
