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
bool VansParticleSurfaceRenderer::PrepareFrameArrays(const VansParticleTextureBindings& textures, VansParticleFrameRequest request)
{
    using Slot = VansParticleTextureSlot;
    if (!m_Positive) return true;
    if (m_Mesh) return m_Positive->Matches(textures[Slot::Color]->GetImage());
    return m_Positive->Matches(textures[Slot::PositiveAxes]->GetImage()) &&
        m_Negative->Matches(textures[Slot::NegativeAxes]->GetImage()) &&
        m_Positive->Request(request) && m_Negative->Request(request);
}

bool VansParticleSurfaceRenderer::Initialize(VansVKDevice& device, VansParticleFrameArray::Cache& arrays,
    VkDescriptorSetLayout globalLayout, const VansParticleTextureBindings& textures, VansParticleFrameRequest request)
{
    const auto& config = m_Config;
    m_DepthTargetSlots.fill(UINT32_MAX);
    m_Mesh=textures.mesh.get();
    if (config.m_Type==VansParticleRendererType::Mesh && !m_Mesh) return false;
    const bool ribbon = config.UsesPolyline();
    const bool softRibbon = ribbon && config.m_Ribbon.softIntersection > 0.0f;
    const bool sixWay = config.m_LightingMode == VansParticleLightingMode::SixWayLit;
    const bool lit=sixWay || config.m_LightingMode==VansParticleLightingMode::MeshLit;
    const bool card = config.m_LightingMode == VansParticleLightingMode::SpriteCard;
    const bool softCard = card && config.m_Card.softIntersection > 0;
    std::string program = ribbon ? (softRibbon ? "ParticleRibbonSoft" : "ParticleRibbon")
        : lit ? "ParticleSixWay" : "Particle";
    const bool decal=config.m_Type==VansParticleRendererType::Decal;
    if (decal) program="ParticleDecal";
    if (SamplesOpaque()) program="ParticleDistortion";
    if (card) program = std::string("ParticleCard") +
        (config.m_Card.output == VansParticleCardOutput::Additive ? "Additive"
        : (config.m_Card.output == VansParticleCardOutput::HalfBlendAdd
            || config.m_Card.output == VansParticleCardOutput::BlendAdd) ? "HalfBlendAdd" : "Alpha") + (softCard ? "Soft" : "");
    const auto& programs = VansShaderManager::Get();
    if (UsesProjectMaterial())
    {
        m_ProjectSlots=textures.projectParameters.get();
        if (!BindProjectPrograms()) return false;
    }
    else
    {
        m_Shader = programs.FindGraphicsShader(program);
        m_CaptureShader = programs.FindGraphicsShader(program + "Capture");
    }
    using Slot = VansParticleTextureSlot;
    auto* color = textures[sixWay ? Slot::PositiveAxes : Slot::Color];
    auto* lookup = textures[Slot::Lookup];
    auto* breakup = textures[Slot::Breakup];
    if (!m_Shader || !color || (sixWay && !textures[Slot::NegativeAxes]) || (card && config.m_Card.lookupBlend > 0 && !lookup)
        || (card && config.m_Card.breakup != VansParticleCardBreakup::None && !breakup))
    { VANS_LOG_ERROR("[Particle] Surface material has unresolved shader or texture dependencies"); return false; }
    std::vector<VkDescriptorSetLayoutBinding> bindings = {
        {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}
    };
    if (UsesProjectMaterial())
    {
        const auto& shader=*config.m_ProjectShader;
        if ((!shader.detailGuid.empty() && !textures[Slot::Detail]) ||
            (!shader.maskGuid.empty() && !textures[Slot::Mask])) return false;
        if (textures[Slot::Detail]) bindings.push_back({1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        if (textures[Slot::Mask]) bindings.push_back({2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    }
    if (lit)
    {
        auto& positive = color->GetImage();
        auto& negative = (sixWay ? textures[Slot::NegativeAxes] : color)->GetImage();
        const auto p = positive.GetImageDimension(), n = negative.GetImageDimension();
        if (p.width != n.width || p.height != n.height)
        {
            VANS_LOG_ERROR("[Particle] Six-way maps must have identical dimensions");
            return false;
        }
        const auto columns = sixWay && config.m_SpriteSheetEnabled ? config.m_SpriteColumns : 1;
        const auto rows = sixWay && config.m_SpriteSheetEnabled ? config.m_SpriteRows : 1;
        m_Positive = VansParticleFrameArray::Acquire(arrays,device,positive,columns,rows,!sixWay,request);
        m_Negative = VansParticleFrameArray::Acquire(arrays,device,negative,columns,rows,!sixWay,request);
        if (!m_Positive || !m_Negative) return false;
        bindings.push_back({1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        bindings.push_back({2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        bindings.push_back({3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VANS_PUNCTUAL_SHADOW_ATLAS_COUNT,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    }
    if (SamplesOpaque()) bindings.push_back({2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    if (softRibbon || decal || SamplesOpaque()) bindings.push_back({1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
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
        if (!lit) write(0,color->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (textures[Slot::Detail]) write(1,textures[Slot::Detail]->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (textures[Slot::Mask]) write(2,textures[Slot::Mask]->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		if (lit)
		{
            manager->WriteImageDescriptor(set,0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{m_Positive->Descriptor()});
            manager->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{m_Negative->Descriptor()});
			manager->WriteImageDescriptor(set,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{passes->GetCascadeShadowSampler(),passes->GetCascadeShadowArrayView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
			manager->WriteImageDescriptor(set,3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				passes->GetPunctualShadowDescriptorInfos());
		}
        if (softRibbon || decal || SamplesOpaque()) write(1,passes->GetDepth(0),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (card) write(1,(lookup ? lookup : color)->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (softCard) write(2,passes->GetDepth(0),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (card) write(3,(breakup ? breakup : color)->GetImage(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}
    manager->CommitDescriptorUpdates();
    m_Layouts = {globalLayout, m_OwnedLayout};
    m_Sets = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    return true;
}

bool VansParticleSurfaceRenderer::BindFrame(const VansParticleFrameBindings& bindings)
{
    if (UsesProjectMaterial() && !BindProjectPrograms()) return false;
    const auto& [globalSet, frameSlot, gbufferTargetSlot, giLayout, giSet, lightingView] = bindings;
    m_LightingView=float(lightingView);
	auto* passes = VansRenderPassManager::GetInstance();
	const bool softRibbon = m_Config.UsesPolyline() &&
		m_Config.m_Ribbon.softIntersection > 0.0f;
    const bool softCard = m_Config.m_LightingMode == VansParticleLightingMode::SpriteCard && m_Config.m_Card.softIntersection > 0;
    const bool softDepth = softRibbon || softCard || SamplesOpaque() || m_Config.m_Type==VansParticleRendererType::Decal;
    if (SamplesOpaque() && (!passes || frameSlot>=passes->GetSceneColorSnapshotTargetCount())) return false;
	if (globalSet == VK_NULL_HANDLE || passes == nullptr ||
		frameSlot >= VansCommandRecordingConfig::MaximumFramesInFlight ||
		gbufferTargetSlot >= passes->GetGBufferFrameTargetCount() ||
		m_OwnedSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
	{
		m_Sets[1] = VK_NULL_HANDLE;
		return false;
	}
    const bool indirect = ReceivesIndirect() && giSet != VK_NULL_HANDLE;
    if (indirect != (m_Layouts.size() == 3))
    {
        const auto& programs = VansShaderManager::Get();
        const std::string program = indirect ? "ParticleSixWayGI" : "ParticleSixWay";
        auto* shader = programs.FindGraphicsShader(program);
        if (!shader || (indirect && !giLayout))
        {
            m_Sets[1] = VK_NULL_HANDLE;
            return false;
        }
        m_Shader = shader;
        m_CaptureShader = programs.FindGraphicsShader(program + "Capture");
        m_Layouts.resize(indirect ? 3 : 2);
        m_Sets.resize(m_Layouts.size());
    }
    if (indirect)
    {
        m_Layouts[2] = giLayout;
        m_Sets[2] = giSet;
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
        if (SamplesOpaque())
        {
            auto& opaque=passes->GetRawOpaqueSceneColor(frameSlot);
            descriptors->WriteImageDescriptor(m_OwnedSets[setSlot],2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{opaque.GetSampler(),opaque.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        }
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
    return m_CaptureShader && m_Sets.size() >= 2u && m_Sets[1] != VK_NULL_HANDLE &&
        m_CaptureShader->GetPipelineProgramDesc().graphicsState.primitiveTopology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}
VansRenderOBB VansParticleSurfaceRenderer::CaptureBillboardBounds(const void* instances, std::uint32_t count, const glm::mat4& view) const
{ return VansBuildParticleSurfaceBounds(m_Config,instances,count,view,m_Mesh ? m_Mesh->radius : 0.f); }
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
		m_Sets.size() < 2 || m_Sets[1] == VK_NULL_HANDLE) return false;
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
    static std::vector<VkVertexInputBindingDescription> packed16 = {{0,16,VK_VERTEX_INPUT_RATE_VERTEX},billboardBindings[1]};
    static std::vector<VkVertexInputBindingDescription> packed24 = {{0,24,VK_VERTEX_INPUT_RATE_VERTEX},billboardBindings[1]};
    static auto meshAttributes=[]{
        auto entries=billboardAttributes;
        entries[0].format=VK_FORMAT_R16G16B16_SFLOAT;
        entries[1].format=VK_FORMAT_R16G16_SFLOAT;
        entries[1].offset=6;
        return entries;
    }();
    auto* savedBindings = state.vertexInputBindingDescriptions;
    auto* savedAttributes = state.vertexInputAttributeDescriptions;
    state.vertexInputBindingDescriptions = item.ribbon ? &ribbonBindings : &billboardBindings;
    state.vertexInputAttributeDescriptions = item.ribbon ? &ribbonAttributes : &billboardAttributes;
    if (m_Mesh)
    {
        state.vertexInputBindingDescriptions=m_Mesh->stride==16 ? &packed16 : &packed24;
        state.vertexInputAttributeDescriptions=&meshAttributes;
    }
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
        const std::uint32_t identity[]{firstToken, item.indexCount/3u, item.motionOffsetWords, item.motionDataAvailable ? (item.indirectBuffer ? 2u : 1u) : 0u};
        std::memcpy(reinterpret_cast<std::uint8_t*>(constants.data())+VANS_TRANSPARENCY_PARTICLE_DRAW_OFFSET, identity, sizeof(identity));
        cmd.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(constants), constants.data());
    };
    const auto& sixWay = m_Config.m_SixWayLighting;
    // sheet.z < 0 表示当前和历史实例使用视图投影轴，原有方向枚举均为非负。
    const float facing=m_Mesh ? 1.f : m_Config.UsesViewAxis() ? -1.f : 0.f;
    if (m_Config.m_Type==VansParticleRendererType::Decal || SamplesOpaque())
    {
        const glm::vec4 constants=SamplesOpaque() ? glm::vec4(1,1,0,m_Config.m_DistortionPixels) :
            glm::vec4(m_Config.m_DecalDepth,float(m_Config.m_DecalPlane),0,0);
        push(sizeof(constants),&constants);
    }
    else if (m_Config.m_LightingMode==VansParticleLightingMode::MeshLit)
    {
        const glm::vec4 constants[4]={
            {m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteColumns : 1,
             m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteRows : 1,1,0},
            {1.f/3.14159265f,1,0,0},{0,1,.004f,0},
            {1,0,m_Config.m_MeshPbr ? m_Config.m_MeshMetallic : -1.f,m_Config.m_MeshRoughness}};
        push(sizeof(constants),constants);
    }
    else if (m_Config.m_LightingMode == VansParticleLightingMode::SixWayLit)
    {
        const glm::vec4 constants[4] = {
            {float(m_Positive->Layers()),1.f,facing,sixWay.m_PremultipliedAxes ? 1.f : 0.f},
            {sixWay.m_LightIntensity,sixWay.m_AmbientIntensity,sixWay.m_EmissiveIntensity,sixWay.m_AbsorptionStrength},
            {sixWay.m_LightmapRemapMin,sixWay.m_LightmapRemapMax,0.004f,m_LightingView},
            {sixWay.m_ReceiveShadowStrength,sixWay.m_BlendFrames ? 1.f : 0.f,0,0}
        };
        push(sizeof(constants), constants);
    }
    else if (m_Config.m_LightingMode == VansParticleLightingMode::SpriteCard)
    {
        const auto& card = m_Config.m_Card;
        const glm::vec4 constants[] = {
            {m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteColumns : 1,m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteRows : 1,
                m_Config.UsesViewAxis() ? facing : static_cast<float>(card.orientation),card.pivotY},
            {card.aspectRatio,card.softIntersection,card.lookupBlend,card.desaturation},
            {card.overbright,static_cast<float>(card.output),static_cast<float>(card.channels),static_cast<float>(card.breakup)},
            {card.breakupZoomScale,card.breakupPreserveAlpha ? 1.f : 0.f,
                card.lookupMultiply ? 1.f : 0.f,card.tintBeforeDesaturation ? 1.f : 0.f}
        };
        push(sizeof(constants), constants);
    }
    else
    {
        const glm::vec4 constants = item.ribbon ? glm::vec4(m_Config.m_Ribbon.softIntersection,
            m_Config.m_Ribbon.edgeSoftness,m_Config.m_Ribbon.uvTileLength,0)
            : glm::vec4(m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteColumns : 1,m_Config.m_SpriteSheetEnabled ? m_Config.m_SpriteRows : 1,facing,0);
        if (m_ProjectSlots)
        {
            struct Parameters { glm::vec4 geometry; VansParticleShaderSlots material; };
            static_assert(sizeof(Parameters)==VANS_TRANSPARENCY_PARTICLE_DRAW_OFFSET);
            const Parameters data{constants,*m_ProjectSlots};
            push(sizeof(data),&data);
        }
        else push(sizeof(constants), &constants);
    }
    if (m_Mesh)
    {
        const auto& mesh=m_Mesh->geometry;
        const VkBuffer buffers[]={mesh.vertexBuffer,item.instanceBuffer ? item.instanceBuffer : buffer};
        const VkDeviceSize offsets[]={mesh.vertexOffset,item.instanceOffset};
        cmd.BindVertexBuffers(0,2,buffers,offsets);
        cmd.BindIndexBuffer(mesh.indexBuffer,mesh.indexOffset,mesh.indexType);
        if (item.indirectBuffer) cmd.DrawIndexedIndirect(item.indirectBuffer,item.indirectOffset,1,sizeof(VkDrawIndexedIndirectCommand));
        else cmd.DrawIndexed(mesh.indexCount,item.instanceCount,mesh.firstIndex,mesh.vertexBase,0);
        return true;
    }
    const VkBuffer buffers[] = {buffer,item.instanceBuffer ? item.instanceBuffer : buffer};
    const VkDeviceSize offsets[] = {item.vertexOffset,item.instanceOffset};
    cmd.BindVertexBuffers(0,item.ribbon ? 1 : 2,buffers,offsets);
    cmd.BindIndexBuffer(buffer,item.indexOffset,VK_INDEX_TYPE_UINT32);
    if (item.indirectBuffer) cmd.DrawIndexedIndirect(item.indirectBuffer,item.indirectOffset,1,sizeof(VkDrawIndexedIndirectCommand));
    else cmd.DrawIndexed(item.indexCount,item.instanceCount,0,0,0);
    return true;
}
}
