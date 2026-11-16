#include "VansVKDevice.h"
#include "../VansScene.h"
#include "../VansRenderNode.h"
#include "../TerrainCore/VansTerrain.h"
#include "../../RuntimeCore/VansThreadContract.h"

namespace VansGraphics
{
void VansVKDevice::RefreshRuntimeRenderTextureCatalog()
{
    VANS_ASSERT_RENDER_THREAD();
    using Source = VansRuntimeRenderTextureCatalog::Source;
    using Slots = VansRenderTextureSlotBinding;
    std::vector<Source> sources;
    const auto project = m_ProjectRenderPassRuntime.CaptureSnapshot();
    for (const auto& target : project.targets)
    {
        std::vector<VansVKImage*> images;
        for (std::uint32_t i = 0; i < target.frameSlots; ++i) images.push_back(m_ProjectRenderPassRuntime.ResolveTarget(target.resourceKey,target.generation,i,false));
        Source source{target.resourceKey,target.passId+" / "+target.targetName,"project",target.passId,std::move(images),Slots::FrameContext};
        source.history = target.history; source.initialized = target.hasContents; source.ownerGeneration = target.generation;
        source.previousSlot = target.previousSlot;
        source.currentSlot = target.currentSlot;
        source.worldRect = target.worldRect;
        sources.push_back(std::move(source));
    }
    if (m_Scene)
    {
        const auto addTerrainSource = [&](const char* key, const char* name, VansVKImage* image)
        {
            if (image)
                sources.push_back({key, name, "terrain", "Terrain RVT", {image}});
        };
        const auto* terrainNode = static_cast<const VansTerrainRenderNode*>(m_Scene->GetTerrainRenderNode());
        if (auto* terrain = terrainNode ? terrainNode->GetTerrain() : nullptr)
        {
            addTerrainSource("terrain.rvt.baseColor", "Terrain RVT Physical Base Color / AO",
                terrain->GetRvtPhysicalImage(false));
            addTerrainSource("terrain.rvt.baseSurface", "Terrain RVT Physical Base Normal / Roughness",
                terrain->GetRvtPhysicalImage(true));
        }
        addTerrainSource("terrain.rvt.pcgAtlas", "Terrain RVT Physical PCG Atlas",
            m_Scene->GetTerrainRvtDecalPhysicalImage());
        auto feedback = m_Scene->GetTerrainRvtFeedbackImages();
        if (!feedback.empty())
            sources.push_back({"terrain.rvt.feedback", "Terrain RVT Screen Mip and Tile ID", "terrain",
                "Terrain RVT", std::move(feedback), Slots::FrameContext});
    }
    m_RenderTextureCatalog.Publish(std::move(sources),m_CurrentRenderSceneSnapshot.sceneEpoch);
    m_RenderTextureCatalogRequested.store(false,std::memory_order_release);
}
}
