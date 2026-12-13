#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "VansScene.h"

#include "SceneBuild/VansScenePhysicsComponentBuilder.h"

#include "../PhysicsCore/VansPhysics.h"
#include "../PhysicsCore/VansPhysicsNativeAccess.h"
#include "../PhysicsCore/VansPhysicsNode.h"
#include "../SceneRuntime/VansPcgPhysicsInstances.h"
#include "../PhysicsCore/VansPhysicsVehicle.h"

#include "../AssetCore/VansAssetObjectRepository.h"
#include "../ProjectSystem/VansProjectManager.h"
#include "../PhysicsCore/VansCharacterControllerNode.h"
#include "../PhysicsCore/VansCollisionLayerManager.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../AnimationCore/VansAnimationNode.h"
#include "../RuntimeCore/VansFramePhase.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "../EventCore/VansEventBus.h"
#include "../SceneRuntime/VansRuntimeComponentTypes.h"

#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <limits>
#include <glm/gtc/quaternion.hpp>

using namespace physx;
using namespace physx::vehicle2;


namespace
{
VansEngine::VansCharacterControllerNode* ResolveCharacter(Vans::VansRuntimeWorld* world, Vans::VansComponentHandle handle)
{
    if (!world || !world->IsComponentEffectivelyEnabled(handle)) return nullptr;
    auto* storage = world->FindStorage<Vans::VansRuntimeCharacterControllerComponent>(Vans::VansRuntimeComponentType_CharacterController);
    auto* component = storage ? storage->Get(handle) : nullptr;
    return component && component->controllerNode && component->controllerNode->IsEnabled() ? component->controllerNode : nullptr;
}

VansGraphics::VansAnimationNode* ResolveCharacterAnimation(Vans::VansRuntimeWorld* world, Vans::VansComponentHandle handle)
{
    if (!world || !world->IsComponentEffectivelyEnabled(handle)) return nullptr;
    auto* storage = world->FindStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation);
    auto* component = storage ? storage->Get(handle) : nullptr;
    return component && component->animationNode && component->animationNode->IsEnabled() ? component->animationNode : nullptr;
}

std::vector<Vans::VansComponentHandle> CollectCharacters(Vans::VansRuntimeWorld* world)
{
    std::vector<Vans::VansComponentHandle> handles;
    auto* storage = world ? world->FindStorage<Vans::VansRuntimeCharacterControllerComponent>(Vans::VansRuntimeComponentType_CharacterController) : nullptr;
    if (storage)
        for (const auto& header : storage->Headers()) handles.push_back(header.self);
    return handles;
}

Vans::VansComponentHandle FindCharacterAnimation(Vans::VansRuntimeWorld* world, std::uint32_t transformId)
{
    auto* storage = world ? world->FindStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation) : nullptr;
    if (storage)
        for (const auto& header : storage->Headers())
            if (auto* animation = ResolveCharacterAnimation(world,header.self))
                if (animation->GetTransformID() == transformId) return header.self;
    return {};
}

glm::vec3 ToVec3(const std::array<float, 3>& value)
{
    return glm::vec3(value[0], value[1], value[2]);
}

void ApplyBodyType(const std::string& bodyType, VansEngine::PhysicsNodeProperties& properties)
{
    if (bodyType == "static")
        properties.bodyType = VansEngine::PhysicsBodyType::Static;
    else if (bodyType == "dynamic")
        properties.bodyType = VansEngine::PhysicsBodyType::Dynamic;
    else if (bodyType == "kinematic")
        properties.bodyType = VansEngine::PhysicsBodyType::Kinematic;
}

void ApplyColliderType(const std::string& colliderType, VansEngine::PhysicsNodeProperties& properties)
{
    if (colliderType == "box")
        properties.colliderType = VansEngine::PhysicsColliderType::Box;
    else if (colliderType == "sphere")
        properties.colliderType = VansEngine::PhysicsColliderType::Sphere;
    else if (colliderType == "capsule")
        properties.colliderType = VansEngine::PhysicsColliderType::Capsule;
    else if (colliderType == "mesh")
        properties.colliderType = VansEngine::PhysicsColliderType::Mesh;
    else if (colliderType == "convex")
        properties.colliderType = VansEngine::PhysicsColliderType::ConvexMesh;
}

}

// ===========================================================================
// Vehicle initialization
// ===========================================================================

VansEngine::VansPhysicsVehicle* VansGraphics::VansScene::BuildVehicleRuntime(
    const glm::vec3& position,
    const std::string& bodyRenderNodeName, uint32_t bodyTransformID,
    const VansEngine::VansVehicleTuning& tuning,
    std::vector<std::vector<VansEngine::VansVehicleVisualBinding>> wheelVisualBindings,
    std::string& error)
{
    error.clear();
    auto& physicsSystem = VansEngine::VansPhysicsSystem::GetInstance();
    std::lock_guard<std::mutex> lock(physicsSystem.GetSimulationMutex());
    if (m_Vehicle)
    {
        error = "Scene already owns a vehicle runtime";
        return nullptr;
    }
    if (!tuning.IsValid(error))
        return nullptr;

    auto vehicle = std::make_unique<VansEngine::VansPhysicsVehicle>();
    vehicle->SetTuning(tuning);
    vehicle->SetBodyRenderNodeName(bodyRenderNodeName);
    vehicle->SetBodyTransformID(bodyTransformID);
    vehicle->SetWheelVisualBindings(std::move(wheelVisualBindings));

    const PxVec3 upAxis = tuning.BuildFrame().getVrtAxis();
    const PxVec3 startPosition(position.x, position.y, position.z);
    PxQuat startRotation(PxIdentity);
    if (Vans::VansTransformStore::IsAllocated(bodyTransformID))
    {
        const glm::vec3 rotationDegrees = Vans::VansTransformStore::Read(bodyTransformID).m_Rotation;
        const glm::quat rotation = glm::normalize(glm::quat(glm::radians(rotationDegrees)));
        startRotation = PxQuat(rotation.x, rotation.y, rotation.z, rotation.w);
    }
    PxTransform startPose(startPosition + upAxis * tuning.startHeightOffset, startRotation);

    if (!vehicle->Initialize(&physicsSystem, startPose, error))
        return nullptr;

    m_Vehicle = vehicle.release();
    return m_Vehicle;
}

bool VansGraphics::VansScene::BindVehicleActivation(VansScriptVehicleComponent& facade)
{
    const auto component = m_RuntimeWorld->FindComponentByGuid(
        facade.m_ComponentGuid, Vans::VansRuntimeComponentType_Vehicle);
    const auto* initial = m_RuntimeWorld->GetComponentHeader(component);
    if (!initial || !facade.m_Vehicle->SetSimulationEnabled(initial->effectiveEnabled))
        return false;

    facade.MirrorRuntimeEnabledState(initial->selfEnabled, initial->effectiveEnabled);
    m_RuntimeWorld->SetPostCommitObserver(
        [&facade, component, requested = initial->effectiveEnabled](const Vans::VansRuntimeWorld& world) mutable
        {
            const auto* header = world.GetComponentHeader(component);
            const bool effective = header && header->effectiveEnabled;
            if (requested != effective)
            {
                requested = effective;
                if (!facade.m_Vehicle->SetSimulationEnabled(effective))
                    VANS_LOG_ERROR("[Vehicle] PhysX rejected participation change for component " << facade.m_ComponentGuid);
            }
            facade.MirrorRuntimeEnabledState(header && header->selfEnabled, facade.m_Vehicle->IsSimulationEnabled());
        });
    return true;
}

void VansGraphics::VansScene::RegisterPhysicsNode(VansEngine::VansPhysicsNode* physicsNode)
{
    if (physicsNode)
        m_PhysicsNodes.push_back(physicsNode);
}

void VansGraphics::VansScene::RegisterCharacterControllerNode(VansEngine::VansCharacterControllerNode* controllerNode)
{
    if (controllerNode)
        m_CharControllerNodes.push_back(controllerNode);
}

// ===========================================================================
// Physics node creation from typed scene component config
// ===========================================================================

// ===========================================================================
// Single physics node creation
// ===========================================================================

std::unique_ptr<VansEngine::VansPhysicsNode>
VansGraphics::VansScenePhysicsComponentBuilder::CreatePhysicsNode(
    VansScene& scene,
	const Vans::VansScenePhysicsNodeConfig& config,
    VansRenderNode* associatedRenderNode,
	uint32_t standaloneTransformID,
	std::string& error)
{
    using namespace VansEngine;

    PhysicsNodeProperties properties;
    if (!config.validationError.empty()) { error=config.validationError; return {}; }
    properties.hinge=config.hinge;

    if (config.enabled)
        properties.enabled = *config.enabled;
    
    if (config.bodyType)
        ApplyBodyType(*config.bodyType, properties);
    if (config.colliderType)
        ApplyColliderType(*config.colliderType, properties);

    if (config.mass)
        properties.mass = *config.mass;
    if (config.useMeshCollider)
        properties.useMeshCollider = *config.useMeshCollider;
    if (config.useConvexDecomposition)
        properties.useConvexDecomposition = *config.useConvexDecomposition;

    if (config.material)
    {
        if (config.material->staticFriction)
            properties.material.staticFriction = *config.material->staticFriction;
        if (config.material->dynamicFriction)
            properties.material.dynamicFriction = *config.material->dynamicFriction;
        if (config.material->restitution)
            properties.material.restitution = *config.material->restitution;
    }

    if (config.boxExtents)
        properties.boxExtents = ToVec3(*config.boxExtents);
    if (config.shapeOffset)
        properties.shapeOffset = ToVec3(*config.shapeOffset);
    if (config.colliderOffset)
        properties.shapeOffset = ToVec3(*config.colliderOffset);
    if (config.sphereRadius)
        properties.sphereRadius = *config.sphereRadius;
    if (config.capsuleRadius)
        properties.capsuleRadius = *config.capsuleRadius;
    if (config.capsuleHalfHeight)
        properties.capsuleHalfHeight = *config.capsuleHalfHeight;

    // 解析碰撞 Layer
    if (config.layer)
        properties.layerName = *config.layer;
    int physicsLayerIndex = -1;
    if (!VansEngine::VansCollisionLayerManager::Get().TryGetLayerIndex(
        properties.layerName, physicsLayerIndex))
    {
        error = "Physics component references unknown collision layer '" +
            properties.layerName + "'";
        return {};
    }

    // 解析 Trigger 标志
    if (config.isTrigger)
        properties.isTrigger = *config.isTrigger;
    if (config.secondaryMotionProxy)
        properties.secondaryMotionProxy = *config.secondaryMotionProxy;
    if (config.canCharacterStepUp)
        properties.canCharacterStepUp = *config.canCharacterStepUp;
    if (config.hitRegion)
        properties.hitRegion = *config.hitRegion;

	if (associatedRenderNode == nullptr && standaloneTransformID == UINT32_MAX)
    {
		error = "Physics component requires an entity transform";
		return {};
    }

	uint32_t transformID = associatedRenderNode ? associatedRenderNode->m_TransformID : standaloneTransformID;

    // Get mesh reference if needed
    VansMesh* mesh = nullptr;
    if (properties.useMeshCollider && config.mesh)
    {
        std::string meshName = *config.mesh;
        mesh = static_cast<VansMesh*>(scene.FindMeshAsset(meshName));
        if (!mesh)
        {
            VANS_LOG_ERROR("[VansScene] Mesh collider source not found for physics node '"
                << config.name.value_or(std::string{})
                << "': mesh='" << meshName << "'");
        }
    }

	auto physicsNode = std::make_unique<VansPhysicsNode>();
	if (config.name)
		physicsNode->SetName(*config.name);
	std::shared_ptr<const Vans::VansTriangleMeshData> collisionData;
	if (mesh && properties.useMeshCollider &&
		(properties.colliderType == PhysicsColliderType::Mesh || properties.colliderType == PhysicsColliderType::ConvexMesh))
	{
		std::string detail;
		if (!mesh->CaptureTriangleMeshData((std::numeric_limits<std::uint64_t>::max)(), collisionData, detail))
			VANS_LOG_WARN("[PhysX] Mesh collider source '" << mesh->m_AssetName
			<< "' for node '" << physicsNode->GetName() << "' is invalid: " << detail);
	}
    physicsNode->Initialize(properties, transformID, collisionData);
	if (properties.enabled && (!physicsNode->IsEnabled() || !physicsNode->HasActor()))
	{
		error = "Physics runtime initialization failed for component '" +
			physicsNode->GetName() + "'";
		return {};
	}
    return physicsNode;
}

// ===========================================================================
// Physics → render transform synchronization
// ===========================================================================

void VansGraphics::VansScene::UpdatePhysicsTransforms()
{
	VANS_ASSERT_MAIN_THREAD();
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GameLogic);
    if(m_PcgPhysicsInstances) m_PcgPhysicsInstances->SynchronizeLifecycle();

    using namespace VansEngine;
    
    // Get physics system
    VansPhysicsSystem& physics = VansPhysicsSystem::GetInstance();
    
    {
    // 1. Acquire the simulation lock FIRST
    // This blocks if the simulation thread is currently inside its update loop (simulate -> fetchResults)
    // Once we have this lock, we know the simulation thread is waiting or sleeping, and NOT writing to the scene.
    // Use std::lock_guard or std::unique_lock with the mutex
    std::unique_lock<std::mutex> simLock(physics.GetSimulationMutex(), std::defer_lock);
    {
        VANS_PROFILE_WAIT("Physics::WaitSimulationLock.SyncRigidBodies");
        simLock.lock();
    }
    VANS_PROFILE_SCOPE("Physics::SyncRigidBodiesLocked", Vans::ProfileCategory::Physics);

    PxScene* scene = VansPhysicsNativeAccess::Scene(physics);
    if (!scene)
        return;
    
    // 2. Sync editor / script transform changes back into PhysX first.
    // This is required for gizmo-driven kinematic movement.
    {
        VANS_PROFILE_SCOPE("Physics::PushAuthoredTransforms", Vans::ProfileCategory::Physics);
        PxSceneWriteLock scopedWriteLock(*scene);

        for (auto* physicsNode : m_PhysicsNodes)
        {
            if (!physicsNode || !physicsNode->IsEnabled())
                continue;

            uint32_t transformID = physicsNode->GetTransformID();
            if (!Vans::VansTransformStore::IsDirty(transformID))
                continue;

            const auto& properties = physicsNode->GetProperties();
			// Dynamic bodies are simulation-driven. Static editor geometry and
			// kinematic/trigger bodies receive authored transform changes.
			if (properties.bodyType == PhysicsBodyType::Dynamic && !properties.isTrigger)
                continue;

            // const Vans::VansTransform& transformData = Vans::VansTransformStore::Read(transformID);
            // VANS_LOG("[PhysX Sync] Push transform -> physics: tid=" << transformID
            //          << " pos=(" << transformData.m_Position.x << ", " << transformData.m_Position.y << ", " << transformData.m_Position.z << ")"
            //          << " rot=(" << transformData.m_Rotation.x << ", " << transformData.m_Rotation.y << ", " << transformData.m_Rotation.z << ")"
            //          << " bodyType=" << static_cast<int>(properties.bodyType)
            //          << " isTrigger=" << properties.isTrigger);

            physicsNode->SyncActorFromTransformLocked();
        }
    }

    // 3. Read back physics simulation results into render transforms.
    VANS_PROFILE_SCOPE("Physics::ReadbackTransforms", Vans::ProfileCategory::Physics);
    PxSceneReadLock scopedLock(*scene);

    // Update all physics nodes from physics simulation
    for (auto* physicsNode : m_PhysicsNodes)
    {
        if (physicsNode && physicsNode->IsEnabled())
        {
            if (physicsNode->SyncTransformFromActorLocked())
            {
                // Record the transform ID if it has changed
                uint32_t transformID = physicsNode->GetTransformID();
                if (transformID != 0) // Invalid ID check
                {
					Vans::VansTransformStore::MarkDirty(transformID);
					// Physics publishes world space; import it before resolving a parented body and its children.
					m_TransformGraph.MarkWorldDirty(transformID);
                }
            }
        }
    }

    // ── Update vehicle render node transforms ────────────────────────────────
    if (m_Vehicle && m_Vehicle->IsSimulationEnabled())
    {
        // Helper: convert PxQuat to Euler angles in degrees for Vans::VansTransform
        auto PxQuatToEulerDeg = [](const PxQuat& q) -> glm::vec3
        {
            glm::quat gq(q.w, q.x, q.y, q.z);
            return glm::degrees(glm::eulerAngles(gq));
        };

        auto writeTransform = [&](uint32_t transformID, const PxTransform& pose, const PxVec3& pivotLocal = PxVec3(0.0f))
        {
            if (!Vans::VansTransformStore::IsAllocated(transformID))
                return false;

            Vans::VansTransform t = Vans::VansTransformStore::Read(transformID);
            const PxVec3 correctedPosition = pose.p - pose.q.rotate(pivotLocal);
            t.m_Position = glm::vec3(correctedPosition.x, correctedPosition.y, correctedPosition.z);
            t.m_Rotation = PxQuatToEulerDeg(pose.q);
            Vans::VansTransformStore::Write(transformID, t);
            Vans::VansTransformStore::MarkDirty(transformID);
			m_TransformGraph.MarkWorldDirty(transformID);
            return true;
        };

        // Update car body object transform. Fall back to the legacy render node binding.
        const PxTransform bodyPose = m_Vehicle->GetTransform();
        if (!writeTransform(m_Vehicle->GetBodyTransformID(), bodyPose))
        {
            const std::string& bodyNodeName = m_Vehicle->GetBodyRenderNodeName();
            if (!bodyNodeName.empty())
            {
                VansRenderNode* bodyNode = FindRenderNodeByName(bodyNodeName);
                if (bodyNode)
                    writeTransform(bodyNode->m_TransformID, bodyPose);
            }
        }

        const auto& wheelVisualBindings = m_Vehicle->GetWheelVisualBindings();
        for (uint32_t wheel = 0; wheel < wheelVisualBindings.size(); ++wheel)
        {
            const PxTransform pose = m_Vehicle->GetWheelVisualWorldPose(wheel);
            for (const auto& binding : wheelVisualBindings[wheel])
                writeTransform(binding.transformID, pose, binding.pivotLocal);
        }
    }
    } // Release the PhysX scene and simulation locks before hierarchy work.
    // Publish the same physics sample to attached actors and target anchors
    // before scripts/animation read them. Resolving only after animation mixed
    // the new chassis pose with last frame's driver pose and overshot IK targets.
    {
        VANS_PROFILE_SCOPE("Transform::ResolveAfterPhysics", Vans::ProfileCategory::Physics);
        m_TransformGraph.Resolve();
    }
}

// ===========================================================================
// Character Controller transform update
// ===========================================================================

void VansGraphics::VansScene::PrepareCharacterLocomotion(float deltaTime)
{
	VANS_ASSERT_MAIN_THREAD();
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::GameLogic);
	m_DeferredCharacterAnimations.clear();
	for (const auto handle : CollectCharacters(m_RuntimeWorld.get()))
	{
		auto* cct = ResolveCharacter(m_RuntimeWorld.get(),handle);
		if (!cct)
			continue;
		const auto animationHandle = FindCharacterAnimation(m_RuntimeWorld.get(),cct->GetTransformID());
		auto* animation = ResolveCharacterAnimation(m_RuntimeWorld.get(),animationHandle);

		Vans::VansCharacterMotionSettings motionSettings;
		VansAnimationController* controller =
			animation ? animation->GetCharacterMotionController() : nullptr;
		const bool hasConfiguredMotionModel =
			(animation && animation->TryGetCharacterMotionSettings(motionSettings)) ||
			(controller && controller->TryGetCharacterMotionSettings(motionSettings));

		bool animationRoutesOwnerMotion = animation && controller &&
			animation->IsRootMotionEnabled() &&
			controller->ShouldApplyRootMotionToOwner();
		if (!cct->HasMotionIntent() && !animationRoutesOwnerMotion)
			continue;

		// 未配置独立运动模型的普通 Animation Graph 保持原有的全量 Root
		// Motion 语义；配置了运动模型时仍遵守 Capsule/RootMotion/Hybrid 策略。
		// 这使 Root Motion 能力与 Motion Matching 的存在完全解耦。
		glm::vec3 animationToWorldScale(motionSettings.rootMotionToWorldScale);
		if (!hasConfiguredMotionModel && animationRoutesOwnerMotion)
		{
			motionSettings.driveMode = Vans::VansLocomotionDriveMode::RootMotion;
			if (Vans::VansTransformStore::IsAllocated(cct->GetTransformID()))
				animationToWorldScale =
					Vans::VansTransformStore::Read(cct->GetTransformID()).m_Scale;
		}

		cct->PrepareLocomotion(deltaTime, motionSettings);
		// 同步脚本回调可能停用或销毁组件，重新验证 generation 后再访问节点。
		cct = ResolveCharacter(m_RuntimeWorld.get(),handle);
		if (!cct) continue;
		animation = ResolveCharacterAnimation(m_RuntimeWorld.get(),animationHandle);
		controller = animation ? animation->GetCharacterMotionController() : nullptr;
		animationRoutesOwnerMotion = animation && controller && animation->IsRootMotionEnabled() &&
			controller->ShouldApplyRootMotionToOwner();
		bool rootMotionValid = false;
		bool rootMotionPreferred = false;
		bool motionMatchingUsed = false;
		glm::vec3 rootDelta(0.0f);
		glm::quat rootRotation(1.0f, 0.0f, 0.0f, 0.0f);
		const bool activeSlotRootMotion = animationRoutesOwnerMotion && controller &&
			motionSettings.slotRootMotionOverridesCapsule && controller->HasActiveRootMotionSlot();
		if (animation && controller && motionSettings.driveMode == Vans::VansLocomotionDriveMode::Capsule &&
			!controller->IsMotionMatchingConfigured() && !activeSlotRootMotion)
		{
			// An in-place Capsule graph has no animation displacement dependency. Evaluate
			// once, after collision resolution and movement-result script callbacks.
			m_DeferredCharacterAnimations.push_back({ handle, animationHandle, deltaTime });
		}
		else if (animation && controller)
		{
			// Root/Hybrid motion and Motion Matching consume the prepared trajectory
			// before collision submission, preserving their existing search/root clocks.
			animation->PrepareCharacterMotionFrame(deltaTime, cct->GetTrajectory());
			rootDelta = animation->GetRootMotionDelta();
			rootRotation = animation->GetRootRotationDelta();
			rootMotionValid = animationRoutesOwnerMotion && animation->HasRootMotionDelta();
			if (activeSlotRootMotion)
			{
				// Slot 覆盖 Capsule 时消费单一播放请求的原始增量，不能乘姿态淡入权重。
				const auto slotRoot=controller->GetSlotRootMotionDelta();
				rootDelta=slotRoot.translation;rootRotation=slotRoot.rotation;
				rootMotionValid=animationRoutesOwnerMotion && slotRoot.valid;
			}
			rootMotionPreferred = controller->CharacterMotionPrefersRootMotion();
			motionMatchingUsed = controller->IsMotionMatchingUsedThisFrame();
			if (hasConfiguredMotionModel && !controller->IsMotionMatchingConfigured())
				rootMotionPreferred = true;
			// Keep this evaluated interval even if a notify stops/replaces its
			// controller. Callbacks run outside the physics mutex and can destroy
			// or disable the CharacterController, as in UE TickCharacterPose.
			if (auto* scripts = VansScriptContext::GetInstance(); scripts && scripts->GetScene() == this)
				scripts->PublishAnimationEvents({animation});
			cct = ResolveCharacter(m_RuntimeWorld.get(),handle);
			if (!cct) continue;
		}
		const Vans::VansLocomotionAuthority authority = Vans::SelectLocomotionAuthority(
			motionSettings, rootMotionValid, motionMatchingUsed, rootMotionPreferred,activeSlotRootMotion);
		cct->ResolveLocomotion(
			rootDelta, rootRotation, rootMotionValid, authority,
			motionSettings, animationToWorldScale);
	}
}

void VansGraphics::VansScene::SyncAnimatedHurtBodies()
{
	VANS_ASSERT_MAIN_THREAD();
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderPrep);
    auto& physics = VansEngine::VansPhysicsSystem::GetInstance();
    std::unique_lock<std::mutex> lock(physics.GetSimulationMutex(), std::defer_lock);
    {
        VANS_PROFILE_WAIT("Physics::WaitSimulationLock.AnimatedHurtBodies");
        lock.lock();
    }
    VANS_PROFILE_SCOPE("Physics::SyncAnimatedHurtBodiesLocked", Vans::ProfileCategory::Physics);
    PxScene* scene = VansEngine::VansPhysicsNativeAccess::Scene(physics);
    if (!scene) return;
    PxSceneWriteLock sceneLock(*scene);
    // CCT 根和动画最终姿态均已完成；同根受击体也要同步，不能只处理 Socket 后代。
    // 区域触发体已启用 kinematic-target queries，后续查询消费当前提交的姿态。
    for (auto* node : m_PhysicsNodes)
    {
        if (!node || !node->IsEnabled()) continue;
        const auto& properties = node->GetProperties();
        if ((!properties.hitRegion.empty() || properties.secondaryMotionProxy) &&
            (m_TransformGraph.HasParent(node->GetTransformID()) ||
                properties.bodyType == VansEngine::PhysicsBodyType::Kinematic || properties.isTrigger))
            node->SyncActorFromTransformLocked();
    }
}

void VansGraphics::VansScene::UpdateCharControllerTransforms()
{
	VANS_ASSERT_MAIN_THREAD();
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GameLogic);

    using namespace VansEngine;

    if (m_CharControllerNodes.empty()) return;

    // 在 SimulationMutex 保护下提交 PxController::move() 并同步 Transform
    VansPhysicsSystem& physics = VansPhysicsSystem::GetInstance();
    m_CharacterMovementResults.clear();
    for (const auto handle : CollectCharacters(m_RuntimeWorld.get()))
    {
        while (auto* node = ResolveCharacter(m_RuntimeWorld.get(),handle))
        {
            VansCharacterMotionFlushResult result;
            {
                std::unique_lock<std::mutex> simLock(physics.GetSimulationMutex(), std::defer_lock);
                {
                    VANS_PROFILE_WAIT("Physics::WaitSimulationLock.CharacterMove");
                    simLock.lock();
                }
                VANS_PROFILE_SCOPE("Physics::CharacterMoveLocked", Vans::ProfileCategory::Physics);
                result = node->FlushMoveAndSync();
            }
            if (result.movement) m_CharacterMovementResults.push_back({handle,*result.movement});
            if (!result.landed) break;
            Vans::VansEventBus::Get().PublishNow(*result.landed);
        }
    }
    for (const auto& result : m_CharacterMovementResults)
        if (ResolveCharacter(m_RuntimeWorld.get(),result.controller))
            Vans::VansEventBus::Get().PublishNow(result.event);
    auto deferredAnimations = std::move(m_DeferredCharacterAnimations);
    for (const auto& pending : deferredAnimations)
    {
        auto* controller = ResolveCharacter(m_RuntimeWorld.get(),pending.controller);
        auto* animation = ResolveCharacterAnimation(m_RuntimeWorld.get(),pending.animation);
        if (controller && animation)
        {
            animation->PrepareCharacterMotionFrame(pending.deltaTime,controller->GetTrajectory());
			if (auto* scripts = VansScriptContext::GetInstance(); scripts && scripts->GetScene() == this)
				scripts->PublishAnimationEvents({animation});
		}
    }
    deferredAnimations.clear();
    if (m_DeferredCharacterAnimations.empty())
        m_DeferredCharacterAnimations = std::move(deferredAnimations);
    m_CharacterMovementResults.clear();
}

// ===========================================================================
// Create a single CharacterController from typed scene component config
// ===========================================================================

std::unique_ptr<VansEngine::VansCharacterControllerNode>
VansGraphics::VansScenePhysicsComponentBuilder::CreateCharacterControllerNode(
    const Vans::VansSceneCharacterControllerConfig& config,
    VansRenderNode* associatedRenderNode,
	uint32_t standaloneTransformID,
	std::string& error)
{
    using namespace VansEngine;

    CharControllerProperties props;

    if (config.radius)
        props.m_Radius = *config.radius;
    if (config.height)
        props.m_Height = *config.height;
    if (config.slopeLimit)
        props.m_SlopeLimit = *config.slopeLimit;
    if (config.stepOffset)
        props.m_StepOffset = *config.stepOffset;
    if (config.perchRadiusThreshold)
        props.m_PerchRadiusThreshold = *config.perchRadiusThreshold;
    if (config.perchAdditionalHeight)
        props.m_PerchAdditionalHeight = *config.perchAdditionalHeight;
    if (config.penetrationPullbackDistance)
        props.m_PenetrationPullbackDistance = *config.penetrationPullbackDistance;
    if (config.penetrationOverlapInflation)
        props.m_PenetrationOverlapInflation = *config.penetrationOverlapInflation;
    if (config.maxDepenetrationWithGeometry)
        props.m_MaxDepenetrationWithGeometry = *config.maxDepenetrationWithGeometry;
    if (config.maxDepenetrationWithCharacters)
        props.m_MaxDepenetrationWithCharacters = *config.maxDepenetrationWithCharacters;
    if (config.useImpactBodyVelocity)
        props.m_UseImpactBodyVelocity = *config.useImpactBodyVelocity;
    if (config.maintainHorizontalGroundVelocity)
        props.m_MaintainHorizontalGroundVelocity = *config.maintainHorizontalGroundVelocity;
    if (config.canWalkOffLedges)
        props.m_CanWalkOffLedges = *config.canWalkOffLedges;
    if (config.canWalkOffLedgesWhenCrouching)
        props.m_CanWalkOffLedgesWhenCrouching = *config.canWalkOffLedgesWhenCrouching;
    if (config.ledgeCheckThreshold)
        props.m_LedgeCheckThreshold = *config.ledgeCheckThreshold;
    if (config.followMovementBaseRotation)
        props.m_FollowMovementBaseRotation = *config.followMovementBaseRotation;
    if (config.impartMovementBaseVelocityX)
        props.m_ImpartMovementBaseVelocityX = *config.impartMovementBaseVelocityX;
    if (config.impartMovementBaseVelocityY)
        props.m_ImpartMovementBaseVelocityY = *config.impartMovementBaseVelocityY;
    if (config.impartMovementBaseVelocityZ)
        props.m_ImpartMovementBaseVelocityZ = *config.impartMovementBaseVelocityZ;
    if (config.impartMovementBaseAngularVelocity)
        props.m_ImpartMovementBaseAngularVelocity = *config.impartMovementBaseAngularVelocity;
    if (config.contactOffset)
        props.m_ContactOffset = *config.contactOffset;
    if (config.layer)
        props.m_LayerName  = *config.layer;
    int controllerLayerIndex = -1;
    if (!VansCollisionLayerManager::Get().TryGetLayerIndex(
        props.m_LayerName, controllerLayerIndex))
    {
        error = "CharacterController references unknown collision layer '" +
            props.m_LayerName + "'";
        return {};
    }
    if (config.climbingMode)
    {
        std::string cm = *config.climbingMode;
        props.m_ClimbingMode = (cm == "constrained")
            ? VansCharacterClimbingMode::Constrained
            : VansCharacterClimbingMode::Easy;
    }
    if (config.positionOffset)
        props.m_PositionOffset = ToVec3(*config.positionOffset);

    // 解析初始位置
    uint32_t transformID = 0;
    glm::vec3 spawnPos(0.0f);
    if (associatedRenderNode)
    {
        transformID = associatedRenderNode->m_TransformID;
        const Vans::VansTransform& t = Vans::VansTransformStore::Read(transformID);
        spawnPos = t.m_Position + props.m_PositionOffset;
    }
    else if (standaloneTransformID != UINT32_MAX)
    {
        transformID = standaloneTransformID;
        const Vans::VansTransform& t = Vans::VansTransformStore::Read(transformID);
        spawnPos = t.m_Position + props.m_PositionOffset;
    }

	auto node = std::make_unique<VansCharacterControllerNode>();
    if (!node->Initialize(props, transformID, spawnPos))
    {
		error = "CharacterController runtime initialization failed";
		return {};
    }

    // ── 延迟绑定标志：ragdoll 在第二阶段加载，先记录意图 ──────────────
    if (config.followRagdoll.value_or(false))
    {
        std::string bone = config.followRagdollBone.value_or("pelvis");
        node->SetPendingFollowRagdoll(true, bone);
    }

    return node;
}

// ===========================================================================
