#include "VansVKDevice.h"
#include "VansRenderPass.h"
#include "../VansScene.h"
#include "VansShader.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

namespace VansGraphics
{
    void VansVKDevice::RecordWorldShadowCache(VansRenderPassManager* passes,VansVKCommandBuffer& command)
    {
        VANS_PROFILE_SCOPE("WorldShadow::Prepare",Vans::ProfileCategory::CommandRecord);
        passes->EnsureWorldShadowResources();
        if (m_WorldShadowNeedsDiscard)
        { m_WorldShadowCache.Reset();passes->DiscardWorldShadowImage();m_WorldShadowNeedsDiscard=false; }
        m_WorldShadowWritten=passes->PrepareWorldShadowImage(command);
        auto input=m_Scene->GetPreparedWorldShadowInput();
        if (!m_CurrentRenderSceneSnapshot.terrainUploads.empty()) ++m_WorldShadowTerrainRevision;
        input.Observe(&m_WorldShadowTerrainRevision,sizeof(m_WorldShadowTerrainRevision));
        const float extent[]{input.bounds.min.x,input.bounds.min.y,input.bounds.min.z,input.bounds.max.x,input.bounds.max.y,input.bounds.max.z};
        input.Observe(extent,sizeof(extent));
        for (const auto* shader : { &m_Scene->GetWorldShadowShader(),
            m_StartupResources.features.vegetation ? &m_Scene->GetTreeWorldShadowShader() : nullptr,
            m_StartupResources.features.terrain ? &m_Scene->GetTerrainWorldShadowShader() : nullptr })
        {
            if (!shader) continue;
            const uint64_t hash=shader->GetShaderBinaryHash();
            input.Observe(&hash,sizeof(hash));
        }
        const auto& lights=m_CurrentRenderSceneSnapshot.light.directionalLights;
        const auto direction=lights.empty()?glm::vec3(0):lights[0].m_Direction;
        const bool job=m_WorldShadowCache.Stage(input,direction,passes->GetWorldShadowGeneration(),GetFrameRecordingSerial(),
            passes->GetWorldShadowImage().GetImageDimension().width);
        passes->WriteWorldShadowData(GetFrameResourceSlot(),m_WorldShadowCache.BuildData(),m_WorldShadowCache.SampleData());
        if (!job) return;
        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"World Shadow Cache Tile",Vans::VansGpuQueueLane::Graphics);
        const auto& build=m_WorldShadowCache.BuildData();
        const auto tile=m_WorldShadowCache.Tile();
        if (!tile) VANS_LOG("[WorldShadow] rebuild content="<<input.content<<" layer="<<build.state.y
            <<" direction="<<direction.x<<","<<direction.y<<","<<direction.z<<" texel="<<build.sampling.x);
        auto state=m_globalRenderStateData;
        passes->BeginWorldShadowTile(command,state,build.state.y,tile);
        m_Scene->DrawWorldShadow(command,state,m_WorldShadowCache.TileViewProjection());
        passes->EndRenderPass(command,state);m_WorldShadowWritten=true;
        if (tile+1==VansWorldShadowCache::TileCount)
            VANS_LOG("[WorldShadow] coherent cache staged tiles="<<VansWorldShadowCache::TileCount<<" serial="<<GetFrameRecordingSerial());
    }
}
