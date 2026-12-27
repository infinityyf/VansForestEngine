#pragma once
#include "VansParticleRenderAsset.h"
#include "VansParticleSurfaceBounds.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansShader.h"

#include <array>

namespace VansGraphics
{
class VansVKCommandBuffer;
struct VansParticleDrawItem;
// 仅有 GPU 材质资源，无场景 Transform、脚本组件或模拟实例的所有权。
class VansParticleSurfaceRenderer final
{
public:
    VansParticleSurfaceRenderer() = default;
    ~VansParticleSurfaceRenderer();
    VansParticleSurfaceRenderer(const VansParticleSurfaceRenderer&) = delete;
    VansParticleSurfaceRenderer& operator=(const VansParticleSurfaceRenderer&) = delete;
    bool Initialize(VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        const VansParticleRendererConfig& config, const VansParticleTextureBindings& textures);
	bool SelectFrameDescriptorSets(VkDescriptorSet globalSet,
		std::uint32_t frameSlot, std::uint32_t gbufferTargetSlot);
    const std::string& ForwardProgram() const { return m_Shader->GetPipelineProgramDesc().name; }
    bool Draw(VansVKCommandBuffer& cmd, GlobalStateData& state,
        VkBuffer buffer, const VansParticleDrawItem& item, VansGraphicsShader* variant = nullptr) const;
    bool BindCaptureHistory(VkBuffer buffer,VkDeviceSize offset,VkDeviceSize range,std::uint32_t frameSlot);
    bool SupportsTransparencyCapture() const;
    VansRenderOBB CaptureBillboardBounds(const void* instances, std::uint32_t count, const glm::mat4& view) const;
    bool DrawCapture(VansVKCommandBuffer& cmd, GlobalStateData& state,
        VkBuffer buffer, const VansParticleDrawItem& item, std::uint32_t firstToken) const;
private:
    bool Record(VansVKCommandBuffer& cmd, GlobalStateData& state, VkBuffer buffer,
        const VansParticleDrawItem& item, VansGraphicsShader* shader, std::uint32_t firstToken) const;
    VansParticleRendererConfig m_Config;
    VansGraphicsShader* m_Shader = nullptr;
    VansGraphicsShader* m_CaptureShader = nullptr;
    std::vector<VkDescriptorSet> m_Sets;
    std::vector<VkDescriptorSetLayout> m_Layouts;
    VkDescriptorSetLayout m_OwnedLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_OwnedSets;
	std::array<std::uint32_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_DepthTargetSlots{};
};
}
