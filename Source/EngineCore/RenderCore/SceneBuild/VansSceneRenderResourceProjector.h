#pragma once
#include "../VansRenderThreadTransaction.h"
#include "../../SceneCore/VansSceneResourcePlan.h"
#include "../../SceneCore/VansSceneResourceLoadContext.h"

#include <functional>
#include <unordered_set>

namespace VansGraphics
{
class VansScene;
class IVansRenderThreadTransactionExecutor;
enum class VansSceneRenderResourceUpdate { TextureResidency, ProjectPasses };
enum class VansSceneRenderResourceApplyStatus { Preparing, Applied, Failed };

// 场景配置由 Main 提交。RenderThread 在候选纹理就绪后提交驻留和可选的 Pass 替换。
class VansSceneRenderResourceProjector final
{
public:
    struct Request;
    struct ConsumerTextureChanges
    {
        std::unordered_set<std::string> cold;
        std::unordered_set<std::string> promotions;
    };
    static ConsumerTextureChanges InspectConsumerTextures(VansScene& scene,
        const std::vector<Vans::VansSceneTextureResourceRequest>& requests);
    static std::unordered_set<std::string> InspectConsumerMeshes(VansScene& scene,
        const std::vector<Vans::VansSceneMeshResourceRequest>& requests);

    struct ConsumerCommit
    {
        std::function<bool(std::string&)> applyStructure;
        std::unordered_set<std::string> requiredMeshGuids;
        std::unordered_set<std::string> requiredShaderGuids;
        std::unique_ptr<IVansRenderThreadTransaction> publishFixedConsumers;
        std::vector<Vans::VansSceneTextureResourceRequest> restoreStreams;
    };
    static std::shared_ptr<Request> Begin(VansScene& scene, IVansRenderThreadTransactionExecutor& executor,
        const Vans::VansSceneResourceBuildPlan& resources, Vans::VansSceneResourceLoadContext loadContext,
        VansSceneRenderResourceUpdate update, std::string& error,
        std::unique_ptr<IVansRenderThreadTransaction> bindingCommit = {},
        std::unordered_set<std::string> bindingTextureGuids = {}, ConsumerCommit consumers = {});
    static VansSceneRenderResourceApplyStatus Advance(const std::shared_ptr<Request>& request, VansScene& scene,
        IVansRenderThreadTransactionExecutor& executor, std::uint32_t width, std::uint32_t height, std::string& error);
    static void Cancel(const std::shared_ptr<Request>& request, IVansRenderThreadTransactionExecutor& executor);
private:
    class Transaction;
};
}
