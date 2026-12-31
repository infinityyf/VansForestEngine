#pragma once
#include "../PluginCore/VansPluginHost.h"
#include "../AudioCore/VansAudioOcclusion.h"
#include "../AudioCore/VansAudioDirectionality.h"
#include "../AudioCore/VansAudioReverbPreset.h"
#include "../AudioCore/VansAudioSourceBinding.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "VansScriptTypes.h"

#include "../EventCore/VansEventConnection.h"
#include "../PhysicsCore/VansPhysicsEvents.h"
#include "../PhysicsCore/VansRagdollSystem.h"
#include "../ParticleCore/VansParticleAsset.h"
#include "../ParticleCore/VansParticleManager.h"
#include "../RuntimeUI/Public/VansUIRuntimeHandles.h"
#include "../SceneRuntime/VansRuntimeHandle.h"
#include "../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../SceneCore/VansSceneSparseVolumeConfig.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

extern "C"
{
#include <lua.h>
#include <lauxlib.h>
}

class VansScriptObject;
class VansLuaScriptComponent;
struct VansLuaEntryChunk;

namespace VansGraphics
{
class VansAnimationNode;
struct VansAnimationEventSample;
class VansCamera;
class VansLightManager;
class VansMaterialManager;
class VansRenderNode;
class VansMesh;
class VansScene;
}

namespace VansEngine
{
class VansAudioManager;
class VansAudioNode;
class VansCharacterControllerNode;
class VansPhysicsNode;
class VansPhysicsVehicle;
}

enum class VansScriptLightIndexKind : std::uint8_t
{
	Directional,
	Point,
	Spot,
	Rect
};

enum class VansLuaScriptState : std::uint8_t
{
	Unloaded,
	Loading,
	Active,
	Disabled,
	Faulted,
	Destroyed
};

class VansScriptComponent
{
public:
	std::string m_ComponentName;
	std::string m_ComponentGuid;
	bool m_Enabled = true;

	virtual ~VansScriptComponent() = default;

	virtual void SetEnabled(bool enabled);
	bool IsEnabled() const { return m_Enabled; }
	bool IsEffectivelyEnabled() const { return m_EffectiveEnabled; }
	virtual void MirrorRuntimeEnabledState(bool selfEnabled, bool effectiveEnabled);
	void ApplyOwnerActive(bool active);
	void ApplyEnabledState(bool selfEnabled, bool effectiveEnabled);
	void Destroy();
	virtual void RebindSceneLightIndex(
		VansScriptLightIndexKind kind,
		int oldIndex,
		int newIndex) {}

protected:
	virtual void OnEnable() {}
	virtual void OnDisable() {}
	virtual void OnDestroy() {}

private:
	bool m_OwnerActive = true;
	bool m_EffectiveEnabled = true;
	bool m_Destroyed = false;
};

class VansScriptObject
{
public:
	std::string m_EntityGuid;
	std::string m_ObjectName;
	// 该实体直接来源的模型资产。普通 ModelRenderer 与 MultiMeshRoot
	// 都在场景构建时写入，工具不需要反查渲染节点或子实体。
	std::string m_ModelAssetGuid;
	std::uint32_t m_TransformID = 0;
	bool m_OwnsTransform = false;
	bool m_Active = true;

	void SetActive(bool active, bool hierarchyActive);
	bool IsActive() const { return m_Active; }
	void AddComponent(VansScriptComponent* comp);
    bool RemoveComponent(VansScriptComponent* comp);
	VansScriptComponent* FindComponentByGuid(const std::string& guid) const;
    const std::vector<VansScriptComponent*>& GetComponents() const { return m_Components; }
    // Scene 拥有此对象，且其成员关系版本在对象销毁后才退役；只在 Main 访问。
    void BindComponentMembershipRevision(std::uint64_t& revision) { m_ComponentMembershipRevision=&revision; }

	std::uint32_t ReleaseOwnedTransform();

	template<typename T>
	T* GetComponent() const
	{
		for (auto* comp : m_Components)
		{
			if (auto* casted = dynamic_cast<T*>(comp))
				return casted;
		}
		return nullptr;
	}

	~VansScriptObject();
private:
    std::vector<VansScriptComponent*> m_Components;
    std::uint64_t* m_ComponentMembershipRevision=nullptr;
};

class VansScriptRenderComponent : public VansScriptComponent
{
public:
	VansGraphics::VansRenderNode* m_RenderNode = nullptr;
	std::vector<VansGraphics::VansRenderNode*> m_RenderNodes;
protected:
	void OnEnable() override;
	void OnDisable() override;
};

// LODGroup 是场景作者组件；它只保存已加载的视觉 Mesh 绑定和选择历史。
// 源 RenderNode::m_Mesh 不会被替换，物理与加速结构继续使用源几何。
class VansScriptLodGroupComponent : public VansScriptComponent
{
public:
	std::vector<VansGraphics::VansRenderNode*> m_RenderNodes;
	std::vector<float> m_LevelErrors;
	std::vector<float> m_LevelScreenHeights;
	std::string m_SelectionMode = "autoScreenError";
	float m_PixelErrorBudget = 1.0f;
	float m_QualityBias = 1.0f;
	float m_Hysteresis = 0.1f;
	std::int32_t m_PreviousLevel = -1;
};

class VansScriptPhysicsComponent : public VansScriptComponent
{
public:
	VansEngine::VansPhysicsNode* m_PhysicsNode = nullptr;
protected:
	void OnEnable() override;
	void OnDisable() override;
};

class VansScriptClothComponent : public VansScriptComponent {};

class VansScriptVehicleComponent : public VansScriptComponent
{
public:
	VansEngine::VansPhysicsVehicle* m_Vehicle = nullptr;
};

class VansScriptAnimationComponent : public VansScriptComponent
{
public:
	VansGraphics::VansAnimationNode* m_AnimNode = nullptr;
protected:
	void OnEnable() override;
	void OnDisable() override;
};

class VansScriptRagdollComponent : public VansScriptComponent
{
public:
	VansScriptRagdollComponent();
	VansGraphics::VansAnimationNode* m_AnimNode = nullptr;
	VansEngine::RagdollDriveMode m_InitialDriveMode = VansEngine::RagdollDriveMode::Animation;
	std::string m_ProfileAssetGuid;
	std::string m_ProfileName;
	int m_ConfiguredBodyCount = 0;
	int m_ConfiguredJointCount = 0;
	std::shared_ptr<const VansEngine::RagdollProfile> m_Profile;
	float m_BlendWeight = 0.f;

	Vans::VansRagdollKey GetRagdollKey() const;
	void SetDriveMode(int mode);
	void SetDriveModeWithVelocity(int mode, float vx, float vy, float vz);
	int GetDriveMode() const;
	void SetBlendWeight(float weight);
	float GetBlendWeight() const;
	bool HasRuntimeRagdoll() const;
	int GetRuntimeBodyCount() const;
	int GetRuntimeJointCount() const;
	void ApplyImpulse(const std::string& boneName, float ix, float iy, float iz);
	bool AddLinearVelocity(const glm::vec3& delta);
	bool AddVelocityAtPosition(const std::string& boneName, const glm::vec3& velocityDelta,
		const glm::vec3& worldPosition, float maxAngularVelocityDelta);

protected:
	void OnEnable() override;
	void OnDisable() override;
};

class VansScriptCharacterControllerComponent : public VansScriptComponent
{
public:
	VansScriptCharacterControllerComponent();
	VansEngine::VansCharacterControllerNode* m_ControllerNode = nullptr;
	bool m_ScriptMovementBlockOwned = false;
	void BindFollowRagdoll(VansScriptRagdollComponent* ragdollComp, const std::string& rootBone = "pelvis");
	void ClearFollowRagdoll();
	bool IsFollowRagdollEnabled() const;
protected:
	void OnEnable() override;
	void OnDisable() override;
};

class VansScriptDirectionalLightComponent : public VansScriptComponent
{
public:
	VansScriptDirectionalLightComponent() { m_ComponentName = "DirectionalLight"; }
	VansGraphics::VansLightManager* m_LightManager = nullptr;
	int m_LightIndex = -1;
	void RebindSceneLightIndex(
		VansScriptLightIndexKind kind,
		int oldIndex,
		int newIndex) override;
};

class VansScriptPointLightComponent : public VansScriptComponent
{
public:
	VansScriptPointLightComponent() { m_ComponentName = "PointLight"; }
	VansGraphics::VansLightManager* m_LightManager = nullptr;
	int m_LightIndex = -1;
	void RebindSceneLightIndex(
		VansScriptLightIndexKind kind,
		int oldIndex,
		int newIndex) override;
};

class VansScriptSpotLightComponent : public VansScriptComponent
{
public:
	VansScriptSpotLightComponent() { m_ComponentName = "SpotLight"; }
	VansGraphics::VansLightManager* m_LightManager = nullptr;
	int m_LightIndex = -1;
	void RebindSceneLightIndex(
		VansScriptLightIndexKind kind,
		int oldIndex,
		int newIndex) override;
};


class VansScriptRectLightComponent : public VansScriptComponent
{
public:
	VansScriptRectLightComponent() { m_ComponentName = "RectLight"; }
	VansGraphics::VansLightManager* m_LightManager = nullptr;
	int m_LightIndex = -1;
	void RebindSceneLightIndex(
		VansScriptLightIndexKind kind,
		int oldIndex,
		int newIndex) override;
};

class VansScriptCameraComponent : public VansScriptComponent
{
public:
	VansScriptCameraComponent() { m_ComponentName = "camera"; }
	VansGraphics::VansCamera* m_Camera = nullptr;
	std::uint32_t m_TransformID = UINT32_MAX;
protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnDestroy() override;
};

class VansScriptAudioComponent : public VansScriptComponent
{
public:
	VansScriptAudioComponent() { m_ComponentName = "Audio"; }
	VansEngine::VansAudioSourceBinding m_Source;
	VansEngine::AudioOcclusionSettings m_OcclusionSettings;
	VansEngine::AudioOcclusionState m_OcclusionState;
	VansEngine::AudioConeSettings m_ConeSettings;
	bool m_DopplerEnabled = false;
	bool m_HasLastAudioPosition = false;
	float m_LastAudioPositionX = 0.0f;
	float m_LastAudioPositionY = 0.0f;
	float m_LastAudioPositionZ = 0.0f;
	bool SwitchSource(const std::string& assetGuid);
protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnDestroy() override;
};

class VansScriptAudioReverbZoneComponent : public VansScriptComponent
{
public:
	VansScriptAudioReverbZoneComponent() { m_ComponentName = "AudioReverbZone"; }
	std::string m_Shape = "sphere";
	std::string m_Preset = "generic";
	std::string m_PresetAssetGuid;
	VansEngine::AudioReverbPresetParameters m_PresetParameters;
	bool m_OverridePresetParameters = false;
	float m_Radius = 8.0f;
	float m_HalfExtentX = 4.0f;
	float m_HalfExtentY = 4.0f;
	float m_HalfExtentZ = 4.0f;
	float m_FadeDistance = 2.0f;
	float m_WetGain = 0.6f;
	int m_Priority = 0;
};

class VansScriptSparseVolumeComponent final : public VansScriptComponent
{
public:
	explicit VansScriptSparseVolumeComponent(VansScriptObject& owner, const Vans::VansSceneSparseVolumeConfig& settings)
		: m_Owner(owner), m_Settings(settings)
	{
		m_ComponentName = "SparseVolume";
		SetEnabled(settings.enabled);
	}
	VansScriptObject& m_Owner;
	Vans::VansSceneSparseVolumeConfig m_Settings;
	double m_PlayedSeconds = 0;
};

class VansScriptLocalVolumetricFogComponent : public VansScriptComponent
{
public:
	VansScriptLocalVolumetricFogComponent()
	{
		m_ComponentName = "LocalVolumetricFog";
	}

	Vans::VansSceneLocalVolumetricFogComponentConfig m_Settings;
};

class VansScriptVideoComponent : public VansScriptComponent
{
public:
	VansScriptVideoComponent(VansGraphics::VansScene& scene, std::string assetGuid)
		: m_Scene(scene), m_AssetGuid(std::move(assetGuid)) { m_ComponentName = "Video"; }
	const std::string& GetAssetGuid() const { return m_AssetGuid; }
	void Play();
	void Pause();
	void Stop();
	bool IsPlaying() const;
	bool IsPaused() const;
	bool SwitchSource(const std::string& assetGuid);
private:
	VansGraphics::VansScene& m_Scene;
	std::string m_AssetGuid;
};

class VansScriptParticleComponent : public VansScriptComponent
{
public:
	VansScriptParticleComponent() { m_ComponentName = "Particle"; }
	std::string m_ParticleAssetGuid;
	std::shared_ptr<const VansGraphics::VansParticleAsset> m_ParticleAsset;
    VansGraphics::VansParticleManager* m_Manager = nullptr;
    Vans::VansGenerationHandle m_Instance;
    const VansGraphics::VansParticleRuntime* GetRuntime() const
    { return m_Manager ? m_Manager->Resolve(m_Instance) : nullptr; }
    bool IsPlaying() const { const auto* rt = GetRuntime(); return rt && rt->IsPlaying(); }
    float GetPlayTime() const { const auto* rt = GetRuntime(); return rt ? rt->GetPlayTime() : 0.0f; }
    bool Control(VansGraphics::VansParticleControl control, float value = 0, uint32_t index = 0)
    { return m_Manager && m_Manager->Queue(m_Instance, control, value, index); }
	bool m_PlayOnAwake = true;
	bool m_HasWorldPositionOverride = false;
	glm::vec3 m_WorldPositionOverride = glm::vec3(0.0f);

	void Play();
	void Stop();
	void Pause();
	void Restart();
	void SetWorldPosition(float x, float y, float z);
	void ClearWorldPositionOverride();
	bool LoadAssetGuid(const std::string& assetGuid);
	void MirrorRuntimeEnabledState(bool selfEnabled, bool effectiveEnabled) override;

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnDestroy() override;
};

class VansLuaScriptComponent : public VansScriptComponent
{
public:
	VansLuaScriptComponent() { MirrorRuntimeEnabledState(false, false); }
	~VansLuaScriptComponent() override;

	std::string m_ScriptPath;
	std::string m_EntryName;
	std::unordered_map<std::string, VansScriptSerializedFieldValue> m_SerializedFields;
	VansScriptObject* m_OwnerObject = nullptr;
	bool m_InitialEnabled = true;
	bool IsLoaded() const { return m_State == VansLuaScriptState::Active || m_State == VansLuaScriptState::Disabled; }
	VansLuaScriptState m_State = VansLuaScriptState::Unloaded;

	int m_ModuleRef = LUA_NOREF;
	int m_InstanceRef = LUA_NOREF;
	int m_OnStartRef = LUA_NOREF;
	int m_OnEnableRef = LUA_NOREF;
	int m_OnDisableRef = LUA_NOREF;
	int m_UpdateRef = LUA_NOREF;
	int m_OnJumpRef = LUA_NOREF;
	int m_OnLandedRef = LUA_NOREF;
	int m_MovementUpdatedRef = LUA_NOREF;
	int m_AnimationEventRef = LUA_NOREF;
	int m_CollisionEnterRef = LUA_NOREF;
	int m_CollisionExitRef = LUA_NOREF;
	int m_TriggerEnterRef = LUA_NOREF;
	int m_TriggerExitRef = LUA_NOREF;
	bool m_HasStarted = false;

	bool Instantiate(VansLuaEntryChunk* previous = nullptr);
	static VansLuaScriptComponent* Current(lua_State* state);
	bool ProtectedCall(lua_State* state, int arguments, const char* phase, int results = 0);
	void SetEnabled(bool enabled) override;
	void Enable();
	void Disable();
	void Teardown();
	void CallUpdate(float deltaTime);
	void CallOnJump();
	void CallOnLanded(const VansEngine::VansCharacterLandedEvent& event);
	void CallOnMovementUpdated(const VansEngine::VansCharacterMovementUpdatedEvent& event);
	void CallOnAnimationEvent(const VansGraphics::VansAnimationEventSample& event);
	void CallOnContact(const VansEngine::VansPhysicsContactEvent& event, bool reverse);

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnDestroy() override;

private:
	friend class VansScriptContext;
	template<class... Push>
	bool InvokeCallback(int ref, const char* name, Push... push);
	void CacheCallback(lua_State* luaState, const char* name, int& ref);
	void ReleaseLuaRefs(lua_State* luaState);
	void ReleaseInstance();
	bool Start();
	void EnterFaultedState(const char* phase, const std::string& error);
};

class VansScriptUIComponent : public VansScriptComponent
{
public:
	VansScriptUIComponent() { m_ComponentName = "UIController"; }
	~VansScriptUIComponent() override;

	std::vector<std::string> m_AutoOpenScreenAssetGuids;
	std::vector<std::string> m_PreloadScreenAssetGuids;
	std::vector<VansRuntime::VansUIHandleId> m_OpenScreens;

	void Preload();
	void ReleasePreloaded();
	void OpenConfiguredScreens();
	void CloseOpenedScreens();

protected:
	void OnEnable() override;
	void OnDisable() override;
};

class VansScriptContext
{
public:
	explicit VansScriptContext(std::function<void()> requestExit = {}) : m_RequestExit(std::move(requestExit)) {}
	~VansScriptContext();
	VansScriptContext(const VansScriptContext&) = delete;
	VansScriptContext& operator=(const VansScriptContext&) = delete;

	void VansScriptSetup();
	bool StartRuntimePlugins(std::string& error);
	void StopRuntimeScripts();
	bool IsStoppingScripts() const { return m_StoppingScripts; }
	bool RuntimePluginsReady() const;
	void VansScriptUpdate();
	void VansScriptUpdateNonCameraScripts();
	void VansScriptUpdateCameraScripts();
	void PublishAnimationEvents(const std::vector<VansGraphics::VansAnimationNode*>& nodes);

	void SetScene(VansGraphics::VansScene* scene);
	void AttachSceneWithoutRebuild(VansGraphics::VansScene* scene);
	bool RegisterScriptComponent(VansScriptObject* owner, VansLuaScriptComponent* component);
	void UnregisterScriptComponent(VansLuaScriptComponent* component);
	Vans::VansComponentHandle RuntimeHandle(VansLuaScriptComponent* component);
	VansLuaScriptComponent* FindScript(Vans::VansComponentHandle handle, bool requireActive = false);
	void ApplyScriptActivity(const std::vector<Vans::VansComponentHandle>& changes);
	void RefreshFrameMembership(VansLuaScriptComponent* component);
	void NavigationSubscriptionsChanged(const std::string& owner);
	VansGraphics::VansScene* GetScene() const { return m_Scene; }

	void ClearTrackedModules();
	void ShutdownLua();
	void ReloadAllLuaScripts(bool runScripts = true);
	lua_State* GetLuaState() const { return m_LuaState; }
	const std::string& GetActiveProjectRoot() const { return m_ActiveProjectRoot; }
	void SetActiveProjectRoot(const std::string& projectRoot);

    // Owned by this Play session. Never retain a VM reference or entity across a world load.
    struct PlaySceneSession
    {
        bool enabled = false;
        std::string pendingScene, pendingData, entryData;
        void Finish(bool loaded)
        {
            if (loaded) entryData.swap(pendingData);
            pendingScene.clear();
            pendingData.clear();
        }
    };
    PlaySceneSession m_PlayScene;

	static VansScriptContext* GetInstance() { return s_Instance; }

private:
	struct ScheduledScript
	{
		VansLuaScriptComponent* component = nullptr;
		VansScriptObject* owner = nullptr;
		std::uint32_t transformID = 0;
		Vans::VansEntityHandle runtimeEntity;
		Vans::VansComponentHandle runtimeComponent;
		bool cameraScript = false;
	};

	Vans::VansPluginHost m_Plugins;
	lua_State* m_LuaState = nullptr;
	std::thread::id m_LuaThreadId;
	VansGraphics::VansScene* m_Scene = nullptr;
	std::string m_ActiveProjectRoot;
	std::vector<ScheduledScript> m_ScheduledScripts;
	std::unordered_map<VansLuaScriptComponent*, std::size_t> m_ScriptIndices;
	std::unordered_map<std::uint32_t, std::vector<VansLuaScriptComponent*>> m_EventSubscribers;
	std::vector<std::size_t> m_FrameScripts;
	bool m_FrameScriptsDirty = false;
	bool m_StoppingScripts = false;
	using ActivityBatch = std::vector<std::pair<std::size_t, Vans::VansComponentHandle>>;
	ActivityBatch* m_PendingActivity = nullptr;
	Vans::VansScopedEventConnections m_EventConnections;

	void VansScriptPreUpdate();
	void UpdateScriptComponents(bool cameraScriptsOnly, bool skipCameraScripts);
	void RebuildScriptSchedule();
	void RebuildFrameScripts();
	bool ResolveRuntimeHandles(ScheduledScript& subscriber, bool requireEnabled = false) const;
	bool NeedsFrame(const VansLuaScriptComponent& component) const;
	void HandlePhysicsContactEvent(const VansEngine::VansPhysicsContactEvent& event);
	void HandleCharacterJumpEvent(const VansEngine::VansCharacterJumpEvent& event);
	void DispatchToEntityScripts(std::uint32_t transformID,
		const std::function<void(VansLuaScriptComponent&)>& callback);
	void AssertLuaThread() const;
	void RegisterLuaBindings();
	void RegisterLuaAudioBindings();
	void InstallLuaSearchPath(bool reloadModules = false);
	void RefreshActiveProjectRoot();

	static VansScriptContext* s_Instance;
	std::function<void()> m_RequestExit;
};
