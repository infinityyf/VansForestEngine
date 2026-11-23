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

namespace VansGraphics
{
	struct VansDrawPacket;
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
		public:

			VansRenderNode(VkDevice& device, RenderNodeType type);

			virtual ~VansRenderNode();

			std::string m_NodeName;

			// If non-empty, this node was auto-generated as part of a multi-mesh group.
			// The hierarchy window uses this to group children under a parent tree node.
			std::string m_ParentGroupKey;

			VansMesh* m_Mesh = nullptr;
            VansClothRenderBinding* m_ClothRenderBinding = nullptr;
            // Main-owned extraction bounds; consumers receive frame snapshots.
            std::optional<VansRenderBounds> m_ClothWorldBounds;

			// Optional visual geometry selected for the current draw submission. This
			// is intentionally separate from m_Mesh: LOD only changes draw packets.
			// A null value keeps the source mesh as the draw geometry.
			VansMesh* m_DrawMesh = nullptr;
			// Scene-built variants indexed by LODGroup level minus one.
			std::vector<VansMesh*> m_DrawLodMeshes;

			// Original model asset and serialized submesh identity.
			// m_Mesh may point at the current runtime slice implementation
			// (sourceMesh->m_SubMeshes[m_SubmeshIndex]).
			VansMesh* m_SourceMesh = nullptr;
			uint32_t m_SubmeshIndex = UINT32_MAX;
			std::string m_EntityGuid;
			std::string m_RenderLayer = "Default";
			std::string m_ParentEntityGuid;

			VansMesh* GetDrawMesh() const { return m_DrawMesh ? m_DrawMesh : m_Mesh; }
			VansMesh* ResolveDrawLod(std::uint32_t level) const;
			std::uint32_t GetDrawSkinStream(const VansMesh* mesh) const;
			void SetDrawMesh(VansMesh* mesh);

			VansMaterial* m_Material = nullptr;

			// Per-instance GI ray-tracing participation. Transparent/transmission
			// materials are always disabled even when the serialized mode is "auto".
		bool m_RayTracingEnabled = true;
		// PCG 道路投影使用独立 pass，避免复用普通弹坑贴花的材质语义。
		bool m_UsesRoadDecalPass = false;
		bool m_UsesSplineDecalPass = false;
		// 贴花节点可覆盖材质默认排序值；投影道路总是使用样条排序值。
		std::optional<int> m_DecalSortPriority;
		// 由节点渲染角色声明是否接收地表天气。参数始终来自统一帧契约，
		// 节点不缓存 WeatherCore 或 Terrain 配置。
		std::uint32_t m_GroundWeatherEffects = VANS_GROUND_WEATHER_NONE;

			// Position.w / Scale.w 是保留实例分量；通过帧快照携带贴花接收组与角度阈值。
			uint32_t m_DecalReceiverId = 0;
			float m_DecalMinimumNormalDot = -1.0f;

			// Vertex deformation state owns shader-facing skinning resources.
			VansVertexDeformationState m_VertexDeformationState;

			// Scene diagnostics retain only semantic flags. GPU resource identity lives
			// in m_VertexDeformationState.
			bool m_HasSkeletonBone = false;
			bool m_AnimationEnabled = false;


		//GPU 数据
		ModelDataStruct m_ModelData;

		// 共享 Transform SSBO 中的槽位索引。默认 -1 表示"未分配槽位"：
		// PrepareInstanceTransformData 仅为 Opaque/Transparent/Decal 节点分配真实索引，
		// 其余节点（Deferred/Terrain/Water/Vegetation 等）保持 -1，
		// UpdateModelData 的 `m_TransfromIndex >= 0` 守卫会跳过 SSBO 写入，
		// 避免未分配节点（如 Water）误写槽位 0 覆盖第一个不透明物体（如 Gun）的 Transform。
		int m_TransfromIndex = -1;

		// ID-based Data Access
		uint32_t m_TransformID;
		VkDevice m_Device = VK_NULL_HANDLE;

		// When false, this node shares another node's transform and must NOT free it.
		bool m_OwnsTransform = true;

		// Make this node share another node's transform (does not allocate/free).
		void ShareTransform(uint32_t sharedID)
		{
			if (m_OwnsTransform)
				Vans::VansTransformStore::Release(m_TransformID);
			m_TransformID = sharedID;
			m_OwnsTransform = false;
		}

		RenderNodeType GetNodeType() const { return m_NodeType; }
		void SetNodeType(RenderNodeType type) { m_NodeType = type; }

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

		bool ValidateDescriptorBindings(
			const char* passName,
			const std::vector<VkDescriptorSetLayout>& layouts,
			const std::vector<VkDescriptorSet>& sets) const;

		// Helper function to compute model matrix from transform
		void ComputeModelDataFromTransform();
		void UpdateWorldBoundsFromModelData();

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
			}
		}

		// Main 提取当前帧值，backend 只消费对应 immutable snapshot。
		void PrepareModelDataForRenderFrame();
		const ModelDataStruct& GetPreparedModelData() const { return m_ModelData; }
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

		bool PreparePipelineForDraw(VkDevice& device, GlobalStateData global_state);
		bool PreparePipelineForShader(
			VkDevice& device,
			GlobalStateData global_state,
			VansGraphicsShader* shader,
			const std::vector<VkDescriptorSetLayout>& layouts,
			const std::vector<VkDescriptorSet>& sets);



		//void DrawWithMaterial(VansMaterial* material ,VansVKCommandBuffer& cmd, GlobalStateData& global_state);

		void SetName(const std::string& name)
		{
			m_NodeName = name;
		}

		void SetTransformData(glm::vec3 position = glm::vec3(0, 0, 0), glm::vec3 rotation = glm::vec3(0, 0, 0), glm::vec3 scale = glm::vec3(1, 1, 1))
		{
			Vans::VansTransform t = Vans::VansTransformStore::Read(m_TransformID);
			t.m_Position = position;
			t.m_Rotation = rotation;
			t.m_Scale = scale;
			Vans::VansTransformStore::Write(m_TransformID, t);
			Vans::VansTransformStore::MarkDirty(m_TransformID);
		}

		glm::vec3 GetTransformPosition()
		{
			return Vans::VansTransformStore::Read(m_TransformID).m_Position;
		}

		glm::vec3 GetTransformRotation()
		{
			return Vans::VansTransformStore::Read(m_TransformID).m_Rotation;
		}

		glm::vec3 GetTransformScale()
		{
			return Vans::VansTransformStore::Read(m_TransformID).m_Scale;
		}

		glm::mat4x4 GetTransformMatrix()
		{
			return Vans::VansTransformStore::Read(m_TransformID).GetModelMatrix();
		}
	};

	//更新材质参数,更新全局数据
	//1. 预计算环境漫反射
	//2. 高光lut
	//3. 大气

	class VansCommonRenderNode : public VansRenderNode
	{
	public:
		bool m_SupportShadow;
		uint32_t m_ShadowCasterMask;

		VansCommonRenderNode(VkDevice& device, RenderNodeType type)
			: VansRenderNode(device, type), m_SupportShadow(false), m_ShadowCasterMask(0xffffffffu) {}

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

		// ── Per-pass descriptor set arrays ─────────────────────────────────
		// Shadow pass: { Global, EmptyPass, Object } (3 sets — no animation, no material textures)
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
	public:

		VansPostProcessRenderNode(VkDevice& device, RenderNodeType type) : VansRenderNode(device, type) {}
		void Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalState) override;

		void CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager) override;

		void UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera) override;

		void UpdateDescriptorSets(VansMaterialManager& materialManager) override;
		void MarkDescriptorSetsDirty() override;
	};

	class VansDeferredRenderNode : public VansRenderNode
	{
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_FrameInputSetDirty{};
		std::array<VkBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_ReceiverVisibilityWriteBuffer{};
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
