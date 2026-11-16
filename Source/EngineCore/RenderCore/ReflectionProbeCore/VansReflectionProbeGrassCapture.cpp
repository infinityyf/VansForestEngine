#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansReflectionProbeGrassCapture.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../VansMaterial.h"
#include "../VansScene.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../Util/VansLog.h"

namespace VansGraphics
{
    namespace
    {
        constexpr VkDeviceSize GrassBufferLimit = 64 * 1024 * 1024;
        struct alignas(16) CaptureGrassInstance
        {
            glm::mat4 model;
            glm::uvec4 offsets; // first bone matrix, first scatter offset
        };
        struct alignas(16) CaptureGrassDraw
        {
            glm::uvec4 geometry; // bones per root, blades per root, procedural flag
            glm::vec4 skinAndMaterial; // base mesh min Y, inverse height, normal, AO
            glm::vec4 lighting; // transmission, indirect diffuse
        };
        static_assert(sizeof(CaptureGrassInstance) == 80 && sizeof(CaptureGrassDraw) == 48);

        void AppendGrassRestPose(std::vector<glm::mat4>& poses, const GrassInstance& instance,
            const Vans::VansPlantGrassSettings& grass)
        {
            std::array<GrassBone, 64> bones;
            BuildGrassRestBones(bones.data(), 1, instance, grass.boneCount,
                grass.bladeHeight, grass.leanDeviation, grass.restTipBendDegrees, grass.restRootBendDegrees);
            const glm::vec3 root(instance.modelMatrix[3]);
            const auto up = glm::normalize(glm::vec3(instance.modelMatrix[1]));
            const auto axisX = glm::vec3(instance.modelMatrix[0]);
            const auto bindRight = glm::normalize(axisX - up * glm::dot(axisX, up));
            const auto bindForward = glm::normalize(glm::cross(bindRight, up));
            const auto inverseBindFrame = glm::transpose(glm::mat3(bindRight, up, bindForward));
            const float step = (grass.bladeHeight / float(grass.boneCount - 1)) *
                glm::length(glm::vec3(instance.modelMatrix[1]));
            auto previousRight = bindRight;
            for (uint32_t bone = 0; bone < grass.boneCount; ++bone)
            {
                const glm::vec3 position(bones[bone].position);
                const auto tangent = bone == 0 ? up : glm::normalize(glm::vec3(
                    bone + 1 < grass.boneCount ? bones[bone + 1].position - bones[bone].position
                        : bones[bone].position - bones[bone - 1].position));
                auto right = previousRight - glm::dot(previousRight, tangent) * tangent;
                if (glm::length(right) < 0.001f)
                {
                    right = glm::cross(glm::vec3(0, 1, 0), tangent);
                    if (glm::length(right) < 0.001f) right = glm::cross(glm::vec3(1, 0, 0), tangent);
                }
                previousRight = glm::normalize(right);
                const glm::mat3 frame(previousRight, tangent, glm::normalize(glm::cross(tangent, previousRight)));
                const glm::mat3 rotation = frame * inverseBindFrame;
                glm::mat4 pose(rotation);
                pose[3] = glm::vec4(position - root - rotation * (up * (float(bone) * step)), 1.0f);
                poses.push_back(pose);
            }
        }
    }

    VansReflectionProbeGrassCapture::VansReflectionProbeGrassCapture(VansVKDevice& device,
        const VansVegetationCollection* vegetation)
        : m_Device(device), m_Vegetation(vegetation),
          m_Bounds(vegetation ? vegetation->BuildReflectionGrassIndex() : VansRenderBoundsIndex{})
    {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(m_Device.GetPhysicalDevice(), &properties);
        m_BufferLimit = std::min(GrassBufferLimit, VkDeviceSize(properties.limits.maxStorageBufferRange));
    }

    bool VansReflectionProbeGrassCapture::PrepareMaterials(const Geometry& geometry)
    {
        for (const auto& part : geometry.parts)
        {
            const auto* material = static_cast<const VansGrassMaterial*>(part.material);
            if (m_MaterialSets.count(material)) continue;
            if (!material->m_AlbedoTexture || !material->m_NormalTexture || !material->m_RoughnessTexture ||
                !material->m_TranslucencyTexture || !material->m_AOTexture) return false;
            std::vector<VkDescriptorSet> sets;
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            VansDescriptorSetLayoutFactory::CreateAndAllocate_GrassTexture(layout, sets);
            if (sets.empty() || !sets.front())
            {
                if (layout) VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);
                return false;
            }
            if (!m_MaterialLayout) m_MaterialLayout = layout;
            else VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);
            material->WriteGrassTextureDescriptors(sets.front());
            m_MaterialSets.emplace(material, sets.front());
        }
        return true;
    }

    bool VansReflectionProbeGrassCapture::Upload(VansVKBuffer& buffer, const void* data, VkDeviceSize bytes, VkDeviceSize limit)
    {
        if (bytes > limit) return false;
        auto& device = m_Device.GetLogicDevice();
        if (buffer.GetBufferSize() < bytes)
        {
            if (buffer.GetNativeBuffer()) buffer.DestroyVulkanBuffer(device);
            auto capacity = std::min(limit, std::max<VkDeviceSize>(65536, bytes + bytes / 2));
            if (!buffer.CreatVulkanBuffer(device, capacity, VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) return false;
        }
        return buffer.SetBufferData(data, 0, bytes);
    }

    bool VansReflectionProbeGrassCapture::PrepareFace(VansScene& scene, const glm::mat4& worldToClip,
        const glm::vec3& capturePosition)
    {
        m_Draws.clear();
        if (!m_Vegetation) return true;
        try
        {
            struct Group
            {
                const Vans::VansPlantVariant* variant;
                std::shared_ptr<const Vans::VansPlantTypeAsset> plant;
                std::array<std::vector<GrassInstance>, 3> bins;
            };
            const VansRenderClipFrustum frustum(worldToClip);
            std::vector<Group> groups;
            std::unordered_map<const Vans::VansPlantVariant*, size_t> indices;
            VkDeviceSize instanceBytes = 0, poseBytes = 0;
            m_Vegetation->VisitReflectionGrassCells(m_Bounds, worldToClip, [&](const auto& source, const auto& variant) {
                const auto inserted = indices.emplace(&variant, groups.size());
                if (inserted.second) groups.push_back({&variant, source.plant, {}});
                auto& bins = groups[inserted.first->second].bins;
                const auto& grass = source.plant->grass;
                for (const auto& point : source.points)
                {
                    const auto instance = VansVegetationCollection::MakeGrassInstance(source, variant, point);
                    const glm::vec3 root(instance.modelMatrix[3]);
                    const glm::vec3 radius(instance.boundsRadius + 0.01f);
                    if (!frustum.IntersectsAABB(root - radius, root + radius)) continue;
                    const float distance = glm::length(glm::vec2(root.x - capturePosition.x, root.z - capturePosition.z));
                    if (source.plant->render.cullingEnabled && distance > source.plant->render.cullDistance) continue;
                    instanceBytes += sizeof(CaptureGrassInstance);
                    poseBytes += grass.boneCount * sizeof(glm::mat4);
                    if (instanceBytes > m_BufferLimit || poseBytes > m_BufferLimit)
                        throw std::runtime_error("Grass face exceeds the capture instance or pose budget.");
                    const float hashed = float(instance.randomSeed) * 0.6180339887f;
                    const float lodDistance = distance + (hashed - std::floor(hashed)) * 6.0f - 3.0f;
                    const uint32_t bin = grass.subBladeLodFarDistance > 0 && lodDistance > grass.subBladeLodFarDistance ? 2u :
                        grass.subBladeLodMidDistance > 0 && lodDistance > grass.subBladeLodMidDistance ? 1u : 0u;
                    bins[bin].push_back(instance);
                }
            });
            std::vector<CaptureGrassInstance> instances;
            std::vector<glm::mat4> poses;
            std::vector<glm::vec4> scatter;
            instances.reserve(instanceBytes / sizeof(CaptureGrassInstance));
            poses.reserve(poseBytes / sizeof(glm::mat4));
            for (auto& group : groups)
            {
                if (std::all_of(group.bins.begin(), group.bins.end(), [](const auto& bin) { return bin.empty(); })) continue;
                auto [entry, inserted] = m_Geometry.try_emplace(group.variant);
                auto& geometry = entry->second;
                const auto& grass = group.plant->grass;
                if (inserted)
                {
                    geometry.parts = VansVegetationCollection::ResolveGrassGeometry(scene, group.plant, *group.variant);
                    if (!PrepareMaterials(geometry)) return false;
                    for (auto& part : geometry.parts)
                    {
                        if (part.proceduralBlade)
                        {
                            if (!geometry.blade)
                                geometry.blade = BuildGrassBladeMesh(m_Device.GetLogicDevice(), grass.boneCount,
                                    grass.bladeHeight, group.variant->bladeWidth);
                            part.mesh = geometry.blade.get();
                        }
                        geometry.highestLod = std::max(geometry.highestLod, part.lod);
                    }
                }
                const auto scatterBase = static_cast<uint32_t>(scatter.size());
                const auto offsets = BuildGrassScatterOffsets(grass.subBladeCount, grass.scatterSeed,
                    grass.scatterRadiusMin, grass.scatterRadiusMax);
                scatter.insert(scatter.end(), offsets.begin(), offsets.begin() + grass.subBladeCount);
                for (uint32_t bin = 0; bin < group.bins.size(); ++bin)
                {
                    const auto& source = group.bins[bin];
                    if (source.empty()) continue;
                    const uint32_t blades = bin == 0 ? grass.subBladeCount : bin == 1 ?
                        std::min(grass.subBladeCount, std::max(3u, grass.subBladeCount / 2)) : std::min(grass.subBladeCount, 2u);
                    m_Draws.push_back({&geometry, std::min(bin, geometry.highestLod), uint32_t(instances.size()),
                        uint32_t(source.size()), blades, grass.boneCount});
                    for (const auto& instance : source)
                    {
                        instances.push_back({instance.modelMatrix, glm::uvec4(uint32_t(poses.size()), scatterBase, 0, 0)});
                        AppendGrassRestPose(poses, instance, grass);
                    }
                }
            }
            if (m_Draws.empty()) return true;
            if (!Upload(m_Instances, instances.data(), instanceBytes, m_BufferLimit) ||
                !Upload(m_Poses, poses.data(), poseBytes, m_BufferLimit) ||
                !Upload(m_Scatter, scatter.data(), scatter.size() * sizeof(glm::vec4), m_BufferLimit)) return false;
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            if (!m_DrawSet)
            {
                std::vector<VkDescriptorSetLayoutBinding> bindings;
                for (uint32_t binding = 0; binding < 3; ++binding)
                    bindings.push_back({binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr});
                std::vector<VkDescriptorSet> sets;
                if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings, m_DrawLayout, sets) ||
                    sets.empty() || !sets.front()) return false;
                m_DrawSet = sets.front();
            }
            descriptors->BeginDescriptorUpdate();
            uint32_t binding = 0;
            for (auto* buffer : {&m_Instances, &m_Poses, &m_Scatter})
                descriptors->WriteBufferDescriptor(m_DrawSet, binding++, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    {{buffer->GetNativeBuffer(), 0, buffer->GetBufferSize()}});
            descriptors->CommitDescriptorUpdates();
            return true;
        }
        catch (const std::exception& error)
        {
            VANS_LOG_ERROR("[ReflectionProbe] Grass face preparation failed: " << error.what());
            return false;
        }
    }

    bool VansReflectionProbeGrassCapture::Record(VansVKCommandBuffer& command, GlobalStateData state, VansGraphicsShader& shader,
        std::vector<VkDescriptorSetLayout> layouts, std::vector<VkDescriptorSet> sets)
    {
        if (m_Draws.empty()) return true;
        layouts.insert(layouts.end(), {m_DrawLayout, m_MaterialLayout});
        sets.insert(sets.end(), {m_DrawSet, VK_NULL_HANDLE});
        for (const auto& draw : m_Draws)
        {
            for (const auto& part : draw.geometry->parts)
            {
                if (part.lod != draw.lod) continue;
                const auto* material = static_cast<const VansGrassMaterial*>(part.material);
                const auto& params = material->m_GrassParams;
                const auto* reference = part.skinningSource ? part.skinningSource : part.mesh;
                const float yMin = reference->GetLocalBoundsMin().y;
                const float range = reference->GetLocalBoundsMax().y - yMin;
                const CaptureGrassDraw constants{{draw.bones, draw.blades, part.proceduralBlade ? 1u : 0u, 0},
                    {yMin, range < 1e-6f ? 1.0f : 1.0f / range, params.normalStrength, params.aoStrength},
                    {params.transmissionStrength, params.indirectDiffuseStrength, 0, 0}};
                sets.back() = m_MaterialSets.at(material);
                command.BindMesh(*part.mesh, 0, state);
                auto* pipeline = command.EnsureGraphicsShader(shader, state, layouts);
                if (!pipeline) return false;
                command.BindGraphicsPipeline(*pipeline);
                command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, shader, 0, sets, {});
                command.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(constants), &constants);
                command.DrawIndexed(part.mesh->GetIndexCount(), draw.instanceCount * draw.blades,
                    0, 0, draw.firstInstance * draw.blades);
            }
        }
        return true;
    }

    VansReflectionProbeGrassCapture::~VansReflectionProbeGrassCapture()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        std::vector<VkDescriptorSet> sets;
        for (const auto& entry : m_MaterialSets) sets.push_back(entry.second);
        if (m_DrawSet) sets.push_back(m_DrawSet);
        if (!sets.empty()) descriptors->DestroyDescriptorSet(sets);
        if (m_DrawLayout) descriptors->ReleaseDescriptorSetLayout(m_DrawLayout);
        if (m_MaterialLayout) descriptors->ReleaseDescriptorSetLayout(m_MaterialLayout);
        for (auto* buffer : {&m_Scatter, &m_Poses, &m_Instances})
            if (buffer->GetNativeBuffer()) buffer->DestroyVulkanBuffer(m_Device.GetLogicDevice());
    }
}
