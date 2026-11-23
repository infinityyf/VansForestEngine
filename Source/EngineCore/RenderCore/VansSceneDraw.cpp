#include "VansScene.h"
#include "Decal/VansTerrainRvtDecals.h"
#include "VansShaderManager.h"

#include "VansMainCameraVisibility.h"
#include "GeometryCore/VansRasterBounds.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "TerrainCore/VansTerrain.h"
#include "WaterCore/VansWaterSystem.h"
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
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <utility>
#include <limits>

namespace
{

    enum class RawCaptureClass : std::uint8_t { Other, Glass, Hair, Particle, Mixed };

    RawCaptureClass ClassifyRawCaptureProgram(const VansGraphics::VansGraphicsShader* shader)
    {
        if (!shader) return RawCaptureClass::Other;
        const auto& name = shader->m_AssetName;
        if (name == "TransmissionGlassCapture" || name == "AssetsvilleGlassTwoSidedCapture")
            return RawCaptureClass::Glass;
        if (name == "HairCapture" || name == "HairQueryCapture" || name == "HairQueryCaptureSky")
            return RawCaptureClass::Hair;
        return RawCaptureClass::Other;
    }

    std::uint8_t RawCaptureProfileClassIndex(std::uint8_t kind)
    {
        return kind <= static_cast<std::uint8_t>(RawCaptureClass::Mixed) ?
            kind : static_cast<std::uint8_t>(RawCaptureClass::Other);
    }

    struct RawCaptureRunTiming
    {
        VkCommandBuffer command = VK_NULL_HANDLE;
        const std::vector<std::uint8_t>* batchClasses = nullptr;
        std::uint32_t plannedRuns = 0, observedRuns = 0;
        std::uint8_t lastClass = 255u;
        std::optional<Vans::VansGpuScopeQuery> scope;

        void BeforeDraw(std::uint8_t kind)
        {
            kind = RawCaptureProfileClassIndex(kind);
            if (kind == lastClass) return;
            lastClass = kind;
            ++observedRuns;
            if (observedRuns > 4u) return; // The fourth bounded tail remains open.
            scope.reset();
            static constexpr const char* names[4][5] = {
                {"RawCapture.Run0.Other", "RawCapture.Run0.Glass", "RawCapture.Run0.Hair", "RawCapture.Run0.Particle", "RawCapture.Run0.Mixed"},
                {"RawCapture.Run1.Other", "RawCapture.Run1.Glass", "RawCapture.Run1.Hair", "RawCapture.Run1.Particle", "RawCapture.Run1.Mixed"},
                {"RawCapture.Run2.Other", "RawCapture.Run2.Glass", "RawCapture.Run2.Hair", "RawCapture.Run2.Particle", "RawCapture.Run2.Mixed"},
                {"RawCapture.Run3.Other", "RawCapture.Run3.Glass", "RawCapture.Run3.Hair", "RawCapture.Run3.Particle", "RawCapture.Run3.Mixed"}
            };
            const char* name = observedRuns == 4u && plannedRuns > 4u ?
                "RawCapture.Run3.TailMixed" : names[observedRuns - 1u][kind];
            scope.emplace(static_cast<void*>(command), name);
        }

        static void BeforeBatch(void* context, std::size_t index)
        {
            auto& timing = *static_cast<RawCaptureRunTiming*>(context);
            timing.BeforeDraw(timing.batchClasses->at(index));
        }
    };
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

void VansGraphics::VansScene::PrepareShadowSortCaches(std::uint64_t sceneEpoch)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
    if (m_ShadowSortCacheEpoch == sceneEpoch) return;
    for (auto& slot : m_CascadeShadowSortCaches)
        for (auto& view : slot)
            for (auto& cache : view) cache.Reset();
    for (auto& slot : m_PunctualShadowSortCaches)
        for (auto& cache : slot) cache.Reset();
    m_DirectionalShadowCasterStability.ResetForScene(sceneEpoch);
    m_ShadowSortCacheEpoch = sceneEpoch;
}

void VansGraphics::VansScene::BuildCascadeShadowDrawPlan(VansCascadeShadowDrawPlan& plan)
{
    VANS_PROFILE_SCOPE("Shadow::SelectCascadeCandidates", Vans::ProfileCategory::RenderPrepare);
    plan.Clear();
    const auto* vkDevice = dynamic_cast<const VansVKDevice*>(m_GraphicsDevice);
    if (vkDevice == nullptr)
        return;

    m_DirectionalShadowCasterStability.ResetForScene(vkDevice->GetCurrentRenderSceneSnapshot().sceneEpoch);
    const auto epoch=vkDevice->GetCurrentRenderSceneSnapshot().sceneEpoch;
    plan.worldInput.sceneEpoch=epoch;
    plan.worldInput.Observe(&epoch,sizeof(epoch));
    const auto appendNode = [&](VansRenderNode* node, std::uint64_t order)
    {
        const VansShadowDrawCandidate candidate{ node, order };
        plan.withoutCascade.push_back(candidate);
        const VansRenderProxyHandle proxy = FindMainRenderProxyHandle(node);
        const auto* caster = vkDevice->FindCurrentShadowCaster(proxy);
        const auto* transform=vkDevice->FindCurrentRenderTransform(proxy);
        auto* mesh=node?node->GetDrawMesh():nullptr;
        auto* material=node?node->m_Material:nullptr;
        auto* shader=material?material->GetPassShader(VansPass::SHADOW):nullptr;
        if (caster && !caster->dynamic && caster->hasBounds && transform && mesh && material &&
            shader && shader->m_AssetName=="Shadow" &&
            !mesh->m_HasAnimation && !mesh->m_HasNodeTransformAnimation && !node->m_ClothRenderBinding &&
            !node->BuildVertexFeatureMask())
        {
            if (const auto pose=m_DirectionalShadowCasterStability.ObserveSettled(proxy,transform->modelMatrix))
            {
                plan.worldStatic.push_back(candidate);plan.worldInput.Include(caster->bounds.aabb);
                const auto identity=MakeRenderProxyStableId(proxy),geometry=mesh->GetGeometryContentRevision();
                plan.worldInput.Observe(&identity,sizeof(identity));plan.worldInput.Observe(&geometry,sizeof(geometry));
                plan.worldInput.Observe(&*pose,sizeof(*pose));
            }
        }
        const auto cascadeMask = caster ? vkDevice->GetCurrentCascadeCasterMask(*caster)
                                       : VansRenderShadowCasterInput::AllDirectionalCascades;
        for (std::size_t cascade = 0; cascade < plan.cascades.size(); ++cascade)
            if (cascadeMask & (1u << cascade))
                plan.cascades[cascade].push_back(candidate);
    };
    std::uint64_t stableOrder = 0;
    for (VansRenderNode* node : m_OpaqueRenderNodes)
        appendNode(node, stableOrder++);
    for (VansRenderNode* node : m_HairRenderNodes)
        appendNode(node, stableOrder++);
    if (m_VegetationCollection) m_VegetationCollection->CollectWorldShadowInput(plan.worldInput);
    if (m_TerrainRenderNode)
    {
        const auto* terrain=static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain();
        if (terrain)
        {
            const float half=terrain->GetTerrainSize()*.5f;
            if (terrain->GetHeightMap())
            {
                const auto image=terrain->GetHeightMap()->GetImage().GetImage();
                plan.worldInput.Observe(&image,sizeof(image));
            }
            plan.worldInput.Include({{-half,terrain->GetHeightOffset(),-half},{half,terrain->GetHeightOffset()+terrain->GetMaxHeight(),half}});
        }
    }
}

void VansGraphics::VansScene::DrawShadowNodes(const VansCascadeShadowDrawPlan& plan)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);

    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    DrawShadowNodes(vkDevice->GetCommandBuffer(), vkDevice->GetGlobalRenderStateData(), plan);
}

void VansGraphics::VansScene::DrawShadowNodes(
    VansVKCommandBuffer& cmd, GlobalStateData globalStateData,
    const VansCascadeShadowDrawPlan& plan)
{
    VansDrawSubmissionList& submission = m_ShadowDrawSubmissionScratch;
    if (BuildShadowDrawSubmission(globalStateData, submission, plan))
    {
        VANS_PROFILE_SCOPE("Shadow::RecordBatches", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(cmd.GetVKCommandBuffer(), "CSM.PacketCasters", Vans::VansGpuQueueLane::Graphics);
        VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
    }
    DrawVegetationShadowNode(cmd, globalStateData);
}

bool VansGraphics::VansScene::BuildShadowDrawSubmission(
    GlobalStateData globalStateData, VansDrawSubmissionList& submission, const VansCascadeShadowDrawPlan& plan)
{
    auto& prepared=m_CascadeShadowPreparationScratch;
    const bool built=PrepareShadowDrawSubmission(globalStateData,plan,prepared) &&
        MaterializeShadowDrawSubmission(globalStateData,prepared,VansShadowPacketMaterialization::All,submission);
    prepared.ReleaseReferences();
    if (!built) submission.Clear();
    return built;
}

bool VansGraphics::VansScene::PrepareShadowDrawSubmission(
    GlobalStateData globalStateData,const VansCascadeShadowDrawPlan& plan,VansPreparedShadowDraw& prepared)
{
    VANS_PROFILE_SCOPE("Shadow::BuildSubmission",Vans::ProfileCategory::CommandRecord);
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
    prepared.ReleaseReferences();
    auto* vkDevice=dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!vkDevice) { prepared.ownedPackets.clear();return false; }
    prepared.sceneEpoch=vkDevice->GetCurrentRenderSceneSnapshot().sceneEpoch;
    prepared.recordingSerial=vkDevice->GetFrameRecordingSerial();
    m_CascadePacketFrameReuse.Begin({prepared.sceneEpoch,prepared.recordingSerial,globalStateData.currentRenderPass,
        globalStateData.currentSubpass,globalStateData.rasterizationSamples,globalStateData.sampleShadingEnable,
        globalStateData.minSampleShading,globalStateData.pSampleMask},m_OpaqueRenderNodes.size()+m_HairRenderNodes.size());
    const auto& candidates=globalStateData.cascadeIndex>=0 && globalStateData.cascadeIndex<static_cast<int>(plan.cascades.size())
        ? plan.cascades[globalStateData.cascadeIndex] : plan.withoutCascade;
    prepared.sources.reserve(candidates.size());
    {
        VansDrawPacketWriter ownedWriter(prepared.ownedPackets);
        for (const auto& candidate:candidates)
        {
            auto* node=candidate.node;const auto order=candidate.stableOrder;
            if (const auto* ready=order<m_OpaqueRenderNodes.size() ? m_CascadePacketFrameReuse.FindReusable(order,node) : nullptr)
            { prepared.sources.push_back({ready,0,false});continue; }
            if (!IsRenderNodeEnabledForCurrentFrame(node)) continue;
            auto* common=static_cast<VansCommonRenderNode*>(node);
            if (!common->m_SupportShadow) continue;
            if (!node->m_Material)
            {
                VANS_LOG_ERROR("[VansScene] Skipping cascade shadow for node '" << node->m_NodeName
                    << "': material is not resolved.");
                continue;
            }
            auto* shader=node->m_Material->GetPassShader(VansPass::SHADOW);
            if (!shader) continue;
            const auto build=[&](VansDrawPacket& output)
            {
                return node->BuildPassDrawPacket(vkDevice->GetLogicDevice(),globalStateData,VansPass::SHADOW,shader,
                    common->m_ShadowDescSets,common->m_ShadowDescSetLayouts,globalStateData.cascadeIndex,0,order,0.0f,output);
            };
            if (node->m_Material->m_MaterialType==VAN_HAIR || node->BuildVertexFeatureMask()!=0)
            {
                const auto index=ownedWriter.Count();ownedWriter.Append(build);
                if (ownedWriter.Count()!=index) prepared.sources.push_back({nullptr,index,false});
                continue;
            }
            auto& scratch=m_ShadowPacketPreparationScratch;scratch.Reset();
            const auto ready=m_CascadePacketFrameReuse.Prepare(order,node,build,scratch);
            if (!ready.packet) continue;
            if (ready.packet==&scratch)
            {
                const auto index=ownedWriter.Count();ownedWriter.AppendReused(scratch,globalStateData.cascadeIndex);
                prepared.sources.push_back({nullptr,index,false});
            }
            else prepared.sources.push_back({ready.packet,0,false});
        }
    }
    prepared.ready=true;
    return true;
}

bool VansGraphics::VansScene::MaterializeShadowDrawSubmission(
    GlobalStateData globalStateData,VansPreparedShadowDraw& prepared,VansShadowPacketMaterialization mode,
    VansDrawSubmissionList& submission)
{
    VANS_PROFILE_SCOPE("Shadow::MaterializeSubmission",Vans::ProfileCategory::CommandRecord);
    auto* device=dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!device || prepared.sceneEpoch!=device->GetCurrentRenderSceneSnapshot().sceneEpoch ||
        prepared.recordingSerial!=device->GetFrameRecordingSerial() ||
        !VansDrawSubmission::MaterializeShadowPackets(prepared,mode,globalStateData.cascadeIndex,submission))
    { submission.Clear();return false; }
    VANS_PROFILE_SCOPE("Shadow::FinalizeSubmission",Vans::ProfileCategory::CommandRecord);
    PrepareShadowSortCaches(prepared.sceneEpoch);
    const auto slot=device->GetFrameResourceSlot();
    auto* sortCache=slot<m_CascadeShadowSortCaches.size() && globalStateData.cascadeIndex>=0 &&
        globalStateData.cascadeIndex<static_cast<int>(m_CascadeShadowSortCaches[slot].size())
        ? &m_CascadeShadowSortCaches[slot][globalStateData.cascadeIndex][mode==VansShadowPacketMaterialization::DynamicOnly ? 1 : 0] : nullptr;
    const bool finalized=FinalizeDrawSubmission(VansDrawSortPolicy::State,submission,sortCache);
    // Observe 同一冻结 model 幂等；只在本 view 完成物化/上传后确认，失败不改变历史。
    if (finalized)
        for (const auto& observation:prepared.stabilityObservations)
            m_DirectionalShadowCasterStability.Observe(observation.proxy,observation.model);
    return finalized;
}

bool VansGraphics::VansScene::BuildCascadeShadowReuseInput(int cascade,VansVKCascadeShadowInput& input)
{
    VANS_PROFILE_SCOPE("Shadow::BuildStaticCacheInput",Vans::ProfileCategory::CommandRecord);
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    const auto& snapshot=device->GetCurrentRenderSceneSnapshot();
    input.key.casters.clear();input.prepared.stabilityObservations.clear();input.staticBatches.clear();input.dynamicBatches.clear();
    for (auto& source:input.prepared.sources) source.isStatic=false;
    if (!input.prepared.ready || input.prepared.sceneEpoch!=snapshot.sceneEpoch ||
        input.prepared.recordingSerial!=device->GetFrameRecordingSerial() ||
        cascade<0 || cascade>=LIGHT_CASCADE_COUNT || snapshot.light.directionalLights.empty()) return false;
    input.key.sceneEpoch=snapshot.sceneEpoch;
    input.key.viewProjection=snapshot.light.directionalLights[0].m_ShadowMatrix[cascade];
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        if (!std::isfinite(input.key.viewProjection[c][r])) return false;
    input.sourceKeys.Begin(snapshot.sceneEpoch,device->GetFrameRecordingSerial(),m_OpaqueRenderNodes.size());
    input.prepared.stabilityObservations.reserve(input.prepared.sources.size());
    for (auto& source:input.prepared.sources)
    {
        const auto* packet=input.prepared.Resolve(source);
        if (!packet) return false;
        if (packet->stableOrder>=m_OpaqueRenderNodes.size() || packet->instanceData.vertexFeatureMask) continue;
        auto* node=m_OpaqueRenderNodes[packet->stableOrder];
        const VansVKCascadeShadowCasterKey* current=nullptr;
        if (!input.sourceKeys.Observe(packet->stableOrder,node,*packet,[&](VansVKCascadeShadowCasterKey& key)
        {
            auto* material=node ? node->m_Material : nullptr;
            auto* shader=material ? material->GetPassShader(VansPass::SHADOW) : nullptr;
            auto* mesh=node ? node->GetDrawMesh() : nullptr;
            if (!material || material->m_MaterialType!=VAN_PBR || !shader || shader->m_AssetName!="Shadow" ||
                !mesh || !node->m_SourceMesh || node->m_SubmeshIndex==UINT32_MAX ||
                mesh->m_HasAnimation || mesh->m_HasNodeTransformAnimation || node->m_SourceMesh->m_HasAnimation ||
                node->m_ClothRenderBinding) return false;
            const auto proxy=FindMainRenderProxyHandle(node);
            const auto* transform=device->FindCurrentRenderTransform(proxy);
            if (!transform || !shader->GetShaderBinaryHash()) return false;
            bool finite=true;
            for (int c=0;c<4;++c) for (int r=0;r<4;++r) finite=finite && std::isfinite(transform->modelMatrix[c][r]);
            if (!finite) return false;
            key={proxy,mesh->GetGeometryContentRevision(),shader->GetShaderBinaryHash(),
                packet->pipelineHash,packet->geometry,transform->modelMatrix};
            if (!m_DirectionalShadowCasterStability.Preview(proxy,transform->modelMatrix))
            { input.prepared.stabilityObservations.push_back({proxy,transform->modelMatrix});return false; }
            return true;
        },&current)) continue;
        source.isStatic=true;
        input.prepared.stabilityObservations.push_back({current->proxy,current->model});
    }
    input.sourceKeys.AppendCurrentView(input.key.casters);
    return !input.key.casters.empty();
}

void VansGraphics::VansScene::DrawVegetationShadowNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData)
{
    if (IsRenderNodeEnabledForCurrentFrame(m_VegetationRenderNode))
        static_cast<VansVegetationRenderNode*>(m_VegetationRenderNode)->DrawShadow(cmd, globalStateData);
}

VansGraphics::VansScene::PunctualShadowNodeLookup
VansGraphics::VansScene::BuildPunctualShadowNodeLookup() const
{
    VANS_PROFILE_SCOPE("Shadow::BuildNodeLookup", Vans::ProfileCategory::RenderPrepare);
    PunctualShadowNodeLookup lookup;
    lookup.Reserve(m_OpaqueRenderNodes.size() + m_HairRenderNodes.size());
    std::uint64_t stableOrder = 0;
    const auto appendNode = [&](VansRenderNode* node)
    {
        const std::uint64_t order = stableOrder++;
        const VansRenderProxyHandle handle = FindMainRenderProxyHandle(node);
        if (handle.IsValid())
            lookup.Emplace(handle, VansShadowDrawCandidate{ node, order });
    };
    for (VansRenderNode* node : m_OpaqueRenderNodes)
        appendNode(node);
    for (VansRenderNode* node : m_HairRenderNodes)
        appendNode(node);
    return lookup;
}

VansGraphics::VansPunctualShadowDrawPlan
VansGraphics::VansScene::BuildPunctualShadowDrawPlan(
    const std::vector<VansPunctualShadowRenderJob>& jobs) const
{
    VANS_PROFILE_SCOPE("Shadow::ResolveCandidates", Vans::ProfileCategory::RenderPrepare);
    VansPunctualShadowDrawPlan plan(jobs.size());
    if (jobs.empty())
        return plan;

    const PunctualShadowNodeLookup nodeLookup = BuildPunctualShadowNodeLookup();
    for (std::size_t jobIndex = 0; jobIndex < jobs.size(); ++jobIndex)
    {
        const VansPunctualShadowRenderJob& job = jobs[jobIndex];
        if (job.shadowViewIndex == VANS_INVALID_SHADOW_INDEX ||
            job.shadowViewIndex >= VANS_MAX_PUNCTUAL_SHADOW_VIEWS)
            continue;

        auto& selectedNodes = plan[jobIndex];
        selectedNodes.reserve(job.casterHandles.size());
        for (const VansRenderProxyHandle& handle : job.casterHandles)
        {
            nodeLookup.ForEach(handle, [&](const VansShadowDrawCandidate& candidate) {
                selectedNodes.push_back(candidate);
            });
        }
        std::sort(selectedNodes.begin(), selectedNodes.end(),
            [](const VansShadowDrawCandidate& a,
                const VansShadowDrawCandidate& b)
            {
                return a.stableOrder < b.stableOrder;
            });
    }
    return plan;
}

void VansGraphics::VansScene::DrawPunctualShadowJob(
    const VansPunctualShadowRenderJob& job,
    const std::vector<VansShadowDrawCandidate>& selectedNodes)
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

	if (job.shadowViewIndex == VANS_INVALID_SHADOW_INDEX ||
		job.shadowViewIndex >= VANS_MAX_PUNCTUAL_SHADOW_VIEWS)
		return;
	const int shaderViewIndex = static_cast<int>(job.shadowViewIndex);

    m_PunctualPacketFrameReuse.Begin({ vkDevice->GetCurrentRenderSceneSnapshot().sceneEpoch,
        vkDevice->GetFrameRecordingSerial(), globalStateData.currentRenderPass,
        globalStateData.currentSubpass, globalStateData.rasterizationSamples,
        globalStateData.sampleShadingEnable, globalStateData.minSampleShading, globalStateData.pSampleMask },
        m_OpaqueRenderNodes.size() + m_HairRenderNodes.size());


    VansDrawSubmissionList& submission = m_ShadowDrawSubmissionScratch;
    {
        VansDrawPacketWriter packetWriter(submission);
        submission.packets.reserve(selectedNodes.size());
        const auto appendCaster = [&](VansRenderNode* node, std::uint64_t order)
        {
            // Other views in this atlas use the same frozen inputs and draw state.
            if (const auto* reusable = m_PunctualPacketFrameReuse.FindReusable(order, node))
            {
                packetWriter.AppendReused(*reusable,shaderViewIndex);
                return;
            }
            if (!IsRenderNodeEnabledForCurrentFrame(node) || node->m_Material == nullptr)
                return;
            auto* commonNode = static_cast<VansCommonRenderNode*>(node);
            if (!commonNode->m_SupportShadow)
                return;
            VansGraphicsShader* shader = node->m_Material->GetPassShader(VansPass::PUNCTUAL_SHADOW);
            if (shader == nullptr)
                return;
            packetWriter.Append([&](VansDrawPacket& packet)
            {
                const auto build = [&](VansDrawPacket& output)
                {
                    return node->BuildPassDrawPacket(
                        vkDevice->GetLogicDevice(), globalStateData, VansPass::PUNCTUAL_SHADOW, shader,
                        commonNode->m_ShadowDescSets, commonNode->m_ShadowDescSetLayouts,
                        shaderViewIndex, 0, order, 0.0f, output);
                };
                // Hair and all deformed/custom vertex paths keep their existing construction.
                if (node->m_Material->m_MaterialType == VAN_HAIR || node->BuildVertexFeatureMask() != 0)
                    return build(packet);
                return m_PunctualPacketFrameReuse.Build(order, node, shaderViewIndex, build, packet);
            });
        };

        {
            VANS_PROFILE_SCOPE("Shadow::BuildPackets", Vans::ProfileCategory::CommandRecord);
            for (const VansShadowDrawCandidate& selected : selectedNodes)
                appendCaster(selected.node, selected.stableOrder);
        }
    }

    bool finalized = false;
    {
        VANS_PROFILE_SCOPE("Shadow::FinalizeSubmission", Vans::ProfileCategory::CommandRecord);
        PrepareShadowSortCaches(vkDevice->GetCurrentRenderSceneSnapshot().sceneEpoch);
        const auto slot = vkDevice->GetFrameResourceSlot();
        auto* sortCache = slot < m_PunctualShadowSortCaches.size()
            ? &m_PunctualShadowSortCaches[slot][job.shadowViewIndex] : nullptr;
        finalized = FinalizeDrawSubmission(VansDrawSortPolicy::State, submission, sortCache);
    }
    if (finalized)
    {
        VANS_PROFILE_SCOPE("Shadow::RecordBatches", Vans::ProfileCategory::CommandRecord);
        VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
    }

}

void VansGraphics::VansScene::DrawOpaqueNodes()
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);

    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    DrawOpaqueNodes(vkDevice->GetCommandBuffer(), vkDevice->GetGlobalRenderStateData());
}

void VansGraphics::VansScene::DrawOpaqueNodes(VansVKCommandBuffer& cmd, GlobalStateData globalStateData)
{
    VansDrawSubmissionList& submission = m_OpaqueDrawSubmissionScratch;
    if (BuildOpaqueDrawSubmission(globalStateData, submission))
        VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
}

bool VansGraphics::VansScene::BuildOpaqueDrawSubmission(
    GlobalStateData globalStateData,
    VansDrawSubmissionList& submission, bool gpuVisibility)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);

    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (vkDevice == nullptr)
    {
        submission.Clear();
        return false;
    }

    submission.packets.reserve(m_OpaqueRenderNodes.size());

    const glm::mat4 viewMatrix = vkDevice->GetCurrentRenderViewSnapshot().view;
    {
        VansDrawPacketWriter packetWriter(submission);
        for (size_t nodeIndex = 0; nodeIndex < m_OpaqueRenderNodes.size(); ++nodeIndex)
        {
            auto& node = m_OpaqueRenderNodes[nodeIndex];
            if (!IsRenderNodeEnabledForCurrentFrame(node))
            {
                continue;
            }
            if (!gpuVisibility && !ShouldDrawMainCameraNode(node))
            {
                continue;
            }
            const VansRenderTransformFrameData* transform =
                FindRenderNodeTransformForCurrentFrame(node);
            const float depth = transform != nullptr
                ? -(viewMatrix * glm::vec4(glm::vec3(transform->position), 1.0f)).z
                : 0.0f;
            packetWriter.Append([&](VansDrawPacket& packet)
            {
                if(!node->BuildPrimaryDrawPacket(
                    vkDevice->GetLogicDevice(), globalStateData, VansPass::GBUFFER,
                    static_cast<int>(node->m_GroundWeatherEffects), 0, nodeIndex, depth, packet))return false;
                packet.mainCameraProxy=FindMainRenderProxyHandle(node);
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

void VansGraphics::VansScene::ObserveOpaqueDrawVisibility()
{
    // Preserve existing public debug counters, without using CPU visibility to
    // admit GPU-driven packets. The existing async owner still serves other paths.
    for(auto* node:m_OpaqueRenderNodes)
        if(IsRenderNodeEnabledForCurrentFrame(node))(void)ShouldDrawMainCameraNode(node);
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

void VansGraphics::VansScene::DrawVegetationNode()
{
    if (m_VegetationRenderNode == nullptr)
    {
        return;
    }
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    DrawVegetationNode(vkDevice->GetCommandBuffer(), vkDevice->GetGlobalRenderStateData());
}

void VansGraphics::VansScene::DrawVegetationNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData)
{
    if (m_VegetationRenderNode == nullptr)
    {
        return;
    }
    m_VegetationRenderNode->Draw(cmd, globalStateData);
}

void VansGraphics::VansScene::DrawWaterNode()
{
    if (m_WaterRenderNode == nullptr)
    {
        return;
    }
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
    m_WaterRenderNode->Draw(cmd, globalStateData);
}

// ============================================================
// DrawWaterGBufferNode — 设计文档 Pass 7
// 在 m_VansWaterGBufferPass 内调用，委托给 VansWaterSystem::RenderWaterGBuffer。
// Phase 1 为 Stub；Phase 2 实现 CDLOD 网格 + water_prepass Shader。
// ============================================================
void VansGraphics::VansScene::DrawWaterGBufferNode()
{
    if (!HasWaterNodes())
    {
        return;
    }
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
    m_WaterSystem->RenderWaterGBuffer(cmd, globalStateData);
}

// ============================================================
// DrawWaterCompositeNode — 设计文档 Pass 9
// 在原始不透明光照 pass 内调用，输出不包含任何介质合成。
// 读 WaterGBuf → 全屏 Fresnel 合成 → 写 SceneColor。
// ============================================================
void VansGraphics::VansScene::DrawWaterCompositeNode()
{
    if (!HasWaterNodes())
        return;
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
    m_WaterSystem->RenderWaterComposite(cmd, globalStateData);
}

// ===========================================================================
// RecordVegetationCompute — dispatches bone simulation + skinning compute
// passes for the vegetation system. Called once per frame BEFORE the deferred
// render pass so that skinned vertex data is ready for the GBuffer draw.
// ===========================================================================
void VansGraphics::VansScene::RecordVegetationCompute(VansVKCommandBuffer& cmd)
{
    if (!m_VegetationCollection) return;
    const auto* device = dynamic_cast<const VansVKDevice*>(m_GraphicsDevice);
    if (!device) return;
    const auto& timing = device->GetCurrentRenderTimingSnapshot();
	const uint32_t frameSlot = device->GetFrameResourceSlot();
    const bool sameQueue = !device->IsAsyncComputeEnabled();
    const auto lane=sameQueue ? Vans::VansGpuQueueLane::Graphics : Vans::VansGpuQueueLane::Compute;
	struct Work { VansVegetationSystem* system; bool grassCullReady=false; bool treeCullReady=false; };
    std::vector<Work> work;
    work.reserve(m_VegetationCollection->BatchCount());
    m_VegetationCollection->ForEachViewRelevant([&](VansVegetationSystem& value)
    {
		work.push_back({&value,false,false});
    });
    bool stateTransferred=false;
    for (auto& item:work)
        if (item.system->HasGrassStateTransfer()) {
            item.system->RecordGrassStateTransfer(cmd);
            stateTransferred=true;
        }
    if (stateTransferred) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{barrier});
    }
    // 按阶段记录固定数量的 GPU 时间戳，避免每区块采样耗尽 query pool。
    {
        VANS_PROFILE_SCOPE("Vegetation::GrassCull", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(cmd.GetVKCommandBuffer(), "Vegetation Grass Cull", lane);
		bool hasGrassCull = false;
        for (auto& item:work)
		{
			item.grassCullReady = item.system->PrepareGrassCull(cmd);
			hasGrassCull |= item.grassCullReady;
		}
		if (hasGrassCull)
		{
			VkMemoryBarrier barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { barrier });
			for (auto& item : work)
				if (item.grassCullReady)
					item.system->DispatchGrassCull(cmd, item.system->GetCullDistance(), frameSlot);
			barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
			cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
					(sameQueue ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u), { barrier });
			for (auto& item : work)
				if (item.grassCullReady)
					item.system->CopyGrassCullCounts(cmd);
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
			cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, { barrier });
		}
    }
    {
        VANS_PROFILE_SCOPE("Vegetation::TreeCull", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(cmd.GetVKCommandBuffer(), "Vegetation Tree Cull", lane);
		bool hasTreeCull = false;
		for (auto& item : work)
		{
			item.treeCullReady = item.system->PrepareTreeCull(cmd, frameSlot);
			hasTreeCull |= item.treeCullReady;
		}
		if (hasTreeCull)
		{
            const auto& lights = device->GetCurrentRenderSceneSnapshot().light.directionalLights;
            const auto* shadowLight = lights.empty() ? nullptr : &lights.front();
			VkMemoryBarrier barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { barrier });
			for (auto& item : work)
				if (item.treeCullReady)
					item.system->DispatchTreeCull(cmd, shadowLight, frameSlot,static_cast<float>(timing.renderDeltaSeconds));
			barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
				(sameQueue ? VK_ACCESS_SHADER_READ_BIT : 0u);
			cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
					(sameQueue ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u), { barrier });
			for (auto& item : work)
				if (item.treeCullReady)
					item.system->CopyTreeCullCounts(cmd, frameSlot);
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
			cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, { barrier });
		}
    }
    {
        VANS_PROFILE_SCOPE("Vegetation::GrassSimulation", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(cmd.GetVKCommandBuffer(), "Vegetation Grass Simulation", lane);
        for (const auto& item:work) {
        auto* system=item.system;
        system->Update(cmd, static_cast<float>(timing.renderDeltaSeconds),
            static_cast<float>(device->GetCurrentRenderSceneSnapshot().wind.timeSeconds),
            device->GetCurrentRenderSceneSnapshot().wind,
            // 投影草必须更新主相机视野外的骨骼，阴影不能读取过期或未初始化的形变。
            item.grassCullReady && !system->CastsShadows(), sameQueue, frameSlot);
        }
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

bool VansGraphics::VansScene::IsRawCaptureDrawProfilingEnabled()
{
    static const bool enabled = []
    {
        const char* value = std::getenv("FORESTENGINE_PROFILE_RAW_CAPTURE_RUNS");
        return value && value[0] == '1' && value[1] == '\0';
    }();
    return enabled && Vans::VansGpuProfiler::Get().IsFrameCaptureActive();
}

bool VansGraphics::VansScene::BuildTransparencyCaptureSubmission(GlobalStateData globalState, const VansTransparencyCaptureWorkload& preflight,
    VansTransparencyCaptureSubmission& submission, std::string& error)
{
    error.clear();
    auto* device = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!device) { error = "Transparency capture requires the Vulkan scene backend"; return false; }
    VansTransparencyCaptureSubmission candidate;
    // 覆盖、主视图可见性和粒子输入已从当前渲染帧准备完成，录制只读取这份证明。
    candidate.workload = preflight;
    candidate.rawProfileClassesAvailable = IsRawCaptureDrawProfilingEnabled();
    std::vector<std::uint8_t> packetProfileClasses;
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
        std::int32_t tokenBits;
        std::memcpy(&tokenBits, &unsignedToken, sizeof(tokenBits));
        const char* capturePass = VansPass::TRANSPARENCY_CAPTURE;
        if (nodes == &m_HairRenderNodes)
        {
            // 查询使用原 Hair BSDF；直接画面的相机域均值仍由原 Lighting pass 生产。
            const auto* localPass = device->GetRayTracingContext().GetGIRegionCount() > 0u
                ? VansPass::HAIR_QUERY_CAPTURE : VansPass::HAIR_QUERY_CAPTURE_SKY;
            const auto* expectedShader = device->GetRayTracingContext().GetGIRegionCount() > 0u
                ? "HairQueryCapture" : "HairQueryCaptureSky";
            const auto* shader = node->m_Material->GetPassShader(localPass);
            const auto layout = device->GetHairPassLayout();
            const auto set = device->GetHairPassDescriptorSet();
            if (shader && shader->m_AssetName == expectedShader && layout != VK_NULL_HANDLE && set != VK_NULL_HANDLE)
            {
                capturePass = localPass;
                node->OverridePassDescriptorSet(1u, layout, set);
            }
            else candidate.localRadianceComplete = false;
        }
        VansDrawPacket packet;
        if (!node->BuildPrimaryDrawPacket(device->GetLogicDevice(), globalState,
            capturePass, tokenBits, 0, stableOrder++, 0.0f, packet))
        {
            error = "Cannot build transparency capture draw for node '" + node->m_NodeName + "'";
            return false;
        }
        if (candidate.rawProfileClassesAvailable)
            packetProfileClasses.push_back(static_cast<std::uint8_t>(
                ClassifyRawCaptureProgram(node->m_Material->GetPassShader(capturePass))));
        candidate.meshes.packets.push_back(std::move(packet));
        nextToken += triangles;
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
        const auto bounds=candidate.workload.PrimitiveCoverage(static_cast<std::uint32_t>(nextToken),triangles);
        if (!bounds) { error="Particle capture identity has no current coverage proof";return false; }
        candidate.particles.push_back({item, static_cast<std::uint32_t>(nextToken),*bounds});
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
    if (candidate.workload.PrimitiveCount() != nextToken)
    { error = "Transparency frozen submission does not match its coverage inputs"; return false; }
    // Finalize 后的 packet/instance 顺序一致；批次只保存全部实例覆盖的保守并集。
    // 每个连续索引段保留原始 token 偏移，窗口外批次可以整批省略。
    std::size_t packetIndex=0u;
    for (const auto& batch:candidate.meshes.batches)
    {
        if (!batch.instanceCount || batch.instanceCount>candidate.meshes.packets.size()-packetIndex)
        { error="Transparency batch instance range is invalid";return false; }
        VansTransparencyCaptureWindow combined{};
        std::uint8_t profileClass = 255u;
        for (std::uint32_t instance=0u;instance<batch.instanceCount;++instance)
        {
            const auto& packet=candidate.meshes.packets[packetIndex++];
            if (candidate.rawProfileClassesAvailable)
            {
                const auto kind = packetProfileClasses.at(packet.stableOrder);
                if (profileClass == 255u) profileClass = kind;
                else if (profileClass != kind) profileClass = static_cast<std::uint8_t>(RawCaptureClass::Mixed);
            }
            const auto bounds=candidate.workload.PrimitiveCoverage(
                static_cast<std::uint32_t>(packet.instanceData.passUser0),packet.geometry.indexCount/3u);
            if (!bounds) { error="Mesh capture identity has no current coverage proof";return false; }
            if (!bounds->width) continue;
            if (!combined.width) combined=*bounds;
            else
            {
                const auto x0=std::min(combined.x,bounds->x),y0=std::min(combined.y,bounds->y);
                const auto x1=std::max(combined.x+combined.width,bounds->x+bounds->width);
                const auto y1=std::max(combined.y+combined.height,bounds->y+bounds->height);
                combined={x0,y0,x1-x0,y1-y0};
            }
        }
        candidate.meshBatchCoverage.push_back(combined);
        if (candidate.rawProfileClassesAvailable)
            candidate.meshBatchProfileClasses.push_back(profileClass);
    }
    if (packetIndex!=candidate.meshes.packets.size())
    { error="Transparency batch coverage omitted submitted instances";return false; }
    submission = std::move(candidate);
    return true;
}

bool VansGraphics::VansScene::RecordTransparencyCaptureSubmission(VansVKCommandBuffer& command, GlobalStateData& globalState,
    const VansTransparencyCaptureSubmission& submission, const VansTransparencyCaptureWindow& region,
    bool requiresLocalRadiance, std::string& error, bool profileRawDraws)
{
    if (requiresLocalRadiance && !submission.localRadianceComplete)
    { error="A frozen surface producer cannot provide the local radiance required by this frame's queries";return false; }
    if (submission.meshBatchCoverage.size()!=submission.meshes.batches.size())
    { error="Transparency batch coverage is incomplete";return false; }
    const auto overlaps=[&](const VansTransparencyCaptureWindow& bounds)
    { return bounds.width && bounds.height && bounds.x<region.x+region.width && region.x<bounds.x+bounds.width &&
        bounds.y<region.y+region.height && region.y<bounds.y+bounds.height; };
    RawCaptureRunTiming timing;
    VansDrawBatchObserver observer;
    profileRawDraws = profileRawDraws && submission.HasRawProfileClasses();
    if (profileRawDraws)
    {
        timing.command = command.GetVKCommandBuffer();
        timing.batchClasses = &submission.meshBatchProfileClasses;
        std::uint8_t last = 255u;
        const auto planDraw = [&](std::uint8_t kind)
        {
            kind = RawCaptureProfileClassIndex(kind);
            if (last != kind) { ++timing.plannedRuns; last = kind; }
        };
        for (std::size_t index=0u;index<submission.meshes.batches.size();++index)
            if (overlaps(submission.meshBatchCoverage[index]) &&
                VansDrawSubmission::IsBatchRecordable(submission.meshes, submission.meshes.batches[index]))
                planDraw(submission.meshBatchProfileClasses[index]);
        for (const auto& draw : submission.particles)
            if (overlaps(draw.coverage))
                planDraw(static_cast<std::uint8_t>(RawCaptureClass::Particle));
        observer = {&timing, &RawCaptureRunTiming::BeforeBatch};
    }
    for (std::size_t begin=0u;begin<submission.meshes.batches.size();)
    {
        while (begin<submission.meshes.batches.size() && !overlaps(submission.meshBatchCoverage[begin])) ++begin;
        auto end=begin;
        while (end<submission.meshes.batches.size() && overlaps(submission.meshBatchCoverage[end])) ++end;
        if (begin<end) VansDrawSubmission::Record(command,submission.meshes,begin,end,
            profileRawDraws ? &observer : nullptr);
        begin=end;
    }
    for (const auto& draw : submission.particles)
        if (overlaps(draw.coverage))
        {
            if (profileRawDraws) timing.BeforeDraw(static_cast<std::uint8_t>(RawCaptureClass::Particle));
            if (!draw.item.material->DrawCapture(command, globalState, submission.particleBuffer, draw.item, draw.firstToken))
            { error = "Cannot record a frozen particle transparency capture draw"; return false; }
        }
    timing.scope.reset();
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
        if (triangles && nodes==&m_HairRenderNodes && GetEnvironmentSettings().volumetricClouds.enabled)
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
        GetEnvironmentSettings().volumetricClouds.enabled,
        GetEnvironmentSettings().volumetricClouds.enabled && hairPrimitives,rainKernelSources, &workload,m_ParticleRenderSystem.MotionResourceBytesPerSlot());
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

void VansGraphics::VansScene::DrawHairNodes(const char* passName)
{
	VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
	VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
	GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();
	VkDescriptorSetLayout passLayout = vkDevice ? vkDevice->GetHairPassLayout() : VK_NULL_HANDLE;
	VkDescriptorSet passSet = vkDevice ? vkDevice->GetHairPassDescriptorSet() : VK_NULL_HANDLE;
	VansDrawSubmissionList submission;
	std::uint64_t stableOrder = 0;
	for (auto& node : m_HairRenderNodes)
	{
		if (!IsRenderNodeEnabledForCurrentFrame(node))
			continue;
		if (!ShouldDrawMainCameraNode(node))
			continue;
		if (passLayout != VK_NULL_HANDLE && passSet != VK_NULL_HANDLE)
		{
			node->OverridePassDescriptorSet(1, passLayout, passSet);
		}
		VansDrawPacket packet;
		if (node->BuildPrimaryDrawPacket(
			vkDevice->GetLogicDevice(), globalStateData, passName,
			0, 0, stableOrder++, 0.0f, packet))
		{
			submission.packets.push_back(std::move(packet));
		}
	}
	if (FinalizeDrawSubmission(VansDrawSortPolicy::State, submission))
		VansDrawSubmission::Record(cmd, submission, 0, submission.batches.size());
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

void VansGraphics::VansScene::DeferredShading()
{
    if (m_DeferredNode == nullptr)
    {
        return;
    }
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    VansVKCommandBuffer& cmd = vkDevice->GetCommandBuffer();
    GlobalStateData globalStateData = vkDevice->GetGlobalRenderStateData();

    m_DeferredNode->Draw(cmd, globalStateData);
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
    const glm::mat4& tileViewProjection,const VansCascadeShadowDrawPlan& plan)
{
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    auto* passes=VansRenderPassManager::GetInstance();
    const auto slot=device->GetFrameResourceSlot();
    std::vector<VkDescriptorSetLayout> layouts{GetGlobalDescriptorSetLayout(),passes->GetWorldShadowCastLayout(),GetObjectDescriptorSetLayout()};
    std::vector<VkDescriptorSet> sets{GetGlobalDescriptorSet(),passes->GetWorldShadowCastSet(slot),GetObjectDescriptorSet()};
    auto* shader=VansShaderManager::Get().FindGraphicsShader("WorldShadow");
    if (!shader) throw std::runtime_error("World shadow shader unavailable");
    VansDrawSubmissionList submission;
    VansDrawPacketWriter writer(submission);
    const VansRenderClipFrustum frustum(tileViewProjection);
    for (const auto& candidate:plan.worldStatic)
    {
        const auto* caster=device->FindCurrentShadowCaster(FindMainRenderProxyHandle(candidate.node));
        if (caster && caster->hasBounds && !frustum.Intersects(caster->bounds)) continue;
        writer.Append([&](VansDrawPacket& packet){return candidate.node->BuildPassDrawPacket(device->GetLogicDevice(),state,
            VansPass::SHADOW,shader,sets,layouts,0,0,candidate.stableOrder,0,packet);});
    }
    if (!FinalizeDrawSubmission(VansDrawSortPolicy::State,submission))
        throw std::runtime_error("World shadow submission failed");
    VansDrawSubmission::Record(cmd,submission,0,submission.batches.size());
    if (m_VegetationCollection)
        m_VegetationCollection->ForEach([&](VansVegetationSystem& system)
        {
            if (system.HasTrees() && frustum.IntersectsAABB(system.WorldShadowBounds().min,system.WorldShadowBounds().max))
                system.DrawWorldShadow(cmd,state,layouts,sets,slot);
        });
    if (m_TerrainRenderNode)
    {
        auto* terrain=static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain();
        if (terrain) terrain->DrawWorldShadow(cmd,state,passes->GetWorldShadowBuildData().viewProjection,tileViewProjection,layouts,sets);
    }
}
