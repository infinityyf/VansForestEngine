#include "VansSceneCrowdRuntime.h"

#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../SceneCore/VansSceneCrowdConfig.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKCrowdDraw.h"
#include "../VulkanCore/VansVKDevice.h"

#include <glm/gtc/matrix_transform.hpp>

#include <limits>
#include <cmath>
#include <algorithm>
#include <array>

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
    const Vans::VansAssetObjectRepository& assets, std::string& error)
{
    auto runtime = std::make_unique<VansSceneCrowdRuntime>();
    if (!runtime->Initialize(config, error))
        return false;
    auto drawBatch = std::make_unique<VansVKCrowdDrawBatch>(device.GetConfiguredFramesInFlight());
    for (std::size_t representation = 0; representation < config.representations.size(); ++representation)
    {
        const auto& type = config.representations[representation];
        auto* mesh = dynamic_cast<VansMesh*>(FindMeshAsset(type.model.ToString()));
        std::vector<std::shared_ptr<const VansAnimationClipAsset>> animationAssets;
        std::vector<VansCrowdAnimationSource> animations;
        animationAssets.reserve(type.animations.size());
        animations.reserve(type.animations.size());
        if (!mesh)
        {
            error = "Missing crowd model for " + type.id;
            return false;
        }
        for (const auto& definition : type.animations)
        {
            auto asset = assets.ResolveLatest<VansAnimationClipAsset>(definition.clip);
            if (!asset)
            {
                error = "Missing crowd animation for " + type.id + "." + definition.id;
                return false;
            }
            animations.push_back({definition.id, asset.get(), definition.cycleMeters,
                definition.loop, definition.motionBound});
            animationAssets.push_back(std::move(asset));
        }
        if (!runtime->AddRepresentation(type, *mesh, animations, error))
        {
            error = type.id + ": " + error;
            return false;
        }
        const auto count = runtime->RepresentationCount(representation);
        if (!count)
        {
            drawBatch->AddRepresentation(nullptr);
            runtime->ReleaseBakedMatrices();
            continue;
        }
        VansVKCrowdDraw::MaterialSets materials;
        for (const auto& set : type.materialSets)
        {
            auto& resolved = materials.emplace_back();
            for (const auto& guid : set)
            {
                auto* material = dynamic_cast<VansMaterial*>(FindMaterialAsset(guid.ToString()));
                if (!material || !material->m_Lit || material->m_Lit->m_AlphaTestEnabled ||
                    !material->m_Config.definition || !material->m_Config.definition->fixedSurface)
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
        auto draw = std::make_unique<VansVKCrowdDraw>();
        const auto& locomotion = runtime->Locomotion();
        if (!draw->Initialize(device, type.id, materials, count, locomotion.boneCount, locomotion.matrices, lods, error))
            return false;
        drawBatch->AddRepresentation(std::move(draw));
        runtime->ReleaseBakedMatrices();
        VANS_LOG("[Crowd] Representation " << type.id << ": " << count << " agents, " << locomotion.boneCount
            << " bones, " << mesh->m_SubMeshes.size() << " base sections, " << lods.size() << " geometry levels, "
            << materials.size() << " material sets");
    }
    VANS_LOG("[Crowd] Initialized " << runtime->Count() << " agents in " << config.representations.size() << " representations");
    m_CrowdRuntime = std::move(runtime);
    m_CrowdDrawBatch = config.representations.empty() ? nullptr : std::move(drawBatch);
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

std::uint32_t VansScene::GetCrowdCount() const
{
    VANS_ASSERT_MAIN_THREAD();
    return m_CrowdRuntime && GetLoadMode() == VansSceneLoadMode::Runtime ? m_CrowdRuntime->Count() : 0u;
}

VansCrowdRuntimeStatistics VansScene::GetCrowdStatistics() const
{
    VANS_ASSERT_MAIN_THREAD();
    return m_CrowdRuntime ? m_CrowdRuntime->CaptureStatistics() : VansCrowdRuntimeStatistics{};
}

bool VansScene::SubmitCrowdMotionCommands(const std::vector<Vans::VansCrowdMotionCommand>& commands,
    std::vector<Vans::VansCrowdMotionReceipt>& receipts, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_CrowdRuntime || GetLoadMode() != VansSceneLoadMode::Runtime)
    {
        receipts.clear();
        error = "Crowd motion requires an active runtime scene.";
        return false;
    }
    return m_CrowdRuntime->SubmitMotionCommands(commands, receipts, error);
}

bool VansScene::ReadCrowdMotionStatuses(const std::vector<std::uint32_t>& ids,
    std::vector<Vans::VansCrowdMotionStatus>& output, std::string& error) const
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_CrowdRuntime || GetLoadMode() != VansSceneLoadMode::Runtime)
    {
        output.clear();
        error = "Crowd motion requires an active runtime scene.";
        return false;
    }
    return m_CrowdRuntime->ReadMotionStatuses(ids, output, error);
}

bool VansScene::SubmitCrowdPlaybackCommands(const std::vector<VansCrowdPlaybackCommand>& commands,
    std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_CrowdRuntime || GetLoadMode() != VansSceneLoadMode::Runtime)
    {
        error = "Crowd playback requires an active runtime scene.";
        return false;
    }
    return m_CrowdRuntime->SubmitPlaybackCommands(commands, error);
}

bool VansScene::ReadCrowdPlaybackStatuses(const std::vector<std::uint32_t>& ids,
    std::vector<VansCrowdPlaybackStatus>& output, std::string& error) const
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_CrowdRuntime || GetLoadMode() != VansSceneLoadMode::Runtime)
    {
        output.clear();
        error = "Crowd playback requires an active runtime scene.";
        return false;
    }
    return m_CrowdRuntime->ReadPlaybackStatuses(ids, output, error);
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
    if (!m_World.Initialize(config.routes, {}, error, config.independentLimit, config.spawns, config.initialMotion))
        return false;
    m_MaxActiveDistanceMeters = config.maxActiveDistanceMeters;
    m_Types.clear();
    m_Assignments.clear();
    m_Players.clear();
    m_Counts.assign(config.representations.size(), 0u);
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
    const VansMesh& mesh, const std::vector<VansCrowdAnimationSource>& animations, std::string& error)
{
    auto& type = m_Types.emplace_back();
    type.id = config.id;
    auto& locomotion = type.locomotion;
    if (!BakeCrowdLocomotion(mesh.m_AnimImportResult.skeleton, animations, locomotion, error))
        return false;
    type.idle = locomotion.FindClip(config.idleAnimation);
    type.walk = locomotion.FindClip(config.walkAnimation);
    type.run = locomotion.FindClip(config.runAnimation);
    type.runThreshold = config.runThresholdMetersPerSecond;
    if (type.idle == InvalidCrowdAnimation || type.walk == InvalidCrowdAnimation)
    {
        error = "Crowd locomotion aliases are missing from the animation bank.";
        return false;
    }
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
    if (!std::isfinite(seconds) || seconds < 0.0)
        return;
    m_World.Advance(seconds, {cameraPosition, m_MaxActiveDistanceMeters});
    const auto& motion = m_World.Motion();
    for (std::size_t i = 0; i < motion.size(); ++i)
    {
        const auto& type = m_Types[m_Assignments[i].type];
        m_Players[i].Advance(type.locomotion, type.idle, type.walk, type.run,
            type.runThreshold, seconds, motion[i].activeSeconds, motion[i].speed,
            !m_World.IsCrowdControlled(motion[i].id));
    }
}

void VansSceneCrowdRuntime::Capture(const glm::vec3& cameraPosition,
    std::vector<std::vector<VansCrowdRenderInstance>>& output) const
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
        const auto pose = m_Players[i].Sample(type.locomotion, type.idle, agent.distance);
        instances.push_back({model, glm::vec4(glm::vec3(model * glm::vec4(type.boundsCenter, 1.0f)), type.radius),
            pose.frames, glm::vec4(pose.weights, 1.0f), assignment.materialSet});
    }
}


VansCrowdRuntimeStatistics VansSceneCrowdRuntime::CaptureStatistics() const
{
    VansCrowdRuntimeStatistics result;
    result.residentCount = m_World.Count();
    result.independentCount = m_World.IndependentCount();
    result.representationCount = static_cast<std::uint32_t>(m_Types.size());
    result.residentStateBytesPerAgent = m_World.ResidentStateBytesPerAgent();
    result.agentCapacityBytes = m_World.AgentCapacityBytes();
    result.requestCapacityBytes = m_World.RequestCapacityBytes();
    result.motionCapacityBytes = m_World.MotionCapacityBytes();
    result.pathCapacityBytes = m_World.PathCapacityBytes();
    result.playerStateBytesPerAgent = sizeof(VansCrowdLocomotionPlayer);
    result.playerCapacityBytes = m_Players.capacity() * sizeof(VansCrowdLocomotionPlayer);
    for (std::size_t i = 0; i < m_Types.size(); ++i)
    {
        const auto& bank = m_Types[i].locomotion;
        result.animationCount += static_cast<std::uint32_t>(bank.clips.size());
        if (i >= m_Counts.size() || m_Counts[i] == 0)
            continue;
        ++result.activeRepresentationCount;
        for (const auto& clip : bank.clips)
            result.bakedMatrixBytes += static_cast<std::uint64_t>(clip.frameCount) *
                bank.boneCount * sizeof(glm::mat4);
    }
    return result;
}

bool VansSceneCrowdRuntime::SubmitPlaybackCommands(
    const std::vector<VansCrowdPlaybackCommand>& commands, std::string& error)
{
    if (commands.size() > MaximumCrowdPlaybackBatch)
    {
        error = "Crowd playback batch exceeds its fixed capacity.";
        return false;
    }
    std::array<std::uint32_t, MaximumCrowdPlaybackBatch> clips{};
    std::array<std::uint32_t, MaximumCrowdPlaybackBatch> ids{};
    for (std::size_t i = 0; i < commands.size(); ++i)
    {
        const auto& command = commands[i];
        if (command.generation != m_World.PopulationGeneration() || !command.id ||
            command.id > m_Players.size() || !m_World.IsCrowdControlled(command.id) ||
            !command.sequence || command.sequence <= m_Players[command.id - 1u].Sequence() ||
            !std::isfinite(command.playRate) || command.playRate <= 0.0f || command.playRate > 8.0f ||
            !std::isfinite(command.blendSeconds) || command.blendSeconds < 0.0f || command.blendSeconds > 5.0f)
        {
            error = "Crowd playback command has a stale identity, sequence, lease or invalid timing.";
            return false;
        }
        const auto& type = m_Types[m_Assignments[command.id - 1u].type];
        clips[i] = type.locomotion.FindClip(command.animation);
        if ((!command.stop && clips[i] == InvalidCrowdAnimation) || (command.stop && !command.animation.empty()))
        {
            error = "Crowd playback command references an unavailable animation.";
            return false;
        }
        ids[i] = command.id;
    }
    std::sort(ids.begin(), ids.begin() + commands.size());
    if (std::adjacent_find(ids.begin(), ids.begin() + commands.size()) != ids.begin() + commands.size())
    {
        error = "A Crowd playback batch may only write each resident once.";
        return false;
    }
    // 完整预检后才写入，拒绝批次不会留下部分播放状态。
    for (std::size_t i = 0; i < commands.size(); ++i)
    {
        const auto& command = commands[i];
        auto& player = m_Players[command.id - 1u];
        if (command.stop)
            player.Stop(command.sequence, command.blendSeconds);
        else
            player.Play(clips[i], command.sequence, command.blendSeconds, command.playRate);
    }
    error.clear();
    return true;
}

bool VansSceneCrowdRuntime::ReadPlaybackStatuses(const std::vector<std::uint32_t>& ids,
    std::vector<VansCrowdPlaybackStatus>& output, std::string& error) const
{
    output.clear();
    if (ids.size() > MaximumCrowdPlaybackBatch)
    {
        error = "Crowd playback status query exceeds its fixed capacity.";
        return false;
    }
    for (const auto id : ids)
        if (!id || id > m_Players.size())
        {
            error = "Crowd playback status query contains an invalid resident.";
            return false;
        }
    output.reserve(ids.size());
    for (const auto id : ids)
    {
        const auto& assignment = m_Assignments[id - 1u];
        const auto& type = m_Types[assignment.type];
        const auto& player = m_Players[id - 1u];
        const auto& clip = type.locomotion.clips[player.Clip(type.idle)];
        output.push_back({m_World.PopulationGeneration(), id, player.Sequence(),
            player.State(!m_World.IsCrowdControlled(id)), clip.id,
            player.NormalizedTime(type.locomotion, type.idle, m_World.Motion()[id - 1u].distance), clip.loop});
    }
    error.clear();
    return true;
}
}
