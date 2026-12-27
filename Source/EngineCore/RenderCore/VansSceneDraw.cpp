#include "VansScene.h"
#include "PathTracingCore/VansPathPrimary.h"
#include "Decal/VansTerrainRvtDecals.h"
#include "VansShaderManager.h"

#include "VansMainCameraVisibility.h"
#include "GeometryCore/VansRasterBounds.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "Animation/VansClothRenderBinding.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "TerrainCore/VansTerrain.h"
#include "WeatherCore/VansRainRenderSystem.h"
#include "VegetationCore/VansVegetationSystem.h"
#include "VegetationCore/VansVegetationCollection.h"
#include "Particles/VansParticleRenderSystem.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "VulkanCore/VansRenderPass.h"
#include "VulkanCore/VansVKCascadeShadowReuse.h"
#include "../RuntimeCore/VansFramePhase.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <utility>
#include <limits>

namespace
{

    bool CaptureParticleTriangleCount(const VansGraphics::VansParticleDrawItem& item,
        std::uint32_t& count, std::string& error)
    {
        count = 0u;
        if (!item.indexCount || !item.instanceCount) return true;
        if (!item.material || !item.material->SupportsTransparencyCapture() || item.indexCount % 3u)
        {
            error = "Particle surface has no valid triangle-list transparency capture export";
            return false;
        }
        const auto primitives = std::uint64_t(item.indexCount/3u)*item.instanceCount;
        if (primitives > UINT32_MAX)
        {
            error = "Particle capture primitive identities exceed the full 32-bit range";
            return false;
        }
        count = static_cast<std::uint32_t>(primitives);
        return true;
    }
    bool CaptureTriangleCount(VansGraphics::VansRenderNode& node, std::uint32_t& count, std::string& error)
    {
        count = 0u;
        auto* mesh = node.GetDrawMesh();
        if (!mesh || !mesh->GetIndexCount()) return true;
        auto* shader = node.m_Material ? node.m_Material->GetPassShader(VansGraphics::VansPass::TRANSPARENCY_CAPTURE) : nullptr;
        if (!shader)
        {
            error = "Transparent node '" + node.m_NodeName + "' has no capture export";
            return false;
        }
        const auto& program = shader->GetPipelineProgramDesc();
        if (program.graphicsState.primitiveTopology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
            shader->m_ShaderModuleDataMap.count(VK_SHADER_STAGE_GEOMETRY_BIT) ||
            shader->m_ShaderModuleDataMap.count(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT) || mesh->GetIndexCount() % 3u != 0u)
        {
            error = "Transparency primitive identities require an explicit triangle-list capture export";
            return false;
        }
        count = mesh->GetIndexCount() / 3u;
        return true;
    }


}

// ===========================================================================
// Draw commands — one per render pass type
// ===========================================================================

bool VansGraphics::VansScene::FinalizeDrawSubmission(
	VansDrawSortPolicy sortPolicy,
	VansDrawSubmissionList& submission,
	VansDrawSortCache* sortCache)
{
	auto* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
	return vkDevice != nullptr &&
		VansDrawSubmission::Finalize(vkDevice->GetDrawInstanceArena(), sortPolicy, submission, sortCache);
}

void VansGraphics::VansScene::PrepareWorldShadowInput(const VansRenderSceneFrameSnapshot& snapshot,
    const VansShadowCasterStore& casters)
{
    VANS_PROFILE_SCOPE("WorldShadow::PrepareFrame",Vans::ProfileCategory::RenderPrepare);
    m_DirectionalShadowCasterStability.ResetForScene(snapshot.sceneEpoch);
    m_WorldShadowContent.Prepare(snapshot,casters,m_DirectionalShadowCasterStability);
    m_PreparedWorldShadowInput=m_WorldShadowContent.Input();
    if (m_VegetationCollection) m_VegetationCollection->CollectWorldShadowInput(m_PreparedWorldShadowInput);
    if (m_TerrainRenderNode)
    {
        const auto* terrain=static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain();
        if (terrain)
        {
            const float half=terrain->GetTerrainSize()*.5f;
            if (terrain->GetHeightMap())
            {
                const auto image=terrain->GetHeightMap()->GetImage().GetImage();
                m_PreparedWorldShadowInput.Observe(&image,sizeof(image));
            }
            m_PreparedWorldShadowInput.Include({{-half,terrain->GetHeightOffset(),-half},{half,terrain->GetHeightOffset()+terrain->GetMaxHeight(),half}});
        }
    }
}

void VansGraphics::VansScene::DrawShadowNodes(const VansCascadeShadowDrawPlan& plan)
{
    auto& device=*static_cast<VansVKDevice*>(m_GraphicsDevice);
    DrawShadowNodes(device.GetCommandBuffer(),device.GetGlobalRenderStateData(),plan);
}

void VansGraphics::VansScene::DrawShadowNodes(VansVKCommandBuffer& cmd,GlobalStateData state,const VansCascadeShadowDrawPlan& plan)
{
    auto& submission=m_ShadowDrawSubmissionScratch;
    BuildCascadeShadowSubmission(state.cascadeIndex,plan,false,submission);
    {
        VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(cmd.GetVKCommandBuffer(),"CSM.PacketCasters",Vans::VansGpuQueueLane::Graphics);
        VansDrawSubmission::RecordPreparedStates(cmd,submission.batches);
    }
    DrawVegetationShadowNode(cmd,state);
}

void VansGraphics::VansScene::BuildCascadeShadowSubmission(int cascade,const VansCascadeShadowDrawPlan& plan,
    bool dynamicOnly,VansShadowDrawSubmissionList& submission)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
    auto& device=*static_cast<VansVKDevice*>(m_GraphicsDevice);
    const auto& selected=cascade>=0 && cascade<static_cast<int>(plan.cascades.size())
        ?plan.cascades[cascade]:device.GetShadowCasterStore().CascadeSources();
    m_CascadeShadowStates.Build(selected,dynamicOnly,cascade,submission,device.GetFrameResourceSlot());
    if(!submission.Upload(device.GetDrawInstanceArena()))throw std::runtime_error("Published cascade shadow instance upload failed");
}

bool VansGraphics::VansScene::PrepareCascadeShadowContent(int cascade,const std::vector<std::uint32_t>& selected,VansVKCascadeShadowKey& key)
{
    VANS_PROFILE_SCOPE("Shadow::BuildStaticCacheInput",Vans::ProfileCategory::CommandRecord);
    const auto& snapshot=static_cast<VansVKDevice*>(m_GraphicsDevice)->GetCurrentRenderSceneSnapshot();
    key.casters.clear();
    if(cascade<0 || cascade>=LIGHT_CASCADE_COUNT || snapshot.light.directionalLights.empty())return false;
    key.sceneEpoch=snapshot.sceneEpoch;
    key.viewProjection=snapshot.light.directionalLights[0].m_ShadowMatrix[cascade];
    for(int c=0;c<4;++c)for(int r=0;r<4;++r)if(!std::isfinite(key.viewProjection[c][r]))return false;
    for(const auto source:selected)
        if(m_CascadeShadowStates.IsStatic(source))key.casters.push_back(m_CascadeShadowStates.Content(source));
    return !key.casters.empty();
}

void VansGraphics::VansScene::DrawVegetationShadowNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData)
{
    if (IsRenderNodeEnabledForCurrentFrame(m_VegetationRenderNode))
        static_cast<VansVegetationRenderNode*>(m_VegetationRenderNode)->DrawShadow(cmd, globalStateData);
}

VansGraphics::VansPunctualShadowDrawPlan
VansGraphics::VansScene::BuildPunctualShadowDrawPlan(
    const std::vector<VansPunctualShadowRenderJob>& jobs) const
{
    VANS_PROFILE_SCOPE("Shadow::ResolveCandidates", Vans::ProfileCategory::RenderPrepare);
    VansPunctualShadowDrawPlan plan(jobs.size());
    if (jobs.empty())
        return plan;

    const auto& casters=static_cast<const VansVKDevice*>(m_GraphicsDevice)->GetShadowCasterStore();
    for (std::size_t jobIndex = 0; jobIndex < jobs.size(); ++jobIndex)
    {
        const VansPunctualShadowRenderJob& job = jobs[jobIndex];
        auto& selectedNodes = plan[jobIndex];
        selectedNodes.reserve(job.casterHandles.size());
        for (const VansRenderProxyHandle& handle : job.casterHandles)
        {
            const auto& sources=casters.PunctualSources(handle);
            selectedNodes.insert(selectedNodes.end(),sources.begin(),sources.end());
        }
        // 发布边界已证明输入按 stableOrder 严格递增；索引排序即原 source 顺序。
        std::sort(selectedNodes.begin(),selectedNodes.end());
    }
    return plan;
}

void VansGraphics::VansScene::DrawPunctualShadowJob(
    const VansPunctualShadowRenderJob& job,
    const std::vector<std::uint32_t>& selectedNodes)
{
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
	if (vkDevice == nullptr)
		return;
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();

    VkViewport viewPort = {};
	viewPort.x = static_cast<float>(job.atlasRect.x);
	viewPort.y = static_cast<float>(job.atlasRect.y);
	viewPort.width = static_cast<float>(job.atlasRect.width);
	viewPort.height = static_cast<float>(job.atlasRect.height);
    viewPort.minDepth = 0.0f;
    viewPort.maxDepth = 1.0f;

    VkRect2D scissor = {};
	scissor.offset = { static_cast<int32_t>(job.atlasRect.x), static_cast<int32_t>(job.atlasRect.y) };
	scissor.extent = { job.atlasRect.width, job.atlasRect.height };

    cmd.SetViewport(0, { viewPort });
    cmd.SetScissor(0, { scissor });

	const int shaderViewIndex = static_cast<int>(job.shadowViewIndex);

    auto& submission=m_ShadowDrawSubmissionScratch;
    m_PunctualShadowStates.Build(selectedNodes,false,shaderViewIndex,submission,vkDevice->GetFrameResourceSlot());
    if(!submission.Upload(vkDevice->GetDrawInstanceArena()))throw std::runtime_error("Published punctual shadow instance upload failed");
    {
        VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
        VansDrawSubmission::RecordPreparedStates(cmd,submission.batches);
    }

}

void VansGraphics::VansScene::PreparePublishedOpaqueFrame(const VansRenderSceneFrameSnapshot& snapshot,const GlobalStateData& state)
{
    VANS_PROFILE_SCOPE("GBuffer::PrepareSlotBindings",Vans::ProfileCategory::RenderPrepare);
    const bool reset = m_PreparedOpaqueSceneEpoch != snapshot.sceneEpoch ||
        m_PreparedOpaqueDrawSource.size() != snapshot.opaqueDraws.size() || !m_PreparedOpaqueContext.Matches(state);
    if (reset)
    {
        m_PreparedOpaqueDrawSource.clear();
        m_PreparedOpaqueClothIndices.clear();
        m_PreparedOpaqueShaderUsers.clear();
        m_PreparedOpaqueSceneEpoch = snapshot.sceneEpoch;m_PreparedOpaqueContext.Adopt(state);
    }
    m_PreparedOpaqueSlotBindings.resize(snapshot.opaqueDraws.size());
    snapshot.opaqueDraws.ForEachChangedPage(m_PreparedOpaqueDrawSource,
        [&](std::size_t begin,const VansRenderOpaqueDrawInput* draws,std::size_t count)
    {
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto index=begin+offset;const auto& draw=draws[offset];
            const auto* node=m_OpaqueRenderNodes[draw.stableOrder];auto& slot=m_PreparedOpaqueSlotBindings[index];
            auto* shader = draw.resourceBinding->passBinding->shader;
            if (reset || slot.shader != shader)
            {
                ++m_PreparedOpaqueShaderUsers[shader];
                // Previous slots contribute only their identity. The new draw supplies the live binding.
                if (!reset)
                {
                    const auto previous = m_PreparedOpaqueShaderUsers.find(slot.shader);
                    if (--previous->second == 0)
                        m_PreparedOpaqueShaderUsers.erase(previous);
                }
                slot.shader = shader;
            }
            slot.native=&shader->PublishNativeDrawBinding(*draw.resourceBinding,state);
            slot.sets=&node->BorrowPrimaryDescriptorSets();slot.geometry=draw.geometry;
            const auto found=std::lower_bound(m_PreparedOpaqueClothIndices.begin(),m_PreparedOpaqueClothIndices.end(),index);
            const bool retained=found!=m_PreparedOpaqueClothIndices.end() && *found==index;
            if((draw.instanceData.vertexFeatureMask&VANS_VERTEX_FEATURE_CLOTH)!=0)
            { if(!retained)m_PreparedOpaqueClothIndices.insert(found,index); }
            else if(retained)m_PreparedOpaqueClothIndices.erase(found);
        }
    });
    // native slot 的几何/set3 每帧轮转，和 Main 的静态 source 页是否改变无关。
    for(const auto index:m_PreparedOpaqueClothIndices)
    {
        const auto& draw=snapshot.opaqueDraws[index];const auto* node=m_OpaqueRenderNodes[draw.stableOrder];
        auto& slot=m_PreparedOpaqueSlotBindings[index];VansDrawPacket geometry;
        geometry.geometry=draw.geometry;geometry.descriptorSets=node->BorrowPrimaryDescriptorSets();
        if(!node->m_ClothRenderBinding || !node->m_ClothRenderBinding->ApplyGeometry(geometry))
            throw std::runtime_error("Published cloth GBuffer slot is unavailable");
        slot.geometry=geometry.geometry;slot.clothSets=std::move(geometry.descriptorSets);slot.sets=&slot.clothSets;
    }
    m_PreparedOpaqueDrawSource=snapshot.opaqueDraws;
}

bool VansGraphics::VansScene::BuildOpaqueDrawSubmission(
    GlobalStateData globalStateData,
    VansDrawSubmissionList& submission, bool gpuVisibility, VansPathGBuffer* primary)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);

    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (vkDevice == nullptr)
    {
        submission.Clear();
        return false;
    }

    const auto& snapshot=vkDevice->GetCurrentRenderSceneSnapshot();
    submission.packets.reserve(snapshot.opaqueDraws.size());
    const glm::mat4 viewMatrix = vkDevice->GetCurrentRenderViewSnapshot().view;
    {
        VANS_PROFILE_SCOPE("GBuffer::BuildPublishedPackets",Vans::ProfileCategory::CommandRecord);
        VansDrawPacketWriter packetWriter(submission);
        for (size_t inputIndex = 0; inputIndex < snapshot.opaqueDraws.size(); ++inputIndex)
        {
            const auto& input=snapshot.opaqueDraws[inputIndex];
            if (!gpuVisibility && !vkDevice->ShouldDrawMainCameraProxy(input.proxy))
            {
                continue;
            }
            const auto& transform=snapshot.transforms[input.transformIndex];
            const float depth=-(viewMatrix*glm::vec4(glm::vec3(transform.position),1.0f)).z;
            const auto& slot=m_PreparedOpaqueSlotBindings[inputIndex];
            packetWriter.Append([&](VansDrawPacket& packet)
            {
                VansDrawSubmission::BuildPublishedOpaquePacket(input,*slot.native,*slot.sets,slot.geometry,depth,packet);
                if (primary) primary->Prepare(vkDevice->GetLogicDevice(),globalStateData,input,slot.shader,packet);
                return true;
            });
        }
    }

    if(gpuVisibility)
    {
        // Keep exactly the original state/depth/source ordering, but freeze all
        // enabled instances before applying retired GPU visibility. No arena alias.
        VansDrawSubmission::SortPackets(VansDrawSortPolicy::StateThenFrontToBack,submission);
        VansDrawSubmission::BuildBatches(submission);
        return true;
    }
    const bool finalized = FinalizeDrawSubmission(VansDrawSortPolicy::StateThenFrontToBack, submission);
    return finalized;
}

void VansGraphics::VansScene::DrawTerrainNode(bool shadowPass)
{
    if(m_TerrainRenderNode== nullptr) return;
    auto* vkDevice=static_cast<VansVKDevice*>(m_GraphicsDevice);
    DrawTerrainNode(vkDevice->GetCommandBuffer(),vkDevice->GetGlobalRenderStateData(),shadowPass);
}

std::vector<VansGraphics::VansSubmitResourceAccess> VansGraphics::VansScene::TerrainInteractionReadResources() const
{
    if (!IsRenderNodeEnabledForCurrentFrame(m_TerrainRenderNode)) return {};
    const auto* terrain=static_cast<const VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain();
    return terrain?terrain->InteractionReadResources():std::vector<VansSubmitResourceAccess>{};
}

void VansGraphics::VansScene::DrawTerrainNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData, bool shadowPass)
{
    if (m_TerrainRenderNode == nullptr)
    {
        return;
    }
    if (shadowPass)
    {
        static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->DrawShadow(cmd, globalStateData);
    }
    else
    {
        static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->Draw(cmd, globalStateData);
    }

}

void VansGraphics::VansScene::DrawVegetationNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData)
{
    if (m_VegetationRenderNode == nullptr)
    {
        return;
    }
    m_VegetationRenderNode->Draw(cmd, globalStateData);
}

void VansGraphics::VansScene::PrewarmTransparentShading(VkDevice& device, GlobalStateData state, VansPipelineBuild& build)
{
    // Only the regular forward path uses the primary layouts without overflow filtering.
    for (auto* node : m_TransParentRenderNodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node)) continue;
        node->PrewarmDrawPipeline(device, state, &build, VansPass::FORWARD_TRANSPARENT);
        break;
    }
}

void VansGraphics::VansScene::DrawTransParentNodes()
{
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
    const glm::mat4 viewMatrix = vkDevice->GetCurrentRenderViewSnapshot().view;
    const bool glassOverflow = vkDevice->GetCurrentRenderSceneSnapshot().features.usesUnifiedTransparency;
    const auto* glassProgram = glassOverflow ? VansShaderManager::Get().FindGraphicsShader("TransmissionGlass") : nullptr;
    const auto* captureProgram = glassOverflow ? VansShaderManager::Get().FindGraphicsShader("TransmissionGlassCapture") : nullptr;
    const auto usesProgram = [](const VansGraphicsShader* shader, const VansGraphicsShader* reference)
    {
        return shader && reference && (shader == reference ||
            (shader->GetShaderBinaryHash() != 0u && shader->GetShaderBinaryHash() == reference->GetShaderBinaryHash()));
    };

    struct TransparentItem
    {
        VansRenderNode* node = nullptr;
        const VansParticleDrawItem* particle = nullptr;
        float depth = 0;
    };
    std::vector<TransparentItem> sorted;
    sorted.reserve(m_TransParentRenderNodes.size()+m_ParticleRenderSystem.DrawItems().size());
    for (auto* node : m_TransParentRenderNodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node)) continue;
        if (glassOverflow &&
            (!node->m_Material || !usesProgram(node->m_Material->GetPassShader(VansPass::TRANSPARENCY_CAPTURE), captureProgram) ||
             !usesProgram(node->m_Material->GetPassShader(VansPass::FORWARD_TRANSPARENT), glassProgram))) continue;
        const auto* transform = FindRenderNodeTransformForCurrentFrame(node);
        const glm::vec3 center = transform ? glm::vec3(transform->position) : glm::vec3(0);
        sorted.push_back({node,nullptr,-(viewMatrix*glm::vec4(center,1)).z});
    }
    if (!glassOverflow)
        for (const auto& particle : m_ParticleRenderSystem.DrawItems())
            sorted.push_back({nullptr,&particle,-(viewMatrix*glm::vec4(particle.center,1)).z});
    std::stable_sort(sorted.begin(),sorted.end(),[](const auto& a,const auto& b) { return a.depth > b.depth; });

    VansDrawSubmissionList submission;
    const auto flushPacketRun = [&]()
    {
        if (submission.packets.empty())
            return;
        if (FinalizeDrawSubmission(VansDrawSortPolicy::PreserveOrder, submission))
            VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
        submission.Clear();
    };

    std::uint64_t stableOrder = 0;
    for (const auto& item : sorted)
    {
        if (item.particle)
        {
            flushPacketRun();
            item.particle->material->Draw(cmd,globalStateData,m_ParticleRenderSystem.UploadBuffer(),*item.particle);
            continue;
        }
        auto* node = item.node;
        VansDrawPacket packet;
        if (node->BuildPrimaryDrawPacket(
            vkDevice->GetLogicDevice(), globalStateData, VansPass::FORWARD_TRANSPARENT,
            static_cast<int>(glassOverflow), 0, stableOrder++, 0.0f, packet))
        {
            submission.packets.push_back(std::move(packet));
        }
    }
    flushPacketRun();
}

std::string VansGraphics::VansScene::DescribeTransparencyCaptureInput(const VansTransparencyCaptureWorkload& workload)
{
    // 仅在准入异常时回溯当前生产者，不在热路径复制名称、遍历几何或写诊断文件。
    struct Input { VansRenderNode* node;std::uint32_t triangles;VansTransparencyCaptureWindow bounds;std::uint64_t cost; };
    std::vector<Input> inputs;
    std::uint64_t first=0u;
    for (const auto* nodes:{&m_TransParentRenderNodes,&m_HairRenderNodes})
    for (auto* node:*nodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node)) continue;
        std::uint32_t triangles=0u;std::string error;
        if (!CaptureTriangleCount(*node,triangles,error) || first+triangles>UINT32_MAX)
            return "; sourceDescriptionUnavailable="+error;
        if (!triangles) continue;
        const auto bounds=workload.PrimitiveCoverage(static_cast<std::uint32_t>(first),triangles);
        if (!bounds) return "; sourceDescriptionUnavailable=producer identities changed";
        const auto area=std::uint64_t(bounds->width)*bounds->height;
        inputs.push_back({node,triangles,*bounds,area>UINT64_MAX/triangles ? UINT64_MAX : area*triangles});
        first+=triangles;
    }
    std::sort(inputs.begin(),inputs.end(),[](const auto& a,const auto& b){return a.cost>b.cost;});
    std::ostringstream description;
    description<<"; visibleMeshInputs="<<inputs.size();
    for (std::size_t i=0u;i<std::min<std::size_t>(8u,inputs.size());++i)
    {
        const auto& input=inputs[i];
        const auto* shader=input.node->m_Material->GetPassShader(VansPass::TRANSPARENCY_CAPTURE);
        description<<"; source["<<i<<"]='"<<input.node->m_NodeName<<"' triangles="<<input.triangles
            <<" bounds="<<input.bounds.x<<","<<input.bounds.y<<","<<input.bounds.width<<","<<input.bounds.height
            <<" shader="<<shader->m_AssetName<<" features="<<input.node->BuildVertexFeatureMask();
    }
    return description.str();
}

bool VansGraphics::VansScene::BuildTransparencyCaptureSubmission(GlobalStateData globalState, const VansTransparencyCaptureWorkload& preflight,
    const VansHairLightingBinding& hair, VansTransparencyFrozenFrame& submission, std::string& error)
{
    error.clear();
    auto* device = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!device) { error = "Transparency capture requires the Vulkan scene backend"; return false; }
    VansTransparencyFrozenFrame candidate;
    // 计数与正式采集使用同一覆盖全集。剔除空投影仍保留其全局 token 区间。
    std::uint64_t nextToken = 0;
    std::uint64_t stableOrder = 0;
    for (const auto* nodes : {&m_TransParentRenderNodes, &m_HairRenderNodes})
    for (auto* node : *nodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node)) continue;
        std::uint32_t triangles = 0u;
        if (!CaptureTriangleCount(*node, triangles, error)) return false;
        if (!triangles) continue;
        if (nextToken + triangles > std::uint64_t(UINT32_MAX))
        {
            error = "Transparency primitive identities exceed the full 32-bit key range";
            return false;
        }
        const auto unsignedToken = static_cast<std::uint32_t>(nextToken);
        nextToken += triangles;
        const auto bounds = preflight.PrimitiveCoverage(unsignedToken, triangles);
        if (!bounds) { error = "Mesh capture identity has no current coverage proof"; return false; }
        if (!bounds->width) continue;
        std::int32_t tokenBits;
        std::memcpy(&tokenBits, &unsignedToken, sizeof(tokenBits));
        const char* capturePass = VansPass::TRANSPARENCY_CAPTURE;
        auto group = VansTransparencyFrozenFrame::Other;
        if (nodes == &m_HairRenderNodes)
        {
            group = VansTransparencyFrozenFrame::Hair;
            // 查询使用原 Hair BSDF；直接画面的相机域均值仍由原 Lighting pass 生产。
            const auto* localPass = hair.usesGI ? VansPass::HAIR_QUERY_CAPTURE : VansPass::HAIR_QUERY_CAPTURE_SKY;
            const auto* expectedShader = hair.usesGI ? "HairQueryCapture" : "HairQueryCaptureSky";
            const auto* shader = node->m_Material->GetPassShader(localPass);
            if (hair && shader && shader->m_AssetName == expectedShader)
            {
                capturePass = localPass;
                node->OverridePassDescriptorSet(1u, hair.layout, hair.set);
            }
            else if (preflight.RequiresRadianceQueries())
            { error = "Hair capture cannot provide local radiance for this frame"; return false; }
        }
        else if (const auto* shader = node->m_Material->GetPassShader(capturePass))
        {
            if (shader->m_AssetName == "TransmissionGlassCapture" || shader->m_AssetName == "AssetsvilleGlassTwoSidedCapture")
                group = VansTransparencyFrozenFrame::Glass;
        }
        VansDrawPacket packet;
        if (!node->BuildPrimaryDrawPacket(device->GetLogicDevice(), globalState,
            capturePass, tokenBits, group, stableOrder++, 0.0f, packet))
        {
            error = "Cannot build transparency capture draw for node '" + node->m_NodeName + "'";
            return false;
        }
        candidate.meshes.packets.push_back(std::move(packet));
    }
    for (const auto& item : m_ParticleRenderSystem.DrawItems())
    {
        std::uint32_t triangles = 0u;
        if (!CaptureParticleTriangleCount(item, triangles, error)) return false;
        if (!triangles) continue;
        if (nextToken + triangles > UINT32_MAX)
        {
            error = "Transparency primitive identities exceed the full 32-bit key range";
            return false;
        }
        const auto bounds=preflight.PrimitiveCoverage(static_cast<std::uint32_t>(nextToken),triangles);
        if (!bounds) { error="Particle capture identity has no current coverage proof";return false; }
        if (bounds->width) candidate.particles.push_back({item, static_cast<std::uint32_t>(nextToken)});
        nextToken += triangles;
    }
    candidate.particleBuffer = m_ParticleRenderSystem.UploadBuffer();
    if (!candidate.particles.empty() && candidate.particleBuffer == VK_NULL_HANDLE)
    { error = "Particle capture upload is unavailable"; return false; }
    if (!candidate.meshes.packets.empty() && !FinalizeDrawSubmission(VansDrawSortPolicy::State, candidate.meshes))
    {
        error = "Cannot publish transparency capture draw instances";
        return false;
    }
    if (preflight.PrimitiveCount() != nextToken)
    { error = "Transparency frozen submission does not match its coverage inputs"; return false; }
    submission = std::move(candidate);
    return true;
}

bool VansGraphics::VansScene::QueryTransparencyCaptureInput(std::uint32_t width, std::uint32_t height,
    VansTransparencyCaptureWorkload& workload, std::string& error)
{
    VANS_PROFILE_SCOPE("Transparency::SceneCoverage", Vans::ProfileCategory::RenderPrepare);
    error.clear();
    if(!m_ParticleRenderSystem.HistoryPreparationError().empty())
    { error=m_ParticleRenderSystem.HistoryPreparationError();return false; }
    std::uint32_t primitiveCount = 0u;
    bool hairPrimitives=false;
    std::vector<VansTransparencyCaptureFootprint> footprints;
    const VansTransparencyCaptureWindow full{0u, 0u, width, height};
    auto* device = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!device || !width || !height)
    { error = "Transparency coverage requires a valid current Vulkan view"; return false; }
    // 以当前实际顶点程序证明位置语义；材质实例的名称与双面光栅状态不改变这份证明。
    // 结果仅在本次不可变场景查询内复用，热更新后的下一次查询重新比较实际字节。
    std::vector<std::pair<const VansShader*,bool>> positionContracts;
    const auto hasBuiltinPosition = [&](const VansShader* shader)
    {
        for (const auto& entry : positionContracts)
            if (entry.first == shader)
                return entry.second;

        const bool matches = VansShaderManager::Get().MatchesRegisteredVertexProgram(*shader,
            { "SimpleColorCapture", "TransmissionGlassCapture", "HairCapture" });
        positionContracts.emplace_back(shader, matches);
        return matches;
    };
    for (const auto* nodes : {&m_TransParentRenderNodes, &m_HairRenderNodes})
    for (auto* node : *nodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node)) continue;
        std::uint32_t triangles = 0u;
        if (!CaptureTriangleCount(*node, triangles, error)) return false;
        if (triangles && nodes==&m_HairRenderNodes && m_VolumetricCloudSystem && GetEnvironmentSettings().volumetricClouds.enabled)
        {
            // 当前前缀适配器只证明内建相同几何/coverage/BSDF；自定义导出不得被静默替换。
            struct RequiredHairPass { const char* pass; const char* shader; };
            for (const auto& required : {
                RequiredHairPass{VansPass::TRANSPARENCY_CAPTURE,"HairCapture"},
                RequiredHairPass{VansPass::HAIR_VISIBILITY,"HairVisibility"},
                RequiredHairPass{VansPass::HAIR_LIGHTING,"HairLighting"},
                RequiredHairPass{VansPass::HAIR_LIGHTING_SKY,"HairLightingSky"},
                RequiredHairPass{VansPass::HAIR_LIGHTING_MEDIA,"HairLightingMedia"},
                RequiredHairPass{VansPass::HAIR_LIGHTING_MEDIA_SKY,"HairLightingMediaSky"}})
            {
                const auto* shader=node->m_Material->GetPassShader(required.pass);
                if (!shader || shader->m_AssetName!=required.shader)
                {
                    error="Hair/Cloud prefix requires the validated builtin pass '"+std::string(required.pass)+"' on node '"+node->m_NodeName+"'";
                    return false;
                }
            }
        }
        if (std::uint64_t(primitiveCount) + triangles > UINT32_MAX)
        {
            error = "Transparency primitive identities exceed the full 32-bit key range";
            return false;
        }
        primitiveCount += triangles;
        hairPrimitives|=triangles!=0u && nodes==&m_HairRenderNodes;
        if (!triangles) continue;
        const auto* transform = FindRenderNodeTransformForCurrentFrame(node);
        const auto* mesh = node->GetDrawMesh();
        const auto* shader = node->m_Material->GetPassShader(VansPass::TRANSPARENCY_CAPTURE);
        const auto position = std::find_if(mesh->m_VertexInputAttributeDescriptions.begin(),
            mesh->m_VertexInputAttributeDescriptions.end(), [](const auto& attribute) { return attribute.location == 0u; });
        std::optional<VansRasterPixelBounds> projected;
        std::optional<VansRasterBoundsProjector> projector;
        std::optional<VansRasterSkinningBounds> skinningBounds;
        const auto featureMask=node->BuildVertexFeatureMask();
        const bool builtinPositionContract = transform && mesh->HasLocalOBB() &&
            hasBuiltinPosition(shader) &&
            !shader->GetPipelineProgramDesc().graphicsState.depthClamp &&
            position != mesh->m_VertexInputAttributeDescriptions.end() &&
            (position->format == VK_FORMAT_R16G16B16_SFLOAT || position->format == VK_FORMAT_R32G32B32_SFLOAT);
        const bool halfPositions=position!=mesh->m_VertexInputAttributeDescriptions.end() && position->format==VK_FORMAT_R16G16B16_SFLOAT;
        if (builtinPositionContract && featureMask==VANS_VERTEX_FEATURE_SKELETAL_SKINNING &&
            node->m_VertexDeformationState.HasValidSkeletalSkinningResources())
        {
            const auto& deformation=node->m_VertexDeformationState;
            skinningBounds=deformation.gpuBinding->CaptureRasterSkinningBounds(device->GetFrameResourceSlot(),
                node->GetDrawSkinStream(mesh),mesh->GetMeshVertexCount());
        }
        // Unknown/custom deformation still retains full-view coverage. Skinning
        // consumes the exact uploaded slot and weight support, never bind-pose bounds.
        const bool provedPositionContract=builtinPositionContract && (featureMask==0u || skinningBounds.has_value());
        if (provedPositionContract)
        {
            const auto& local = mesh->GetLocalOBB();
            VansRenderOBB bounds;
            bounds.center = local.center; bounds.axisX = local.axes[0]; bounds.axisY = local.axes[1];
            bounds.axisZ = local.axes[2]; bounds.halfExtent = local.halfExtent; bounds.valid = local.valid;
            const auto& camera = device->GetCameraData();
            projector.emplace(transform->modelMatrix, camera.viewMatrix, camera.projectionMatrix,
                width, height, device->GetCurrentRenderViewSnapshot().nearClip,
                halfPositions && !skinningBounds,
                skinningBounds ? skinningBounds->HomogeneousScaleRange() : glm::dvec2(1.0));
            if (skinningBounds)
            {
                const auto extent=glm::abs(bounds.axisX)*bounds.halfExtent.x+glm::abs(bounds.axisY)*bounds.halfExtent.y+
                    glm::abs(bounds.axisZ)*bounds.halfExtent.z;
                const auto deformed=skinningBounds->Deform({bounds.center-extent,bounds.center+extent,triangles},halfPositions);
                if (deformed) projected=projector->Project(*deformed);
            }
            else projected = projector->Project(bounds);
        }
        // 内建 transmission 材质声明查询需求；最终准入仍由任意 Capture producer 的同帧能力标记决定。
        const bool queries = node->m_Material->m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION;
        const auto parent = projected.value_or(VansRasterPixelBounds{full.x, full.y, full.width, full.height});
        if (!parent.width)
        {
            footprints.push_back({0u,0u,0u,0u,triangles,queries});
            continue;
        }
        footprints.push_back({parent.x,parent.y,parent.width,parent.height,triangles,queries});
    }
    for (const auto& item : m_ParticleRenderSystem.DrawItems())
    {
        std::uint32_t triangles = 0u;
        if (!CaptureParticleTriangleCount(item, triangles, error)) return false;
        if (std::uint64_t(primitiveCount) + triangles > UINT32_MAX)
        { error = "Transparency primitive identities exceed the full 32-bit key range"; return false; }
        primitiveCount += triangles;
        if (!triangles) continue;
        const auto& camera = device->GetCameraData();
        const VansRasterBoundsProjector projector(glm::mat4(1.0f),camera.viewMatrix,
            camera.projectionMatrix,width,height,device->GetCurrentRenderViewSnapshot().nearClip,false);
        // Preserve the draw and its global primitive interval. Each billboard's
        // conservative bounds apply only to its own triangles, rather than
        // multiplying the whole emitter's union by every instance.
        const auto instanceTriangles=item.indexCount/3u;
        for (std::uint32_t instance=0; instance<item.instanceCount; ++instance)
        {
            const auto bounds=m_ParticleRenderSystem.QueryCaptureBounds(item,device->GetCurrentRenderViewSnapshot(),instance);
            const auto projected=projector.Project(bounds);
            if (projected) footprints.push_back({projected->x,projected->y,projected->width,projected->height,instanceTriangles});
            else footprints.push_back({full.x,full.y,full.width,full.height,instanceTriangles});
        }
    }
    if (!m_ParticleRenderSystem.DrawItems().empty() && !m_ParticleRenderSystem.UploadBuffer())
    { error = "Particle capture upload is unavailable"; return false; }
    const auto& frame=device->GetCurrentRenderSceneSnapshot();
    const auto rainKernelSources=frame.features.hasRainPrecipitation ?
        (frame.postProcess.depthOfField.m_EnableDOF ? VANS_TRANSPARENCY_RAIN_KERNEL_SOURCES : 1u) : 0u;
    if (rainKernelSources && (!m_RainRenderSystem ||
        std::uint64_t(primitiveCount)+VansRainRenderSystem::SourcePrimitiveCount>UINT32_MAX))
    { error="Rain source owner or global primitive identity range is unavailable";return false; }
    auto candidate = VansTransparencyCaptureWorkload::Build(width,height,std::move(footprints),error,
        m_VolumetricCloudSystem && GetEnvironmentSettings().volumetricClouds.enabled,
        m_VolumetricCloudSystem && GetEnvironmentSettings().volumetricClouds.enabled && hairPrimitives,rainKernelSources, &workload,m_ParticleRenderSystem.MotionResourceBytesPerSlot());
    if (!candidate) return false;

    if (candidate->RequiresRadianceQueries())
    {
        for (auto* node : m_HairRenderNodes)
        {
            if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node)) continue;
            std::uint32_t triangles = 0u;
            if (!CaptureTriangleCount(*node, triangles, error)) return false;
            if (!triangles) continue;
            for (const auto& required : {
                std::pair<const char*,const char*>{VansPass::HAIR_QUERY_CAPTURE,"HairQueryCapture"},
                std::pair<const char*,const char*>{VansPass::HAIR_QUERY_CAPTURE_SKY,"HairQueryCaptureSky"}})
            {
                const auto* shader = node->m_Material->GetPassShader(required.first);
                if (!shader || shader->m_AssetName != required.second)
                { error = "Hair local-radiance query requires validated builtin capture passes"; return false; }
            }
        }
    }
    workload = std::move(*candidate);
    return true;
}

void VansGraphics::VansScene::DrawHairNodes(VkDevice& device, VansVKCommandBuffer& command,
    GlobalStateData state, const char* passName, const VansHairLightingBinding& lighting)
{
    VansDrawSubmissionList submission;
    std::uint64_t stableOrder = 0;
    for (auto* node : m_HairRenderNodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node) || !ShouldDrawMainCameraNode(node))
            continue;
        if (lighting)
            node->OverridePassDescriptorSet(1, lighting.layout, lighting.set);
        VansDrawPacket packet;
        if (node->BuildPrimaryDrawPacket(device, state, passName, 0, 0, stableOrder++, 0.0f, packet))
            submission.packets.push_back(std::move(packet));
    }
    if (FinalizeDrawSubmission(VansDrawSortPolicy::State, submission))
        VansDrawSubmission::Record(command, submission, 0, submission.batches.size());
}

void VansGraphics::VansScene::DrawForwardOpaquePreAtmosphereNodes()
{
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
    VansDrawSubmissionList submission;
    const glm::mat4 viewMatrix = vkDevice->GetCurrentRenderViewSnapshot().view;
    std::uint64_t stableOrder = 0;
    for (auto& node : m_ForwardOpaquePreAtmosphereRenderNodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node))
        {
            continue;
        }
        if (!ShouldDrawMainCameraNode(node))
        {
            continue;
        }
        const VansRenderTransformFrameData* transform =
            FindRenderNodeTransformForCurrentFrame(node);
        const float depth = transform != nullptr
            ? -(viewMatrix * glm::vec4(glm::vec3(transform->position), 1.0f)).z
            : 0.0f;
        VansDrawPacket packet;
        if (node->BuildPrimaryDrawPacket(
            vkDevice->GetLogicDevice(), globalStateData, VansPass::FORWARD_OPAQUE_PRE_ATMOSPHERE,
            0, 0, stableOrder++, depth, packet))
        {
            submission.packets.push_back(std::move(packet));
        }
    }
    if (FinalizeDrawSubmission(VansDrawSortPolicy::StateThenFrontToBack, submission))
        VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
}

void VansGraphics::VansScene::DrawPostProcessNodes()
{
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
    for (auto& node  : m_PostProcessRenderNodes)
    {
        if (!IsRenderNodeEnabledForCurrentFrame(node)) continue;
        //apply mesh
        node->Draw(cmd, globalStateData);
    }
}



void VansGraphics::VansScene::DrawDecalNodes(VansVKCommandBuffer& cmd, GlobalStateData globalStateData)
{
    VansDrawSubmissionList submission;
    if (BuildDecalDrawSubmission(globalStateData, submission))
        VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
}

bool VansGraphics::VansScene::BuildDecalDrawSubmission(
    GlobalStateData globalStateData,
    VansDrawSubmissionList& submission)
{
    submission.Clear();
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (vkDevice == nullptr)
        return false;

    const auto& materials = vkDevice->GetCurrentRenderSceneSnapshot().materials;
    for (size_t nodeIndex = 0; nodeIndex < m_DecalRenderNodes.size(); ++nodeIndex)
    {
        auto& node = m_DecalRenderNodes[nodeIndex];
        if (m_TerrainRvtOwnsProjectedSplines && (node->m_UsesRoadDecalPass || node->m_UsesSplineDecalPass))
            continue;
        if (!IsRenderNodeEnabledForCurrentFrame(node)) continue;
        if (!ShouldDrawMainCameraNode(node)) continue;
        const auto group = static_cast<std::uint64_t>(VansDecalSortPriority(*node,materials)+32768);
        VansDrawPacket packet;
        if (node->BuildPrimaryDrawPacket(
            vkDevice->GetLogicDevice(), globalStateData,
            node->m_UsesRoadDecalPass ? VansPass::ROAD_DECAL_MODIFIER :
                node->m_UsesSplineDecalPass ? VansPass::SPLINE_DECAL_MODIFIER : VansPass::DECAL_MODIFIER,
            0, group, nodeIndex, 0.0f, packet))
        {
            submission.packets.push_back(std::move(packet));
        }
    }

    // 不同层级不能合成同一个实例批次，否则混合顺序失去逐层保证。
    std::sort(submission.packets.begin(), submission.packets.end(),
        [](const VansDrawPacket& lhs, const VansDrawPacket& rhs) {
            return lhs.orderGroup != rhs.orderGroup ? lhs.orderGroup < rhs.orderGroup : lhs.stableOrder < rhs.stableOrder;
        });
    return FinalizeDrawSubmission(VansDrawSortPolicy::PreserveOrder, submission);
}

void VansGraphics::VansScene::PrewarmDeferredShading(VkDevice& device, GlobalStateData state, VansPipelineBuild (&build)[2])
{
    if (!m_DeferredNode) return;
    m_DeferredNode->PrewarmDrawPipeline(device, state, &build[0], VansPass::DEFERRED);
    m_DeferredNode->PrewarmDrawPipeline(device, state, &build[1], VansPass::THIN);
    // 较短的程序在渲染线程取得本地强引用，与后台主光照编译重叠。
#ifndef FOREST_SHIPPING
    if (m_RuntimeResourceDevice && m_RuntimeResourceDevice->SupportsRayTracing())
        m_DeferredNode->PrewarmDrawPipeline(device, state, nullptr, VansPass::PROBE_VIEW);
#endif
}

void VansGraphics::VansScene::DeferredShading(VansVKCommandBuffer& cmd, GlobalStateData state)
{
    if (m_DeferredNode)
        m_DeferredNode->Draw(cmd, state);
}

std::vector<VansGraphics::VansRenderNode*> VansGraphics::VansScene::CollectReflectionBakeMeshes(
    const VansVKDevice& device) const
{
    std::vector<VansRenderNode*> result;
    result.reserve(m_OpaqueRenderNodes.size());
    for (auto* node : m_OpaqueRenderNodes)
    {
        if (!node || !node->IsEnabled() || !node->m_Mesh || !node->m_Material || node->m_ClothRenderBinding ||
            node->m_AnimationEnabled || node->m_HasSkeletonBone || node->m_Mesh->m_HasAnimation ||
            node->m_Mesh->m_HasNodeTransformAnimation)
            continue;
        const auto proxy = FindMainRenderProxyHandle(node);
        const auto* caster = device.FindCurrentShadowCaster(proxy);
        if (caster && caster->dynamic) continue;
        if (device.FindCurrentRenderTransform(proxy)) result.push_back(node);
    }
    return result;
}

VansGraphics::VansTerrain* VansGraphics::VansScene::GetReflectionBakeTerrain() const
{
    return IsRenderNodeEnabledForCurrentFrame(m_TerrainRenderNode)
        ? static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain()
        : nullptr;
}

VansGraphics::VansVegetationCollection* VansGraphics::VansScene::GetReflectionBakeVegetation() const
{
    return IsRenderNodeEnabledForCurrentFrame(m_VegetationRenderNode)
        ? m_VegetationCollection.get() : nullptr;
}

void VansGraphics::VansScene::DrawWorldShadow(VansVKCommandBuffer& cmd,GlobalStateData state,
    const glm::mat4& tileViewProjection)
{
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    auto* passes=VansRenderPassManager::GetInstance();
    const auto slot=device->GetFrameResourceSlot();
    std::vector<VkDescriptorSetLayout> layouts{GetGlobalDescriptorSetLayout(),passes->GetWorldShadowCastLayout(),GetObjectDescriptorSetLayout()};
    std::vector<VkDescriptorSet> sets{GetGlobalDescriptorSet(),passes->GetWorldShadowCastSet(slot),GetObjectDescriptorSet()};
    const VansRenderClipFrustum frustum(tileViewProjection);
    const auto& snapshot=device->GetCurrentRenderSceneSnapshot();
    auto& selected=m_WorldShadowSelectedSources;selected.clear();
    for(const auto index:m_WorldShadowContent.Sources())
        if(frustum.Intersects(snapshot.shadowCasters[snapshot.shadowDraws[index].casterIndex].bounds))selected.push_back(index);
    auto& submission=m_ShadowDrawSubmissionScratch;
    m_WorldShadowStates[slot].Build(selected,false,0,submission);
    if(!submission.Upload(device->GetDrawInstanceArena()))throw std::runtime_error("World shadow submission failed");
    VansDrawSubmission::RecordPreparedStates(cmd,submission.batches);
    if (m_VegetationCollection)
        m_VegetationCollection->ForEach([&](VansVegetationSystem& system)
        {
            if (system.HasTrees() && frustum.IntersectsAABB(system.WorldShadowBounds().min,system.WorldShadowBounds().max))
                system.DrawWorldShadow(cmd,state,GetTreeWorldShadowShader(),layouts,sets,slot);
        });
    if (m_TerrainRenderNode)
    {
        auto* terrain=static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain();
        if (terrain) terrain->DrawWorldShadow(cmd,state,GetTerrainWorldShadowShader(),passes->GetWorldShadowBuildData().viewProjection,tileViewProjection,layouts,sets);
    }
}
