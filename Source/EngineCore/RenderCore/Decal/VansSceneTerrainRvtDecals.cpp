#include "../VansScene.h"
#include "VansTerrainRvtDecals.h"
#include "../TerrainCore/VansTerrain.h"
#include "../TerrainCore/VansTerrainRvtFeedback.h"
#include "../PcgCore/VansPcgSplineFieldResources.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace VansGraphics
{
    std::vector<VansProjectedSplineDecalSource> VansScene::CollectProjectedSplineDecals(const VansVKDevice& device,
        const VansProjectedSplineDecalPrograms& programs) const
    {
        const auto* field = m_SplineFieldResources ? m_SplineFieldResources->Snapshot() : nullptr;
        if (!field) return {};
        std::unordered_map<const VansRenderNode*, std::shared_ptr<const Vans::VansPcgSplineSurface>> splines;
        splines.reserve(m_SplineSurfaces.size());
        for (const auto& [id, runtime] : m_SplineSurfaces)
        {
            const auto found = field->surfaces.find(id);
            if (found == field->surfaces.end() || found->second->mode == Vans::VansPcgSplineSurfaceMode::RoadMesh ||
                found->second->fingerprint != runtime.fingerprint || !runtime.node || !runtime.node->m_Material)
                continue;
            const bool road = found->second->mode == Vans::VansPcgSplineSurfaceMode::RoadDecal;
            const auto* shader = runtime.node->m_Material->GetPassShader(
                road ? VansPass::ROAD_DECAL_MODIFIER : VansPass::SPLINE_DECAL_MODIFIER);
            if (shader && shader == (road ? programs.road : programs.spline))
                splines.emplace(runtime.node, found->second);
        }
        const auto& materials = device.GetCurrentRenderSceneSnapshot().materials;
        std::vector<VansProjectedSplineDecalSource> sources;
        sources.reserve(splines.size());
        for (const auto* node : m_DecalRenderNodes)
        {
            if (!node || !node->m_Material || !IsRenderNodeEnabledForCurrentFrame(node))
                continue;
            const auto spline = splines.find(node);
            if (spline != splines.end())
                sources.push_back({spline->second, node->m_Material->GetGlobalMaterialIndex(),
                    VansDecalSortPriority(*node, materials), node->m_DecalMinimumNormalDot});
        }
        return sources;
    }

    bool VansScene::RecordTerrainRvtDecals(VansVKCommandBuffer& command,uint32_t slot,
        float terrainSize,uint32_t baseAxis,VkDescriptorSetLayout terrainLayout,VkDescriptorSet terrainSet)
    {
        if (!m_StartupResources.features.pcg || !m_StartupResources.features.decals) return true;
        const bool requestedOwnership = baseAxis != 0;
        const bool hasProjectedSplines = std::any_of(m_DecalRenderNodes.begin(),m_DecalRenderNodes.end(),
            [&](const auto* node) {
                return node && (node->m_UsesRoadDecalPass || node->m_UsesSplineDecalPass) &&
                    IsRenderNodeEnabledForCurrentFrame(node);
            });
        m_TerrainRvtOwnsProjectedSplines = false;
        const auto decalSet = GetDecalPassDescriptorSet(slot);
        if (decalSet == VK_NULL_HANDLE)
            return !requestedOwnership || !hasProjectedSplines;
        auto* device = static_cast<VansVKDevice*>(m_GraphicsDevice);
        if (!m_TerrainRvtDecals)
        {
            if (!requestedOwnership)
                return true;
            m_TerrainRvtDecals = std::make_unique<VansTerrainRvtDecals>(*device);
        }
        const auto& scene = device->GetCurrentRenderSceneSnapshot();
        auto view = device->GetCurrentRenderViewSnapshot();
        const auto* field = m_SplineFieldResources ? m_SplineFieldResources->Snapshot() : nullptr;
        std::vector<VansProjectedSplineDecalSource> sources;
        auto* passes = VansRenderPassManager::GetInstance();
        const auto runtime = passes->GetRenderPassRuntimeInfo(passes->GetVansDecalPass(),static_cast<int>(slot),0);
        view.viewportWidth = static_cast<uint32_t>(runtime.viewport.width);
        view.viewportHeight = static_cast<uint32_t>(std::abs(runtime.viewport.height));
        bool available = !requestedOwnership || !hasProjectedSplines;
        if (baseAxis && hasProjectedSplines && field && scene.features.hasDecal && runtime.renderPass != VK_NULL_HANDLE &&
            runtime.framebuffer != VK_NULL_HANDLE && terrainSet != VK_NULL_HANDLE)
        {
            // Capability readiness is independent of page residency. A cold
            // cache still owns every projected spline once its pipelines work.
            available = m_TerrainRvtDecals->PrepareResolve(command, device->GetGlobalRenderStateData(), runtime,
                GetGlobalDescriptorSetLayout(), GetDecalPassLayout());
            if (!available)
                baseAxis = 0;
        }
        else
            baseAxis = 0;
        if (baseAxis)
        {
            VANS_PROFILE_SCOPE("Terrain RVT::PCG Contributors",Vans::ProfileCategory::CommandRecord);
            sources = CollectProjectedSplineDecals(*device, m_TerrainRvtDecals->ProjectedPrograms());
        }
        if (requestedOwnership && hasProjectedSplines && sources.empty())
        {
            available = false;
            baseAxis = 0;
        }
        const bool changedHeight = scene.splineFieldUpdate || std::any_of(
            scene.terrainUploads.begin(),scene.terrainUploads.end(),[](const auto& update) {
                return update.texture == VansRenderTerrainTexture::Height;
            });
        const auto demand = m_TerrainRvtFeedback ? m_TerrainRvtFeedback->PcgDemand(
            m_TerrainRvtDecals->GetFeedbackBaseAxis(), m_TerrainRvtDecals->GetFeedbackCoverageGeneration())
            : VansTerrainRvtDemand{};
        const auto result = m_TerrainRvtDecals->Record(command,slot,terrainSize,baseAxis,GetGlobalDescriptorSetLayout(),
            GetGlobalDescriptorSet(),terrainLayout,terrainSet,decalSet,
            std::move(sources),scene.materials,view,view.projection*view.view,changedHeight,demand.Pages());
        available = available && result == VansTerrainRvtDecals::RecordResult::Ready;
        m_TerrainRvtOwnsProjectedSplines = requestedOwnership && available;
        return !requestedOwnership || available;
    }

    bool VansScene::PrepareTerrainRvtFeedback(VansVKCommandBuffer& command, uint32_t slot)
    {
        auto& device = *static_cast<VansVKDevice*>(m_GraphicsDevice);
        if (!m_TerrainRvtFeedback)
            m_TerrainRvtFeedback = std::make_unique<VansTerrainRvtFeedback>(
                device.GetLogicDevice(), device.GetConfiguredFramesInFlight());
        auto* passes = VansRenderPassManager::GetInstance();
        const auto target = device.GetCurrentGBufferTargetSlot();
        const VkDeviceSize coverageBytes = m_TerrainRvtDecals
            ? m_TerrainRvtDecals->GetFeedbackCoverage().size() * sizeof(uint32_t) : sizeof(uint32_t);
        if (!m_TerrainRvtFeedback->Prepare(command, slot, device.GetFrameRecordingSerial(), passes->GetGbuffer1(target),
            passes->GetGbuffer2(target), coverageBytes))
        {
            m_TerrainRvtOwnsProjectedSplines = false;
            return false;
        }
        return true;
    }

    void VansScene::RecordTerrainRvtFeedback(VansVKCommandBuffer& command, uint32_t slot)
    {
        auto* node = IsRenderNodeEnabledForCurrentFrame(m_TerrainRenderNode)
            ? static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode) : nullptr;
        auto* terrain = node ? node->GetTerrain() : nullptr;
        const auto* rvt = terrain ? terrain->PendingRvtDiagnostics() : nullptr;
        if (!rvt || !rvt->effective)
            return;
        auto& device = *static_cast<VansVKDevice*>(m_GraphicsDevice);
        if (!m_TerrainRvtFeedback)
            throw std::logic_error("Terrain RVT feedback was not prepared before terrain draws.");
        const auto& view = device.GetCurrentRenderViewSnapshot();
        const auto* pcg = m_TerrainRvtDecals.get();
        static const std::vector<uint32_t> noCoverage;
        m_TerrainRvtFeedback->Record(command, slot, device.GetFrameRecordingSerial(), rvt->worldSize,
            view.projection[1][1], device.GetTemporalUpscaleMipBias(), rvt->basePagesPerAxis,
            pcg ? pcg->GetFeedbackBaseAxis() : 0,
            pcg ? pcg->GetFeedbackCoverage() : noCoverage,
            pcg ? pcg->GetFeedbackCoverageGeneration() : 0,
            device.GetCurrentRenderSceneSnapshot().sceneEpoch);
    }

    bool VansScene::HasTerrainRvtDecalRoutes(uint32_t slot) const
    {
        return m_TerrainRvtOwnsProjectedSplines && m_TerrainRvtDecals && m_TerrainRvtDecals->HasRoutes(slot);
    }

    bool VansScene::HasTerrainRvtDecalResolve() const
    {
        return m_GraphicsDevice && HasTerrainRvtDecalRoutes(
            static_cast<const VansVKDevice*>(m_GraphicsDevice)->GetFrameResourceSlot());
    }

    VansVKImage* VansScene::GetTerrainRvtDecalPhysicalImage() const
    {
        return m_TerrainRvtDecals ? m_TerrainRvtDecals->GetPhysicalAtlas() : nullptr;
    }

    std::vector<VansVKImage*> VansScene::GetTerrainRvtFeedbackImages() const
    {
        return m_TerrainRvtFeedback ? m_TerrainRvtFeedback->PreviewImages() : std::vector<VansVKImage*>{};
    }

    void VansScene::DrawTerrainRvtDecalResolve(VansVKCommandBuffer& command,GlobalStateData state)
    {
        auto* device = static_cast<VansVKDevice*>(m_GraphicsDevice);
        const auto slot = device->GetFrameResourceSlot();
        if (!HasTerrainRvtDecalRoutes(slot))
            return;
        m_TerrainRvtDecals->DrawResolve(command, slot, state, GetGlobalDescriptorSetLayout(), GetDecalPassLayout(),
            GetGlobalDescriptorSet(), GetDecalPassDescriptorSet(slot));
    }

    void VansScene::FinishTerrainRvtDecals(bool accepted)
    {
        if (m_TerrainRvtDecals)
            m_TerrainRvtDecals->FinishFrame(accepted);
    }

    void VansScene::PopulateTerrainRvtDecalDiagnostics(TerrainRvtDiagnostics& diagnostics) const
    {
        if (m_TerrainRvtOwnsProjectedSplines)
            diagnostics.routedSplineDecals = static_cast<uint32_t>(std::count_if(
                m_DecalRenderNodes.begin(), m_DecalRenderNodes.end(), [&](const auto* node) {
                    return node && (node->m_UsesRoadDecalPass || node->m_UsesSplineDecalPass) &&
                        IsRenderNodeEnabledForCurrentFrame(node);
                }));
        if (m_TerrainRvtDecals)
            m_TerrainRvtDecals->AppendDiagnostics(diagnostics,
                static_cast<VansVKDevice*>(m_GraphicsDevice)->GetFrameResourceSlot());
    }

    bool VansScene::GrowTerrainRvtFrameSlotsAtIdle(uint32_t framesInFlight)
    {
        return (!m_TerrainRvtFeedback || m_TerrainRvtFeedback->GrowFrameSlotsAtIdle(framesInFlight)) &&
            (!m_TerrainRvtDecals || m_TerrainRvtDecals->GrowFrameSlotsAtIdle(framesInFlight));
    }

    void VansScene::ShrinkTerrainRvtFrameSlotsAtIdle(uint32_t framesInFlight, uint64_t sceneEpoch)
    {
        if (m_TerrainRvtFeedback)
            m_TerrainRvtFeedback->ShrinkFrameSlotsAtIdle(framesInFlight, sceneEpoch);
        if (m_TerrainRvtDecals)
            m_TerrainRvtDecals->ShrinkFrameSlotsAtIdle(framesInFlight);
    }

    void VansScene::ResetTerrainRvtDecals()
    {
        m_TerrainRvtOwnsProjectedSplines = false;
        m_TerrainRvtDecals.reset();
        m_TerrainRvtFeedback.reset();
    }
}
