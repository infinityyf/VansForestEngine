#pragma once

#include "../../SceneCore/VansSceneResourceLoadContext.h"
#include "../../SceneCore/VansSceneResourcePlan.h"

#include <memory>
#include <string>

namespace Vans
{
struct VansPcgBatchUpdate;
struct VansPcgResourcePlan;
}

namespace VansGraphics
{
class VansScene;
class IVansRenderThreadTransaction;

struct VansPcgPreviewProjection
{
    std::vector<Vans::VansSceneMeshResourceRequest> meshes;
    Vans::VansSceneResourceLoadContext loadContext;
    std::shared_ptr<const Vans::VansPcgResourcePlan> resources;
    std::shared_ptr<const Vans::VansPcgBatchUpdate> update;
};

// 场景资源事务准备好固定纹理后，在同一个 RenderThread 维护点应用植被。
class VansPcgPreviewProjector
{
public:
    static std::unique_ptr<IVansRenderThreadTransaction> Prepare(
        VansScene& scene, VansPcgPreviewProjection projection, std::shared_ptr<std::string> error);
};
}
