#include "VansSceneCrowdRuntime.h"

#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../SceneCore/VansSceneCrowdConfig.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKCrowdDraw.h"

#include <glm/gtc/matrix_transform.hpp>

#include <limits>
#include <cmath>

namespace VansGraphics
{
namespace
{
bool SameSkinBinding(const Skeleton& base, const Skeleton& lod)
{
    if (base.bones.size() != lod.bones.size())
        return false;
    for (std::size_t index = 0; index < base.bones.size(); ++index)
    {
        const auto& a = base.bones[index];
        const auto& b = lod.bones[index];
        if (a.canonicalPath != b.canonicalPath || a.parentIndex != b.parentIndex)
            return false;
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (std::abs(a.localTransform[column][row] - b.localTransform[column][row]) > 1.e-5f ||
                    std::abs(a.offsetMatrix[column][row] - b.offsetMatrix[column][row]) > 1.e-5f)
                    return false;
    }
    return true;
}
}

bool VansScene::ConfigureCrowd(VansVKDevice& device, const Vans::VansSceneCrowdConfig& config,
    std::string& error)
{
    auto runtime = std::make_unique<VansSceneCrowdRuntime>();
    if (!runtime->Initialize(config, error))
        return false;
    auto& assets = Vans::VansProjectManager::Get().GetAssetObjectRepository();
    std::vector<std::unique_ptr<VansVKCrowdDraw>> draws;
    for (const auto& type : config.representations)
    {
        auto* mesh = dynamic_cast<VansMesh*>(FindMeshAsset(type.model.ToString()));
        const auto idle = assets.ResolveLatest<VansAnimationClipAsset>(type.idleClip);
        const auto walk = assets.ResolveLatest<VansAnimationClipAsset>(type.walkClip);
        if (!mesh || !idle || !walk)
        {
            error = "Missing crowd model or animation for " + type.id;
            return false;
        }
        if (!runtime->AddRepresentation(type, *mesh, *idle, *walk, error))
        {
            error = type.id + ": " + error;
            return false;
        }
        auto& draw = draws.emplace_back();
        const auto count = runtime->RepresentationCount(draws.size() - 1);
        if (!count)
        {
            runtime->ReleaseBakedMatrices();
            continue;
        }
        VansVKCrowdDraw::MaterialSets materials;
        for (const auto& set : type.materialSets)
        {
            auto& resolved = materials.emplace_back();
            for (const auto& guid : set)
            {
                auto* material = dynamic_cast<VansPBRMaterial*>(FindMaterialAsset(guid.ToString()));
                if (!material || material->m_MaterialType != VAN_PBR || material->m_AlphaTestEnabled)
                {
                    error = "Crowd requires opaque PBR materials: " + type.id + ": " + guid.ToString();
                    return false;
                }
                resolved.push_back(material);
            }
            if (resolved.size() == 1)
                resolved.resize(mesh->m_SubMeshes.size(), resolved.front());
        }
        std::vector<VansVKCrowdDraw::GeometryLod> lods(1);
        if (materials.front().size() != mesh->m_SubMeshes.size())
        {
            error = "Crowd base sections and material slots disagree: " + type.id;
            return false;
        }
        for (std::uint32_t i = 0; i < mesh->m_SubMeshes.size(); ++i)
            lods.front().sections.push_back({mesh->m_SubMeshes[i], &mesh->m_SubMeshBoneData[i], i});
        const auto& skeleton = mesh->m_AnimImportResult.skeleton;
        for (const auto& level : type.lods)
        {
            auto& lod = lods.emplace_back();
            lod.minDistanceMeters = level.minDistanceMeters;
            for (const auto& guid : level.models)
            {
                const auto* model = dynamic_cast<VansMesh*>(FindMeshAsset(guid.ToString()));
                if (!model || model->m_SubMeshes.empty())
                {
                    error = "Crowd LOD model is unavailable: " + guid.ToString();
                    return false;
                }
                const bool derived = !model->m_SubMeshes.front()->GetLodSkin().vertices.empty();
                if (!derived && (!SameSkinBinding(skeleton, model->m_AnimImportResult.skeleton) ||
                    model->m_SubMeshBoneData.size() != model->m_SubMeshes.size()))
                {
                    error = "Crowd authored LOD requires its base mesh's skin binding: " + guid.ToString();
                    return false;
                }
                for (std::size_t i = 0; i < model->m_SubMeshes.size(); ++i)
                {
                    auto* section = model->m_SubMeshes[i];
                    const auto& skin = section->GetLodSkin();
                    const auto slot = derived ? skin.sourceSection :
                        (lod.sections.size() < level.materialSlots.size() ? level.materialSlots[lod.sections.size()] : UINT32_MAX);
                    if (slot >= materials.front().size() ||
                        (derived && !skin.Matches(skeleton, slot, section->GetMeshVertexCount())))
                    {
                        error = "Invalid crowd LOD skin or material slot: " + guid.ToString();
                        return false;
                    }
                    lod.sections.push_back({section, derived ? &skin.vertices : &model->m_SubMeshBoneData[i], slot});
                }
            }
            if (!level.materialSlots.empty() && level.materialSlots.size() != lod.sections.size())
            {
                error = "Crowd authored LOD sections and material slots disagree: " + type.id;
                return false;
            }
        }
        draw = std::make_unique<VansVKCrowdDraw>();
        const auto& locomotion = runtime->Locomotion();
        if (!draw->Initialize(device, type.id, materials, count, locomotion.boneCount, locomotion.matrices, lods, error))
            return false;
        runtime->ReleaseBakedMatrices();
        VANS_LOG("[Crowd] Representation " << type.id << ": " << count << " agents, " << locomotion.boneCount
            << " bones, " << mesh->m_SubMeshes.size() << " base sections, " << lods.size() << " geometry levels, "
            << materials.size() << " material sets");
    }
    VANS_LOG("[Crowd] Initialized " << runtime->Count() << " agents in " << draws.size() << " representations");
    m_CrowdRuntime = std::move(runtime);
    m_CrowdDraws = std::move(draws);
    return true;
}

void VansScene::AdvanceCrowd(double seconds)
{
    if (m_CrowdRuntime && m_Camera)
        m_CrowdRuntime->Advance(seconds, glm::vec3(m_Camera->GetPosition()));
}

std::uint32_t VansScene::FindCrowdResident(const glm::vec3& origin, float rangeMeters,
    Vans::VansCrowdProximity* proximity) const
{
    VANS_ASSERT_MAIN_THREAD();
    VANS_PROFILE_SCOPE("Crowd::FindNearest", Vans::ProfileCategory::Script);
    return m_CrowdRuntime && GetLoadMode() == VansSceneLoadMode::Runtime
        ? m_CrowdRuntime->FindNearestResident(origin, rangeMeters, proximity) : 0;
}

Vans::VansCrowdMotionState VansScene::GetCrowdMotionState() const
{
    VANS_ASSERT_MAIN_THREAD();
    return m_CrowdRuntime && GetLoadMode() == VansSceneLoadMode::Runtime
        ? m_CrowdRuntime->MotionState() : Vans::VansCrowdMotionState{};
}

void VansScene::FindNearbyCrowdResidents(const glm::vec3& origin, float rangeMeters, std::size_t limit,
    std::vector<std::uint32_t>& output) const
{
    VANS_ASSERT_MAIN_THREAD();
    VANS_PROFILE_SCOPE("Crowd::FindNearby", Vans::ProfileCategory::Script);
    if (m_CrowdRuntime && GetLoadMode() == VansSceneLoadMode::Runtime)
        m_CrowdRuntime->FindNearbyResidents(origin, rangeMeters, limit, output);
}

bool VansScene::BeginCrowdInteraction(std::uint32_t id, Vans::VansCrowdControlLease& lease, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_CrowdRuntime || GetLoadMode()!=VansSceneLoadMode::Runtime)
    {
        lease = {};
        error = "Crowd interaction requires an active runtime scene.";
        return false;
    }
    return m_CrowdRuntime->BeginInteraction(id, lease, error);
}

bool VansScene::EndCrowdInteraction(std::uint32_t id, std::uint64_t token,
    const glm::vec3& position, float heading, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_CrowdRuntime || GetLoadMode()!=VansSceneLoadMode::Runtime)
    {
        error = "Crowd interaction requires an active runtime scene.";
        return false;
    }
    return m_CrowdRuntime->EndInteraction(id, token, position, heading, error);
}

std::string_view VansScene::GetCrowdRepresentation(std::uint32_t id, std::uint32_t& materialSet) const
{
    VANS_ASSERT_MAIN_THREAD();
    return m_CrowdRuntime && GetLoadMode() == VansSceneLoadMode::Runtime
        ? m_CrowdRuntime->Representation(id, materialSet) : std::string_view{};
}

bool VansSceneCrowdRuntime::Initialize(const Vans::VansSceneCrowdConfig& config, std::string& error)
{
    if (!m_World.Initialize(config.routes, {}, error, config.independentLimit))
        return false;
    m_MaxActiveDistanceMeters = config.maxActiveDistanceMeters;
    m_Counts.resize(config.representations.size());
    double totalWeight = 0.0;
    for (const auto& type : config.representations)
        totalWeight += type.weight;
    m_Assignments.reserve(m_World.Motion().size());
    m_Players.reserve(m_World.Motion().size());
    for (const auto& agent : m_World.Motion())
    {
        const auto hash = (agent.id * 2654435761u) >> 8u;
        double weight = static_cast<double>(hash) * (totalWeight / 16777216.0);
        std::uint32_t index = 0;
        while (index + 1 < config.representations.size() && weight >= config.representations[index].weight)
            weight -= config.representations[index++].weight;
        const auto material = (agent.id * 2246822519u) >> 8u;
        m_Assignments.push_back({index, material % static_cast<std::uint32_t>(config.representations[index].materialSets.size())});
        ++m_Counts[index];
        m_Players.emplace_back(agent.id);
    }
    return true;
}

std::string_view VansSceneCrowdRuntime::Representation(std::uint32_t id, std::uint32_t& materialSet) const
{
    if (id == 0 || id > m_Assignments.size())
        return {};
    const auto& assignment = m_Assignments[id - 1];
    materialSet = assignment.materialSet;
    return m_Types[assignment.type].id;
}

bool VansSceneCrowdRuntime::AddRepresentation(const Vans::VansSceneCrowdConfig::Representation& config,
    const VansMesh& mesh, const VansAnimationClipAsset& idle, const VansAnimationClipAsset& walk, std::string& error)
{
    auto& type = m_Types.emplace_back();
    type.id = config.id;
    auto& locomotion = type.locomotion;
    if (!BakeCrowdLocomotion(mesh.m_AnimImportResult.skeleton, idle, walk, config.scale,
        locomotion, error, config.walkCycleMeters))
        return false;
    if (mesh.m_SubMeshes.empty() || mesh.m_SubMeshes.size() != mesh.m_SubMeshBoneData.size())
    {
        error = "Crowd model requires weighted mesh sections";
        return false;
    }
    glm::vec3 minimum{std::numeric_limits<float>::max()};
    glm::vec3 maximum{-std::numeric_limits<float>::max()};
    for (std::size_t section = 0; section < mesh.m_SubMeshes.size(); ++section)
    {
        const auto* submesh = mesh.m_SubMeshes[section];
        if (!submesh || !submesh->HasLocalBounds())
        {
            error = "Crowd model section lacks local bounds";
            return false;
        }
        const glm::vec3 low = submesh->GetLocalBoundsMin();
        const glm::vec3 high = submesh->GetLocalBoundsMax();
        minimum = glm::min(minimum, low);
        maximum = glm::max(maximum, high);
        std::vector<bool> used(locomotion.boneCount, false);
        for (const auto& influence : mesh.m_SubMeshBoneData[section])
            for (std::size_t i = 0; i < MAX_BONE_INFLUENCE; ++i)
                if (influence.boneIDs[i] >= 0 &&
                    static_cast<std::uint32_t>(influence.boneIDs[i]) < locomotion.boneCount &&
                    influence.weights[i] > 0.0f)
                    used[influence.boneIDs[i]] = true;
        // The weighted vertex and the interpolated palette lie in the convex hull
        // of these transformed bounds, including transitions between both clips.
        for (std::size_t sample = 0; sample < locomotion.matrices.size(); ++sample)
        {
            if (!used[sample % locomotion.boneCount])
                continue;
            const auto& matrix = locomotion.matrices[sample];
            for (int corner = 0; corner < 8; ++corner)
            {
                const glm::vec4 point{
                    (corner & 1) ? high.x : low.x,
                    (corner & 2) ? high.y : low.y,
                    (corner & 4) ? high.z : low.z, 1.0f};
                const glm::vec3 posed(matrix * point);
                minimum = glm::min(minimum, posed);
                maximum = glm::max(maximum, posed);
            }
        }
    }
    type.boundsCenter = (minimum + maximum) * 0.5f;
    type.radius = glm::length(maximum - type.boundsCenter) * config.scale;
    type.basis = glm::mat4_cast(config.modelOrientation) *
        glm::scale(glm::mat4(1.0f), glm::vec3(config.scale));
    return true;
}

void VansSceneCrowdRuntime::Advance(double seconds, const glm::vec3& cameraPosition)
{
    VANS_PROFILE_SCOPE("Crowd::Advance", Vans::ProfileCategory::Script);
    m_World.Advance(seconds, {cameraPosition, m_MaxActiveDistanceMeters});
}

void VansSceneCrowdRuntime::Capture(const glm::vec3& cameraPosition,
    std::vector<std::vector<VansCrowdRenderInstance>>& output)
{
    VANS_PROFILE_SCOPE("Crowd::Capture", Vans::ProfileCategory::RenderPrepare);
    const Vans::VansCrowdActivityRange range{cameraPosition, m_MaxActiveDistanceMeters};
    const auto& motion = m_World.Motion();
    output.resize(m_Types.size());
    for (std::size_t index = 0; index < output.size(); ++index)
    {
        output[index].clear();
        output[index].reserve(m_Counts[index]);
    }
    for (std::size_t i = 0; i < motion.size(); ++i)
    {
        const auto& assignment = m_Assignments[i];
        const auto& type = m_Types[assignment.type];
        auto& instances = output[assignment.type];
        const auto& agent = motion[i];
        if (!m_World.IsCrowdControlled(agent.id) || !range.Contains(agent.position))
        {
            instances.emplace_back();
            continue;
        }
        const glm::mat4 model = glm::translate(glm::mat4(1.0f), agent.position) *
            glm::rotate(glm::mat4(1.0f), agent.heading, glm::vec3(0.0f, 1.0f, 0.0f)) * type.basis;
        const auto pose = m_Players[i].Sample(type.locomotion, agent.activeSeconds, agent.distance, agent.speed);
        instances.push_back({model, glm::vec4(glm::vec3(model * glm::vec4(type.boundsCenter, 1.0f)), type.radius),
            pose.frames, glm::vec4(pose.weights, 1.0f), assignment.materialSet});
    }
}
}
