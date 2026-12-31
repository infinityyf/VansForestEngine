#pragma once
#include "VansParticleRenderAsset.h"
#include "VansParticleFrameArray.h"
#include "VansParticleSurfaceBounds.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansShader.h"

#include <array>

namespace VansGraphics
{
class VansVKCommandBuffer;
struct VansParticleDrawItem;
struct VansParticleFrameBindings
{
    VkDescriptorSet globalSet;
    std::uint32_t frameSlot;
    std::uint32_t gbufferTargetSlot;
    VkDescriptorSetLayout giLayout = VK_NULL_HANDLE;
    VkDescriptorSet giSet = VK_NULL_HANDLE;
    uint32_t lightingView=0;
};
// 仅有 GPU 材质资源，无场景 Transform、脚本组件或模拟实例的所有权。
class VansParticleSurfaceRenderer final
{
public:
    explicit VansParticleSurfaceRenderer(const VansParticleRendererConfig& config) : m_Config(config) {}
    ~VansParticleSurfaceRenderer();
    VansParticleSurfaceRenderer(const VansParticleSurfaceRenderer&) = delete;
    VansParticleSurfaceRenderer& operator=(const VansParticleSurfaceRenderer&) = delete;
    bool Initialize(VansVKDevice& device, VansParticleFrameArray::Cache& arrays,
        VkDescriptorSetLayout globalLayout, const VansParticleTextureBindings& textures, VansParticleFrameRequest request);
    bool PrepareFrameArrays(const VansParticleTextureBindings& textures, VansParticleFrameRequest request);
    const VansParticleSixWayLightingConfig* SmokeCaster() const
    {
        const auto& lighting = m_Config.m_SixWayLighting;
        return m_Config.m_LightingMode == VansParticleLightingMode::SixWayLit &&
            lighting.m_CastSmokeShadow && lighting.m_ShadowDensity > 0.f ? &lighting : nullptr;
    }
    const VkDescriptorImageInfo& SmokeCoverage() const { return m_Positive->Descriptor(); }
    bool SamplesOpaque() const {return m_Config.m_Type==VansParticleRendererType::Distortion;}
    bool ReceivesIndirect() const
    {
        return m_Config.m_LightingMode==VansParticleLightingMode::MeshLit ||
            (m_Config.m_LightingMode==VansParticleLightingMode::SixWayLit &&
             m_Config.m_SixWayLighting.m_AmbientIntensity>0.f);
    }
    bool BindFrame(const VansParticleFrameBindings& bindings);
    bool UsesProjectMaterial() const { return m_Config.m_LightingMode==VansParticleLightingMode::ProjectGLSL; }
    VansGraphicsShader* ProjectPathTracingShader(const VansGraphicsShader& reference) const;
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
    // The owning material entry pins the immutable asset for this renderer's entire lifetime.
    const VansParticleRendererConfig& m_Config;
    std::shared_ptr<VansParticleFrameArray> m_Positive, m_Negative;
    VansGraphicsShader* m_Shader = nullptr;
    VansGraphicsShader* m_CaptureShader = nullptr;
    VansGraphicsShader* m_ProjectPT = nullptr;
    float m_LightingView=0;
    const VansParticleMeshBinding* m_Mesh = nullptr;
    const VansParticleShaderSlots* m_ProjectSlots = nullptr;
    std::array<uint64_t,3> m_ProjectHashes{};
    mutable uint64_t m_ValidatedPTReference = 0;
    bool BindProjectPrograms();
    std::vector<VkDescriptorSet> m_Sets;
    std::vector<VkDescriptorSetLayout> m_Layouts;
    VkDescriptorSetLayout m_OwnedLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_OwnedSets;
	std::array<std::uint32_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_DepthTargetSlots{};
};
}
