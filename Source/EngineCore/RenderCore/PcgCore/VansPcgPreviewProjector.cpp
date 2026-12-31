#include "VansPcgPreviewProjector.h"

#include "../VansRenderThreadTransaction.h"
#include "../VansScene.h"
#include "../SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../PcgCore/VansPcgResourcePlan.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace VansGraphics
{
namespace
{
bool HasCpuGeometry(const VansMesh* mesh)
{
    if (!mesh) return false;
    if (!mesh->m_IsMultiMesh) return !mesh->GetMeshRawPositionData().empty();
    return std::all_of(mesh->m_SubMeshes.begin(), mesh->m_SubMeshes.end(),
        [](const auto* part) { return part && !part->GetMeshRawPositionData().empty(); });
}

class PcgPreviewProjectionTransaction final : public IVansRenderThreadTransaction
{
public:
    PcgPreviewProjectionTransaction(VansScene& scene, VansPcgPreviewProjection projection,
        std::shared_ptr<std::string> error)
        : m_Scene(scene), m_Projection(std::move(projection)), m_Error(std::move(error))
    {
    }

    bool Execute(VansGraphicsDevice& backend) override
    {
        VANS_ASSERT_RENDER_THREAD();
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        auto* vegetation = m_Scene.GetVegetationCollection();
        if (!device || !vegetation)
        {
            *m_Error = "The scene vegetation renderer is unavailable.";
            return false;
        }
        try
        {
            std::vector<VansGrassInputs*> grass;
            for (const auto& resource : m_Projection.resources->resources)
            {
                if (resource.type != Vans::VansAssetType::Material)
                    continue;
                const auto guid = resource.guid.ToString();
                auto* material = m_Scene.FindMaterialAsset(guid);
                if (!material)
                {
                    *m_Error = "This material was added after the scene opened. Reopen the scene to initialize it: " + guid;
                    return false;
                }
                if (resource.requiresFixedTextures)
                    if (auto* value = static_cast<VansMaterial*>(material)->m_Grass.get())
                        grass.push_back(value);
            }

            std::vector<Vans::VansSceneMeshResourceRequest> meshes;
            for (auto request : m_Projection.meshes)
            {
                auto* loaded = static_cast<VansMesh*>(m_Scene.FindMeshAsset(request.name));
                if (loaded && (!request.needCpuData || HasCpuGeometry(loaded)))
                    continue;
                if (loaded)
                {
                    // 现有渲染网格保留原身份，草地蒙皮使用 CPU 几何副本。
                    request.name = "pcg-cpu/" + request.assetGuid;
                    if (m_Scene.FindMeshAsset(request.name))
                        continue;
                }
                request.supportRayTracing = false;
                meshes.push_back(std::move(request));
            }
            auto native = device->GetLogicDevice();
            if (!meshes.empty() && !VansSceneProjectResourceBuilder::LoadMeshes(
                m_Scene, meshes, m_Projection.loadContext, native, device))
            {
                *m_Error = "A selected PCG model could not be loaded.";
                return false;
            }
            for (auto* material : grass)
            {
                if (material->m_GrassOwnedLayout == VK_NULL_HANDLE)
                    material->BuildGrassTextureDescriptors();
                else
                    material->owner.RefreshOwnedTextureDescriptorsAtIdle();
            }
            if (!vegetation->Apply(m_Scene, *device, *m_Projection.update, *m_Error, m_Projection.resources))
                return false;
            VANS_LOG("[PcgPreview] Applied prepared recipe, cells=" << m_Projection.update->batches.size());
            return true;
        }
        catch (const std::exception& exception)
        {
            *m_Error = exception.what();
            return false;
        }
    }

private:
    VansScene& m_Scene;
    VansPcgPreviewProjection m_Projection;
    std::shared_ptr<std::string> m_Error;
};
}

std::unique_ptr<IVansRenderThreadTransaction> VansPcgPreviewProjector::Prepare(
    VansScene& scene, VansPcgPreviewProjection projection, std::shared_ptr<std::string> error)
{
    return std::make_unique<PcgPreviewProjectionTransaction>(scene, std::move(projection), std::move(error));
}
}
