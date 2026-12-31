#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansReflectionProbeLightCapture.h"
#include "VansReflectionProbe.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../TerrainCore/VansTerrain.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../VegetationCore/VansVegetationSystem.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansPipelineRegistry.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansShader.h"
#include "../../Util/VansLog.h"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>

namespace VansGraphics
{
    namespace
    {
        struct alignas(16) VansReflectionProbeSunLight
        {
            std::array<glm::mat4, VansReflectionProbeLightCapture::LayerCount> views;
            std::array<glm::vec4, VansReflectionProbeLightCapture::LayerCount> sampling;
            glm::vec4 directionIntensity;
            glm::vec4 color;
        };
        static_assert(sizeof(VansReflectionProbeSunLight) == 192);

        struct alignas(16) VansReflectionProbeSunDraw
        {
            glm::mat4 model;
            glm::ivec4 material;
        };
        static_assert(sizeof(VansReflectionProbeSunDraw) == 80);

        constexpr uint32_t MaxPunctualLights = VANS_MAX_POINT_LIGHTS + VANS_MAX_SPOT_LIGHTS;
        constexpr uint32_t MaxPunctualViews = VANS_MAX_POINT_LIGHTS * 6 + VANS_MAX_SPOT_LIGHTS + VANS_MAX_RECT_LIGHTS * 2;
        constexpr uint16_t TileGutter = 4;

        struct alignas(16) CapturePunctualLight
        {
            glm::vec4 positionRadius;
            glm::vec4 colorIntensity;
            glm::vec4 directionInnerCos;
            glm::vec4 outerCosIesScaleBias;
            glm::ivec4 indices;
        };
        static_assert(sizeof(CapturePunctualLight) == 80);

        struct alignas(16) CapturePunctualView
        {
            glm::mat4 worldToShadow;
            glm::vec4 tileAndScale;
        };
        static_assert(sizeof(CapturePunctualView) == 80);

        struct alignas(16) CaptureRectLight
        {
            VansRectLightGPU values;
            glm::ivec4 indices; // Cookie槽、首个视图、单/双面视图数。
            glm::vec4 bias;
        };
        static_assert(sizeof(CaptureRectLight) == 128);

        struct alignas(16) CapturePunctualData
        {
            glm::ivec4 info;
            std::array<CapturePunctualLight, MaxPunctualLights> lights;
            std::array<CaptureRectLight, VANS_MAX_RECT_LIGHTS> rectLights;
            std::array<CapturePunctualView, MaxPunctualViews> views;
        };
    }

    VansWorldShadowData VansReflectionProbeLightCapture::FitView(const VansRenderAABB& receivers,
        const VansRenderAABB& casters, glm::vec3 light, uint32_t layer)
    {
        VansWorldShadowData result;
        const float lengthSquared = glm::dot(light, light);
        if (!receivers.IsValid() || !std::isfinite(lengthSquared) || lengthSquared < 1e-8f) return result;
        light /= std::sqrt(lengthSquared);
        const glm::vec3 center = (receivers.min + receivers.max) * 0.5f;
        const glm::vec3 up = std::abs(light.y) > 0.98f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
        // 沿光线挪动观察点只改变深度。近区横向精度不受远处遮挡体的包围盒拖累。
        const auto positiveCorner = glm::mix(casters.min, casters.max, glm::greaterThanEqual(light, glm::vec3(0)));
        const float receiverRadius = glm::length(receivers.max - center);
        const float casterDistance = casters.IsValid() ? glm::dot(positiveCorner - center, light) : 0.0f;
        const glm::mat4 view = glm::lookAtRH(center + light * (std::max(receiverRadius, casterDistance) + 16.0f), center, up);
        const auto project = [&](const VansRenderAABB& bounds)
        {
            VansRenderAABB projected;
            for (uint32_t i = 0; i < 8; ++i)
            {
                const glm::vec3 corner((i & 1) ? bounds.max.x : bounds.min.x,
                    (i & 2) ? bounds.max.y : bounds.min.y, (i & 4) ? bounds.max.z : bounds.min.z);
                const glm::vec3 point(view * glm::vec4(corner, 1.0f));
                projected.min = glm::min(projected.min, point);
                projected.max = glm::max(projected.max, point);
            }
            return projected;
        };
        const auto xy = project(receivers);
        auto depth = xy;
        if (casters.IsValid())
        {
            const auto projected = project(casters);
            depth.min.z = std::min(depth.min.z, projected.min.z);
            depth.max.z = std::max(depth.max.z, projected.max.z);
        }
        const glm::vec2 span = glm::vec2(xy.max - xy.min);
        const float texel = std::max(std::max(span.x, span.y) / float(Resolution - 16), 0.001f);
        const float half = texel * float(Resolution) * 0.5f;
        const glm::vec2 mid = glm::round(glm::vec2(xy.min + xy.max) * 0.5f / texel) * texel;
        const float nearZ = std::max(-depth.max.z - 4.0f, 0.01f);
        const float farZ = std::max(-depth.min.z + 4.0f, nearZ + 1.0f);
        result.viewProjection = glm::orthoRH_ZO(mid.x - half, mid.x + half, mid.y - half, mid.y + half, nearZ, farZ) * view;
        result.lightDirection = glm::vec4(light, 0.0f);
        result.sampling = {texel, 1.0f / (farZ - nearZ), 1.0f, 0.0f};
        result.state = {1, layer, Resolution, 0};
        return result;
    }

    bool VansReflectionProbeLightCapture::Initialize(const std::vector<VansRenderNode*>& nodes,
        const std::vector<uint32_t>& lightSlots)
    {
        const auto& frame = m_Device.GetCurrentRenderSceneSnapshot();
        const auto& lights = frame.light.directionalLights;
        if (!lights.empty())
        {
            const auto& light = lights.front();
            const float lengthSquared = glm::dot(light.m_Direction, light.m_Direction);
            if (std::isfinite(lengthSquared) && lengthSquared > 1e-8f && light.m_Intensity > 0.0f)
            {
                m_DirectionIntensity = glm::vec4(glm::normalize(light.m_Direction), light.m_Intensity);
                m_Color = glm::vec4(light.m_Color, 0.0f);
            }
        }
        for (const auto& light : frame.punctualShadow.lights)
        {
            const bool point = light.type == VansPunctualShadowLightType::Point;
            const bool rect = light.type == VansPunctualShadowLightType::Rect;
            if ((!point && !rect && light.type != VansPunctualShadowLightType::Spot) ||
                !std::isfinite(light.radius) || light.radius <= 0.0f ||
                !std::isfinite(light.intensity) || light.intensity <= 0.0f) continue;
            const uint32_t cookieSlot = (point ? LIGHT_COOKIE_POINT_OFFSET : rect ? LIGHT_COOKIE_RECT_OFFSET : LIGHT_COOKIE_SPOT_OFFSET) + light.gpuLightIndex;
            if (!std::binary_search(lightSlots.begin(), lightSlots.end(), cookieSlot)) continue;
            const bool shadows = light.settings.castShadows && light.settings.policy != VansShadowPolicy::Disabled &&
                light.settings.shadowCasterMask;
            if (rect)
            {
                if (light.gpuLightIndex >= frame.light.rectLights.size()) return false;
                const auto& values = frame.light.rectLights[light.gpuLightIndex];
                const uint32_t views = shadows ? (values.m_TwoSided > 0.5f ? 2u : 1u) : 0u;
                m_RectLights.push_back({light, values, cookieSlot, views});
                m_ViewCapacity += views;
                continue;
            }
            const uint32_t viewCount = shadows ? (point ? 6u : 1u) : 0u;
            if (point && light.gpuLightIndex < frame.light.pointLights.size())
            {
                const auto& values = frame.light.pointLights[light.gpuLightIndex];
                m_PunctualLights.push_back({light, cookieSlot, 0.0f, values.m_IESProfileIndex, 1.0f, viewCount});
            }
            else if (!point && light.gpuLightIndex < frame.light.spotLights.size())
            {
                const auto& values = frame.light.spotLights[light.gpuLightIndex];
                m_PunctualLights.push_back({light, cookieSlot, values.m_InnerCutOff, values.m_IESProfileIndex,
                    values.m_IESIntensityScale, viewCount});
            }
            else return false;
            m_ViewCapacity += viewCount;
        }
        if (m_PunctualLights.size() > MaxPunctualLights || m_RectLights.size() > VANS_MAX_RECT_LIGHTS ||
            m_ViewCapacity > MaxPunctualViews || sizeof(CapturePunctualData) > m_Device.GetDeviceProperties().limits.maxStorageBufferRange) return false;

        std::vector<VansRenderBoundsIndex::Entry> casterEntries;
        for (auto* node : nodes)
        {
            const auto* common = dynamic_cast<const VansCommonRenderNode*>(node);
            if (!common || !common->m_SupportShadow) continue;
            const auto* shader = node->m_Material->GetPassShader(VansPass::SHADOW);
            const auto& definition = node->m_Material->m_Config.definition;
            if (!shader) continue;
            if (!definition || !definition->standardCoverage)
            {
                VANS_LOG_ERROR("[ProbeCapture] Unsupported shadow coverage on " << node->m_NodeName);
                return false;
            }
            const auto* material = (node->m_Material ? node->m_Material->m_Lit.get() : nullptr);
            const int alphaMaterial = material && material->m_AlphaTestEnabled ? int(material->owner.GetGlobalMaterialIndex()) : -1;
            const auto& model = node->m_ModelData.ModelMatrix;
            const auto bounds = MakeRenderBoundsFromLocalAABB(node->m_Mesh->GetLocalBoundsMin(),
                node->m_Mesh->GetLocalBoundsMax(), model);
            const auto category = uint32_t(node->GetNodeType());
            casterEntries.push_back({uint32_t(m_Casters.size()), bounds, node->m_Mesh->HasLocalBounds(), category});
            m_CasterExtents[category].Include(bounds.aabb);
            m_Casters.push_back({node, model, alphaMaterial, common->m_ShadowCasterMask});
        }
        m_CasterBounds.Build(std::move(casterEntries));

        auto& device = m_Device.GetLogicDevice();
        m_MeshShader = VansShaderManager::Get().FindGraphicsShader("ReflectionProbeSunShadow");
        if (!m_MeshShader || !m_Depth.CreateVulkanImage(device, {Resolution, Resolution, 1}, VK_FORMAT_D32_SFLOAT,
            1, LayerCount, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, true))
            return false;
        std::vector<VkAttachmentDescription> attachments{{0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT,
            VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
        VkAttachmentReference depth{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        SubpassParameters subpass{};
        subpass.PipelineType = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.DepthStencilAttachment = &depth;
        std::vector<SubpassParameters> subpasses{subpass};
        constexpr VkPipelineStageFlags depthStages =
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        std::vector<VkSubpassDependency> dependencies{
            {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | depthStages, depthStages,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, depthStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}};
        m_Pass.CreateRenderPass(device, attachments, subpasses, dependencies, {Resolution, Resolution});
        auto renderPass = m_Pass.GetRenderPass();
        const auto alignment = m_Device.GetDeviceProperties().limits.minUniformBufferOffsetAlignment;
        m_ViewStride = ((sizeof(VansWorldShadowData) + alignment - 1) / alignment) * alignment;
        const auto viewCount = LayerCount + m_ViewCapacity;
        m_ViewStaging.resize(m_ViewStride * viewCount);
        if (!renderPass || !VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
            {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}},
            m_ViewLayout, m_ViewSets, viewCount) ||
            !m_ViewBuffer.CreatVulkanBuffer(device, m_ViewStaging.size(), VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
            !m_LightBuffer.CreatVulkanBuffer(device, sizeof(VansReflectionProbeSunLight), VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
            !m_PunctualBuffer.CreatVulkanBuffer(device, sizeof(CapturePunctualData), VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            return false;

        if (m_ViewCapacity)
        {
            m_TileSize = m_ViewCapacity <= 128 ? 256 : 128;
            m_TilesPerRow = uint32_t(std::ceil(std::sqrt(float(m_ViewCapacity))));
            const uint32_t extent = m_TileSize * m_TilesPerRow;
            if (extent > m_Device.GetDeviceProperties().limits.maxImageDimension2D) return false;
            if (!m_PunctualDepth.CreateVulkanImage(device, {extent, extent, 1}, VK_FORMAT_D32_SFLOAT,
                1, 1, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, true))
                return false;
            m_PunctualFramebuffer.CreateFrameBuffer(device, renderPass, {m_PunctualDepth.GetImageView()}, {extent, extent, 1});
            if (!m_PunctualFramebuffer.GetFrameBuffer()) return false;
        }
        for (uint32_t layer = 0; layer < LayerCount; ++layer)
        {
            m_Layers[layer] = m_Depth.CreateLayerMipView(device, layer, 0, {}, VK_IMAGE_ASPECT_DEPTH_BIT);
            if (!m_Layers[layer]) return false;
            m_Framebuffers[layer].CreateFrameBuffer(device, renderPass, {m_Layers[layer]}, {Resolution, Resolution, 1});
            if (!m_Framebuffers[layer].GetFrameBuffer()) return false;
        }
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for (uint32_t view = 0; view < viewCount; ++view)
            descriptors->WriteBufferDescriptor(m_ViewSets[view], 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{m_ViewBuffer.GetNativeBuffer(), m_ViewStride * view, sizeof(VansWorldShadowData)}});
        descriptors->CommitDescriptorUpdates();
        VANS_LOG("[ReflectionProbe] Local sun workspace ready: opaqueCasters=" << m_Casters.size()
            << " direction=" << m_DirectionIntensity.x << ',' << m_DirectionIntensity.y << ',' << m_DirectionIntensity.z
            << " intensity=" << m_DirectionIntensity.w << " layers=" << LayerCount << " resolution=" << Resolution
            << " punctualLights=" << m_PunctualLights.size() << " rectLights=" << m_RectLights.size() << " punctualViews=" << m_ViewCapacity
            << " punctualTileSize=" << m_TileSize);
        return true;
    }

    VkDescriptorImageInfo VansReflectionProbeLightCapture::DepthDescriptor()
    {
        return {m_Depth.GetSampler(), m_Depth.GetImageView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    }

    VkDescriptorBufferInfo VansReflectionProbeLightCapture::LightDescriptor()
    {
        return {m_LightBuffer.GetNativeBuffer(), 0, sizeof(VansReflectionProbeSunLight)};
    }

    VkDescriptorImageInfo VansReflectionProbeLightCapture::PunctualDepthDescriptor()
    {
        if (m_ViewCapacity)
            return {m_PunctualDepth.GetSampler(), m_PunctualDepth.GetImageView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        return {m_Depth.GetSampler(), m_Layers[0], VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    }

    VkDescriptorBufferInfo VansReflectionProbeLightCapture::PunctualLightDescriptor()
    {
        return {m_PunctualBuffer.GetNativeBuffer(), 0, sizeof(CapturePunctualData)};
    }

    bool VansReflectionProbeLightCapture::RecordCasters(VansScene& scene, VansVKCommandBuffer& command,
        const glm::mat4& matrix, VkRect2D area, uint32_t view, uint32_t cullingMask, uint32_t shadowMask,
        const std::vector<VansReflectionTreeBatch>& treeBatches)
    {
        GlobalStateData state;
        state.currentRenderPass = m_Pass.GetRenderPass();
        state.currentSubpass = 0;
        state.viewport = {float(area.offset.x), float(area.offset.y) + float(area.extent.height),
            float(area.extent.width), -float(area.extent.height), 0.0f, 1.0f};
        state.scissor = area;
        command.SetViewport(0, {state.viewport});
        command.SetScissor(0, {area});
        const std::vector<VkDescriptorSetLayout> layouts{
            scene.GetGlobalDescriptorSetLayout(), m_ViewLayout, scene.GetObjectDescriptorSetLayout()};
        const std::vector<VkDescriptorSet> sets{
            scene.GetGlobalDescriptorSet(), m_ViewSets[view], scene.GetObjectDescriptorSet()};
        try
        {
            std::vector<uint32_t> visibleCasters;
            m_CasterBounds.QueryClipFrustum(matrix, cullingMask, visibleCasters);
            for (const uint32_t casterIndex : visibleCasters)
            {
                const auto& caster = m_Casters[casterIndex];
                auto& node = *caster.node;
                if (!(shadowMask & caster.shadowMask)) continue;
                command.BindMesh(*node.m_Mesh, 0, state);
                auto* pipeline = command.EnsureGraphicsShader(*m_MeshShader, state, layouts);
                if (!pipeline) return false;
                command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_MeshShader, 0, sets, {});
                const VansReflectionProbeSunDraw draw{caster.model, glm::ivec4(caster.alphaMaterial, 0, 0, 0)};
                command.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(draw), &draw);
                command.DrawMesh(*node.m_Mesh, *m_MeshShader, 1);
            }
            if (auto* terrain = scene.GetReflectionBakeTerrain(); terrain && (cullingMask & TERRAIN_NODE))
                terrain->DrawWorldShadow(command, state, scene.GetTerrainWorldShadowShader(), matrix, matrix, layouts, sets);
            if ((cullingMask & VEGETATION_NODE) && !treeBatches.empty())
            {
                auto& shader = scene.GetTreeWorldShadowShader();
                for (const auto& batch : treeBatches)
                    if (!batch.system->RecordReflectionTrees(command, state, layouts, sets, shader, shader,
                        batch.bounds, matrix, nullptr, m_Device.GetFrameResourceSlot())) return false;
            }
        }
        catch (const std::exception& error)
        {
            VANS_LOG_ERROR("[ReflectionProbe] Static shadow recording failed: " << error.what());
            return false;
        }
        return true;
    }

    bool VansReflectionProbeLightCapture::Render(VansScene& scene, VansVKCommandBuffer& command,
        const VansReflectionProbeDesc& probe, const std::vector<VansReflectionTreeBatch>& treeBatches)
    {
        const glm::vec3 radius(probe.farPlane);
        const glm::vec3 nearRadius(std::min(32.0f, probe.farPlane));
        return Render(scene, command, {probe.capturePosition - radius, probe.capturePosition + radius},
            {probe.capturePosition - nearRadius, probe.capturePosition + nearRadius}, probe.cullingMask, treeBatches);
    }

    bool VansReflectionProbeLightCapture::Render(VansScene& scene, VansVKCommandBuffer& command,
        const VansRenderAABB& receivers, const VansRenderAABB& detail, uint32_t cullingMask,
        const std::vector<VansReflectionTreeBatch>& treeBatches)
    {
        VansWorldShadowInput casters;
        for (const auto& [category, extent] : m_CasterExtents)
            if (cullingMask & category) casters.Include(extent.bounds);
        if (auto* terrain = scene.GetReflectionBakeTerrain(); terrain && (cullingMask & TERRAIN_NODE))
        {
            const float half = terrain->GetTerrainSize() * 0.5f;
            casters.Include({{-half, terrain->GetHeightOffset(), -half},
                {half, terrain->GetHeightOffset() + terrain->GetMaxHeight(), half}});
        }
        if (cullingMask & VEGETATION_NODE)
            for (const auto& batch : treeBatches)
                if (batch.system->CastsShadows())
                    casters.Include(batch.system->WorldShadowBounds());

        const auto stageView = [&](uint32_t index, const VansWorldShadowData& data)
        {
            std::memcpy(m_ViewStaging.data() + index * m_ViewStride, &data, sizeof(data));
        };
        std::array<VansWorldShadowData, LayerCount> views;
        VansReflectionProbeSunLight sun{};
        sun.directionIntensity = m_DirectionIntensity;
        sun.color = m_Color;
        views[0] = FitView(detail, casters.bounds, glm::vec3(m_DirectionIntensity), 0);
        views[1] = FitView(receivers, casters.bounds, glm::vec3(m_DirectionIntensity), 1);
        for (uint32_t layer = 0; layer < LayerCount; ++layer)
        {
            sun.views[layer] = views[layer].viewProjection;
            sun.sampling[layer] = views[layer].sampling;
            stageView(layer, views[layer]);
        }

        CapturePunctualData punctual{};
        const uint32_t extent = m_TilesPerRow * m_TileSize;
        punctual.info = {0, int(m_TileSize), int(extent), 0};
        uint32_t usedViews = 0;
        std::vector<uint32_t> viewMasks;
        viewMasks.reserve(m_ViewCapacity);
        glm::mat4 toVulkanDepth(1.0f);
        toVulkanDepth[2][2] = toVulkanDepth[3][2] = 0.5f;
        for (const auto& source : m_PunctualLights)
        {
            const auto& light = source.light;
            const auto delta = light.position - glm::clamp(light.position, receivers.min, receivers.max);
            if (!(glm::dot(delta, delta) < light.radius * light.radius)) continue;
            auto& output = punctual.lights[punctual.info.x++];
            output.positionRadius = glm::vec4(light.position, light.radius);
            output.colorIntensity = glm::vec4(light.color, light.intensity);
            output.directionInnerCos = glm::vec4(light.direction, std::cos(source.innerCone));
            output.outerCosIesScaleBias = {std::cos(light.outerConeRadians), source.iesScale,
                light.settings.normalBiasTexels, light.settings.depthBiasTexels};
            output.indices = {int(source.cookieSlot), int(source.iesIndex), int(usedViews), int(source.viewCount)};
            for (uint32_t face = 0; face < source.viewCount; ++face, ++usedViews)
            {
                auto& view = punctual.views[usedViews];
                VansShadowAtlasBlock block;
                block.resolution = uint16_t(m_TileSize);
                block.gutter = TileGutter;
                view.worldToShadow = toVulkanDepth * BuildPunctualShadowMatrix(light, face, block);
                // Clip W is forward distance, and row X has magnitude cot(halfFov).
                const auto& matrix = view.worldToShadow;
                const float texelScale = 2.0f / (float(m_TileSize) * glm::length(glm::vec3(
                    matrix[0][0], matrix[1][0], matrix[2][0])));
                view.tileAndScale = {float((usedViews % m_TilesPerRow) * m_TileSize),
                    float((usedViews / m_TilesPerRow) * m_TileSize), texelScale, light.settings.sourceRadius};
                VansWorldShadowData cast{};
                cast.viewProjection = matrix;
                cast.lightDirection = glm::vec4(-matrix[0][3], -matrix[1][3], -matrix[2][3], 0.0f);
                cast.state = {1, 0, m_TileSize, 0};
                stageView(LayerCount + usedViews, cast);
                viewMasks.push_back(light.settings.shadowCasterMask);
            }
        }
        for (const auto& source : m_RectLights)
        {
            const auto& light = source.shadow;
            const auto delta = light.position - glm::clamp(light.position, receivers.min, receivers.max);
            if (!(glm::dot(delta, delta) < light.radius * light.radius)) continue;
            auto& output = punctual.rectLights[punctual.info.w++];
            output.values = source.values;
            output.indices = {int(source.cookieSlot), int(usedViews), int(source.viewCount), 0};
            output.bias = {light.settings.normalBiasTexels, light.settings.depthBiasTexels, 0.0f, 0.0f};
            for (uint32_t face = 0; face < source.viewCount; ++face, ++usedViews)
            {
                auto& view = punctual.views[usedViews];
                VansShadowAtlasBlock block;
                block.resolution = uint16_t(m_TileSize);
                block.gutter = TileGutter;
                auto sided = light;
                if (face) sided.direction = -sided.direction;
                view.worldToShadow = toVulkanDepth * BuildPunctualShadowMatrix(sided, 0, block);
                const auto& matrix = view.worldToShadow;
                const float texelScale = 2.0f / (float(m_TileSize) * glm::length(glm::vec3(
                    matrix[0][0], matrix[1][0], matrix[2][0])));
                view.tileAndScale = {float((usedViews % m_TilesPerRow) * m_TileSize),
                    float((usedViews / m_TilesPerRow) * m_TileSize), texelScale, light.settings.sourceRadius};
                VansWorldShadowData cast{};
                cast.viewProjection = matrix;
                cast.lightDirection = glm::vec4(-matrix[0][3], -matrix[1][3], -matrix[2][3], 0.0f);
                cast.state = {1, 0, m_TileSize, 0};
                stageView(LayerCount + usedViews, cast);
                viewMasks.push_back(light.settings.shadowCasterMask);
            }
        }
        if (!m_ViewBuffer.SetBufferData(m_ViewStaging.data(), 0, (LayerCount + usedViews) * m_ViewStride) ||
            !m_LightBuffer.SetBufferData(&sun, 0, sizeof(sun)) ||
            !m_PunctualBuffer.SetBufferData(&punctual, 0, sizeof(punctual)) ||
            !command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
            return false;

        const auto beginPass = [&](VkFramebuffer framebuffer, VkExtent2D size)
        {
            VkClearValue clear{};
            clear.depthStencil = {1.0f, 0};
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass = m_Pass.GetRenderPass();
            begin.framebuffer = framebuffer;
            begin.renderArea = {{0, 0}, size};
            begin.clearValueCount = 1;
            begin.pClearValues = &clear;
            command.BeginRenderPass(begin, VK_SUBPASS_CONTENTS_INLINE);
        };
        bool ok = true;
        for (uint32_t layer = 0; layer < LayerCount && ok; ++layer)
        {
            const VkRect2D area{{0, 0}, {Resolution, Resolution}};
            beginPass(m_Framebuffers[layer].GetFrameBuffer(), area.extent);
            if (views[layer].state.x)
                ok = RecordCasters(scene, command, views[layer].viewProjection, area, layer, cullingMask,
                    UINT32_MAX, treeBatches);
            command.EndRenderPass();
        }
        if (ok && m_ViewCapacity)
        {
            beginPass(m_PunctualFramebuffer.GetFrameBuffer(), {extent, extent});
            for (uint32_t i = 0; i < usedViews && ok; ++i)
            {
                const auto& view = punctual.views[i];
                if (!VansRenderClipFrustum(view.worldToShadow).IntersectsAABB(receivers.min, receivers.max)) continue;
                const VkRect2D tile{{int32_t(view.tileAndScale.x), int32_t(view.tileAndScale.y)}, {m_TileSize, m_TileSize}};
                ok = RecordCasters(scene, command, view.worldToShadow, tile, LayerCount + i,
                    cullingMask, viewMasks[i], treeBatches);
            }
            command.EndRenderPass();
        }
        const bool submitted = ok && command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(
            m_Device.GetGraphicsQueue(), m_Device.GetLogicDevice(), {command.GetVKCommandBuffer()}, {}, {},
            command.m_CommandBufferFinishSubmitFence);
        command.ResetCommandBuffer(false);
        return submitted;
    }

    VansReflectionProbeLightCapture::~VansReflectionProbeLightCapture()
    {
        auto& device = m_Device.GetLogicDevice();
        if (const auto pass = m_Pass.GetRenderPass())
        {
            for (const char* name : {"ReflectionProbeSunShadow", "TreeWorldShadow", "TerrainWorldShadow"})
                if (auto* shader = VansShaderManager::Get().FindGraphicsShader(name))
                    shader->RetireRenderPassPipelineVariants(pass);
        }
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (!m_ViewSets.empty()) descriptors->DestroyDescriptorSet(m_ViewSets);
        if (m_ViewLayout) descriptors->ReleaseDescriptorSetLayout(m_ViewLayout);
        for (uint32_t layer = 0; layer < LayerCount; ++layer)
        {
            m_Framebuffers[layer].DestroyFrameBuffer(device);
            VansVKImage::DestroyImageView(device, m_Layers[layer]);
        }
        m_PunctualFramebuffer.DestroyFrameBuffer(device);
        if (m_Pass.GetRenderPass()) m_Pass.DestroyRenderPass(device);
        if (m_ViewBuffer.GetNativeBuffer()) m_ViewBuffer.DestroyVulkanBuffer(device);
        if (m_PunctualBuffer.GetNativeBuffer()) m_PunctualBuffer.DestroyVulkanBuffer(device);
        if (m_PunctualDepth.HasResources()) m_PunctualDepth.DestroyVulkanImage(device);
        if (m_LightBuffer.GetNativeBuffer()) m_LightBuffer.DestroyVulkanBuffer(device);
        if (m_Depth.HasResources()) m_Depth.DestroyVulkanImage(device);
        VansPipelineRegistry::Get().Compact();
    }
}
