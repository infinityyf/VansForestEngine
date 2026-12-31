#include "VansScene.h"
#include "VansSceneHairPhysics.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "GeometryCore/VansMeshGeometryReadback.h"
#include "VulkanCore/VansVKDevice.h"
#include "VulkanCore/VansMesh.h"
#include "../AnimationCore/VansAnimationNode.h"
#include "../PhysicsCore/Hair/VansHairGuideBinding.h"
#include "../PhysicsCore/VansSecondaryMotionCollisions.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cstring>
#include <limits>

namespace VansGraphics
{
namespace
{
class HairBindingBarrier final : public IVansRenderThreadTransaction
{
public:
    bool Execute(VansGraphicsDevice& device) override { return device.WaitForIdle(); }
};
VansRenderNode* HairNode(VansScriptObject* object)
{
    auto* render = object ? object->GetComponent<VansScriptRenderComponent>() : nullptr;
    auto* node = render ? render->m_RenderNode : nullptr;
    return node && node->GetNodeType() == HAIR_NODE ? node : nullptr;
}
bool ReadSurface(VansRenderNode* node, Vans::VansHairSurface& surface, std::string& error)
{
    auto* device = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!node || !node->m_Mesh || !device)
    { error = "HairPhysics requires a single Hair material ModelRenderer"; return false; }
    std::vector<VansMeshGeometryData> geometry;
    if (!VansMeshGeometryReadback::Read(*device, {node->m_Mesh}, geometry, error, {false, true}) || geometry.size() != 1) return false;
    surface.positions = std::move(geometry[0].positions);
    surface.uvs = std::move(geometry[0].texcoords);
    surface.triangles = std::move(geometry[0].indices);
    return true;
}
bool UniformScale(const glm::mat4& world, float& scale)
{
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        if (!std::isfinite(world[c][r])) return false;
    scale = glm::length(glm::vec3(world[0]));
    return std::isfinite(scale) && scale > 0.00001f && glm::determinant(glm::mat3(world)) > 0.0f &&
        std::abs(glm::dot(glm::vec3(world[0]), glm::vec3(world[1]))) < scale * scale * 0.001f &&
        std::abs(glm::dot(glm::vec3(world[0]), glm::vec3(world[2]))) < scale * scale * 0.001f &&
        std::abs(glm::dot(glm::vec3(world[1]), glm::vec3(world[2]))) < scale * scale * 0.001f &&
        std::abs(glm::length(glm::vec3(world[1])) - scale) < scale * 0.001f &&
        std::abs(glm::length(glm::vec3(world[2])) - scale) < scale * 0.001f;
}
void Restore(VansSceneHairPhysicsRuntime& runtime, VansCamera* camera,
    VansLightManager& lights, VansMaterialManager& materials)
{
    if (!runtime.bound || !runtime.renderNode) return;
    auto& node = *runtime.renderNode;
    node.SetVertexDeformationState(runtime.sourceDeformation);
    node.SetSkeletonBoneEnabled(runtime.sourceHasSkeleton);
    node.SetAnimationEnabled(runtime.sourceAnimationEnabled);
    // Static geometry does not refresh skinning descriptors during ordinary
    // frames. Restore descriptor ownership at this existing idle boundary.
    node.RecreateDescriptorSets(camera, lights, materials);
    runtime.bound = false;
    runtime.resetSourceHistory = true;
}
}

bool VansScene::GenerateHairPhysicsGuides(const std::string& entityGuid,
    const Vans::VansSceneHairPhysicsConfig& config, std::vector<Vans::VansHairGuide>& guides, std::string& error)
{
    Vans::VansHairSurface surface;
    if (!ReadSurface(HairNode(FindObjectByGuid(entityGuid)), surface, error)) return false;
    return Vans::VansHairGuideBinding::Generate(surface, config.guideCount, config.pointsPerGuide,
        config.rootAtMinimumV, guides, error);
}

bool VansScene::GenerateHairPhysicsAttachment(const std::string& entityGuid,
    const Vans::VansSceneHairPhysicsConfig& config, Vans::VansSerializedValue& region, std::string& error)
{
    Vans::VansHairSurface surface;
    if (!ReadSurface(HairNode(FindObjectByGuid(entityGuid)), surface, error)) return false;
    Vans::VansHairAttachmentRegion draft;
    if (!Vans::VansHairGuideBinding::CreateAttachment(surface, config.guides, 0, draft, error)) return false;
    region = Vans::VansWriteHairAttachments({draft}).arrayItems.front();
    return true;
}

bool VansScene::ConfigureHairPhysics(const std::string& entityGuid,
    const Vans::VansSceneHairPhysicsConfig& config, std::string& error)
{
    error.clear();
    auto runtime = std::make_unique<VansSceneHairPhysicsRuntime>();
    runtime->entityGuid = entityGuid;
    runtime->config = config;
    runtime->renderNode = HairNode(FindObjectByGuid(entityGuid));
    if (!runtime->renderNode) { error = "HairPhysics requires a Hair material on its ModelRenderer"; return false; }
    auto& node = *runtime->renderNode;
    const auto previous = m_HairPhysics.find(entityGuid);
    runtime->sourceDeformation = previous != m_HairPhysics.end() ? previous->second->sourceDeformation : node.m_VertexDeformationState;
    runtime->sourceHasSkeleton = previous != m_HairPhysics.end() ? previous->second->sourceHasSkeleton : node.m_HasSkeletonBone;
    runtime->sourceAnimationEnabled = previous != m_HairPhysics.end() ? previous->second->sourceAnimationEnabled : node.m_AnimationEnabled;
    if (!UniformScale(node.GetTransformMatrix(), runtime->meshScale))
    { error = "HairPhysics requires a positive uniform model scale; bake nonuniform scale into the model"; return false; }
    if (config.guides.empty())
    {
        runtime->status.diagnostic = "Generate guides in the HairPhysics Inspector to configure simulation";
        RemoveHairPhysics(entityGuid);
        m_HairPhysics.emplace(entityGuid, std::move(runtime));
        return true;
    }
    Vans::VansHairSurface surface;
    if (!ReadSurface(&node, surface, error)) return false;
    std::vector<Vans::VansHairVertexInfluence> influences;
    if (!Vans::VansHairGuideBinding::Bind(surface, config.guides, config.rootAtMinimumV, influences, error,
        config.attachments, config.simulation.rootAttachmentFalloff)) return false;
    auto physicalGuides = config.guides;
    for (auto& guide : physicalGuides) for (auto& p : guide.points) p *= runtime->meshScale;
    auto physicalAttachments = config.attachments;
    for (auto& region : physicalAttachments)
    { region.center *= runtime->meshScale; region.cardAnchor *= runtime->meshScale;
        region.radius *= runtime->meshScale; region.falloff *= runtime->meshScale; }
    if (!runtime->simulation.Initialize(physicalGuides, config.simulation, error, physicalAttachments)) return false;
    const auto segmentCount = runtime->simulation.SegmentTransforms().size();
    if (segmentCount > MAX_BONES) { error = "HairPhysics exceeds the existing skinning matrix capacity"; return false; }
    runtime->rootSkin.resize(config.guides.size());
    if (runtime->sourceDeformation.HasValidSkeletalSkinningResources())
    {
        auto& ids = *runtime->sourceDeformation.boneIDBuffer;
        auto& weights = *runtime->sourceDeformation.boneWeightBuffer;
        if (ids.GetBufferSize() < surface.positions.size() * sizeof(VertexBoneID) ||
            weights.GetBufferSize() < surface.positions.size() * sizeof(VertexBoneWeight) || !ids.PersistentMap() || !weights.PersistentMap())
        { error = "HairPhysics cannot read the source mesh skin binding"; return false; }
        for (std::size_t g = 0; g < config.guides.size(); ++g)
        {
            std::size_t nearest = 0;
            float distance = std::numeric_limits<float>::max();
            for (std::size_t v = 0; v < surface.positions.size(); ++v)
            {
                const auto d = surface.positions[v] - config.guides[g].points.front();
                if (glm::dot(d,d) < distance) { distance = glm::dot(d,d); nearest = v; }
            }
            const auto readSkinRow = [&](std::size_t index) {
                VansSkinInfluenceRow row;
                std::memcpy(&row.ids, static_cast<const char*>(ids.GetMappedPtr()) + index * sizeof(row.ids), sizeof(row.ids));
                std::memcpy(&row.values, static_cast<const char*>(weights.GetMappedPtr()) + index * sizeof(row.values), sizeof(row.values));
                return row;
            };
            const auto primary = readSkinRow(nearest);
            const auto tail = nearest + primary.ExtraOffset();
            if (tail >= ids.GetBufferSize()/sizeof(VertexBoneID) || tail >= weights.GetBufferSize()/sizeof(VertexBoneWeight))
            { error = "Hair root skin extension is out of bounds"; return false; }
            const auto extra = primary.ExtraOffset() ? readSkinRow(tail) : VansSkinInfluenceRow{};
            const auto& vertex = runtime->rootSkin[g] = primary.Expand(&extra);
            float weightSum = 0;
            for (std::size_t i = 0; i < MAX_BONE_INFLUENCE; ++i)
            {
                if (!std::isfinite(vertex.weights[i]) || vertex.weights[i] < 0 ||
                    (vertex.weights[i] > 0 && uint32_t(vertex.boneIDs[i]) >= MAX_BONES))
                { error = "Hair root has an invalid source skin influence"; return false; }
                weightSum += vertex.weights[i];
            }
            if (std::abs(weightSum - 1.0f) > 0.001f)
            { error = "Hair root source skin weights must sum to one"; return false; }
        }
    }
    Skeleton skeleton;
    for (std::size_t i = 0; i < segmentCount; ++i)
    {
        BoneInfo bone;
        bone.id = static_cast<int>(i);
        bone.name = "HairSegment" + std::to_string(i);
        bone.guid = entityGuid + ":hair:" + std::to_string(i);
        skeleton.bones.push_back(std::move(bone));
    }
    skeleton.BuildTopologicalOrder();
    auto pose = std::make_unique<VansAnimationNode>("HairPhysics:" + entityGuid);
    pose->SetSkeleton(skeleton);
    pose->SetTransformID(node.m_TransformID);
    if (!pose->SetController(std::make_unique<VansAnimationController>()))
    { error = "HairPhysics deformation pose initialization failed"; return false; }
    std::vector<VertexBoneData> skin(influences.size());
    for (std::size_t v = 0; v < influences.size(); ++v)
        for (std::size_t i = 0; i < 4; ++i)
        { skin[v].boneIDs[i] = static_cast<int>(influences[v].segments[i]); skin[v].weights[i] = influences[v].weights[i]; }
    auto binding = std::make_unique<VansAnimationRenderBinding>();
    auto* device = static_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!binding->Initialize(device->GetLogicDevice(), VansCommandRecordingConfig::MaximumFramesInFlight,
        pose->GetBoneSSBO(), pose->GetName()) || !binding->UploadSkinWeights({skin}, pose->GetName()))
    { error = "HairPhysics deformation buffer creation failed"; return false; }
    binding->SetRenderNodes({&node}, *pose);
    if (!RegisterAnimationRuntime(pose.get(), std::move(binding)))
    { error = "HairPhysics deformation binding registration failed"; return false; }
    runtime->poseNode = pose.release();
    runtime->attachments.resize(config.guides.size());
    runtime->modelPose.resize(segmentCount);
    runtime->status.configured = true;
    runtime->status.guides = static_cast<std::uint32_t>(config.guides.size());
    runtime->status.segments = static_cast<std::uint32_t>(segmentCount);
    for (const auto& influence : influences)
        runtime->status.attachedVertices += influence.attachmentWeight == 1.0f;
    for (std::uint32_t g = 0; g < config.guides.size(); ++g)
        for (std::size_t p = 2; p < config.guides[g].points.size(); ++p)
            runtime->status.attachedPoints += Vans::HairGuideAttachmentWeight(config.guides[g].points[p], config.attachments, g) == 1.0f;
    RemoveHairPhysics(entityGuid);
    m_HairPoseNodes.insert(runtime->poseNode);
    m_HairPhysics.emplace(entityGuid, std::move(runtime));
    return true;
}

void VansScene::RemoveHairPhysics(const std::string& entityGuid)
{
    const auto found = m_HairPhysics.find(entityGuid);
    if (found == m_HairPhysics.end()) return;
    auto& runtime = *found->second;
    Restore(runtime, m_Camera, m_LightManager, m_MaterialManager);
    if (runtime.poseNode)
    {
        m_HairPoseNodes.erase(runtime.poseNode);
        m_AnimationRenderBindings.erase(runtime.poseNode);
        m_AnimationNodes.erase(std::remove(m_AnimationNodes.begin(), m_AnimationNodes.end(), runtime.poseNode), m_AnimationNodes.end());
        delete runtime.poseNode;
    }
    m_HairPhysics.erase(found);
}

VansHairPhysicsStatus VansScene::GetHairPhysicsStatus(const std::string& entityGuid) const
{
    const auto found = m_HairPhysics.find(entityGuid);
    return found == m_HairPhysics.end() ? VansHairPhysicsStatus{} : found->second->status;
}

bool VansScene::SetHairPhysicsPreview(const std::string& entityGuid, bool playing, bool reset)
{
    const auto found = m_HairPhysics.find(entityGuid);
    if (m_LoadMode != VansSceneLoadMode::Editor || found == m_HairPhysics.end() || !found->second->poseNode) return false;
    found->second->status.preview = playing;
    found->second->reset |= reset;
    return true;
}

void VansScene::UpdateHairPhysics(float gameplayDelta, float previewDelta, const Vans::VansWindSample& wind)
{
    if (m_HairPhysics.empty()) return;
    VANS_PROFILE_SCOPE("Hair::Simulate", Vans::ProfileCategory::Physics);
    bool idleForBindingChange = false;
    const auto ensureBindingIdle = [&]()
    {
        if (!idleForBindingChange)
            idleForBindingChange = ExecuteRenderThreadTransaction(std::make_unique<HairBindingBarrier>());
        return idleForBindingChange;
    };
    for (auto& entry : m_HairPhysics)
    {
        auto& r = *entry.second;
        if (!r.poseNode || !r.renderNode) continue;
        const auto restore = [&]()
        {
            if (!r.bound || ensureBindingIdle()) Restore(r, m_Camera, m_LightManager, m_MaterialManager);
            else r.status.diagnostic = "Hair binding transition could not reach the render idle boundary";
            r.status.simulating = false;
        };
        const auto entity = m_RuntimeWorld->Entities().FindByGuid(entry.first);
        const auto component = m_RuntimeWorld->FindComponentOwnedBy(entity, Vans::VansRuntimeComponentType_HairPhysics);
        const bool enabled = m_RuntimeWorld->IsComponentEffectivelyEnabled(component);
        const bool running = enabled && (m_LoadMode == VansSceneLoadMode::Runtime || r.status.preview);
        r.status.simulating = running;
        if (!running) { restore(); r.reset = true; continue; }
        const float dt = m_LoadMode == VansSceneLoadMode::Editor ? previewDelta : gameplayDelta;
        const auto world = r.renderNode->GetTransformMatrix();
        float scale = 0;
        if (!UniformScale(world, scale) || std::abs(scale - r.meshScale) > r.meshScale * 0.001f)
        { restore(); r.status.diagnostic = "Model scale changed; rebuild HairPhysics binding"; continue; }
        for (std::size_t g = 0; g < r.attachments.size(); ++g)
        {
            glm::mat4 skin(1);
            if (r.sourceDeformation.HasValidSkeletalSkinningResources())
            {
                skin = glm::mat4(0);
                const auto& matrices = r.sourceDeformation.poseSource->GetBoneSSBO();
                for (uint32_t i = 0; i < MAX_BONE_INFLUENCE; ++i)
                {
                    const int bone = r.rootSkin[g].boneIDs[i];
                    if (bone >= 0 && bone < static_cast<int>(MAX_BONES)) skin += matrices.boneMatrices[bone] * r.rootSkin[g].weights[i];
                }
            }
            const auto transform = world * skin;
            const auto rotation = glm::mat3_cast(glm::normalize(glm::quat_cast(glm::mat3(transform) / r.meshScale)));
            const auto rest = r.config.guides[g].points.front();
            r.attachments[g] = glm::mat4(rotation);
            r.attachments[g][3] = glm::vec4(glm::vec3(transform * glm::vec4(rest, 1)) - rotation * (rest * r.meshScale), 1);
        }
        std::vector<Vans::VansHairCollisionCapsule> colliders;
        if (r.config.collideWithPhysics)
        {
            VANS_PROFILE_SCOPE("Hair::CaptureCollisionSnapshot", Vans::ProfileCategory::Physics);
            const auto center = glm::vec3(r.attachments.front() * glm::vec4(r.config.guides.front().points.front() * r.meshScale, 1));
            float radius = 0.1f;
            for (std::size_t g = 0; g < r.config.guides.size(); ++g)
                for (const auto& p : r.config.guides[g].points)
                    radius = std::max(radius, glm::length(glm::vec3(r.attachments[g] * glm::vec4(p * r.meshScale,1)) - center));
            if (!r.reset)
                for (const auto& p : r.simulation.Positions()) radius = std::max(radius, glm::length(p - center));
            auto snapshot = VansEngine::VansSecondaryMotionCollisions::Capture(center, radius + 0.25f);
            r.collisionHistory.Resolve(snapshot, dt, r.reset);
            r.status.colliders = static_cast<std::uint32_t>(snapshot.capsules.size());
            r.status.unsupportedColliders = snapshot.unsupportedShapes;
            r.status.colliderBudgetExceeded = snapshot.truncated;
            for (const auto& c : snapshot.capsules)
                colliders.push_back({c.a, c.b, c.previousA, c.previousB, c.radius});
        }
        std::string error;
        {
            VANS_PROFILE_SCOPE("Hair::AdvanceGuides", Vans::ProfileCategory::Physics);
            if (!r.simulation.Advance(dt, r.attachments, colliders, wind, r.reset, error))
            { restore(); r.reset = true; r.status.diagnostic = error; continue; }
        }
        r.reset = false;
        VANS_PROFILE_SCOPE("Hair::PublishPose", Vans::ProfileCategory::Physics);
        const auto inverse = glm::inverse(world);
        const auto restScale = glm::scale(glm::mat4(1), glm::vec3(r.meshScale));
        for (std::size_t i = 0; i < r.modelPose.size(); ++i)
            r.modelPose[i] = inverse * r.simulation.SegmentTransforms()[i] * restScale;
        if (!r.poseNode->GetController()->SubmitExternalModelPose(r.modelPose, r.poseNode->GetSkeleton(),
            0.0f, VansExternalPoseEvaluationMode::DirectFinalPose))
        { restore(); r.status.diagnostic = "HairPhysics could not publish the deformation pose"; continue; }
        if (!r.bound)
        {
            if (!ensureBindingIdle())
            { r.status.simulating = false; r.status.diagnostic = "Hair binding transition could not reach the render idle boundary"; continue; }
            auto& binding = *m_AnimationRenderBindings.at(r.poseNode);
            auto& node = *r.renderNode;
            VansVertexDeformationState deformation;
            deformation.poseSource = r.poseNode;
            deformation.gpuBinding = &binding;
            deformation.boneIDBuffer = &binding.GetBoneIdBuffer(0);
            deformation.boneWeightBuffer = &binding.GetBoneWeightBuffer(0);
            deformation.featureMask = VANS_VERTEX_FEATURE_SKELETAL_SKINNING;
            node.SetVertexDeformationState(deformation);
            node.SetSkeletonBoneEnabled(true);
            node.SetAnimationEnabled(true);
            node.MarkAnimationDescriptorDirty();
            r.bound = true;
        }
        r.status.simulation = r.simulation.Diagnostics();
        r.status.diagnostic.clear();
    }
}
}
