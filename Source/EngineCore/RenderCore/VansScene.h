#include "../SceneRuntime/Transform/VansTransform.h"
#include "Particles/VansSceneParticleDiagnostics.h"
#pragma once
#include "../SceneCore/VansSceneRuntimeSnapshot.h"
#include <optional>
#include <array>
#include <memory>
#include <mutex>
#include "../ParticleCore/VansParticleManager.h"
#include "Particles/VansParticleRenderSystem.h"
#include "VolumeCore/VansVolumeFrame.h"

#include "VansRenderNode.h"
#include "VulkanCore/VansPipeline.h"
#include "../ScriptCore/VansScriptComponentView.h"
#include "GICore/VansGIInstanceMaterial.h"
#include "RayTracingCore/VansRayTracingGeometry.h"
#include "GICore/VansGIVoxelSourceManager.h"
#include "VansDrawSubmission.h"
#include "VansRenderProxyLookup.h"
#include "VansRenderBootstrapSettings.h"
#include "ShadowCore/VansPunctualShadowTypes.h"
#include "ShadowCore/VansScreenSpaceShadowSettings.h"
#include "ShadowCore/VansShadowCasterStability.h"
#include "ShadowCore/VansWorldShadowContent.h"
#include "ShadowCore/VansShadowDrawSubmission.h"
#include "TransparencyCore/VansTransparencyCaptureLayout.h"
#include <unordered_map>
#include "VansRenderFrame.h"
#include "VansRenderFrameSource.h"
#include "VansRenderThreadTransaction.h"
#include "VansRenderRuntimeConfig.h"
#include "../PostProcessCore/VansPostProcessProfile.h"
#include "../PostProcessCore/VansPostProcessCompositor.h"
#include "SkyLightingCore/VansSkyLighting.h"
#include "BRDFData/VansRectLightRenderResources.h"
#include "VansProjectRenderPassState.h"
#include "VansFrameDraws.h"

#include "VansSceneAssetRegistry.h"

#include "VansMainCameraVisibility.h"
#include "../SceneRuntime/VansRuntimeWorld.h"
#include "../SceneRuntime/Transform/VansTransformGraph.h"
#include "../CameraCore/VansCameraCore.h"
#include "../PhysicsCore/VansPhysicsEvents.h"
#include "../SceneCore/VansSceneParentReference.h"
#include "../SceneCore/VansSceneClothConfig.h"
#include "../SceneCore/VansSceneRenderSettingsConfig.h"
#include "../AnimationCore/Procedural/VansProceduralTypes.h"
#include "../AnimationCore/Runtime/VansSkeletonAnchorRegistry.h"

namespace Vans { struct VansProjectileSpawnRequest; struct VansProjectileSceneBackend; class VansSceneGameplayComposition; }
namespace Vans { struct VansRuntimeRenderComponent; }
namespace Vans { struct VansDecalSceneBackend; }
namespace Vans { struct VansCombatSceneBackend; }
namespace Vans { struct VansVFXSceneBackend; }
namespace Vans { struct VansSceneTextureResourceRequest; }
namespace Vans { struct VansTerrainDirtyRect; }
namespace VansGraphics { struct VansVKCascadeShadowKey; }
namespace VansGraphics { class VansSceneSurfaceQuery; struct VansGILightingContentChanges; }
namespace VansGraphics
{
	class VansImpactDecalSystem;
	class VansTerrainRvtDecals;
	class VansTerrainRvtFeedback;
	struct VansProjectedSplineDecalSource;
	struct TerrainRvtDiagnostics;
}
namespace VansGraphics { class VansGpuCommands; class VansSceneAssembly; }
namespace VansGraphics { struct VansSceneHairPhysicsRuntime; struct VansHairPhysicsStatus; }
namespace VansGraphics { struct VansSceneClothRuntime; struct VansClothStatus; struct VansClothComponentUpdate; struct VansClothSurfaceSnapshot; }

#include "WaterCore/VansWaterConfig.h"








namespace VansGraphics { class VansWaterSystem; }
namespace VansGraphics { class VansAtmosphereSystem; }
namespace VansGraphics { class VansNearMediaSystem; }
namespace VansGraphics { class VansVolumetricCloudSystem; }
namespace VansGraphics { class VansRainRenderSystem; }

namespace VansGraphics { class VansMesh; }

namespace VansGraphics { class VansTexture; }
namespace VansGraphics { struct VansRenderNodeBuildResult; }
namespace VansGraphics { struct VansPreparedProjectShaderReplacement; }

namespace Vans { struct VansSceneAudioResourceRequest; struct VansSceneVideoResourceRequest; }
namespace Vans { struct VansSceneEntityBatchResult; struct VansSceneObjectBuildPlan; }
namespace Vans { struct VansPackagedResourcePlan; }
namespace Vans { struct VansSerializedValue; struct VansSceneContentBuildPlan; struct VansSceneProjectContext; class VansAssetObjectRepository; class VansProjectManager; }
namespace Vans { struct VansSceneCrowdConfig; struct VansCrowdControlLease; struct VansCrowdProximity; struct VansCrowdMotionState;
    struct VansCrowdMotionCommand; struct VansCrowdMotionReceipt; struct VansCrowdMotionStatus; }
namespace VansGraphics { class VansSceneCrowdRuntime; class VansVKCrowdDrawBatch;
    struct VansCrowdPlaybackCommand; struct VansCrowdPlaybackStatus; struct VansCrowdRuntimeStatistics; }
namespace Vans { class VansTimelineRuntimeSystem; }
namespace Vans { class VansGameplayRuntime; }
namespace Vans { class VansAIWorld; class VansSceneNavigationRuntime; class VansNavigationWorld; class VansRuntimeNavigationSources; }
namespace Vans { struct VansNavigationSettings; struct VansNavigationSourceSnapshot; }
namespace Vans { struct VansPcgCollisionPlan; class VansPcgPhysicsInstances; }
namespace VansEngine { struct VansPhysicsHeightfieldSnapshot; struct AudioReverbZoneState; }
namespace Vans { struct VansRuntimeAudioReverbZoneComponent; }
namespace VansGraphics { class VansCameraControlArbiter; }
namespace VansGraphics { class VansVirtualCameraParameterStore; }

namespace VansGraphics { class VansCamera; }

namespace VansGraphics { class VansAnimationRenderBinding; class VansAnimationNode;
	struct VansAnimationFrameContext; enum class VansAnimationEvaluationPurpose : std::uint8_t; }

namespace VansGraphics { class VansAnimationController; }

namespace VansGraphics { class VansVegetationCollection; struct GIVoxelSource; }
namespace VansGraphics { class VansPcgSplineFieldResources; }

namespace VansGraphics { class VansVKCommandBuffer; class VansPipelineBuild; }

class VansScriptObject;
class VansScriptVehicleComponent;
class VansScriptAudioComponent;
class VansScriptVideoComponent;
class VansScriptParticleComponent;

#include "BRDFData/VansLight.h"

#include "BRDFData/VansIESProfile.h"

#include "VulkanCore/VansDescriptorSetLayouts.h"

#include "VansVideoManager.h"

#include "../AudioCore/VansAudioManager.h"
#include "../AudioCore/VansAudioVirtualization.h"

#include "ReflectionProbeCore/VansReflectionProbeSystem.h"

#include "GICore/VansGISettings.h"

#include "VansTransformSlotAllocator.h"

#include <algorithm>
#include <vector>
#include <atomic>
#include <memory>
#include <unordered_set>

#include <map>

#include <set>

#include <unordered_map>



namespace VansEngine

{

	class VansTerrainPhysicsNode;
	class VansPhysicsSystem;
	class VansPhysicsVehicle;
	struct VansVehicleTuning;
	struct VansVehicleVisualBinding;

}



namespace Vans

{

	class VansAssetDatabase;

}

namespace VansEngine
{
	class VansPhysicsNode;
	class VansClothWorld;
	struct VansClothInputs;
	class VansCharacterControllerNode;
}



namespace VansGraphics

{

	enum class VansSceneState

	{

        Empty,       // No scene is loaded.

        Unloading,   // The previous scene is unloading.

		Loading,

		Ready

	};









	enum class VansSceneLoadMode

	{

		Editor,

        Runtime   // Runtime mode.

	};

	enum class VansSceneLoadFailure
	{
		None,
		MissingDevice,
		ProjectResourcesUnavailable,
		PreviousSceneDrainFailed,
		RendererRebuildFailed,
		ContentPreparationFailed,
		ContentBuildFailed,
		RenderPreparationFailed
	};

    // 只持有当前内存投影与来源上下文；在卸载旧 Scene 前准备并完整校验。
    struct VansPreparedSceneContent
    {
        std::shared_ptr<const Vans::VansSceneContentBuildPlan> content;
        std::optional<Vans::VansValidatedSceneSnapshot> document;
        std::string projectRoot;
    };

	struct VansSceneLoadResult
	{
		bool m_Loaded = false;
		VansSceneLoadFailure m_Failure = VansSceneLoadFailure::None;
		std::string m_Error;
	};
	struct VansRenderSourcePreparationStats
	{
		std::size_t totalSources=0, preparedSources=0, dirtyNodes=0;
		std::uint64_t membershipRebuilds=0;
	};

	enum class VansSceneObjectBuildFailure
	{
		None,
		GameplaySetupFailed,
		DependencyResolutionFailed,
		ComponentBuildFailed,
		EntityPublishFailed,
		VehicleBuildFailed,
		VehiclePublishFailed,
		MultiMeshPreparationFailed,
		EntityParentFailed,
		AnimationBuildFailed,
		AnimationPublishFailed,
		AnchorParentFailed,
		ClothBindingFailed,
		TimelineSetupFailed,
		NavigationInitializationFailed,
		AIInitializationFailed
	};

	struct VansSceneObjectBuildResult
	{
		bool m_Built = false;
		VansSceneObjectBuildFailure m_Failure = VansSceneObjectBuildFailure::None;
		std::string m_Error;
	};



	// A logical group representing a multi-mesh parent and all its auto-expanded child render nodes.

	struct MultiMeshGroup

	{

		std::string parentName;

		std::string parentEntityGuid;

		VansMesh* sourceMesh = nullptr;              // non-owning project asset reference

		glm::vec3 position = glm::vec3(0);

		glm::vec3 rotation = glm::vec3(0);

		glm::vec3 scale    = glm::vec3(1);

		uint32_t sharedTransformID = 0;            // group root transform or first child transform

		bool ownsSharedTransform = false;

		std::vector<VansRenderNode*> childNodes;   // opaque + transparent children

	};

	//struct TLASInstanceData

	//{

	//	glm::mat4x4 m_MVMatrix;

	//	int m_BufferIndex;

	//};



    struct VansTransparencyFrozenFrame
    {
        enum Group : std::uint64_t { Other, Glass, Hair };
        struct ParticleDraw { VansParticleDrawItem item; std::uint32_t firstToken; };
        VansDrawSubmissionList meshes;
        std::vector<ParticleDraw> particles;
        VkBuffer particleBuffer = VK_NULL_HANDLE;
    };

	class VansScene : public IVansRenderFrameSource

	{

	private:
		bool FinalizeDrawSubmission(
			VansDrawSortPolicy sortPolicy,
			VansDrawSubmissionList& submission,
			VansDrawSortCache* sortCache = nullptr);
		bool SetEntityParentReferenceInternal(
			const std::string& childEntityGuid,
			const Vans::VansSceneParentReference* parent,
			Vans::VansTransformReparentMode mode,
			const Vans::VansLocalTransform* anchorLocalTransform);

	public:

		VansScene();
		~VansScene();
		std::uint64_t GetRenderSceneEpoch() const { return m_RenderSceneEpoch; }

		void BindRenderThreadTransactionExecutor(
			IVansRenderThreadTransactionExecutor* executor)
		{
			m_RenderThreadTransactionExecutor = executor;
		}

		bool ExecuteRenderThreadTransaction(
			std::unique_ptr<IVansRenderThreadTransaction> transaction)
		{
			return m_RenderThreadTransactionExecutor != nullptr &&
				m_RenderThreadTransactionExecutor->ExecuteRenderThreadTransaction(
					std::move(transaction));
		}



		void CreateNodeDescriptorSets();

	private:



		VansCamera* m_Camera = nullptr;
		Vans::VansCameraLensLimits m_CameraLensLimits;



	VansLightManager m_LightManager;
	VansRenderStartupResources m_StartupResources;
	VansRectLightRenderResources m_RectLightRenderResources;

		VansMaterialManager m_MaterialManager;
		uint64_t m_LastClothLightingRevision = 0;



		VansReflectionProbeSystem m_ReflectionProbeSystem;





		VansIESProfileManager m_IESProfileManager;



		VansAsset* GetMeshAsset(const std::string& name);






		VansAsset* GetMaterialAsset(const std::string& name);



		VansTexture* ResolveTextureOrDefault(VansTexture* texture, const char* fallbackName);



		void RegisterMeshAsset(VansAsset* asset);

		void RegisterSceneSubMeshAsset(VansAsset* asset);


		void RegisterTextureAsset(VansAsset* asset);

		void RegisterMaterialAsset(VansAsset* asset);

		void RebuildAssetLookup();

		void ClearSceneAssetLookup();



	public:

		VansAsset* GetTextureAsset(const std::string& name);
        VansAsset* FindTextureAssetByGuid(const std::string& guid) const { return m_AssetRegistry.FindTextureByGuid(guid); }
        // 使用方的引用已经由资源计划或公共绑定表覆盖。
        VansAsset* FindPlannedTextureAssetByGuid(const std::string& guid) const
        { return m_AssetRegistry.LookupTextureByGuid(guid); }
        VansAsset* GetPlannedTextureAsset(const std::string& name) { return m_AssetRegistry.LookupTexture(name); }



		void AddMeshAsset(VansAsset* asset);

		void AddSceneSubMeshAsset(VansAsset* asset);


		void AddTextureAsset(VansAsset* asset, const std::string& guid = {});

		void AddMaterialAsset(VansAsset* asset);

		VansGpuCommands& GpuCommands();
        VansVKDevice* GetRuntimeResourceDevice() const { return m_RuntimeResourceDevice; }

		bool LoadProjectAudioResources(const std::vector<Vans::VansSceneAudioResourceRequest>& audios);

		bool LoadProjectVideoResources(const std::vector<Vans::VansSceneVideoResourceRequest>& videos);

        bool PrepareWorldShadowShaders(std::string& error);
        VansGraphicsShader& GetWorldShadowShader() const { return *m_WorldShadowShader; }
        VansGraphicsShader& GetTreeWorldShadowShader() const { return *m_TreeWorldShadowShader; }
        VansGraphicsShader& GetTerrainWorldShadowShader() const { return *m_TerrainWorldShadowShader; }


		void FinalizeProjectResourceBatch();

		bool HasProjectMeshAlias(const std::string& name) const;

		void SetProjectMeshAlias(const std::string& name, VansAsset* asset);

		VansAsset* FindMeshAsset(const std::string& name);


		VansAsset* FindMaterialAsset(const std::string& name) { return GetMaterialAsset(name); }

		VansTexture* FindOrLoadTexture(const std::string& absPath, bool isSRGB);

		VansTexture* ResolveTextureAssetOrDefault(VansTexture* texture, const char* fallbackName) { return ResolveTextureOrDefault(texture, fallbackName); }

		const std::vector<VansAsset*>& GetMeshAssets() const { return m_AssetRegistry.GetMeshes(); }

		const std::vector<VansAsset*>& GetSceneSubMeshAssets() const { return m_AssetRegistry.GetSceneSubMeshes(); }


		const std::vector<VansAsset*>& GetTextureAssets() const { return m_AssetRegistry.GetTextures(); }

		const std::vector<VansAsset*>& GetMaterialAssets() const { return m_AssetRegistry.GetMaterials(); }



	private:



		VansSceneAssetRegistry m_AssetRegistry;
		std::unordered_map<const VansRenderNode*, VansMaterial*> m_NodeMaterials;
		bool AdoptNodeMaterial(VansRenderNode& node, std::unique_ptr<VansMaterial>& material, std::string& error);
		void DestroyRegisteredRenderNode(VansRenderNode* node);

		VansRenderNode* m_DeferredNode = nullptr;
		std::vector<VansRenderNode*> m_OpaqueRenderNodes;
		// GBuffer 提交列表跨帧复用容量，避免大量模型场景每帧重复分配 packet/batch/instance 数组。
		VansDrawSubmissionList m_OpaqueDrawSubmissionScratch;
		// 串行阴影视图只借用资源准备阶段发布的状态组，逐视图存储 16B 实例。
        VansShadowDrawSubmissionList m_ShadowDrawSubmissionScratch;
        VansShadowDrawStateStore m_CascadeShadowStates,m_PunctualShadowStates;
        std::array<VansRenderPublishedArray<VansRenderShadowDrawInput>,VansCommandRecordingConfig::MaximumFramesInFlight> m_PreparedShadowStateSources;
        std::array<VansShadowDrawStateStore,VansCommandRecordingConfig::MaximumFramesInFlight> m_WorldShadowStates;
        std::array<VansRenderPublishedArray<VansRenderShadowDrawInput>,VansCommandRecordingConfig::MaximumFramesInFlight> m_PreparedWorldShadowSources;
        std::array<std::uint64_t,VansCommandRecordingConfig::MaximumFramesInFlight> m_PreparedWorldShadowEpochs{};
        std::vector<std::uint32_t> m_ShadowChangedSources,m_WorldShadowSelectedSources;
        VansShadowCasterStability m_DirectionalShadowCasterStability;
        VansWorldShadowContent m_WorldShadowContent;
        VansWorldShadowInput m_PreparedWorldShadowInput;
		std::vector<VansRenderNode*> m_HairRenderNodes;
		// RT 拥有，每个当前捕获节点只保留上一组精确投影结果；节点移除/场景卸载即退役。
		VansRenderNode* m_TerrainRenderNode = nullptr;
		VansRenderNode* m_VegetationRenderNode = nullptr;
		std::unique_ptr<VansVegetationCollection> m_VegetationCollection;
		std::unique_ptr<Vans::VansPcgCollisionPlan> m_CommittedPcgCollisionPlan;
		VansGIVoxelSourceManager m_GIVoxelSourceManager;
		VansWaterConfig m_WaterConfig;
		bool m_HasWater = false;
		VansWaterSystem* m_WaterSystem = nullptr;
		std::unique_ptr<VansAtmosphereSystem> m_AtmosphereSystem;
		VansSkyLighting m_SkyLighting;
		std::unique_ptr<VansNearMediaSystem> m_NearMediaSystem;
		std::unique_ptr<VansVolumetricCloudSystem> m_VolumetricCloudSystem;
		std::unique_ptr<VansRainRenderSystem> m_RainRenderSystem;
		std::vector<VansRenderNode*> m_TransParentRenderNodes;
		std::vector<VansRenderNode*> m_ForwardOpaquePreAtmosphereRenderNodes;
		std::vector<VansRenderNode*> m_PostProcessRenderNodes;
		std::vector<VansRenderNode*> m_DecalRenderNodes;
        VansParticleRenderSystem m_ParticleRenderSystem;
        std::weak_ptr<const struct VansParticleScenePreview> m_ParticlePreview;
        std::unordered_map<const VansParticleAsset*,std::weak_ptr<const VansParticleRenderAsset>> m_ParticleRenderAssets;
        struct ParticleSourceBinding
        {
            Vans::VansGenerationHandle instance;
            Vans::VansGenerationHandle emissionGroup;
            Vans::VansEntityHandle owner;
            Vans::VansEntityHandle sourceEntity;
            Vans::VansAssetGuid effect;
            Vans::VansSceneParentReference source;
            Vans::VansTransformAnchorHandle anchor;
            bool detached = false;
            bool autoRelease = false, pendingStart = true;
            glm::vec3 lastSourcePosition{0};
        };
        std::vector<ParticleSourceBinding> m_ParticleSources;
        bool ResolveParticleSource(const ParticleSourceBinding& binding,glm::mat4& world) const;
        void PrepareParticleSources();
        void RetireCompletedParticlePulses();
		std::unordered_map<std::string, MultiMeshGroup> m_MultiMeshGroups;
		struct MainRenderProxyBinding final
		{
			VansRenderProxyHandle handle;
			Vans::VansEntityHandle ownerEntity;
			Vans::VansComponentHandle renderComponent;
			std::uint64_t spatialBoundsRevision = 0;
			std::uint64_t contentRevision = 1;
			std::uint64_t updateRevision = 1;
            std::uint32_t capturedTransformIndex=UINT32_MAX;
            std::uint32_t capturedCasterIndex=UINT32_MAX;
			std::uint32_t transformSlot = VANS_INVALID_RENDER_TRANSFORM_SLOT;
			std::uint32_t spatialViews = 0;
			std::string spatialDebugName;
			bool enabled = true;
			bool presentInSources = false;
			bool preparationDirty = false;
			bool sourceValueDirty = false;
			bool drawInputsDirty = false;
			std::uint32_t transformGeneration = 0;
			std::uint32_t observedTransformId = UINT32_MAX;
			VansMaterial* cachedMaterial = nullptr;
			std::uint64_t cachedMaterialIdentity = 0;
			std::vector<std::size_t> sourceIndices;
		};
		struct MainRenderProxySource final
		{
			VansRenderNode* node;
			MainRenderProxyBinding* binding;
			VansMainCameraCullClass cullClass;
			bool firstForNode;
            std::uint64_t stableOrder;
            std::uint32_t shadowCasterIndex=UINT32_MAX;
			std::uint32_t cullDetailIndex=UINT32_MAX;
			std::uint32_t shadowDrawIndex=UINT32_MAX;
			std::uint32_t opaqueDrawIndex=UINT32_MAX;
			std::uint32_t selectedLod=0;
			VansRenderBoundsIndex::EntryIndex textureBoundsEntry=VansRenderBoundsIndex::InvalidIndex;
		};
        struct PreparedShadowSlotBinding
        {
            VansGraphicsShader* shader=nullptr;
            VansGraphicsShader* punctualShader=nullptr;
            const VansPreparedGraphicsDrawBinding* native=nullptr;
            const VansPreparedGraphicsDrawBinding* punctualNative=nullptr;
            const VansGraphicsDrawBinding* worldResource=nullptr;
            const VansPreparedGraphicsDrawBinding* worldNative=nullptr;
            const std::vector<VkDescriptorSet>* sets=nullptr;
            std::vector<VkDescriptorSet> clothSets;
            VansGeometryKey geometry;
        };
        std::vector<PreparedShadowSlotBinding> m_PreparedShadowSlotBindings;
        std::unordered_map<VansGraphicsShader*,std::size_t> m_PreparedShadowShaderUsers;
        VansGraphicsDrawContextKey m_PreparedShadowContext,m_PreparedPunctualShadowContext,m_PreparedWorldShadowContext;
        std::unordered_map<const VansGraphicsDrawBinding*,std::size_t> m_PreparedWorldBindingUsers;
		VansRenderPublishedArray<VansRenderShadowDrawInput> m_PreparedShadowDrawSource;
		std::uint64_t m_PreparedShadowSceneEpoch=0;
		std::vector<std::uint32_t> m_PreparedShadowClothSlots;
        void PreparePublishedShadowFrame(const VansRenderSceneFrameSnapshot& snapshot,
            const GlobalStateData& state,const GlobalStateData& punctualState,const GlobalStateData& worldState);
		struct PreparedOpaqueSlotBinding
		{
			VansGraphicsShader* shader = nullptr;
            const VansPreparedGraphicsDrawBinding* native=nullptr;
			const std::vector<VkDescriptorSet>* sets = nullptr;
			std::vector<VkDescriptorSet> clothSets;
			VansGeometryKey geometry;
		};
		std::vector<PreparedOpaqueSlotBinding> m_PreparedOpaqueSlotBindings;
		std::unordered_map<VansGraphicsShader*, std::size_t> m_PreparedOpaqueShaderUsers;
		VansRenderPublishedArray<VansRenderOpaqueDrawInput> m_PreparedOpaqueDrawSource;
		std::uint64_t m_PreparedOpaqueSceneEpoch=0;
        VansGraphicsDrawContextKey m_PreparedOpaqueContext;
		std::vector<std::size_t> m_PreparedOpaqueClothIndices;
        std::vector<std::array<VansDrawPacket, 3>> m_PreparedFrameDraws;
        void PrepareFrameDraws(const VansRenderSceneFrameSnapshot&, const GlobalStateData&, const GlobalStateData&, const GlobalStateData&);
        void AppendFrameShadows(const glm::mat4&, bool, int, VansShadowDrawSubmissionList&);
        VansFrameDraws m_FrameDraws;
		void PreparePublishedOpaqueFrame(const VansRenderSceneFrameSnapshot& snapshot,const GlobalStateData& state);
		std::array<VansRenderPublishedArray<VansRenderTransformFrameData>,VansCommandRecordingConfig::MaximumFramesInFlight> m_UploadedTransformPages;
		std::array<std::uint64_t,VansCommandRecordingConfig::MaximumFramesInFlight> m_UploadedTransformEpochs{};
		using RuntimeRenderStorage = Vans::VansComponentStorage<Vans::VansRuntimeRenderComponent>;
		static std::uint32_t ResolveRuntimeEntityTransformId(
			const Vans::VansRuntimeWorld& runtimeWorld, Vans::VansEntityHandle entity);
		bool RefreshMainRenderProxySources(const RuntimeRenderStorage* renderStorage);
		void ReleaseStaleMainRenderProxyBindings(VansRenderMutationBatch& mutations);
		void CaptureMainRenderProxyBinding(
			const MainRenderProxySource& source,
			const std::vector<std::uint32_t>& drivenEntities,
			const RuntimeRenderStorage* renderStorage,
			VansRenderMutationBatch& mutations);
		VansRenderProxyHandle FindMainRenderProxyHandle(const VansRenderNode* node) const;
		void ReleaseMainRenderProxyBinding(
			VansRenderNode* node,
			VansRenderMutationBatch& mutations);
		VansRenderProxyHandleAllocator m_RenderProxyHandleAllocator;
		std::unordered_map<const VansRenderNode*, MainRenderProxyBinding> m_MainRenderProxyBindings;
        std::unordered_set<const VansRenderNode*> m_RefractiveSources;
		// 只在节点分桶、实体索引或 Render 组件结构变化时重建。RT 只读取帧快照。
		std::vector<MainRenderProxySource> m_MainRenderProxySources;
		std::uint64_t m_MainRenderProxyEntityRevision = 0;
		std::uint64_t m_MainRenderProxyComponentRevision = 0;
		bool m_MainRenderProxySourcesDirty = true;
		// Source owners enqueue changes; steady frames never search for changes.
		void AttachRenderSourceObservers();
		void ResetRenderSourcePublication();
		void CollectRenderSourceChanges();
		void MarkRenderSourceDirty(const VansRenderNode* node, bool sourceChanged=true, bool drawInputsChanged=false);
		void NotifyRenderNodeChanged(VansRenderNode& node, VansRenderNodeChange change);
		void RebuildRenderDrivenMembership();
		struct ActiveRenderMaterialReference {std::size_t references=0,publishedIndex=0;VansMaterial* material=nullptr;};
		std::unordered_map<std::uint64_t,ActiveRenderMaterialReference> m_RenderActiveMaterialReferences;
		void ProcessRenderResourceChange(const VansRenderNode* node);
		void ReleaseRenderSourceResources(const VansRenderNode* node);
		void UpdateObservedRenderTransformGeneration(std::uint32_t id);
		void AddRenderMaterialReference(VansMaterial* material);
		void RemoveRenderMaterialReference(std::uint64_t identity);
		void BeginRenderMaterialReferenceRebuild();
		void EndRenderMaterialReferenceRebuild();
		void ResetRenderMaterialReferences();
		Vans::VansRuntimeWorld* m_ObservedRenderWorld = nullptr;
		std::uint64_t m_RenderTransformObserver = 0;
		std::mutex m_RenderSourceChangeMutex;
		std::vector<Vans::VansRuntimeSourceChange> m_RenderSourceChanges;
		std::vector<std::pair<std::uint32_t,std::uint32_t>> m_RenderTransformChanges;
		std::vector<std::uint32_t> m_ObservedRenderTransformGenerations;
		std::vector<std::pair<const VansRenderNode*,VansRenderNodeChange>> m_RenderNodeChanges;
		std::unordered_map<std::uint32_t,std::vector<const VansRenderNode*>> m_RenderSourcesByTransform;
		std::unordered_map<std::uint64_t,std::vector<const VansRenderNode*>> m_RenderSourcesByEntity;
		std::vector<const VansRenderNode*> m_DirtyRenderSources;
		std::vector<const VansRenderNode*> m_RenderTransformSettle;
		std::vector<std::size_t> m_RenderPreparationSources;
		std::vector<std::uint32_t> m_RenderDrivenEntities;
		bool m_RenderDrivenMembershipDirty = true;
		bool m_RenderSourceLayoutDirty = true;
		bool m_RenderSourcePublicationReady = false;
		VansRenderSourcePreparationStats m_RenderSourcePreparationStats;
		VansRenderMainCameraCullList m_PublishedMainCameraCull;
		VansRenderPublishedArray<VansRenderAnimationFrameData, 1> m_PublishedAnimations;
		VansRenderPublishedArray<VansRenderShadowCasterInput> m_PublishedShadowCasters;
		VansRenderPublishedArray<VansRenderTransformFrameData> m_PublishedTransforms;
		VansRenderPublishedArray<VansRenderShadowDrawInput> m_PublishedShadowDraws;
		VansRenderPublishedArray<VansRenderOpaqueDrawInput> m_PublishedOpaqueDraws;
		std::vector<VansMaterial*> m_PublishedActiveMaterials;
		std::vector<std::uint64_t> m_PublishedActiveMaterialIdentities;
		std::unordered_map<const VansRenderNode*,std::vector<VansRenderSceneFrameSnapshot::DrawLod>> m_RenderDrawLocations;
		VansRenderBoundsIndex m_TextureUsageBounds;
		std::vector<std::uint32_t> m_TextureUsageCandidates;
		bool m_RenderPublicationHasTextureStreams = false;
        uint32_t m_TextureDetailLimit = 0;
        float m_TextureDensityScale = 1.f;
		VansRenderMutationBatch m_PendingRenderMutations;
		std::vector<VansRenderTerrainRegionUpload> m_PendingTerrainUploads;
		Vans::VansAssetGuid m_SplineAssetGuid;
		std::shared_ptr<const Vans::VansPcgSplineFieldSnapshot> m_SplineField;
		std::shared_ptr<const Vans::VansPcgSplineFieldSnapshot> m_PendingSplineField;
		std::unique_ptr<VansPcgSplineFieldResources> m_SplineFieldResources;
		struct SplineSurfaceRuntime
		{
			VansRenderNode* node = nullptr; // opaque/decal vectors 统一销毁节点。
			std::shared_ptr<VansMesh> mesh;
			std::uint64_t fingerprint = 0;
		};
		std::map<std::string, SplineSurfaceRuntime> m_SplineSurfaces;
		bool UpdateSplineSurfaceRenderNodes(const Vans::VansPcgSplineFieldSnapshot& field, std::string& error);
		std::vector<std::shared_ptr<const Vans::VansPcgBatchUpdate>> m_PendingVegetationUpdates;
		std::vector<VansAnimationNode*> m_AnimationNodes;
		std::unique_ptr<VansSceneCrowdRuntime> m_CrowdRuntime;
		std::unique_ptr<VansVKCrowdDrawBatch> m_CrowdDrawBatch;
		std::unordered_map<VansAnimationNode*, std::unique_ptr<VansAnimationRenderBinding>>
			m_AnimationRenderBindings;
		std::unordered_set<VansAnimationNode*> m_ExternallyDrivenAnimationNodes;
        std::unordered_map<std::string, std::unique_ptr<VansSceneHairPhysicsRuntime>> m_HairPhysics;
        std::unordered_set<VansAnimationNode*> m_HairPoseNodes;
        void UpdateHairPhysics(float gameplayDelta, float previewDelta, const Vans::VansWindSample& wind);
        void RemoveHairPhysics(const std::string& entityGuid);
		// 场景级查询批次跨帧复用容量，避免每帧为 Grounding 临时分配。
		std::vector<VansWorldQueryRequest> m_AnimationWorldQueryRequests;
		std::vector<VansWorldQueryResult> m_AnimationWorldQueryResults;
		// Scene owns cross-skeleton dependencies; controllers only receive pose values.
		struct AnimationEvaluationPlan
		{
			std::vector<VansAnimationNode*> nodes;
			std::vector<std::uint32_t> transformInputs;
			std::vector<std::vector<std::size_t>> layers;
			std::vector<std::size_t> unresolved;
			std::uint64_t topology = 0, skeletonMembership = 0;
		};
		AnimationEvaluationPlan m_AnimationEvaluationPlan;
		std::vector<std::uint32_t> m_AnimationDependencyInputs;
		VansMainCameraHiZCullSettings m_MainCameraHiZCullSettings;
		Vans::VansSceneEnvironmentSettingsConfig m_EnvironmentSettings;
		std::uint64_t m_EnvironmentSettingsGeneration = 0;
		Vans::VansRainRuntime m_RainRuntime;
		Vans::VansWindRuntime m_WindRuntime;
        VansVegetationWindRuntime m_VegetationWindRuntime;
		VansVKBuffer m_DummyBoneIDBuffer;
		VansVKBuffer m_DummyBoneBuffer;
		VansVKBuffer m_DummyWeightBuffer;
		std::vector<VansEngine::VansPhysicsNode*> m_PhysicsNodes;
		VansEngine::VansTerrainPhysicsNode* m_TerrainPhysicsNode = nullptr;
        std::unique_ptr<VansEngine::VansClothWorld> m_ClothWorld;
        std::unordered_map<std::string, std::unique_ptr<VansSceneClothRuntime>> m_ClothRuntimes;
        std::unique_ptr<VansSceneClothRuntime> PrepareClothRuntime(const std::string& entityGuid,const std::string& componentGuid,
            const Vans::VansSceneClothConfig& config,std::string& error);
        void RetireCloth(const std::string& entityGuid);
        bool StageRenderNodeDeformation(const std::string& entityGuid, const VansRenderNode& previous,
            VansRenderNode& next, std::string& error) const;
        void PublishRenderNodeDeformation(const std::string& entityGuid, VansRenderNode& previous,
            VansRenderNode& next) noexcept;
        bool ReplaceRayTracingGeometry(const VansRayTracingGeometryEdits& edits,std::string& error);
		std::vector<VansEngine::VansCharacterControllerNode*> m_CharControllerNodes;
		struct DeferredCharacterAnimation
		{
			Vans::VansComponentHandle controller;
			Vans::VansComponentHandle animation;
			float deltaTime;
		};
		std::vector<DeferredCharacterAnimation> m_DeferredCharacterAnimations;
		struct CharacterMovementResult
		{
			Vans::VansComponentHandle controller;
			VansEngine::VansCharacterMovementUpdatedEvent event;
		};
		std::vector<CharacterMovementResult> m_CharacterMovementResults;
		VansEngine::VansPhysicsVehicle* m_Vehicle = nullptr;
		friend class VansSceneVehicleComponentBuilder;
		VansEngine::VansPhysicsVehicle* BuildVehicleRuntime(
			const glm::vec3& position,
			const std::string& bodyRenderNodeName,
			uint32_t bodyTransformId,
			const VansEngine::VansVehicleTuning& tuning,
			std::vector<std::vector<VansEngine::VansVehicleVisualBinding>> wheelVisualBindings,
			std::string& error);
		bool BindVehicleActivation(VansScriptVehicleComponent& facade);
		std::vector<VansScriptObject*> m_SceneObjects;
		struct SceneObjectSlot
		{
			Vans::VansEntityHandle entity;
			VansScriptObject* object = nullptr;
		};
		std::vector<SceneObjectSlot> m_SceneObjectSlots;
		void PublishSceneObject(Vans::VansEntityHandle entity, std::unique_ptr<VansScriptObject> object);
		// 仅在实体集合结构发生变化时递增，供上层空间注册表按需重建。
		std::uint64_t m_SceneObjectCollectionGeneration = 0;
        std::uint64_t m_SceneComponentMembershipRevision=0;
        VansScriptComponentView<VansScriptLodGroupComponent> m_LodSelectionComponents;
        VansScriptComponentView<VansScriptSparseVolumeComponent> m_VolumeComponents;
        std::unordered_map<std::string,std::shared_ptr<const Vans::VansContentLocator>> m_VolumeSources;

		std::vector<Vans::VansEntityHandle> m_PendingEntityDestructions;
		VansParticleManager m_ParticleManager;
		std::unique_ptr<Vans::VansRuntimeWorld> m_RuntimeWorld;
		std::unique_ptr<Vans::VansPcgPhysicsInstances> m_PcgPhysicsInstances;
		std::unique_ptr<Vans::VansGameplayRuntime> m_GameplayRuntime;
		std::unique_ptr<VansImpactDecalSystem> m_ImpactDecals;
		std::unique_ptr<VansSceneSurfaceQuery> m_CombatSurfaces;
		std::unique_ptr<Vans::VansSceneNavigationRuntime> m_NavigationRuntime;
		std::unique_ptr<Vans::VansRuntimeNavigationSources> m_NavigationSources;
		std::unique_ptr<VansEngine::VansPhysicsHeightfieldSnapshot> m_NavigationTerrain;
        std::optional<std::uint64_t> m_NavigationSourceObservation;
		std::unique_ptr<Vans::VansAIWorld> m_AIWorld;
		std::string m_NavigationSyncError;
		std::unique_ptr<Vans::VansTimelineRuntimeSystem> m_TimelineRuntime;
		std::unique_ptr<VansCameraControlArbiter> m_CameraControlArbiter;
		std::unique_ptr<VansVirtualCameraParameterStore> m_VirtualCameraParameters;
		friend class Vans::VansSceneGameplayComposition;
		friend class VansSceneAssembly;
		friend class VansProjectRenderPassRuntime;
        friend class VansSceneRenderResourceProjector;
        friend class VansSceneResourceBatchExecutor;
        friend class VansSceneRenderNodeBuilder;


	public:

		bool HasWaterNodes() const  { return m_HasWater && m_WaterSystem != nullptr; }





		VansWaterSystem* GetWaterSystem() const { return m_WaterSystem; }

		void SetWaterRuntimeConfig(const VansWaterConfig& config);

		void SetWaterSystem(VansWaterSystem* waterSystem) { m_WaterSystem = waterSystem; }

		VansRenderNode* GetTerrainRenderNode() const { return m_TerrainRenderNode; }
		bool SetTerrainInteraction(const Vans::VansTerrainInteraction& input, std::string& error);
		const Vans::VansTerrainInteraction& GetTerrainInteraction() const { return m_TerrainInteraction; }
		std::vector<VansSubmitResourceAccess> TerrainInteractionReadResources() const;



		void SetTerrainPhysicsNode(VansEngine::VansTerrainPhysicsNode* terrainPhysicsNode);

		void SetVegetationCollection(std::unique_ptr<VansVegetationCollection> collection);
		void SetCommittedPcgCollisionPlan(Vans::VansPcgCollisionPlan plan);
		bool InitializePcgPhysics(std::string& error);
        void CollectGIVoxelSources(std::vector<GIVoxelSource>& sources);
		VansGIVoxelSourceManager& GetGIVoxelSourceManager() { return m_GIVoxelSourceManager; }
		VansVegetationCollection* GetVegetationCollection() const { return m_VegetationCollection.get(); }
		void QueueVegetationUpdate(std::shared_ptr<const Vans::VansPcgBatchUpdate> update);
		void DiscardPendingVegetationUpdates();
		Vans::VansAssetGuid GetSplineAssetGuid() const { return m_SplineAssetGuid; }
		void SetSplineAssetGuid(Vans::VansAssetGuid guid) { m_SplineAssetGuid = guid; }
		const std::shared_ptr<const Vans::VansPcgSplineFieldSnapshot>& GetSplineFieldSnapshot() const { return m_SplineField; }
		std::shared_ptr<const Vans::VansTerrainAsset> ResolveEffectiveTerrain(Vans::VansAssetGuid guid) const;
		bool PublishSplineField(std::shared_ptr<const Vans::VansPcgSplineFieldSnapshot> field,
			std::string& error, bool retainFixedProbeLayout = false,
			const Vans::VansTerrainDirtyRect* changedHeights = nullptr);
		VansPcgSplineFieldResources* GetSplineFieldResources() const { return m_SplineFieldResources.get(); }

		const std::vector<VansRenderNode*>& GetOpaqueRenderNodes() const { return m_OpaqueRenderNodes; }
		std::vector<VansRenderNode*> CollectReflectionBakeMeshes(const VansVKDevice& device) const;
		VansTerrain* GetReflectionBakeTerrain() const;
		VansVegetationCollection* GetReflectionBakeVegetation() const;
		std::vector<uint32_t> CollectReflectionBakeLightSlots() const;
        void BeginDrawFrame() { m_FrameDraws.Begin(); }
        bool CanDraw(const VansDrawRequest& request, std::string& error) { return m_FrameDraws.CanDraw(*this, request, error); }
        bool SubmitDraw(const VansDrawRequest& request, std::string& error) { return m_FrameDraws.SubmitDraw(*this, request, error); }
        bool HasFrameDraws(const VansMaterial& material) const { return m_FrameDraws.Uses(material); }
		VansProjectRenderPassState& ProjectRenderPasses() { return m_ProjectRenderPasses; }
		const VansProjectRenderPassState& ProjectRenderPasses() const { return m_ProjectRenderPasses; }
		VansDrawSubmissionList& GetOpaqueDrawSubmissionScratch() { return m_OpaqueDrawSubmissionScratch; }

		const std::vector<VansRenderNode*>& GetHairRenderNodes() const { return m_HairRenderNodes; }

		const std::vector<VansRenderNode*>& GetTransparentRenderNodes() const { return m_TransParentRenderNodes; }

		const std::vector<VansRenderNode*>& GetForwardOpaquePreAtmosphereRenderNodes() const { return m_ForwardOpaquePreAtmosphereRenderNodes; }

		const std::vector<VansRenderNode*>& GetPostProcessRenderNodes() const { return m_PostProcessRenderNodes; }


		const std::vector<VansRenderNode*>& GetDecalRenderNodes() const { return m_DecalRenderNodes; }

        std::shared_ptr<const VansParticleRenderAsset> PrepareParticleRenderAsset(std::shared_ptr<const VansParticleAsset> asset);

		const std::vector<VansAnimationNode*>& GetAnimationNodes() const { return m_AnimationNodes; }
		const std::vector<VansRenderNode*>& GetAnimationRenderNodes(VansAnimationNode* node) const;
		VansAnimationFrameContext CreateAnimationFrameContext(VansAnimationNode& node,
			VansAnimationEvaluationPurpose purpose, float deltaTime = 0.0f) const;

		const std::vector<VansScriptObject*>& GetSceneObjects() const { return m_SceneObjects; }
		std::uint64_t GetSceneObjectCollectionGeneration() const
		{
			return m_SceneObjectCollectionGeneration;
		}
        void AttachParticlePreview(const std::shared_ptr<const VansParticleScenePreview>& preview)
        { m_ParticlePreview = preview; }
        VansSceneParticleDiagnostics CaptureParticleDiagnostics(bool includePoints = false) const;
        VansParticleDebugSnapshot CaptureParticleDebugSnapshot() const { return m_ParticleManager.CaptureDebugSnapshot(); }
		VansParticleManager& GetParticleManager() { return m_ParticleManager; }
		Vans::VansRuntimeWorld* GetRuntimeWorld() { return m_RuntimeWorld.get(); }
		const VansRenderSourcePreparationStats& GetRenderSourcePreparationStats() const { return m_RenderSourcePreparationStats; }
		const Vans::VansRuntimeWorld* GetRuntimeWorld() const { return m_RuntimeWorld.get(); }
		Vans::VansGameplayRuntime* GetGameplayRuntime() { return m_GameplayRuntime.get(); }
		const Vans::VansGameplayRuntime* GetGameplayRuntime() const { return m_GameplayRuntime.get(); }
		Vans::VansNavigationWorld* GetNavigationWorld();
		const Vans::VansNavigationWorld* GetNavigationWorld() const;
		Vans::VansAIWorld* GetAIWorld() { return m_AIWorld.get(); }
		const Vans::VansAIWorld* GetAIWorld() const { return m_AIWorld.get(); }
		VansSkeletonInstanceHandle RegisterSkeletonInstance(VansAnimationNode& animationNode)
		{
			return m_SkeletonAnchorRegistry.RegisterInstance(animationNode);
		}
		bool UnregisterSkeletonInstance(VansSkeletonInstanceHandle handle)
		{
			return m_SkeletonAnchorRegistry.UnregisterInstance(handle);
		}
		bool ApplyRuntimeComponentEnabled(
			Vans::VansComponentHandle component,
			bool effectiveEnabled);
		bool ApplyRuntimeActivity(const Vans::VansRuntimeCommandCommitResult& commit);
		bool SyncRuntimeAudioComponentFromFacade(VansScriptAudioComponent& component);
		bool SwitchRuntimeVideoSource(const std::string& componentGuid,
			const std::string& oldAssetGuid, const std::string& newAssetGuid);
		bool SyncRuntimeParticleComponentFromFacade(VansScriptParticleComponent& component);

		VansScriptObject* FindSceneObjectByName(const std::string& name) const { return FindObjectByName(name); }

		bool HasMultiMeshGroup(const std::string& name) const { return m_MultiMeshGroups.find(name) != m_MultiMeshGroups.end(); }

		MultiMeshGroup& GetOrCreateMultiMeshGroup(const std::string& name) { return m_MultiMeshGroups[name]; }

		MultiMeshGroup* FindAnimationMultiMeshGroup(const std::string& meshGroupName, const std::string& objectName, const std::string& entityGuid);

		uint32_t GetParentTransformID(uint32_t childTransformID) const { return m_TransformGraph.GetParent(childTransformID); }
		void MarkTransformOffsetDirty(uint32_t childTransformID) { m_TransformGraph.MarkWorldDirty(childTransformID); }


		void ClearTransformParentID(uint32_t childTransformID) { m_TransformGraph.ClearParent(childTransformID); }
		bool SetTransformAnchorReference(
			uint32_t childTransformID,
			uint32_t ownerTransformID,
			const Vans::VansSceneParentReference& parent,
			Vans::VansTransformReparentMode mode = Vans::VansTransformReparentMode::KeepLocal,
			const Vans::VansLocalTransform* anchorLocalTransform = nullptr);

		bool SetEntityParentReferenceByGuid(
			const std::string& childEntityGuid,
			const Vans::VansSceneParentReference* parent,
			Vans::VansTransformReparentMode mode);
		bool BindEntityToAnimationAttachmentProfileByGuid(
			const std::string& childEntityGuid,
			const Vans::VansSceneParentReference& parent);
		bool TryGetEntityParentReferenceByGuid(
			const std::string& childEntityGuid,
			Vans::VansSceneParentReference& parent,
			bool& hasParent) const;
		bool TryGetEntityLocalTransformByGuid(
			const std::string& entityGuid,
			Vans::VansLocalTransform& transform) const;
		bool SetEntityLocalTransformByGuid(
			const std::string& entityGuid,
			const Vans::VansLocalTransform& transform);
		bool TryGetEntityWorldTransformByGuid(
			const std::string& entityGuid,
			Vans::VansLocalTransform& transform) const;
		bool SetEntityWorldTransformByGuid(
			const std::string& entityGuid,
			const Vans::VansLocalTransform& transform);
		void ResolveAnimationTargetBindings(VansAnimationNode& node);
		std::vector<VansAnimationNode*> GetAnimationTargetDependencies(const VansAnimationNode& node) const;
		std::uint32_t FindAnimationTargetTransform(const std::string& entityGuid) const;
		bool EvaluateAnimationBatch(const std::vector<VansAnimationNode*>& nodes, float deltaTime, bool gameplay);
		void ApplyRagdollPose(VansAnimationNode& node);
		bool SetEntityNameByGuid(const std::string& entityGuid, const std::string& name);
		bool SetEntityActiveByGuid(const std::string& entityGuid, bool active);



		// Find an object by its logical name.

		VansScriptObject* FindObjectByName(const std::string& name) const;



	public:

		VansVKBuffer& GetInstanceTransformDataBuffer(std::uint32_t slot) { return m_InstanceTransformDataBuffers.at(slot); }
		const VansVKBuffer& GetInstanceTransformDataBuffer(std::uint32_t slot) const { return m_InstanceTransformDataBuffers.at(slot); }
		uint32_t AllocateTransformSlot();
		bool CreateInstanceTransformBuffer(VkDevice& device, VkDeviceSize size, uint32_t framesInFlight);
		bool SetInstanceTransformData(const ModelDataStruct& data, uint32_t slot);
	private:
		void UpdateMappedInstanceTransformData(const ModelDataStruct& data, uint32_t slot);

		std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_InstanceTransformDataBuffers;



	public:


		// ===== New: Reorganized descriptor set system =====

		// Global descriptor set (Set 0): Camera + Lights + Materials + IBL + Bindless
	private:

		VkDescriptorSetLayout m_GlobalDescriptorSetLayout = VK_NULL_HANDLE;

		VkDescriptorSet m_GlobalDescriptorSet = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_GlobalDescriptorSets;
		std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_SurfaceWeatherFrameBuffers;

	public:

		VkDescriptorSetLayout GetGlobalDescriptorSetLayout() const { return m_GlobalDescriptorSetLayout; }

		VkDescriptorSet GetGlobalDescriptorSet() const { return m_GlobalDescriptorSet; }
        bool BindProjectRenderPassOutputs(std::uint32_t slot);
		const std::vector<VkDescriptorSet>& GetGlobalDescriptorSets() const { return m_GlobalDescriptorSets; }
		bool BindFrameDescriptorSetsForSlot(std::uint32_t slot, std::uint32_t gbufferTargetSlot);



		// Object descriptor set (Set 2): transform SSBO shared by all geometry nodes.
	private:

		VkDescriptorSetLayout m_ObjectDescriptorSetLayout = VK_NULL_HANDLE;

		VkDescriptorSet m_ObjectDescriptorSet = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_ObjectDescriptorSets;

	public:

		VkDescriptorSetLayout GetObjectDescriptorSetLayout() const { return m_ObjectDescriptorSetLayout; }

		VkDescriptorSet GetObjectDescriptorSet() const { return m_ObjectDescriptorSet; }



		// Vertex deformation descriptor set (Set 3): skeletal skinning buffers.
		// Per-node for skinned geometry; static nodes bind this shared dummy set.
	private:

		VkDescriptorSetLayout m_VertexDeformationDescriptorSetLayout = VK_NULL_HANDLE;

		VkDescriptorSet m_VertexDeformationDescriptorSet = VK_NULL_HANDLE;  // shared dummy for static nodes

	public:

		VkDescriptorSetLayout GetVertexDeformationDescriptorSetLayout() const { return m_VertexDeformationDescriptorSetLayout; }

		VkDescriptorSet GetVertexDeformationDescriptorSet() const { return m_VertexDeformationDescriptorSet; }



		// Empty pass layout (Set 1) for passes that have no per-pass resources
	private:

		VkDescriptorSetLayout m_EmptyPassLayout = VK_NULL_HANDLE;

		VkDescriptorSet m_EmptyPassDescriptorSet = VK_NULL_HANDLE;

	public:

		VkDescriptorSetLayout GetEmptyPassLayout() const { return m_EmptyPassLayout; }

		VkDescriptorSet GetEmptyPassDescriptorSet() const { return m_EmptyPassDescriptorSet; }

		VkDescriptorSetLayout GetDecalPassLayout() const { return m_DecalPassLayout; }
		VkDescriptorSet GetCurrentDecalPassDescriptorSet() const;
		VkDescriptorSet GetDecalPassDescriptorSet(std::uint32_t slot) const
		{
			return slot < m_DecalPassDescriptorSets.size() ? m_DecalPassDescriptorSets[slot] : VK_NULL_HANDLE;
		}
		bool UpdateDecalPassDescriptorSet(std::uint32_t slot, std::uint32_t gbufferTargetSlot);
		std::vector<VansProjectedSplineDecalSource> CollectProjectedSplineDecals(const VansVKDevice& device) const;
		bool RecordTerrainRvtDecals(VansVKCommandBuffer& command, uint32_t slot, float terrainSize,
			uint32_t baseAxis, VkDescriptorSetLayout terrainLayout, VkDescriptorSet terrainSet);
		void DrawTerrainRvtDecalResolve(VansVKCommandBuffer& command, GlobalStateData state);
		bool HasTerrainRvtDecalResolve() const;
		VansVKImage* GetTerrainRvtDecalPhysicalImage() const;
		std::vector<VansVKImage*> GetTerrainRvtFeedbackImages() const;
		bool PrepareTerrainRvtFeedback(VansVKCommandBuffer& command, uint32_t slot);
		void RecordTerrainRvtFeedback(VansVKCommandBuffer& command, uint32_t slot);
		void FinishTerrainRvtFrame(bool accepted);
		void FinishTerrainRvtDecals(bool accepted);
		bool HasTerrainRvtDecalRoutes(uint32_t slot) const;
		void PopulateTerrainRvtDecalDiagnostics(TerrainRvtDiagnostics& diagnostics) const;
		void ResetTerrainRvtDecals();
	private:
		bool GrowTerrainRvtFrameSlotsAtIdle(uint32_t framesInFlight);
		void ShrinkTerrainRvtFrameSlotsAtIdle(uint32_t framesInFlight, uint64_t sceneEpoch);
		std::unique_ptr<VansTerrainRvtDecals> m_TerrainRvtDecals;
		std::unique_ptr<VansTerrainRvtFeedback> m_TerrainRvtFeedback;
		bool m_TerrainRvtOwnsProjectedSplines = false;
		VkDescriptorSetLayout m_DecalPassLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_DecalPassDescriptorSets;
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_DecalPassDescriptorsDirty{};
		std::array<std::array<VkDescriptorImageInfo, 3>, VansCommandRecordingConfig::MaximumFramesInFlight> m_DecalPassImages{};
	public:



		// Creates the global Set 0 descriptor set and writes all global resources into it

		void PrepareMaterialResources(VkDevice device, VansVKCommandBuffer& maintenance, uint32_t framesInFlight);
		void CreateGlobalDescriptorSet(VkDevice device);

		bool InitializeEnvironmentRendering(VansVKDevice& device);

		void ShutdownEnvironmentRendering();

		bool ReinitializeEnvironmentRendering(VansVKDevice& device);

		VansAtmosphereSystem* GetAtmosphereSystem() const
		{
			return m_AtmosphereSystem.get();
		}

		VansNearMediaSystem* GetNearMediaSystem() const
		{
			return m_NearMediaSystem.get();
		}

		VansVolumetricCloudSystem* GetVolumetricCloudSystem() const
		{
			return m_VolumetricCloudSystem.get();
		}

		void UpdateGlobalDescriptorSet();
		void UpdateGlobalDescriptorSetFor(VkDescriptorSet set, std::uint32_t slot);

		void WriteGlobalTileLightDescriptors(std::uint32_t slot,
			const VkDescriptorBufferInfo& header, const VkDescriptorBufferInfo& indices);

		VansSkyLighting& GetSkyLighting() { return m_SkyLighting; }
		const VansSkyLighting& GetSkyLighting() const { return m_SkyLighting; }

		bool PrepareReflectionProbeRuntime(VansVKDevice& device);
		VansAtmosphereLightingFrame BuildAtmosphereLightingFrame(
            const VansPreparedDirectionalLighting& prepared) const;
        bool PrepareSkyLighting(VansVKDevice& device);
		void PublishSkyLightingDescriptors();
		void WriteSkyLightingDescriptors(VkDescriptorSet globalSet, uint32_t slot);

		void BindWaterSystemGlobalDescriptors();

		void CreateSceneNodeDescriptorSets() { CreateNodeDescriptorSets(); }



	private:

		bool BindEnvironmentDescriptors(VansVKDevice& device);
		VansSkeletonAnchorRegistry m_SkeletonAnchorRegistry;
		Vans::VansTransformGraph m_TransformGraph;



	public:







		/// Are project resources loaded? (mesh/texture/shader)

		bool AreResourcesLoaded() const { return m_ResourcesLoaded; }
		bool HasProjectTextureStreams() const;
        void SetTextureDetail(uint32_t limit, float scale) { m_TextureDetailLimit = limit; m_TextureDensityScale = scale; }
        uint32_t TextureDetailLimit() const { return m_TextureDetailLimit; }
        float TextureDensityScale() const { return m_TextureDensityScale; }
		void CommitResidentTextureAtIdle(VansTexture& texture, VansTexture& candidate);

		VansEngine::VansPhysicsVehicle* GetVehicle() const { return m_Vehicle; }

		void RegisterPhysicsNode(VansEngine::VansPhysicsNode* physicsNode);

        bool ConfigureCloth(const std::string& entityGuid, const std::string& componentGuid,
            const Vans::VansSceneClothConfig& config, bool enabled, std::string& error);
        bool ApplyClothComponents(const std::vector<VansClothComponentUpdate>& updates,std::string& error);
        bool ValidateClothResponse(const std::string& entityGuid,const Vans::VansSceneClothConfig& candidate,std::string& error) const;
        bool RemoveCloth(const std::string& entityGuid);
        void ClearCloth();
        bool PrepareClothRenderResources();
        VansClothStatus GetClothStatus(const std::string& entityGuid) const;
        bool SetClothPreview(const std::string& entityGuid, bool playing, bool reset);
        bool CaptureClothSurface(const std::string& entityGuid,VansClothSurfaceSnapshot& surface,std::string& error) const;
		void RegisterCharacterControllerNode(VansEngine::VansCharacterControllerNode* controllerNode);

		const std::vector<VansEngine::VansPhysicsNode*>& GetPhysicsNodes() const { return m_PhysicsNodes; }

		bool RegisterAnimationRuntime(
			VansAnimationNode* animNode,
			std::unique_ptr<VansAnimationRenderBinding> gpuBinding);
        bool ConfigureHairPhysics(const std::string& entityGuid,
            const Vans::VansSceneHairPhysicsConfig& config, std::string& error);
        bool GenerateHairPhysicsGuides(const std::string& entityGuid,
            const Vans::VansSceneHairPhysicsConfig& config, std::vector<Vans::VansHairGuide>& guides, std::string& error);
        VansHairPhysicsStatus GetHairPhysicsStatus(const std::string& entityGuid) const;
        bool SetHairPhysicsPreview(const std::string& entityGuid, bool playing, bool reset);
        bool GenerateHairPhysicsAttachment(const std::string& entityGuid,
            const Vans::VansSceneHairPhysicsConfig& config, Vans::VansSerializedValue& region, std::string& error);

		/// Is a scene currently loaded and ready for rendering?

		bool IsSceneReady() const { return m_SceneState == VansSceneState::Ready; }





		VansSceneState GetSceneState() const { return m_SceneState; }





		bool IsSceneSwitching() const

		{

			return m_SceneState == VansSceneState::Unloading ||

				   m_SceneState == VansSceneState::Loading;

		}







		/// Load project-wide resources (mesh, texture, shader) from a

		/// AssetDatabase dependency closure. Called once after opening a project,

		/// before any scene is loaded.

		bool LoadProjectAssets(Vans::VansProjectManager& project,

			const Vans::VansSerializedValue& sceneDocument,

			const std::filesystem::path& sceneSourcePath, VansVKDevice* device);

		bool LoadPackagedProjectAssets(const Vans::VansProjectManager& project,
			const Vans::VansPackagedResourcePlan& packagePlan, VansVKDevice* device);
        bool EnsureProjectAssetDependencies(Vans::VansProjectManager& project,
            const Vans::VansSerializedValue& sceneDocument, const std::filesystem::path& sceneSourcePath,
            std::vector<Vans::VansSceneTextureResourceRequest>& textureReadmissions,
            std::vector<VansPreparedProjectShaderReplacement>& shaderReplacements);
        void AdmitResidentTextureStreamsAtIdle(const Vans::VansProjectManager& project,
            const std::vector<Vans::VansSceneTextureResourceRequest>& requests);



        bool PrepareSceneForRendering(
            const Vans::VansValidatedSceneSnapshot& document,
            const Vans::VansSceneProjectContext& project,
            VansPreparedSceneContent& prepared,std::string& error) const;

        // 只消费已校验的同一份计划，保留后续 Scene/GPU 构建与发布顺序。
        VansSceneLoadResult LoadSceneForRendering(
            const VansPreparedSceneContent& prepared,const Vans::VansSceneProjectContext& project,
            VansVKDevice* device,
            VansSceneLoadMode mode = VansSceneLoadMode::Editor,
            std::vector<VansPreparedProjectShaderReplacement>* shaderReplacements = nullptr,
            bool reuseFixedWorldLayout = false);





		// Find a render node by name across all render node lists

		VansRenderNode* FindRenderNodeByName(const std::string& name) const;
		const std::vector<VansRenderNode*>& GetSceneDrawNodes(VansProjectSceneBucket bucket) const;

		VansScriptObject* FindObjectByGuid(const std::string& guid) const;
		VansScriptObject* FindObjectByEntity(Vans::VansEntityHandle entity) const;

		VansRenderNode* FindPrimaryRenderNodeByEntityGuid(const std::string& guid) const;





		const VansWaterConfig& GetWaterConfig() const;
		VansWaterConfig& EditWaterConfig();



		void RegistRenderNode(VansRenderNode* renderNode, RenderNodeType type);

		// 丢弃尚未随 Entity 发布的节点批次；只用于 SceneBuild 失败回滚。
		void DiscardRenderNodeBuild(VansRenderNodeBuildResult& build);



		bool DestroyEntity(VansScriptObject* obj);
		bool DestroyEntities(const std::vector<VansScriptObject*>& entities);

		// 脚本和事件回调不得在遍历生命周期列表时直接释放实体。
		// 此接口把销毁推迟到下一个脚本帧边界，并统一清理实体拥有的全部子系统资源。
		bool QueueDestroyEntity(VansScriptObject* obj);

		// 创建独立动态实体，复用已加载静态渲染实体的网格和材质。
		Vans::VansEntityHandle SpawnPhysicsInstance(const Vans::VansProjectileSpawnRequest& request,
			const Vans::VansAssetObjectRepository& repository, std::string& error);
		Vans::VansProjectileSceneBackend MakeProjectileSceneBackend(const Vans::VansAssetObjectRepository& repository);
		Vans::VansDecalSceneBackend MakeDecalSceneBackend();
		Vans::VansCombatSceneBackend MakeCombatSceneBackend();
        Vans::VansVFXSceneBackend MakeVFXSceneBackend();
		bool PrepareCombatSurfaces(VansVKDevice& device);
		bool PrepareImpactDecalPools();
		const VansImpactDecalSystem* GetImpactDecals() const { return m_ImpactDecals.get(); }

		void FlushPendingEntityDestructions();

		bool GrowTransformBuffer(VkDevice& device, uint32_t newCapacity);





		void UpdateTransformDescriptorSet();
        void WriteFrameInputs(uint32_t slot);





		size_t GetTransformSlotCount()    const;

		size_t GetTransformSlotCapacity() const;

		float  GetTransformSlotUsage()    const;





	private:
		Vans::VansRuntimeCommandCommitResult DestroyEntityAfterGeometryRetired(VansScriptObject* obj, Vans::VansEntityHandle runtimeEntity);
		TransformSlotAllocator m_TransformSlotAllocator;

	public:



		void UnloadScene(VansVKDevice* device);





		void UnloadProjectResources(VansVKDevice* device);



		std::optional<VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(
			const VansRenderFramePreparationContext& context) override;

		// RT 只把已发布值写入当前退役帧资源，不再从代理反查逻辑模型槽。
		void PrepareRenderObjectFrameData(const VansRenderSceneFrameSnapshot& snapshot);
		void PrepareRenderBackendData(
			const VansRenderViewSnapshot& view,
			const VansRenderSceneFrameSnapshot& sceneSnapshot,
            const GlobalStateData& opaqueState,const GlobalStateData& shadowState,const GlobalStateData& punctualState,const GlobalStateData& worldState);







		void SyncLightTransforms();



		// spatial=true ? AudioComponent ????? OpenAL source?

		void UpdateAudioComponents(float deltaTime);

		void ReleaseAudioSourceBindings();

		void UpdateAudioReverbEnvironment(float deltaTime);



		// Per-frame skeletal animation CPU update + GPU bone matrix upload.

		void EvaluateAnimations(float deltaTime);
		bool BeginExternalAnimationEvaluation(VansAnimationNode* animationNode);
		void EndExternalAnimationEvaluation(VansAnimationNode* animationNode);
		bool EvaluateExternalAnimationStep(
			VansAnimationNode* animationNode, float deltaTime);
        void UploadAnimationRenderData(const VansRenderSceneFrameSnapshot& snapshot, bool resetHistory);
        void ResolveAnimationRenderFrame(bool accepted);
        bool ConfigureCrowd(VansVKDevice& device, const Vans::VansSceneCrowdConfig& config,
            const Vans::VansAssetObjectRepository& assets, std::string& error);
        void AdvanceCrowd(double seconds);
        std::uint32_t FindCrowdResident(const glm::vec3& origin, float rangeMeters,
            Vans::VansCrowdProximity* proximity = nullptr) const;
        Vans::VansCrowdMotionState GetCrowdMotionState() const;
        std::uint32_t GetCrowdCount() const;
        VansCrowdRuntimeStatistics GetCrowdStatistics() const;
        bool SubmitCrowdMotionCommands(const std::vector<Vans::VansCrowdMotionCommand>& commands,
            std::vector<Vans::VansCrowdMotionReceipt>& receipts, std::string& error);
        bool ReadCrowdMotionStatuses(const std::vector<std::uint32_t>& ids,
            std::vector<Vans::VansCrowdMotionStatus>& statuses, std::string& error) const;
        bool SubmitCrowdPlaybackCommands(const std::vector<VansCrowdPlaybackCommand>& commands, std::string& error);
        bool ReadCrowdPlaybackStatuses(const std::vector<std::uint32_t>& ids,
            std::vector<VansCrowdPlaybackStatus>& statuses, std::string& error) const;
        void FindNearbyCrowdResidents(const glm::vec3& origin, float rangeMeters, std::size_t limit,
            std::vector<std::uint32_t>& output) const;
        bool BeginCrowdInteraction(std::uint32_t id, Vans::VansCrowdControlLease& lease, std::string& error);
        bool EndCrowdInteraction(std::uint32_t id, std::uint64_t token, const glm::vec3& position,
            float heading, std::string& error);
        VansVKCrowdDrawBatch* GetCrowdDrawBatch() const { return m_CrowdDrawBatch.get(); }
        std::string_view GetCrowdRepresentation(std::uint32_t id, std::uint32_t& materialSet) const;
		void AdvanceCameraRuntime(double deltaSeconds);
		void UpdateActionsEarly(double deltaSeconds);
		void PrepareNavigation();
		bool SynchronizeNavigation(std::string& error);
        bool CaptureNavigationSources(const Vans::VansNavigationSettings& settings,
            Vans::VansNavigationSourceSnapshot& snapshot, std::uint64_t& observation, std::string& error);
        std::optional<std::uint64_t> GetNavigationSourceObservation() const { return m_NavigationSourceObservation; }
        const std::string& GetNavigationSynchronizationError() const { return m_NavigationSyncError; }
		void UpdateAI(double deltaSeconds);
		void UpdateNavigation(double deltaSeconds);
		bool RunActionLateContinuation();
		void UpdateTimelinesPostScript(double deltaSeconds);
		void BeginCameraControlFrame();
		void CaptureCameraControlBase();
		void ResolveCameraControlFrame();
		VansCameraControlArbiter& CameraControlArbiter();
		bool IsUserCameraLookSuppressed() const;
		void UpdateTimelinesCamera(double deltaSeconds);
		void UpdateTimelinePreviewsPostScript(double deltaSeconds);
		void UpdateTimelinePreviewsCamera(double deltaSeconds);
		bool PlayRuntimeTimeline(const std::string& componentGuid, bool restart);
		bool PauseRuntimeTimeline(const std::string& componentGuid);
		bool ResumeRuntimeTimeline(const std::string& componentGuid);
		bool StopRuntimeTimeline(const std::string& componentGuid);
		bool SeekRuntimeTimeline(const std::string& componentGuid, std::int64_t tick);
		bool GetRuntimeTimelineState(
			const std::string& componentGuid,
			std::string& state,
			std::int64_t& tick) const;
		std::string FindTimelineInstanceOwnerGuid(const std::string& assetGuid) const;
		bool StartTimelinePreview(
			const std::string& previewId,
			const std::string& canonicalJson,
			const std::string& ownerEntityGuid,
			bool safeEvents,
			bool includeSubTimelines,
			std::string& error);
		bool PlayTimelinePreview(const std::string& previewId);
		bool PauseTimelinePreview(const std::string& previewId);
		bool ConfigureTimelinePreviewPlayback(const std::string& previewId, double playRate,
			int direction, bool loopPlaybackRange, bool safeEvents, bool includeSubTimelines);
		bool SeekTimelinePreview(const std::string& previewId, std::int64_t tick, bool safeEdges);
		bool StopTimelinePreview(const std::string& previewId);
		bool GetTimelinePreviewState(const std::string& previewId, int& state, std::int64_t& tick) const;



		// Update per-node GPU data once per frame before command buffer recording.

		void UpdateRenderNodesDataBeforeRecord(
			const VansRenderViewSnapshot& view,
			const VansRenderSceneFrameSnapshot& sceneSnapshot);
		void MarkRenderNodeDescriptorSetsDirty();

		void SetMainCameraHiZCullSettings(const VansMainCameraHiZCullSettings& settings);
		const VansMainCameraHiZCullSettings& GetMainCameraHiZCullSettings() const { return m_MainCameraHiZCullSettings; }
		bool SetCameraLensLimits(
			const Vans::VansCameraLensLimits& limits,
			std::string& error);
		const Vans::VansCameraLensLimits& GetCameraLensLimits() const { return m_CameraLensLimits; }
		void SetEnvironmentSettings(const Vans::VansSceneEnvironmentSettingsConfig& settings)
		{
			m_EnvironmentSettings = settings;
			++m_EnvironmentSettingsGeneration;
		}

		VansRainRenderSystem* GetRainRenderSystem() const
		{
			return m_RainRenderSystem.get();
		}
        const Vans::IVansWindProvider& GetWindProvider() const { return m_WindRuntime; }
        const Vans::VansWindSettings& GetWindSettings() const { return m_WindRuntime.Settings(); }
        bool ApplyWindSettings(const Vans::VansWindSettings& settings, std::string& error)
        { return m_WindRuntime.ApplySettings(settings, error); }
		void SetRainSettings(const Vans::VansRainSettings& settings)
		{
			m_RainRuntime.Configure(settings);
		}
		bool ApplyRainSettings(
			const Vans::VansRainSettings& settings,
			std::string& error)
		{
			if (!Vans::ValidateRainSettings(settings, error))
				return false;
			m_RainRuntime.ApplySettings(settings);
			error.clear();
			return true;
		}
		bool ApplyRainPuddleFill(float puddleFill, std::string& error)
		{
			if (!m_RainRuntime.SetPuddleFill(puddleFill))
			{
				error = "Rain puddle-fill preview must be finite and within [0, 1]";
				return false;
			}
			error.clear();
			return true;
		}
		const Vans::VansRainSettings& GetRainSettings() const
		{
			return m_RainRuntime.Settings();
		}
		const Vans::VansRainState& GetRainState() const
		{
			return m_RainRuntime.State();
		}
    // 项目能力只限制运行时采集，不回写场景的作者设置。
    Vans::VansSceneSkyLightingSettingsConfig GetSkyLightingSettings() const
    {
        auto settings = m_EnvironmentSettings.skyLighting;
        settings.enabled = settings.enabled && m_StartupResources.features.HasSkyCaptureSource();
        return settings;
    }
		const Vans::VansSceneEnvironmentSettingsConfig& GetEnvironmentSettings() const
		{
			return m_EnvironmentSettings;
		}
		std::uint64_t GetEnvironmentSettingsGeneration() const
		{
			return m_EnvironmentSettingsGeneration;
		}

	private:
		bool ShouldDrawMainCameraNode(VansRenderNode* node);
		bool IsRenderNodeEnabledForCurrentFrame(const VansRenderNode* node) const;
		const VansRenderTransformFrameData* FindRenderNodeTransformForCurrentFrame(
			const VansRenderNode* node) const;

	public:





		void RecordFrameUploads(
			VansVKCommandBuffer& cmd, uint32_t frameSlot,
			const VansRenderSceneFrameSnapshot& sceneSnapshot,
            VansGILightingContentChanges& lightingChanges);
		void QueueTerrainRegionUpload(VansRenderTerrainRegionUpload upload);



    void UpdatePhysicsTransforms();
    void SyncAnimatedHurtBodies();







		void UpdateCharControllerTransforms();
		void PrepareCharacterLocomotion(float deltaTime);



		// Cloth: launch after pose collection, join before bounds extraction;
        // immutable raster geometry is uploaded only when a frame slot changes.

        bool BeginClothSimulation(double gameplayDelta,double previewDelta,const Vans::VansWindSample& wind);
        void CompleteClothSimulation(VansRenderFrameId frameId,VansRenderSceneFrameSnapshot& snapshot);
        void ResolveClothRenderFrame(bool submitted);

		void WriteClothResultsToStagingBuffers(const VansRenderSceneFrameSnapshot& snapshot);

		void RecordClothVertexUploads(
			VansVKCommandBuffer& cmd,
			const VansRenderSceneFrameSnapshot& snapshot);



		bool GrowRenderFrameSlotsAtIdle(uint32_t framesInFlight);
		void ShrinkRenderFrameSlotsAtIdle(uint32_t framesInFlight);



		void RemoveRenderNodeFromVector(VansRenderNode* node);

		std::vector<VansRenderNode*> CollectSSBOManagedRenderNodes() const;

		const std::unordered_map<std::string, MultiMeshGroup>& GetMultiMeshGroups() const { return m_MultiMeshGroups; }





		void UpdateLightComponentIndex(int oldIndex, int newIndex, VansLightType type);



	private:

		bool RemoveLightByIndex(int index, VansLightType type);


		// Helper: loads or reuses a texture by its absolute file path.

		// Returns the existing VansTexture* if one with the same name was already loaded.

		VansTexture* LoadOrGetTexture(const std::string& absPath, bool isSRGB);



	public:



		std::unique_ptr<VansRayTracingGeometry> PrepareRayTracingGeometry(VansVKDevice* device,VansVKCommandBuffer* command,
            const VansRayTracingGeometryEdits& edits={});
        void PublishRayTracingGeometry(std::unique_ptr<VansRayTracingGeometry> geometry);
        bool RefreshRayEmissionAtIdle(const VansEmissionInputs& proposed);
        void PublishRayTracingMaterialBindings(VansRayTracingMaterialBindings bindings);
        const VansRayTracingGeometry& GetRayTracingGeometry() const {return *m_RayTracingGeometry;}



		void ReleaseASTempBuffer(VansVKDevice* vans_device);



	public:



		void PrepareWorldShadowInput(const VansRenderSceneFrameSnapshot& snapshot,const VansShadowCasterStore& casters);
        const VansWorldShadowInput& GetPreparedWorldShadowInput() const { return m_PreparedWorldShadowInput; }
        void DrawWorldShadow(VansVKCommandBuffer& cmd,GlobalStateData state,const glm::mat4& tileViewProjection);
		bool PrepareCascadeShadowContent(int cascade,const std::vector<std::uint32_t>& selected,VansVKCascadeShadowKey& key);
		void BuildCascadeShadowSubmission(int cascade,const VansCascadeShadowDrawPlan& plan,bool dynamicOnly,
            VansShadowDrawSubmissionList& submission);
        void DrawShadowNodes(const VansCascadeShadowDrawPlan& plan);
        void DrawShadowNodes(VansVKCommandBuffer& cmd,GlobalStateData globalStateData,const VansCascadeShadowDrawPlan& plan);
		void DrawVegetationShadowNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData);






		VansPunctualShadowDrawPlan BuildPunctualShadowDrawPlan(
			const std::vector<VansPunctualShadowRenderJob>& jobs) const;
		void DrawPunctualShadowJob(
			const VansPunctualShadowRenderJob& job,
			const std::vector<std::uint32_t>& selectedNodes);






		template<class Visitor>
		void ForEachPublishedOpaqueShader(Visitor&& visit) const
		{
			for (const auto& entry : m_PreparedOpaqueShaderUsers)
				visit(*entry.first);
		}
		bool BuildOpaqueDrawSubmission(GlobalStateData globalStateData, VansDrawSubmissionList& submission, bool gpuVisibility = false,
            class VansPathGBuffer* primary = nullptr);

		void DrawHairNodes(VkDevice& device, VansVKCommandBuffer& command, GlobalStateData state,
			const char* passName, const struct VansHairLightingBinding& lighting);




		void DrawTerrainNode(bool shadowPass = false);
		void DrawTerrainNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData, bool shadowPass = false);








		void DrawVegetationNode(VansVKCommandBuffer& cmd, GlobalStateData globalStateData);



		void DrawForwardOpaquePreAtmosphereNodes();



		void DrawTransParentNodes();
        const VansParticleRenderSystem& GetPreparedParticles() const { return m_ParticleRenderSystem; }
		bool BuildTransparencyCaptureSubmission(GlobalStateData globalState, const VansTransparencyCaptureWorkload& preflight,
			const struct VansHairLightingBinding& hair, VansTransparencyFrozenFrame& submission, std::string& error);
        void ResolveParticleRenderFrame(bool accepted);
		bool QueryTransparencyCaptureInput(std::uint32_t width, std::uint32_t height,
			VansTransparencyCaptureWorkload& workload, std::string& error);
		std::string DescribeTransparencyCaptureInput(const VansTransparencyCaptureWorkload& workload);








		void DrawPostProcessNodes();








		void DrawDecalNodes(VansVKCommandBuffer& cmd, GlobalStateData globalStateData);
		bool BuildDecalDrawSubmission(GlobalStateData globalStateData, VansDrawSubmissionList& submission);



		void PrewarmDeferredShading(VkDevice& device, GlobalStateData state, VansPipelineBuild (&build)[2]);
		void PrewarmTransparentShading(VkDevice& device, GlobalStateData state, VansPipelineBuild& build);
		void DeferredShading(VansVKCommandBuffer& cmd, GlobalStateData state);



	public:



		void InjectCamera(VansCamera* camera);



		VansMaterialManager* GetMaterialManager() { return &m_MaterialManager; }
		void RefreshClothLightingTextures(const VansClothInputs& material);



		VansReflectionProbeSystem* GetReflectionProbeSystem() { return &m_ReflectionProbeSystem; }

		const VansReflectionProbeSystem* GetReflectionProbeSystem() const { return &m_ReflectionProbeSystem; }

		VansPostProcessProfile& GetPostProcessProfile() { return m_PostProcessProfile; }
		const VansPostProcessProfile& GetPostProcessProfile() const { return m_PostProcessProfile; }
        VansPostProcessCompositor& GetPostProcessCompositor() { return m_PostProcessCompositor; }
        bool BeginPostProcessOverride(const std::string& owner, std::uint64_t& token,
            VansPostProcessProfile& base, std::string& error);
        bool UpdatePostProcessOverride(const std::string& owner, std::uint64_t token,
            const VansPostProcessProfile& value, std::string& error);
        bool ReleasePostProcessOverride(const std::string& owner, std::uint64_t token, std::string& error);
		const VansScreenSpacePunctualShadowSettings& GetScreenSpacePunctualShadowSettings() const
		{ return m_ScreenSpacePunctualShadowSettings; }
		void ApplyScreenSpacePunctualShadowSettingsAtIdle(const VansScreenSpacePunctualShadowSettings& settings,
			VansVKDevice* device);

		const VansGISettings& GetGISettings() const { return m_GISettings; }

		void SetGISettings(const VansGISettings& settings)
		{
			VansGISettings normalizedSettings = settings;
			NormalizeGISettings(normalizedSettings);
			const bool resourceLayoutChanged =
				!GISettingsResourceLayoutEquals(m_GISettings, normalizedSettings);

			m_GISettings = normalizedSettings;
			if (resourceLayoutChanged)
			{
				m_GIProbeResourcesDirty = true;
			}
			m_GIParametersDirty = true;
		}

		bool ReplaceAnimationRuntimeController(
			VansAnimationNode* animNode,
			std::unique_ptr<VansAnimationController> controller);
		bool ExchangeAnimationRuntimeController(
			VansAnimationNode* animNode,
			std::unique_ptr<VansAnimationController> controller,
			std::unique_ptr<VansAnimationController>& previousController);

		bool AreGIProbeResourcesDirty() const { return m_GIProbeResourcesDirty; }
		bool AreGIParametersDirty() const { return m_GIParametersDirty; }
		void ClearGIProbeResourcesDirty() { m_GIProbeResourcesDirty = false; }
		void ClearGIParametersDirty() { m_GIParametersDirty = false; }



		VansRectLightRenderResources& GetRectLightRenderResources() { return m_RectLightRenderResources; }
		const VansRectLightRenderResources& GetRectLightRenderResources() const { return m_RectLightRenderResources; }
		void SetStartupResources(const VansRenderStartupResources& resources) { m_StartupResources = resources; }
		bool IsPhysicalSkyEnabled() const { return m_StartupResources.features.physicalSky; }
		const VansLightingFeatures& LightingFeatures() const { return m_StartupResources.lightingFeatures; }
		VansLightManager* GetLightManager() { return &m_LightManager; }
		const VansLightManager* GetLightManager() const { return &m_LightManager; }



		VansIESProfileManager* GetIESProfileManager() { return &m_IESProfileManager; }



		VansCamera* GetCamera() { return m_Camera; }

		const VansCamera* GetCamera() const { return m_Camera; }



		VansVideoManager* GetVideoManager() { return &m_VideoManager; }

		const VansVideoManager* GetVideoManager() const { return &m_VideoManager; }



		VansEngine::VansAudioManager* GetAudioManager() { return &m_AudioManager; }

		const VansEngine::VansAudioManager* GetAudioManager() const { return &m_AudioManager; }

		const VansEngine::AudioVoiceBudgetSettings& GetAudioVoiceBudgetSettings() const { return m_AudioVoiceBudgetSettings; }

		static VansEngine::AudioReverbZoneState MakeAudioReverbZoneState(
			const Vans::VansRuntimeAudioReverbZoneComponent& zone, const Vans::VansTransform& transform);
		void SetAudioMaxActiveVoices(std::size_t maxActiveVoices);
		void SetAudioSourceLimit(std::size_t sourceLimit);



		VansSceneLoadMode GetLoadMode() const { return m_LoadMode; }



		VkAccelerationStructureKHR GetTopAS(std::uint32_t slot) const { return m_RayTracingGeometry->slots.at(slot).top; }
        void ReleaseRayTracingAS();
        void AppendClothUploadResources(VansFrameSubmitNode& node) const;
        void AppendClothDrawResources(VansFrameSubmitNode& node) const;
        uint64_t GetRayTracingGeometryRevision() const { return m_RayTracingGeometryRevision; }
        void NotifyRayMaterialStructureChanged() { ++m_RayTracingGeometryRevision; }





		bool HasDecalNodes() const
		{
			for (const auto* node : m_DecalRenderNodes) if (node && node->IsEnabled()) return true;
			return false;
		}



		bool HasForwardOpaquePreAtmosphereNodes() const { return !m_ForwardOpaquePreAtmosphereRenderNodes.empty(); }



	private:





        std::unique_ptr<VansRayTracingGeometry> m_RayTracingGeometry=std::make_unique<VansRayTracingGeometry>();
        uint64_t m_RayTracingGeometryRevision=0;

	private:



		VansSceneState   m_SceneState    = VansSceneState::Empty;
		std::uint64_t m_RenderSceneEpoch = 1;

		VansSceneLoadMode m_LoadMode     = VansSceneLoadMode::Editor;

		bool m_ResourcesLoaded = false;
		std::vector<std::string> m_ProjectMaterialGuids;
		std::uint64_t m_SceneProjectGeneration = 0;
		const Vans::VansAssetObjectRepository* m_SceneProjectRepository = nullptr;

		bool m_UsingPackagedProjectAssets = false;

        // Loaded shader resources borrowed through scene/project structural transactions.
        VansGraphicsShader* m_WorldShadowShader=nullptr;
        VansGraphicsShader* m_TreeWorldShadowShader=nullptr;
        VansGraphicsShader* m_TerrainWorldShadowShader=nullptr;
		VansVKDevice* m_RuntimeResourceDevice = nullptr;
		std::unique_ptr<VansGpuCommands> m_GpuCommands;
        VansProjectRenderPassState m_ProjectRenderPasses;
		Vans::VansTerrainInteraction m_TerrainInteraction;
		void ExtractProjectRenderPassFrame(VansRenderSceneFrameSnapshot& snapshot, const glm::vec3& cameraPosition);
        void CollectProjectRenderPassDraws(VansProjectRenderPassFrameInput& frame) const;
		IVansRenderThreadTransactionExecutor* m_RenderThreadTransactionExecutor = nullptr;







	private:

		VansVideoManager m_VideoManager;







		// AssetDatabase records are uploaded by the legacy resource batch executor and released with the project.

		VansEngine::VansAudioManager m_AudioManager;
		VansEngine::AudioVoiceBudgetSettings m_AudioVoiceBudgetSettings;
		float m_AudioEnvironmentReverbWetGain = 1.0f;
		std::size_t m_AudioOcclusionQueryCursor = 0;
		bool m_AudioHasLastListenerPosition = false;
		float m_AudioLastListenerX = 0.0f;
		float m_AudioLastListenerY = 0.0f;
		float m_AudioLastListenerZ = 0.0f;
		float m_AudioListenerVelocityX = 0.0f;
		float m_AudioListenerVelocityY = 0.0f;
		float m_AudioListenerVelocityZ = 0.0f;



	private:

		// Keep newly added scene data at the end to preserve existing member offsets.

		VansGISettings m_GISettings;
		bool m_GIProbeResourcesDirty = false;
		bool m_GIParametersDirty = false;
		VansPostProcessProfile m_PostProcessProfile;
		VansScreenSpacePunctualShadowSettings m_ScreenSpacePunctualShadowSettings;
        VansPostProcessCompositor m_PostProcessCompositor;
        std::vector<VansPostProcessLayer> m_PostProcessLayerScratch;

	};

}



extern VansGraphics::VansScene* m_Scene;
