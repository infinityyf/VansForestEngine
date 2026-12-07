#include "../VansScene.h"
#include "VansImpactDecalSystem.h"
#include "../../GameplayActionAdapters/Decal/VansDecalActionService.h"
#include "../../PhysicsCore/VansTerrainPhysicsNode.h"
#include "../../Util/VansLog.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansVKDevice.h"

namespace VansGraphics
{
VkDescriptorSet VansScene::GetCurrentDecalPassDescriptorSet() const
{
    // 新 Scene 的已选槽可能不同于设备遗留槽；创建节点时与 Scene 的 Global/Object 保持一致。
    for (std::uint32_t slot = 0; slot < m_GlobalDescriptorSets.size(); ++slot)
        if (m_GlobalDescriptorSet != VK_NULL_HANDLE && m_GlobalDescriptorSets[slot] == m_GlobalDescriptorSet)
            return GetDecalPassDescriptorSet(slot);
    return VK_NULL_HANDLE;
}

bool VansScene::UpdateDecalPassDescriptorSet(
    std::uint32_t slot, std::uint32_t gbufferTargetSlot)
{
    if (slot >= m_DecalPassDescriptorSets.size() ||
        m_DecalPassDescriptorSets[slot] == VK_NULL_HANDLE)
        return false;
    auto* passes = VansRenderPassManager::GetInstance();
    if (gbufferTargetSlot >= passes->GetGBufferFrameTargetCount())
        return false;
    const auto image = [](VansVKImage& value) {
        return VkDescriptorImageInfo{value.GetSampler(), value.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    };
    const std::array<VkDescriptorImageInfo, 3> images{image(passes->GetGbuffer2(gbufferTargetSlot)),
        image(passes->GetGbuffer1(gbufferTargetSlot)), image(passes->GetNormal(gbufferTargetSlot))};
    bool changed = m_DecalPassDescriptorsDirty[slot];
    for (size_t i=0; i<images.size(); ++i)
        changed |= images[i].sampler != m_DecalPassImages[slot][i].sampler
            || images[i].imageView != m_DecalPassImages[slot][i].imageView;
    if (!changed) return true;
    // 当前槽已在上传前退役；其它 pending 槽的 descriptor 不会被重写。
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    const uint32_t bindings[] = {DECAL_PASS_BINDING_GBUFFER2, DECAL_PASS_BINDING_GBUFFER1, DECAL_PASS_BINDING_NORMAL};
    for (size_t i=0; i<images.size(); ++i)
        descriptors->WriteImageDescriptor(m_DecalPassDescriptorSets[slot], bindings[i],
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {images[i]});
    descriptors->CommitDescriptorUpdates();
    m_DecalPassImages[slot] = images;
    m_DecalPassDescriptorsDirty[slot] = false;
    return true;
}

Vans::VansDecalSceneBackend VansScene::MakeDecalSceneBackend()
{
    return {[this](const std::string& source, const Vans::VansSurfaceImpact& impact, std::string& error) {
        if (!m_ImpactDecals || m_LoadMode != VansSceneLoadMode::Runtime) return false;
        if (impact.kind == Vans::VansSurfaceImpactKind::Terrain &&
            (!m_TerrainPhysicsNode || !m_TerrainPhysicsNode->IsEnabled())) return false;
        return m_ImpactDecals->Spawn(source, impact, error);
    }};
}

bool VansScene::PrepareImpactDecalPools()
{
    if (m_LoadMode != VansSceneLoadMode::Runtime || !m_RuntimeWorld) return true;
    const auto templates = m_DecalRenderNodes;
    size_t total = 0;
    for (auto* node : templates)
    {
        const auto* source = dynamic_cast<VansDecalRenderNode*>(node);
        if (!source || !source->m_ImpactPoolConfig) continue;
        total += source->m_ImpactPoolConfig->capacity;
        if (!source->m_ImpactPoolConfig->IsValid() || !source->m_Mesh || !source->m_Material ||
            total > VansImpactDecalSystem::MaximumInstances)
        { VANS_LOG_ERROR("[Decal] Invalid impact pool: " << source->m_NodeName); return false; }
    }
    if (!total) return true;
    m_ImpactDecals = std::make_unique<VansImpactDecalSystem>(*m_RuntimeWorld, m_TerrainRenderNode);
    for (auto* node : templates)
    {
        auto* source = dynamic_cast<VansDecalRenderNode*>(node);
        if (!source || !source->m_ImpactPoolConfig) continue;
        const auto config = *source->m_ImpactPoolConfig;
        source->SetEnabled(false);
        std::vector<VansDecalRenderNode*> nodes;
        for (uint32_t i=0; i<config.capacity; ++i)
        {
            // 场景加载阶段创建，模型/材质共享；开枪只改实例状态，不分配 GPU 描述符。
            auto instance = std::make_unique<VansDecalRenderNode>(source->m_Device);
            instance->SetMesh(source->m_Mesh);
            instance->m_SourceMesh = source->m_SourceMesh;
            instance->m_SubmeshIndex = source->m_SubmeshIndex;
            instance->SetMaterial(source->m_Material);
            instance->SetRayTracingEnabled(false);
            instance->SetName(source->m_NodeName + "_Runtime_" + std::to_string(i));
            instance->SetTransformData(glm::vec3(0), glm::vec3(0), glm::vec3(config.diameter/2,config.depth/2,config.diameter/2));
            instance->SetEnabled(false);
            nodes.push_back(instance.get());
            RegistRenderNode(instance.release(), DECAL_NODE);
        }
        std::string error;
        if (!m_ImpactDecals->AddPool(source->m_EntityGuid, config, nodes, error))
        { VANS_LOG_ERROR("[Decal] " << error); return false; }
        VANS_LOG("[Decal] Prepared impact pool template=" << source->m_EntityGuid << " capacity=" << config.capacity);
    }
    return true;
}
}
