#include "VansParticleSurfaceRenderer.h"
#include "VansParticleRenderSystem.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../../ParticleCore/VansParticleInstanceData.h"
#include "../../Util/VansLog.h"
#include "../TransparencyCore/VansTransparencyGPU.h"
#include <cstring>

namespace VansGraphics
{
VansParticleSurfaceRenderer::~VansParticleSurfaceRenderer()
{
    auto* manager = VansVKDescriptorManager::GetInstance();
    if (!m_OwnedSets.empty()) manager->DestroyDescriptorSet(m_OwnedSets);
    if (m_OwnedLayout) manager->ReleaseDescriptorSetLayout(m_OwnedLayout);
}
bool VansParticleSurfaceRenderer::Initialize(VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
    const VansParticleRendererConfig& config, const VansParticleTextureBindings& textures)
{
    m_Config = config;
    const bool ribbon = config.m_Type == VansParticleRendererType::Ribbon;
    const bool softRibbon = ribbon && config.m_Ribbon.softIntersection > 0.0f;
    const bool sixWay = config.m_LightingMode == VansParticleLightingMode::SixWayLit;
    const bool card = config.m_LightingMode == VansParticleLightingMode::SpriteCard;
    const bool softCard = card && config.m_Card.softIntersection > 0;
    const bool softDepth = softRibbon || softCard;
    std::string program = ribbon ? (softRibbon ? "ParticleRibbonSoft" : "ParticleRibbon")
        : sixWay ? "ParticleSixWay" : "Particle";
    if (card) program = std::string("ParticleCard") +
        (config.m_Card.output == VansParticleCardOutput::Additive ? "Additive"
        : (config.m_Card.output == VansParticleCardOutput::HalfBlendAdd
            || config.m_Card.output == VansParticleCardOutput::BlendAdd) ? "HalfBlendAdd" : "Alpha") + (softCard ? "Soft" : "");
    const auto& programs = VansShaderManager::Get();
    m_Shader = programs.FindGraphicsShader(program);
    m_CaptureShader = programs.FindGraphicsShader(program + "Capture");
    VansTexture* color = sixWay ? textures.positiveAxes : textures.color;
    if (!m_Shader || !color || (sixWay && !textures.negativeAxes) || (card && config.m_Card.lookupBlend > 0 && !textures.lookup)
        || (card && config.m_Card.breakup != VansParticleCardBreakup::None && !textures.breakup))
    { VANS_LOG_ERROR("[Particle] Surface material has unresolved shader or texture dependencies"); return false; }
    std::vector<VkDescriptorSetLayoutBinding> bindings = {
        {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}
    };
    if (sixWay)
    {
        bindings.push_back({1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        bindings.push_back({2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        bindings.push_back({3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VANS_PUNCTUAL_SHADOW_ATLAS_COUNT,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    }
    if (softRibbon) bindings.push_back({1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    if (card) bindings.push_back({1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    if (softCard) bindings.push_back({2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    if (card) bindings.push_back({3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    bindings.push_back({4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr});
    if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_OwnedLayout,m_OwnedSets,
		VansCommandRecordingConfig::MaximumFramesInFlight)) return false;
    auto* manager = VansVKDescriptorManager::GetInstance();
    auto* passes = VansRenderPassManager::GetInstance();
    manager->BeginDescriptorUpdate();
    for (VkDescriptorSet set : m_OwnedSets)
	{
		const auto write = [&](uint32_t binding, VansVKImage& image, VkImageLayout layout) {
			manager->WriteImageDescriptor(set,binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{image.GetSampler(),image.GetImageView(),layout}});
		};
		write(0,color->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		if (sixWay)
		{
			write(1,textures.negativeAxes->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			manager->WriteImageDescriptor(set,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{passes->GetCascadeShadowSampler(),passes->GetCascadeShadowArrayView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
			manager->WriteImageDescriptor(set,3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				passes->GetPunctualShadowDescriptorInfos());
		}
		if (softRibbon) write(1,passes->GetDepth(0),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (card) write(1,(textures.lookup ? textures.lookup : color)->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (softCard) write(2,passes->GetDepth(0),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (card) write(3,(textures.breakup ? textures.breakup : color)->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}
    manager->CommitDescriptorUpdates();
    m_Layouts = {globalLayout, m_OwnedLayout};
    m_Sets = {globalSet, m_OwnedSets[0]};
    return true;
}

bool VansParticleSurfaceRenderer::SelectFrameDescriptorSets(
	VkDescriptorSet globalSet, std::uint32_t frameSlot,
	std::uint32_t gbufferTargetSlot)
{
	auto* passes = VansRenderPassManager::GetInstance();
	const bool softRibbon = m_Config.m_Type == VansParticleRendererType::Ribbon &&
		m_Config.m_Ribbon.softIntersection > 0.0f;
    const bool softCard = m_Config.m_LightingMode == VansParticleLightingMode::SpriteCard && m_Config.m_Card.softIntersection > 0;
    const bool softDepth = softRibbon || softCard;
	if (globalSet == VK_NULL_HANDLE || passes == nullptr ||
		frameSlot >= VansCommandRecordingConfig::MaximumFramesInFlight ||
		gbufferTargetSlot >= passes->GetGBufferFrameTargetCount() ||
		m_OwnedSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
	{
		if (m_Sets.size() == 2) m_Sets[1] = VK_NULL_HANDLE;
		return false;
	}
	const std::uint32_t setSlot = frameSlot;
	if (softDepth && m_DepthTargetSlots[setSlot] != gbufferTargetSlot)
	{
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		if (descriptors == nullptr)
		{
			m_Sets[1] = VK_NULL_HANDLE;
			return false;
		}
		VansVKImage& depth = passes->GetDepth(gbufferTargetSlot);
		descriptors->BeginDescriptorUpdate();
		descriptors->WriteImageDescriptor(m_OwnedSets[setSlot], softCard ? 2 : 1,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ depth.GetSampler(), depth.GetImageView(),
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
		descriptors->CommitDescriptorUpdates();
		m_DepthTargetSlots[setSlot] = gbufferTargetSlot;
	}
	m_Sets[0] = globalSet;
	m_Sets[1] = m_OwnedSets[setSlot];
	return true;
}
bool VansParticleSurfaceRenderer::BindCaptureHistory(VkBuffer buffer,VkDeviceSize offset,VkDeviceSize range,std::uint32_t slot)
{
    if(!buffer || !range || slot>=m_OwnedSets.size()) return false;
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteBufferDescriptor(m_OwnedSets[slot],4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{buffer,offset,range}});
    descriptors->CommitDescriptorUpdates();return true;
}
bool VansParticleSurfaceRenderer::Draw(VansVKCommandBuffer& cmd, GlobalStateData& state,
    VkBuffer buffer, const VansParticleDrawItem& item, VansGraphicsShader* variant) const
{
    return Record(cmd, state, buffer, item, variant ? variant : m_Shader, 0u);
}
bool VansParticleSurfaceRenderer::SupportsTransparencyCapture() const
{
    return m_CaptureShader && m_Sets.size() == 2u && m_Sets[1] != VK_NULL_HANDLE &&
        m_CaptureShader->GetPipelineProgramDesc().graphicsState.primitiveTopology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}
VansRenderOBB VansParticleSurfaceRenderer::CaptureBillboardBounds(const void* instances, std::uint32_t count, const glm::mat4& view) const
{ return VansBuildParticleSurfaceBounds(m_Config,instances,count,view); }
bool VansParticleSurfaceRenderer::DrawCapture(VansVKCommandBuffer& cmd, GlobalStateData& state,
    VkBuffer buffer, const VansParticleDrawItem& item, std::uint32_t firstToken) const
{
    return Record(cmd, state, buffer, item, m_CaptureShader, firstToken);
}
bool VansParticleSurfaceRenderer::Record(VansVKCommandBuffer& cmd, GlobalStateData& state,
    VkBuffer buffer, const VansParticleDrawItem& item, VansGraphicsShader* shader, std::uint32_t firstToken) const
{
    const bool capture = shader == m_CaptureShader;
    if (!shader || !buffer || !item.indexCount || !item.instanceCount ||
		m_Sets.size() != 2 || m_Sets[1] == VK_NULL_HANDLE) return false;
    static std::vector<VkVertexInputBindingDescription> billboardBindings = {
        {0,16,VK_VERTEX_INPUT_RATE_VERTEX},{1,sizeof(VansParticleInstanceData),VK_VERTEX_INPUT_RATE_INSTANCE}
    };
    static std::vector<VkVertexInputAttributeDescription> billboardAttributes = {
        {0,0,VK_FORMAT_R32G32_SFLOAT,0},{1,0,VK_FORMAT_R32G32_SFLOAT,8},
        {2,1,VK_FORMAT_R32G32B32_SFLOAT,offsetof(VansParticleInstanceData,m_WorldPosition)},
        {3,1,VK_FORMAT_R32_SFLOAT,offsetof(VansParticleInstanceData,m_Size)},
        {4,1,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(VansParticleInstanceData,m_Color)},
        {5,1,VK_FORMAT_R32_SFLOAT,offsetof(VansParticleInstanceData,m_Rotation)},
        {6,1,VK_FORMAT_R32_SFLOAT,offsetof(VansParticleInstanceData,m_FrameIndex)},
        {7,1,VK_FORMAT_R32G32_UINT,offsetof(VansParticleInstanceData,m_Padding)}
    };
    static std::vector<VkVertexInputBindingDescription> ribbonBindings = {{0,sizeof(VansPolylineVertex),VK_VERTEX_INPUT_RATE_VERTEX}};
    static std::vector<VkVertexInputAttributeDescription> ribbonAttributes = {
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(VansPolylineVertex,position)},
        {1,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(VansPolylineVertex,color)},
        {2,0,VK_FORMAT_R32G32_SFLOAT,offsetof(VansPolylineVertex,uv)}
    };
    auto* savedBindings = state.vertexInputBindingDescriptions;
    auto* savedAttributes = state.vertexInputAttributeDescriptions;
    state.vertexInputBindingDescriptions = item.ribbon ? &ribbonBindings : &billboardBindings;
    state.vertexInputAttributeDescriptions = item.ribbon ? &ribbonAttributes : &billboardAttributes;
    auto* pipeline = cmd.EnsureGraphicsShader(*shader,state,m_Layouts);
    state.vertexInputBindingDescriptions = savedBindings;
    state.vertexInputAttributeDescriptions = savedAttributes;
    if (!pipeline) return false;
    cmd.BindGraphicsPipeline(*pipeline);
    cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,*pipeline,0,m_Sets,{});
    const auto push = [&](std::uint32_t bytes, const void* values)
    {
        if (!capture)
        {
            cmd.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT, 0, bytes, values);
            return;
        }
        std::array<std::uint32_t, VANS_TRANSPARENCY_PARTICLE_PUSH_BYTES/sizeof(std::uint32_t)> constants{};
        std::memcpy(constants.data(), values, bytes);
        const std::uint32_t identity[]{firstToken, item.indexCount/3u, item.motionOffsetWords, item.motionDataAvailable ? 1u : 0u};
        std::memcpy(reinterpret_cast<std::uint8_t*>(constants.data())+VANS_TRANSPARENCY_PARTICLE_DRAW_OFFSET, identity, sizeof(identity));
        cmd.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(constants), constants.data());
    };
    const auto& sixWay = m_Config.m_SixWayLighting;
    if (m_Config.m_LightingMode == VansParticleLightingMode::SixWayLit)
    {
        const glm::vec4 constants[5] = {
            {m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteColumns : 1,m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteRows : 1,0,0},
            {sixWay.m_LightIntensity,sixWay.m_AmbientIntensity,sixWay.m_EmissiveIntensity,sixWay.m_AbsorptionStrength},
            {sixWay.m_LightmapRemapMin,sixWay.m_LightmapRemapMax,0.004f,0}, {0,-1,0,0},{1,1,1,1}
        };
        push(sizeof(constants), constants);
    }
    else if (m_Config.m_LightingMode == VansParticleLightingMode::SpriteCard)
    {
        const auto& card = m_Config.m_Card;
        const glm::vec4 constants[] = {
            {m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteColumns : 1,m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteRows : 1,
                static_cast<float>(card.orientation),card.pivotY},
            {card.aspectRatio,card.softIntersection,card.lookupBlend,card.desaturation},
            {card.overbright,static_cast<float>(card.output),static_cast<float>(card.channels),static_cast<float>(card.breakup)},
            {card.breakupZoomScale,card.breakupPreserveAlpha ? 1.f : 0.f,
                card.lookupMultiply ? 1.f : 0.f,card.tintBeforeDesaturation ? 1.f : 0.f}
        };
        push(sizeof(constants), constants);
    }
    else
    {
        const glm::vec4 constants = item.ribbon ? glm::vec4(m_Config.m_Ribbon.softIntersection,0,0,0)
            : glm::vec4(m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteColumns : 1,m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteRows : 1,0,0);
        push(sizeof(constants), &constants);
    }
    const VkBuffer buffers[] = {buffer,buffer};
    const VkDeviceSize offsets[] = {item.vertexOffset,item.instanceOffset};
    cmd.BindVertexBuffers(0,item.ribbon ? 1 : 2,buffers,offsets);
    cmd.BindIndexBuffer(buffer,item.indexOffset,VK_INDEX_TYPE_UINT32);
    cmd.DrawIndexed(item.indexCount,item.instanceCount,0,0,0);
    return true;
}
}
