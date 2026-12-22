#pragma once

//#include "VulkanCore/VansMesh.h"
#include "../VansNode.h"
#include "VansMaterial.h"
#include "../SceneCore/VansSceneImpactDecalConfig.h"
#include "VansRenderBounds.h"
#include "VansVertexDeformationState.h"
#include "WeatherCore/VansSurfaceWeather.h"
#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "BRDFData/VansLight.h"
#include "VansRenderRuntimeConfig.h"
#include <array>
#include <cstdint>
#include <vector>
#include <queue>
#include <optional>
#include <functional>
#include <string_view>

namespace VansGraphics
{
	class VansPipelineBuild;
	struct VansDrawPacket;
    struct VansGraphicsDrawBinding;
    enum class VansRenderNodeChange : std::uint32_t
    {
        Resources=1u, DrawState=2u, Geometry=4u, Enabled=8u, MaterialParameters=16u
    };
    class VansClothRenderBinding;
	enum  RenderNodeType
	{
		NONE_NODE = 0,
		OPAQUE_NODE = 1 << 0,
		TRANSPARENT_NODE = 1 << 1,
		POSTPROCESS_NODE = 1 << 2,
		DEFERRED_NODE = 1 << 4,
		TERRAIN_NODE = 1 << 6,
		VEGETATION_NODE = 1 << 7,
		DECAL_NODE = 1 << 8,    // OBB 贴花节点，叠写 GBuffer
		WATER_NODE = 1 << 10,   // 水面节点，独立 Water GBuffer Pass
		FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE = 1 << 11,
		HAIR_NODE = 1 << 12,
	};

	struct alignas(16) ModelDataStruct
	{
		glm::mat4x4 ModelMatrix;
		glm::mat4x4 NormalMatrix;
		glm::vec4 Postion;
		glm::vec4 Scale;
		glm::mat4x4 PrevModelMatrix;
	};

	class VansCamera;
	class VansRenderNode : public VansNode
	{
        std::string m_NodeNameValue;
        VansMesh* m_MeshValue = nullptr;
        VansClothRenderBinding* m_ClothRenderBindingValue = nullptr;
        std::optional<VansRenderBounds> m_ClothWorldBoundsValue;
        VansMesh* m_DrawMeshValue = nullptr;
        std::vector<VansMesh*> m_DrawLodMeshesValue;
        VansMaterial* m_MaterialValue = nullptr;
        bool m_RayTracingEnabledValue = true;
        bool m_InstanceRefractionGlitch = false;
        std::uint8_t m_InstanceGlitchStrength = 0;
        std::uint32_t m_GroundWeatherEffectsValue = VANS_GROUND_WEATHER_NONE;
        uint32_t m_DecalReceiverIdValue = 0;
        float m_DecalMinimumNormalDotValue = -1.0f;
        VansVertexDeformationState m_VertexDeformationStateValue;
        bool m_HasSkeletonBoneValue = false;
        bool m_AnimationEnabledValue = false;
        ModelDataStruct m_ModelDataValue;
        int m_TransfromIndexValue = -1;
        uint32_t m_TransformIDValue = UINT32_MAX;
        bool m_OwnsTransformValue = true;
		public:

			VansRenderNode(VkDevice& device, RenderNodeType type);
            VansRenderNode(const VansRenderNode&)=delete;
            VansRenderNode& operator=(const VansRenderNode&)=delete;
            VansRenderNode(VansRenderNode&&)=delete;
            VansRenderNode& operator=(VansRenderNode&&)=delete;

			virtual ~VansRenderNode();

        std::string const& m_NodeName = m_NodeNameValue;

			// If non-empty, this node was auto-generated as part of a multi-mesh group.
			// The hierarchy window uses this to group children under a parent tree node.
			std::string m_ParentGroupKey;

        VansMesh* const& m_Mesh = m_MeshValue;
        VansClothRenderBinding* const& m_ClothRenderBinding = m_ClothRenderBindingValue;
            // Main-owned extraction bounds; consumers receive frame snapshots.
        std::optional<VansRenderBounds> const& m_ClothWorldBounds = m_ClothWorldBoundsValue;

			// Optional visual geometry selected for the current draw submission. This
			// is intentionally separate from m_MeshValue: LOD only changes draw packets.
			// A null value keeps the source mesh as the draw geometry.
        VansMesh* const& m_DrawMesh = m_DrawMeshValue;
			// Scene-built variants indexed by LODGroup level minus one.
        std::vector<VansMesh*> const& m_DrawLodMeshes = m_DrawLodMeshesValue;

			// Original model asset and serialized submesh identity.
			// m_MeshValue may point at the current runtime slice implementation
			// (sourceMesh->m_SubMeshes[m_SubmeshIndex]).
			VansMesh* m_SourceMesh = nullptr;
			uint32_t m_SubmeshIndex = UINT32_MAX;
			std::string m_EntityGuid;
			std::string m_RenderLayer = "Default";
			std::string m_ParentEntityGuid;

			VansMesh* GetDrawMesh() const { return m_DrawMeshValue ? m_DrawMeshValue : m_MeshValue; }
			VansMesh* ResolveDrawLod(std::uint32_t level) const;
			std::uint32_t GetDrawSkinStream(const VansMesh* mesh) const;
			void SetDrawMesh(VansMesh* mesh);

        VansMaterial* const& m_Material = m_MaterialValue;
            using SourceChangeObserver=std::function<void(VansRenderNode&,VansRenderNodeChange)>;
            void SetSourceChangeObserver(SourceChangeObserver observer) { m_SourceChangeObserver=std::move(observer); }
            void NotifySourceChanged(VansRenderNodeChange change);
            void SetMaterial(VansMaterial* material);
            void SetMesh(VansMesh* mesh);
            void SetDrawLodMeshes(std::vector<VansMesh*> meshes);
            void SetGroundWeatherEffects(std::uint32_t effects);
            bool HasInstanceRefractionGlitch() const { return m_InstanceRefractionGlitch; }
            void SetInstanceRefractionGlitch(bool enabled)
            {
                if (m_InstanceRefractionGlitch == enabled) return;
                m_InstanceRefractionGlitch = enabled;
                NotifySourceChanged(VansRenderNodeChange::DrawState);
            }
            std::uint8_t InstanceGlitchStrength() const { return m_InstanceGlitchStrength; }
            void SetInstanceGlitchStrength(std::uint8_t strength)
            {
                if (m_InstanceGlitchStrength == strength) return;
                m_InstanceGlitchStrength = strength;
                NotifySourceChanged(VansRenderNodeChange::DrawState);
            }
            void SetRayTracingEnabled(bool enabled);
            void SetSkeletonBoneEnabled(bool enabled);
            void SetAnimationEnabled(bool enabled);
            void SetVertexDeformationState(VansVertexDeformationState state);
            void SetTransformSlot(std::int32_t slot);
            void ShareTransform(const VansRenderNode& source);
            void TakeTransformOwnershipFrom(VansRenderNode& previous);
            void SetClothWorldBounds(std::optional<VansRenderBounds> bounds);
            void SetClothRenderBinding(VansClothRenderBinding* binding);
            void SetDecalReceiverId(std::uint32_t receiver);
            void SetDecalMinimumNormalDot(float value);
            void PublishMaterialDrawBindings();
            const VansGraphicsDrawBinding* GetPublishedDrawBinding(const VansMesh* mesh,std::string_view pass) const;
            const std::vector<VkDescriptorSet>& BorrowPrimaryDescriptorSets() const { return m_UsedDescSets; }

			// Per-instance GI ray-tracing participation. Transparent/transmission
			// materials are always disabled even when the serialized mode is "auto".
        bool const& m_RayTracingEnabled = m_RayTracingEnabledValue;
		// PCG 道路投影使用独立 pass，避免复用普通弹坑贴花的材质语义。
		bool m_UsesRoadDecalPass = false;
		bool m_UsesSplineDecalPass = false;
		// 贴花节点可覆盖材质默认排序值；投影道路总是使用样条排序值。
		std::optional<int> m_DecalSortPriority;
		// 由节点渲染角色声明是否接收地表天气。参数始终来自统一帧契约，
		// 节点不缓存 WeatherCore 或 Terrain 配置。
        std::uint32_t const& m_GroundWeatherEffects = m_GroundWeatherEffectsValue;

			// Position.w / Scale.w 是保留实例分量；通过帧快照携带贴花接收组与角度阈值。
        uint32_t const& m_DecalReceiverId = m_DecalReceiverIdValue;
        float const& m_DecalMinimumNormalDot = m_DecalMinimumNormalDotValue;

			// Vertex deformation state owns shader-facing skinning resources.
        VansVertexDeformationState const& m_VertexDeformationState = m_VertexDeformationStateValue;

			// Scene diagnostics retain only semantic flags. GPU resource identity lives
			// in m_VertexDeformationStateValue.
        bool const& m_HasSkeletonBone = m_HasSkeletonBoneValue;
        bool const& m_AnimationEnabled = m_AnimationEnabledValue;


		//GPU 数据
        ModelDataStruct const& m_ModelData = m_ModelDataValue;

		// 共享 Transform SSBO 中的槽位索引。默认 -1 表示"未分配槽位"：
		// PrepareInstanceTransformData 仅为 Opaque/Transparent/Decal 节点分配真实索引，
		// 其余节点（Deferred/Terrain/Water/Vegetation 等）保持 -1，
		// UpdateModelData 的 `m_TransfromIndexValue >= 0` 守卫会跳过 SSBO 写入，
		// 避免未分配节点（如 Water）误写槽位 0 覆盖第一个不透明物体（如 Gun）的 Transform。
        int const& m_TransfromIndex = m_TransfromIndexValue;

		// ID-based Data Access
        uint32_t const& m_TransformID = m_TransformIDValue;
		VkDevice m_Device = VK_NULL_HANDLE;

		// When false, this node shares another node's transform and must NOT free it.
        bool const& m_OwnsTransform = m_OwnsTransformValue;

		// Make this node share another node's transform (does not allocate/free).
		void ShareTransform(uint32_t sharedID)
		{
				const auto generation=Vans::VansTransformStore::IsAllocated(sharedID)
                    ? Vans::VansTransformStore::GetGeneration(sharedID):0u;
                if(m_TransformIDValue==sharedID && m_TransformBindingGeneration==generation)return;
				if (m_OwnsTransformValue && m_TransformBindingGeneration!=0 &&
                    Vans::VansTransformStore::GetGeneration(m_TransformIDValue)==m_TransformBindingGeneration)
				Vans::VansTransformStore::Release(m_TransformIDValue);
			m_TransformIDValue = sharedID;
				m_TransformBindingGeneration=generation;
			m_OwnsTransformValue = false;
                m_ModelTransformId=UINT32_MAX;m_ModelTransformRevision=0;m_TransformBoundsPublished=false;
				NotifySourceChanged(VansRenderNodeChange::Resources);
		}
            std::uint32_t GetTransformBindingGeneration() const { return m_TransformBindingGeneration; }

		RenderNodeType GetNodeType() const { return m_NodeType; }
		void SetNodeType(RenderNodeType type) { if(m_NodeType!=type){m_NodeType=type;NotifySourceChanged(VansRenderNodeChange::Resources);} }

	protected:

		RenderNodeType m_NodeType;

		//描述符相关
		VkDescriptorSetLayout modelBufferLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> modelBufferDescriptorSets;
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_AnimationDescriptorDirtySlots{};
		bool EnsureAnimationDescriptorSets();
		void UpdateAnimationDescriptorSetForSlot(std::uint32_t slot);

		//sampler imgae 描述符
		VkDescriptorSetLayout textureResourceLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> textureResourceDescriptorSets;

		VkDescriptorSetLayout frameBufferInputLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> frameBufferInputDescriptorSets;

		void DestroyDescriptorSets();


		std::vector<VkDescriptorSetLayout> m_UsedDescSetLayouts;

		std::vector<VkDescriptorSet> m_UsedDescSets;

		bool m_DescriptorsetsDirty;

		bool m_DescriptorsetsSetDone;

		bool CheckRenderNodeState();
		void DrawPass(VansVKCommandBuffer& cmd, GlobalStateData& state, const char* pass, uint32_t count = 1);

		bool ValidateDescriptorBindings(
			const char* passName,
			const std::vector<VkDescriptorSetLayout>& layouts,
			const std::vector<VkDescriptorSet>& sets) const;

		// Helper function to compute model matrix from transform
		bool ComputeModelDataFromTransform();
		void UpdateWorldBoundsFromModelData();

	protected:
        struct MaterialDrawBinding final
        {
            const VansMesh* mesh=nullptr;
            std::string_view pass;
            const VansGraphicsDrawBinding* binding=nullptr;
        };
        using MaterialDrawBindings=std::vector<MaterialDrawBinding>;
        static void AppendMaterialDrawBinding(MaterialDrawBindings& prepared,VansMesh* mesh,
            std::string_view passName,const VansMaterialPassBinding* pass,const std::vector<VkDescriptorSetLayout>& layouts);
        virtual void CollectMaterialDrawBindings(MaterialDrawBindings& prepared);
    private:
		SourceChangeObserver m_SourceChangeObserver;
        MaterialDrawBindings m_MaterialDrawBindings;
        VansMaterial* m_DependencyMaterial=nullptr;
        bool m_PrimaryDescriptorsPublished=false;
        std::uint32_t m_TransformBindingGeneration=0;
        bool m_ModelDataInitialized=false;
        void ReleaseMaterialDrawBindings();
        void RefreshMeshSourceObservers();
        std::vector<std::pair<VansMesh*,std::uint64_t>> m_MeshSourceObservers;
    protected:
        void OnEnable() override { NotifySourceChanged(VansRenderNodeChange::Enabled); }
        void OnDisable() override { NotifySourceChanged(VansRenderNodeChange::Enabled); }
        void OnDestroy() override { NotifySourceChanged(VansRenderNodeChange::Enabled); }
    private:
		void PublishWorldBounds(const VansRenderBounds& bounds);
		VansRenderBounds m_WorldBounds;
		bool m_HasWorldBounds = false;
		// 已发布的 bounds 由节点拥有。写入端推进版本，帧消费者只读同一结果。
		std::uint32_t m_ModelTransformId = UINT32_MAX;
		std::uint64_t m_ModelTransformRevision = 0;
		std::uint32_t m_BoundsTransformId = UINT32_MAX;
		std::uint64_t m_BoundsTransformValueRevision = 0;
		std::uint64_t m_BoundsLocalOBBRevision = 0;
		std::uint64_t m_TransformBoundsRevision = 0;
		bool m_TransformBoundsPublished = false;

	public:
		void virtual CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) {};

		void virtual UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) {};

		virtual void UpdateDescriptorSets(VansMaterialManager& materialManager) {}

		virtual void RefreshAnimationDescriptorSet() {}

		virtual void MarkAnimationDescriptorDirty() {}

		virtual void MarkDescriptorSetsDirty() { m_DescriptorsetsDirty = true; }
		virtual void BindFrameDescriptorSets(
			VkDescriptorSet globalSet, VkDescriptorSet objectSet, std::uint32_t slot)
		{
			(void)slot;
			if (!m_UsedDescSets.empty()) m_UsedDescSets[0] = globalSet;
			if (m_UsedDescSets.size() > 2) m_UsedDescSets[2] = objectSet;
		}

		void RecreateDescriptorSets(
			VansCamera* camera,
			VansLightManager& lightManager,
			VansMaterialManager& materialManager);

		static std::uint64_t GetDescriptorValidationFailureCount();
		static void ResetDescriptorValidationFailureCount();

		void OverridePassDescriptorSet(uint32_t setIndex, VkDescriptorSetLayout layout, VkDescriptorSet descriptorSet)
		{
			if (setIndex < m_UsedDescSetLayouts.size() && setIndex < m_UsedDescSets.size())
			{
				m_UsedDescSetLayouts[setIndex] = layout;
				m_UsedDescSets[setIndex] = descriptorSet;
                if(m_NodeType==OPAQUE_NODE)
                {
                    PublishMaterialDrawBindings();
                    NotifySourceChanged(VansRenderNodeChange::Resources);
                }
			}
		}

		// Main 提取当前帧值，backend 只消费对应 immutable snapshot。
		bool PrepareModelDataForRenderFrame();
		const ModelDataStruct& GetPreparedModelData() const { return m_ModelDataValue; }
		void UpdateWorldBoundsFromTransform();
		bool HasWorldBounds() const { return m_HasWorldBounds; }
		const VansRenderBounds& GetWorldBounds() const { return m_WorldBounds; }
		std::uint64_t GetTransformBoundsRevision() const { return m_TransformBoundsRevision; }

		void BeforeDrawCall();

		bool HasValidSkeletalSkinningResources() const;
		std::uint32_t BuildVertexFeatureMask() const;

		virtual void Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state);

		bool BuildPrimaryDrawPacket(
			VkDevice& device,
			GlobalStateData globalState,
			const char* passName,
			int passUser0,
			std::uint64_t orderGroup,
			std::uint64_t stableOrder,
			float cameraDepth,
			VansDrawPacket& packet);

		bool BuildPassDrawPacket(
			VkDevice& device,
			GlobalStateData globalState,
			const char* passName,
			VansGraphicsShader* shader,
			const std::vector<VkDescriptorSet>& descriptorSets,
			const std::vector<VkDescriptorSetLayout>& descriptorSetLayouts,
			int passUser0,
			std::uint64_t orderGroup,
			std::uint64_t stableOrder,
			float cameraDepth,
			VansDrawPacket& packet);

		bool CopyProjectDrawBindings(std::vector<VkDescriptorSetLayout>& layouts, std::vector<VkDescriptorSet>& sets) const
		{
			// 就绪性由真实布局/集合决定；Vegetation 的专用初始化标记不适用于普通节点。
			if (m_UsedDescSetLayouts.size() < 4 || m_UsedDescSets.size() != m_UsedDescSetLayouts.size()) return false;
			for (std::size_t i = 0; i < m_UsedDescSets.size(); ++i)
				if (!m_UsedDescSetLayouts[i] || !m_UsedDescSets[i]) return false;
			layouts = m_UsedDescSetLayouts; sets = m_UsedDescSets;
			return true;
		}

		void PrewarmDrawPipeline(VkDevice& device, GlobalStateData state, VansPipelineBuild* build, const char* pass);

		void SetNodeName(std::string name)
		{
			if(m_NodeNameValue==name)return;
			m_NodeNameValue = std::move(name);
            NotifySourceChanged(VansRenderNodeChange::DrawState);
		}
        void SetName(const std::string& name) { SetNodeName(name); }

		void SetTransformData(glm::vec3 position = glm::vec3(0, 0, 0), glm::vec3 rotation = glm::vec3(0, 0, 0), glm::vec3 scale = glm::vec3(1, 1, 1))
		{
            if(m_TransformBindingGeneration==0 || Vans::VansTransformStore::GetGeneration(m_TransformIDValue)!=m_TransformBindingGeneration)return;
			Vans::VansTransform t = Vans::VansTransformStore::Read(m_TransformIDValue);
			t.m_Position = position;
			t.m_Rotation = rotation;
			t.m_Scale = scale;
			Vans::VansTransformStore::Write(m_TransformIDValue, t);
			Vans::VansTransformStore::MarkDirty(m_TransformIDValue);
		}

		glm::vec3 GetTransformPosition()
		{
			return Vans::VansTransformStore::Read(m_TransformIDValue).m_Position;
		}

		glm::vec3 GetTransformRotation()
		{
			return Vans::VansTransformStore::Read(m_TransformIDValue).m_Rotation;
		}

		glm::vec3 GetTransformScale()
		{
			return Vans::VansTransformStore::Read(m_TransformIDValue).m_Scale;
		}

		glm::mat4x4 GetTransformMatrix()
		{
			return Vans::VansTransformStore::Read(m_TransformIDValue).GetModelMatrix();
		}
	};

	//更新材质参数,更新全局数据
	//1. 预计算环境漫反射
	//2. 高光lut
	//3. 大气

	class VansCommonRenderNode : public VansRenderNode
	{
    private:
        bool m_SupportShadowValue=false;
    private:
        uint32_t m_ShadowCasterMaskValue=0xffffffffu;
	public:
        bool const& m_SupportShadow = m_SupportShadowValue;
        uint32_t const& m_ShadowCasterMask = m_ShadowCasterMaskValue;
        void SetSupportShadow(bool enabled) { if(m_SupportShadowValue==enabled)return; m_SupportShadowValue=enabled; NotifySourceChanged(VansRenderNodeChange::DrawState); }
        void SetShadowCasterMask(std::uint32_t mask) { if(m_ShadowCasterMaskValue==mask)return; m_ShadowCasterMaskValue=mask; NotifySourceChanged(VansRenderNodeChange::DrawState); }

		VansCommonRenderNode(VkDevice& device, RenderNodeType type)
			: VansRenderNode(device, type) {}

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;
		
		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;

		void RefreshAnimationDescriptorSet() override;

		void MarkAnimationDescriptorDirty() override;
		void BindFrameDescriptorSets(
			VkDescriptorSet globalSet, VkDescriptorSet objectSet, std::uint32_t slot) override
		{
			VansRenderNode::BindFrameDescriptorSets(globalSet, objectSet, slot);
			if (slot < modelBufferDescriptorSets.size() && m_UsedDescSets.size() > 3)
				m_UsedDescSets[3] = modelBufferDescriptorSets[slot];
			if (slot < modelBufferDescriptorSets.size() && m_ShadowDescSets.size() > 3)
				m_ShadowDescSets[3] = modelBufferDescriptorSets[slot];
			if (!m_ShadowDescSets.empty()) m_ShadowDescSets[0] = globalSet;
			if (m_ShadowDescSets.size() > 2) m_ShadowDescSets[2] = objectSet;
			if (m_Material && m_Material->m_MaterialType == VansMaterialType::VAN_HAIR)
			{
				const auto& hairSets = static_cast<VansHairMaterial*>(m_Material)->m_HairOwnedDescSets;
				if (slot < hairSets.size())
				{
					if (m_UsedDescSets.size() > 4) m_UsedDescSets[4] = hairSets[slot];
					if (m_ShadowDescSets.size() > 4) m_ShadowDescSets[4] = hairSets[slot];
				}
			}
		}

    protected:
        void CollectMaterialDrawBindings(MaterialDrawBindings& prepared) override;
    private:
        friend class VansScene;
        // 资源创建/重建唯一发布合法集合；Scene backend 只按 retired slot 借用。
        // Shadow: Global / EmptyPass / Object / Deformation，加可选 Hair/Cloth 材质集合。
		std::vector<VkDescriptorSet>       m_ShadowDescSets;
		std::vector<VkDescriptorSetLayout> m_ShadowDescSetLayouts;
	};

	// ── Transparent render node ───────────────────────────────────────────────────
	// Each transparent material owns its own descriptor set and layout.
	// Uses objectIndex push constant to read model data from the Object
	// transform SSBO. No materialIndex — each material is self-contained.
	class VansTransparentRenderNode : public VansRenderNode
	{
	public:
		VansTransparentRenderNode(VkDevice& device, RenderNodeType type)
			: VansRenderNode(device, type) {}

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;
		void MarkAnimationDescriptorDirty() override;
		void BindFrameDescriptorSets(
			VkDescriptorSet globalSet, VkDescriptorSet objectSet, std::uint32_t slot) override;

	};

	class VansPostProcessRenderNode : public VansRenderNode
	{
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_FrameInputSetDirty{};
	std::array<std::array<uint64_t,3>,VansCommandRecordingConfig::MaximumFramesInFlight> m_SurfaceAllocations{};
	public:

		VansPostProcessRenderNode(VkDevice& device, RenderNodeType type) : VansRenderNode(device, type) {}
		void Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalState) override;

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void MarkDescriptorSetsDirty() override;
	private:
		void UpdateFrameInputBindings(std::uint32_t slot,const VansVKDevice& device);
	};

	class VansDeferredRenderNode : public VansRenderNode
	{
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_FrameInputSetDirty{};
		std::array<VkBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_ReceiverVisibilityWriteBuffer{};
        std::array<std::array<VkImageView,2>,VansCommandRecordingConfig::MaximumFramesInFlight> m_LightingViews{};
	public:

		VansDeferredRenderNode(VkDevice& device, RenderNodeType type) : VansRenderNode(device, type) {}
        void Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalState) override;

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;
		void MarkDescriptorSetsDirty() override;
	};



	// ── Vegetation render node — GPU-driven grass (indirect draw) ──────────────
	class VansVegetationCollection;
	class VansVegetationRenderNode : public VansRenderNode
	{
	private:
		VansVegetationCollection* m_VegetationCollection = nullptr;

	public:
		VansVegetationRenderNode(VkDevice& device, RenderNodeType type)
			: VansRenderNode(device, type) {}

		void SetVegetationCollection(VansVegetationCollection* collection) { m_VegetationCollection = collection; }

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;

		void Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state) override;
		void DrawShadow(VansVKCommandBuffer& cmd, GlobalStateData& global_state);
	};

	// ── Water render node — flat grid plane at waterLevel, driven by VansWaterConfig ──
	class VansWaterSystem;
	struct VansWaterConfig;
	class VansWaterRenderNode : public VansRenderNode
	{
	public:
		VansWaterRenderNode(VkDevice& device, RenderNodeType type)
			: VansRenderNode(device, type) {}

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;

		void Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state) override;
	};

	class VansTerrain;
	struct TerrainConfig;
	class VansTerrainRenderNode : public VansRenderNode
	{
	private:

		VansTerrain* m_Terrain = nullptr;

	public:

		VansTerrainRenderNode(VansVKDevice* device, const TerrainConfig& config, RenderNodeType type);

		~VansTerrainRenderNode() override;

		VansTerrain* GetTerrain() const { return m_Terrain; }

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;

		void Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state);

		void DrawShadow(VansVKCommandBuffer& cmd, GlobalStateData& global_state);

	};

	// OBB 贴花节点：采样接收表面，只输出独立的材质修饰属性。
	class VansDecalRenderNode : public VansRenderNode
	{
	public:
		VansDecalRenderNode(VkDevice& device) : VansRenderNode(device, DECAL_NODE) {}
		std::optional<Vans::VansSceneImpactDecalConfig> m_ImpactPoolConfig;

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;
		void BindFrameDescriptorSets(
			VkDescriptorSet globalSet, VkDescriptorSet objectSet, std::uint32_t slot) override;
	};

}
