#pragma once

#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../VansRenderBounds.h"
#include "../VansRenderBootstrapSettings.h"
#include "../VansRenderRuntimeConfig.h"
#include "VansGrassWorkset.h"
#include "VansTreeWind.h"
#include "VansTreeWindNeighborhood.h"
#include "../../WeatherCore/VansWind.h"
#include "../../AssetCore/VansModelLod.h"
#include <glm/glm.hpp>
#include <array>
#include <vector>
#include <string>
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <list>
#include <optional>
#include <stdexcept>

namespace VansGraphics
{
	class VansVKDevice;
	struct VansCameraDataGPU;
	struct VansDirectionalLightGPU;
	// ========================================================================
	// GPU-driven vegetation rendering system.
	//
	// Shared across all vegetation types (grass, brush, tree, etc.).
	// - Owns all GPU buffers for instanced vegetation
	// - Dispatches bone simulation + vertex skinning compute passes
	// - Issues indirect draw calls into the GBuffer
	// ========================================================================

	class VansMesh;
	class VansMaterial;
    class VansTexture;

	// PCG 已确定完整变换；GPU 只模拟和绘制，不再生成或重新分配位置。
	struct GrassInstance
	{
		glm::mat4 modelMatrix = glm::mat4(1.0f);
		float boundsRadius = 0;
		uint32_t randomSeed = 0;
		uint32_t padding[2] = {};
	};
	static_assert(sizeof(GrassInstance) == 80, "Grass instance must match GLSL std430");
	static_assert(offsetof(GrassInstance, boundsRadius) == 64 && offsetof(GrassInstance, randomSeed) == 68,
		"Grass instance field offsets must match GLSL");

	// Per-bone simulation state (GPU only after init)
	struct GrassBone
	{
		glm::vec4 position;     // world-space joint position
		glm::vec4 velocity;     // for Verlet integration (prevPosition)
		glm::vec4 restOffset;   // rest-pose offset from parent
	};

	std::unique_ptr<VansMesh> BuildGrassBladeMesh(VkDevice device, uint32_t boneCount, float height, float width);
	std::array<glm::vec4, 32> BuildGrassScatterOffsets(uint32_t count, uint32_t seed, float radiusMin, float radiusMax);
	void BuildGrassRestBones(GrassBone* bones, uint32_t stride, const GrassInstance& instance,
		uint32_t boneCount, float bladeHeight, float leanDeviation, float tipBend, float rootBend);

	struct GrassPageUploadRegion
	{
		GrassStateBuffer buffer;
		VkDeviceSize sourceOffset, destinationOffset, byteCount;
	};
	struct GrassPageUploadLayout
	{
		VkDeviceSize instanceOffset, boneOffset, matrixOffset, lodOffset, byteCount;
		std::vector<GrassPageUploadRegion> regions;
	};
	// Staging data is dense; the destination retains each page's bone-plane stride
	// and the whole pool's current/history matrix bases.
	inline GrassPageUploadLayout BuildGrassPageUploadLayout(uint32_t poolCapacity,
		uint32_t boneCount, const GrassInstanceRange& destination)
	{
		const auto count = destination.instanceCount;
		const auto copies = BuildGrassStateCopyRegions(count, poolCapacity, boneCount,
			{0, count, count}, destination);
		GrassPageUploadLayout result{};
		result.boneOffset = VkDeviceSize(count) * sizeof(GrassInstance);
		result.matrixOffset = result.boneOffset + VkDeviceSize(count) * boneCount * sizeof(GrassBone);
		result.lodOffset = result.matrixOffset + VkDeviceSize(count) * boneCount * 2u * sizeof(glm::mat4);
		result.byteCount = result.lodOffset + VkDeviceSize(count) * sizeof(float);
		result.regions.push_back({GrassStateBuffer::Instances, 0,
			VkDeviceSize(destination.baseInstance) * sizeof(GrassInstance), result.boneOffset});
		for (const auto& copy : copies)
		{
			const auto stride = copy.buffer == GrassStateBuffer::Bones ? sizeof(GrassBone) :
				copy.buffer == GrassStateBuffer::Matrices ? sizeof(glm::mat4) : sizeof(float);
			const auto base = copy.buffer == GrassStateBuffer::Bones ? result.boneOffset :
				copy.buffer == GrassStateBuffer::Matrices ? result.matrixOffset : result.lodOffset;
			result.regions.push_back({copy.buffer, base + copy.sourceElement * stride,
				copy.destinationElement * stride, copy.elementCount * stride});
		}
		return result;
	}

	// Push constants for bone simulation compute
	struct GrassSimPushConstants
	{
		float deltaTime;
		float time;
        float windSpeedMetersPerSecond;
        float windDirX;
        float windDirZ;
		float stiffness;
		float damping;
		float softness;        // 0.0 = rigid (hard), 1.0 = fully soft




		// LOD distances (camera position comes from global CameraData UBO, not push constant)
		float lodFullDist;
		float lodFadeDist;
		int   subBladeCount;   // number of sub-blades per main instance (matches m_SubBladeCount)
		float grassHeight;     // blade height in world units (controls segment length)
		uint32_t cullVisibilityEnabled; // Grass cull 已产生本帧可见性掩码时为 1
		uint32_t boneCount;    // bones per instance — must match m_BoneCountPerInstance
		uint32_t workgroupOffset;
	};
	static_assert(sizeof(GrassSimPushConstants) == 60);

	// Push constants for VS-skinning draw (grass vertex shader)
	struct GrassDrawPushConstants
    {
        int materialIndex;
        int objectIndex;
        uint32_t vertexFeatureMask;
        uint32_t boneCount;
        uint32_t subBladeCount;
        float grassHeight;
        float lodMidDist;
        float lodFarDist;
        float aoStrength;
        float normalStrength;
        float transmissionStrength;
        uint32_t instanceCount;
        float indirectDiffuseStrength;
        uint32_t visibleOffset;
    };
    static_assert(sizeof(GrassDrawPushConstants) == 56);
    static_assert(offsetof(GrassDrawPushConstants, indirectDiffuseStrength) == 48);

	// P0: Push constants for GPU cull compute pass
	struct GrassCullPushConstants
	{
		float    cullDistance;         // 超出此距离的实例被剪除
		float    grassHeight;          // 草叶高度
		uint32_t instanceCount;        // 总实例数
		float    scatterRadiusMax;     // 子叶片最大散布半径—用于包围球扩展




		uint32_t subBladeCount;        // 子叶片数，用于 atomicAdd 直接计算 indirect instanceCount
		// Hi-Z 遮挡剔除参数。输入为上一帧 max-depth occlusion HZB，shader 使用历史相机矩阵重投影。
		float    hizSampleBias;        // 线性深度偏差，单位为米；只有超过该偏差才判为遮挡
		int      hizMipCount;          // Hi-Z mip 层数
		int      hizEnabled;           // 是否启用 Hi-Z 剪除
		uint32_t shadowEnabled;       // 当前绘制需求是否包含草阴影
		uint32_t workgroupOffset;
		uint32_t lodCount;
		float lodMidDistance;
		float lodFarDistance;
	};
	static_assert(sizeof(GrassCullPushConstants) == 52);
	// The no-depth kernel needs only the eye on the ground plane and six
	// frustum planes. Pass the original matrix so extraction stays on the GPU.
	struct alignas(16) GrassCullNoHiZPushConstants
	{
		GrassCullPushConstants cull;
		uint32_t padding;
		glm::vec2 eyeXZ;
		glm::mat4 unjitteredVP;
	};
	static_assert(offsetof(GrassCullNoHiZPushConstants, eyeXZ) == 56);
	static_assert(offsetof(GrassCullNoHiZPushConstants, unjitteredVP) == 64);
	static_assert(sizeof(GrassCullNoHiZPushConstants) == 128);

	// 程序化草叶模板使用的轻量顶点，语义顺序与标准导入 Mesh 保持一致：
	// vec3 position (loc 0)、vec2 uv (loc 1)、vec3 normal (loc 2)。
	struct GrassVertex
	{
		glm::vec3 position;
		glm::vec2 uv;
		glm::vec3 normal;
	};

	// 每个 GPU 批次对应一个分布项的一种模型变体；所有部件共享同一实例列表。
	struct GrassRenderConfig
	{
		VansMesh* mesh = nullptr;
		VansMaterial* material = nullptr;
		bool proceduralBlade = false;
        uint32_t lod=0;
        VansMesh* skinningSource=nullptr;
	};

	enum class TreePartType : uint32_t { Trunk = 0, Leaves = 1, Custom = 2, Billboard = 3 };
    enum class TreeDrawPurpose { MainAndShadow,MainOnly,ShadowOnly };
	struct TreePartConfig
	{
		VansMesh* mesh = nullptr;
		VansMaterial* material = nullptr;
		TreePartType type = TreePartType::Custom;
        uint32_t lod = 0;
        glm::vec4 billboardAnchorRadius{};
        glm::vec4 billboardLayout{};
        TreeDrawPurpose purpose=TreeDrawPurpose::MainAndShadow;
        VansTexture* visibilityPositive=nullptr;
        VansTexture* visibilityNegative=nullptr;
	};

	struct TreeInstanceGPU
	{
		glm::mat4 modelMatrix = glm::mat4(1.0f);
		glm::vec4 boundsSphere = glm::vec4(0.0f); // xyz center, w radius
        glm::vec4 staticBoundsSphere = glm::vec4(0.0f);
		uint32_t speciesIndex = 0;
		uint32_t regionIndex = 0; // visibility group index for GPU cull output
		uint32_t randomSeed = 0;
		uint32_t padding = 0; // std430 数组步长保持 16 字节对齐；LOD 历史单独存放。
	};

	static_assert(sizeof(TreeInstanceGPU)==112 && offsetof(TreeInstanceGPU,padding)==108);
    struct TreeLodStateGPU
    {
        glm::uvec4 quality{0,0,~0u,~0u}; // current/previous LOD, current/previous atlas view
        glm::vec4 temporal{}; // transition seconds, initialized, reserved
    };
    static_assert(sizeof(TreeLodStateGPU)==32);

	struct TreeSpeciesCullInfo
	{
		uint32_t visibleOffset = 0;
		uint32_t maxCount = 0;
		uint32_t padding[2] = { 0, 0 };
	};

    struct TreeCullPushConstants
    {
        float shadowDistance;
        uint32_t instanceCount,lodCount,hizEnabled;
        float hizSampleBias;
        int hizMipCount;
        float lodMidDistance,lodFarDistance,hysteresis;
        uint32_t cullingEnabled,shadowCascadeCount,shadowViewValid;
        float maximumRenderDistance,billboardMaximumScreenHeight,billboardRadiusRatio;
        float renderDeltaSeconds;
        uint32_t farShadowCascadeMask;
    };
    static_assert(sizeof(TreeCullPushConstants)==68);

    struct alignas(16) TreeBillboardShadowPushConstants
    {
        glm::vec4 anchorRadius;
        glm::vec4 atlasLayout;
        glm::ivec4 draw; // Material index, visible list offset, cascade index, unused.
    };
    static_assert(sizeof(TreeBillboardShadowPushConstants)==48);

	struct GrassShadowPushConstants
	{
		uint32_t boneCount;
		uint32_t subBladeCount;
		int32_t shadowIndex;
		uint32_t visibleOffset = 0;
	};
	static_assert(sizeof(GrassShadowPushConstants) == 16);

    struct TreeWindPushConstants
    {
        glm::vec4 directionSpeed{};
        glm::vec4 phase{},phaseDelta{};
        float deltaTime=0;
        uint32_t boneCount=0,instanceCount=0,cooperative=0;
        float warmupSeconds=TreeWindWarmupSeconds;
        uint32_t frameSerial=0,padding[2]{};
    };
    static_assert(sizeof(TreeWindPushConstants)==80);
	struct TreeDrawPushConstants
	{
		int materialIndex;
		int objectIndex;
		uint32_t visibleOffset;
		uint32_t alphaTestEnabled;
        uint32_t windBoneCount=0;
        float windFullDistance=0,windExitDistance=0;
        float windWarmupSeconds=TreeWindWarmupSeconds;
        glm::vec4 windDirectionSpeed{},previousWindDirectionSpeed{};
        glm::vec4 windPhase{},previousWindPhase{};
        glm::vec4 billboardAnchorRadius{},billboardLayout{};
	};

	struct TreeShadowPushConstants
	{
		int materialIndex;
		int objectIndex;
		uint32_t visibleOffset;
		int cascadeIndex;
		uint32_t alphaTestEnabled;
        uint32_t windBoneCount=0;
        float windFullDistance=0,windExitDistance=0;
        float windWarmupSeconds=TreeWindWarmupSeconds;
        float alphaFootprintScale=1.0f;
        uint32_t padding[2]{};
        glm::vec4 windDirectionSpeed{},previousWindDirectionSpeed{};
        glm::vec4 windPhase{},previousWindPhase{};
	};
    static_assert(sizeof(TreeDrawPushConstants)==128 && sizeof(TreeShadowPushConstants)==112);

	class VansMesh;
	class VansMaterial;

	// Per-config GPU resources
	struct GrassRenderConfigGPU
	{
        uint32_t lod=0;
		// Mesh — always valid; points to the system's template blade or an external mesh.
		VansMesh* mesh = nullptr;

		// Static bone-weight SSBO — one vec4 per vertex: (boneIdx0, boneIdx1, w0, w1)
		VansVKBuffer  boneWeightBuffer;

		// Instance remap buffer — uint[] maps [0, assignedCount) → global bone chain index
		uint32_t      assignedInstanceCount = 0;

		// Indirect draw command
		VansVKBuffer indirectDrawBuffer;
		VansVKBuffer shadowIndirectDrawBuffer;

		// Descriptor set for draw pass (Set 3)
		VkDescriptorSet drawDescSet = VK_NULL_HANDLE;

		// Material info (resolved at load)
		int materialIndex = -1;
		VansMaterial* material = nullptr;
	};

	struct TreeDrawConfigGPU
	{
        std::shared_ptr<const VansVKBuffer> windVertexBuffer;
		VansMesh* mesh = nullptr;
		VansMaterial* material = nullptr;
		int materialIndex = -1;
		uint32_t speciesIndex = 0;
		uint32_t partIndex = 0;
		TreePartType partType = TreePartType::Custom;
        TreeDrawPurpose purpose=TreeDrawPurpose::MainAndShadow;
        glm::vec4 billboardAnchorRadius{},billboardLayout{};
		uint32_t visibilityGroupIndex = 0;
        VansTexture* visibilityPositive=nullptr;
        VansTexture* visibilityNegative=nullptr;
		int32_t submeshIndex = -1;
		uint32_t visibleOffset = 0;
		uint32_t instanceCapacity = 0;
		VkDeviceSize indirectDrawOffset = 0;
		VkDeviceSize shadowIndirectDrawOffset = 0;
		std::array<VkDescriptorSet, VansCommandRecordingConfig::MaximumFramesInFlight> drawDescSets{};
        std::array<VkImageView,VansCommandRecordingConfig::MaximumFramesInFlight> temporalHintViews{};
        std::array<uint64_t,VansCommandRecordingConfig::MaximumFramesInFlight> temporalHintGenerations{};
	};

	enum class VansVegetationBufferUse : uint8_t { ComputeOnly, Draw, ReadOnlyDraw, ComputeRead, VertexRead, ScatterUniform, TransferRead, TransferWrite };

	class VansVegetationSystem
	{
	public:
		static constexpr uint32_t GrassShadowCascadeCount = 2u;
		static constexpr uint32_t MeshTreeShadowCascadeCount = 2u;
		static constexpr uint32_t TreeShadowCascadeCount = kVansRenderBootstrapSettings.cascadeCount;
		VansVegetationSystem() = default;
		~VansVegetationSystem();

		// 显式实例输入；零实例不会创建默认草叶或默认树。
		void Init(VkDevice device, std::vector<GrassInstance> grass,
			std::vector<TreeInstanceGPU> trees, uint32_t boneCountPerInstance,
			std::vector<GrassInstanceRange> grassRanges);
		void SetRenderConfigs(const std::vector<GrassRenderConfig>& configs) { m_RenderConfigs = configs; }
		void SetTreeParts(const std::vector<TreePartConfig>& parts) { m_TreeParts = parts; }
        void SetTreeMaximumRenderDistance(float distance){m_TreeMaximumRenderDistance=distance;}
        void SetTreeBillboardRadiusRatio(float ratio){m_TreeBillboardRadiusRatio=ratio;}
        // Render preparation publishes this once before parallel command recording.
        void PrepareWindFrame(const VansTreeWindFrame& wind)
        { m_TreeWindPrevious=m_TreeWindCurrent;m_TreeWindCurrent=wind; }
        // Called after the frame-slot fence, before culling/simulation recording.
        // Reserves only the conservative LOD0 neighbourhood; TreeCull remains LOD authority.
        void PrepareTreeWindView(const glm::vec3& cameraPosition,uint32_t frameSlot);
        void PrepareTreeTemporalView(VkImageView hints,uint64_t generation,uint32_t frameSlot);
        void SetTreeLodSettings(const std::vector<float>& distances,float hysteresis)
        {
            if(distances.size()<Vans::MinimumModelLodLevelCount || distances.size()>Vans::MaximumModelLodLevelCount)
                throw std::invalid_argument("Tree LOD distance count exceeds the runtime capacity.");
            if(!std::isfinite(hysteresis) || hysteresis<0 || hysteresis>=1 ||
                !std::isfinite(distances[0]) || distances[0]<=0 ||
                (distances.size()>1 && (!std::isfinite(distances[1]) || distances[1]<=distances[0])))
                throw std::invalid_argument("Tree LOD distances or hysteresis are invalid.");
            m_TreeLodSettings=TreeLodRuntimeSettings{
                distances[0],distances.size()>1?distances[1]:distances[0],hysteresis};
        }
		void BuildRenderConfigs();
		void BuildTreeResources();
		void SetRenderOptions(bool culling, float distance, bool castShadows)
		{
			m_CullEnabled = culling;
			m_CullDistance = distance;
			m_CastShadows = castShadows;
		}
		bool CastsShadows() const { return m_CastShadows; }

		// 草骨骼与树木风场分别录制，不能让树的成本和调度隐藏在草的入口内。
		void UpdateGrassSimulation(VansVKCommandBuffer& computeCmd, float deltaTime, float time, const Vans::VansWindSample& wind,
		            bool useCullVisibilityMask = false,
		            bool sameQueueGraphicsConsumer = true, uint32_t frameSlot = 0u);
        void UpdateTreeWind(VansVKCommandBuffer& command,float deltaTime,bool sameQueue,uint32_t frameSlot);

		// 植被批次按清零、剔除、间接命令生成三个阶段提交；阶段间同步由调用方统一执行。
		bool PrepareGrassCull(VansVKCommandBuffer& computeCmd);
		void DispatchGrassCull(VansVKCommandBuffer& computeCmd, uint32_t frameSlot, bool producesHZB,
			const VansCameraDataGPU& camera);
		void CopyGrassCullCounts(VansVKCommandBuffer& computeCmd);
		// 调用方须在该帧槽 fence 退役后上传；实例和绘制输出仍由物理资源依赖保护。
		void SetGrassWorkRanges(uint32_t frameSlot, const std::vector<GrassInstanceRange>& ranges);
		struct GrassStateTransfer
		{
			GrassInstanceRange source;
			GrassInstanceRange destination;
		};
		void PreserveGrassState(std::shared_ptr<VansVegetationSystem> source,
			std::vector<GrassStateTransfer> ranges);
		struct GrassPageUpdate
		{
			GrassInstanceRange range;
			std::vector<GrassInstance> instances;
		};
		struct GrassPageUpload
		{
			VansVKBuffer staging;
			std::vector<GrassPageUploadRegion> regions;
			bool recorded = false, accepted = false;
		};
		using GrassPageUploads = std::list<std::shared_ptr<GrassPageUpload>>;
		// Preparation owns only staging resources. Commit is allocation-free and
		// happens after the collection's complete PCG transaction is prepared.
		GrassPageUploads PrepareGrassPageUpdates(const std::vector<GrassPageUpdate>& pages) const;
		void CommitGrassPageUpdates(GrassPageUploads&& uploads) noexcept;
		bool HasGrassStateTransfer() const { return !m_GrassStateSources.empty() || !m_GrassPageUploads.empty(); }
		void RecordGrassStateTransfer(VansVKCommandBuffer& command);
		void ResolveGrassStateTransfer(bool submitted);
		void RetireGrassStateTransfer(VansVKDevice& device);
		bool PrepareTreeCull(VansVKCommandBuffer& computeCmd, uint32_t frameSlot);
		void DispatchTreeCull(VansVKCommandBuffer& computeCmd, const VansDirectionalLightGPU* light, uint32_t frameSlot, float renderDeltaSeconds, bool producesHZB);
		void CopyTreeCullCounts(VansVKCommandBuffer& computeCmd, uint32_t frameSlot);

		// ── Draw: issues one indirect indexed draw per render config ───
		void Draw(VansVKCommandBuffer& graphicsCmd,
		          GlobalStateData& globalState,
		          const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
		          const std::vector<VkDescriptorSet>& baseDescSets,
		          int pushConstantTransformIndex);
		void DrawGrassDepth(VansVKCommandBuffer& graphicsCmd, GlobalStateData& globalState,
			const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
			const std::vector<VkDescriptorSet>& baseDescSets, int pushConstantTransformIndex);
		void DrawGrassCascadeShadow(VansVKCommandBuffer& graphicsCmd, GlobalStateData& globalState,
			const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
			const std::vector<VkDescriptorSet>& baseDescSets, int cascadeIndex);
		void DrawTrees(VansVKCommandBuffer& graphicsCmd,
		               GlobalStateData& globalState,
		               const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
		               const std::vector<VkDescriptorSet>& baseDescSets,
		               int pushConstantTransformIndex, uint32_t frameSlot);
		void DrawTreeCascadeShadow(VansVKCommandBuffer& graphicsCmd,
		                            GlobalStateData& globalState,
		                            const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
		                            const std::vector<VkDescriptorSet>& baseDescSets,
		                            int pushConstantTransformIndex, uint32_t frameSlot, float alphaFootprintScale,
                                    const VansRenderClipFrustum* visibilityFrustum);
        void DrawFarTreeCascadeShadow(VansVKCommandBuffer& graphicsCmd, const GlobalStateData& globalState,
            const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
            const std::vector<VkDescriptorSet>& baseDescSets, const VansRenderClipFrustum& frustum, uint32_t frameSlot);

		// ── Cleanup ────────────────────────────────────────────────────
		void Cleanup(VkDevice device);

		// ── Hi-Z 遮挡剔除 (HZB 必须在 cull descriptor 写入前就绪) ─────
		void SetHiZDepth(VkImageView imageView, VkSampler sampler, uint32_t mipCount,
		                float sampleBias = 0.2f);

		// ── Blade height — must be set before Init() ──────────────────────
		void SetBladeHeight(float h) { m_BladeHeight = h; }
		void SetBladeWidth(float w) { m_BladeWidthRoot = w; }

		// ── Sub-blade tuft config — must be set before Init() ────────────────
		void SetSubBladeParams(uint32_t count, float radiusMin, float radiusMax)
		{
			m_SubBladeCount            = count;
			m_SubBladeScatterRadiusMin = radiusMin;
			m_SubBladeScatterRadiusMax = radiusMax;
		}
		void SetRestShape(float tipDegrees,float rootDegrees,uint32_t scatterSeed)
		{
			m_RestTipBendDegrees=tipDegrees;m_RestRootBendDegrees=rootDegrees;m_SubBladeScatterSeed=scatterSeed;
		}

		// 植物模拟配置由 Collection 在 Init/发布前写入，Update 直接消费。
        void SetSimParams(float stiffness, float damping, float softness,
                          float lodFullDist, float lodFadeDist)
        {
			m_SimStiffness     = stiffness;
			m_SimDamping       = damping;
			m_SimSoftness      = softness;
			m_SimLodFullDist   = lodFullDist;
			m_SimLodFadeDist   = lodFadeDist;
		}

        void SetRestLeanDeviation(float degrees) { m_InitLeanDeviation = glm::radians(degrees); }

		// ── Global camera descriptor set (set=0 in bone sim compute) ────
		void SetGlobalDescriptorSet(VkDescriptorSetLayout layout, VkDescriptorSet set)
		{
			m_GlobalDescSetLayout = layout;
			m_GlobalDescSet       = set;
		}

		// ── Accessors ──────────────────────────────────────────────────
		VansVKBuffer& GetInstanceBuffer()         { return m_InstanceBuffer; }
		uint32_t GetInstanceCount() const         { return m_InstanceCount; }
		uint32_t GetBoneCountPerInstance() const  { return m_BoneCountPerInstance; }
		uint32_t GetVertexCount() const           { return m_VertexCount; }
		uint32_t GetIndexCount() const            { return m_IndexCount; }
		uint32_t GetSubBladeCount() const         { return m_SubBladeCount; }
		float    GetBladeHeight() const           { return m_BladeHeight; }

		// ── P0: Visibility data accessors ──────────────────────────────
		VansVKBuffer& GetVisibilityBuffer()       { return m_VisibilityBuffer; }
		VansVKBuffer& GetVisibleCountBuffer()     { return m_VisibleCountBuffer; }
		VansVKBuffer& GetVisibleIndexBuffer() { return m_VisibleIndexBuffer; }

	private:
		friend class VansVegetationCollection;
		void DrawGrassPass(VansVKCommandBuffer& graphicsCmd, GlobalStateData& globalState,
			const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
			const std::vector<VkDescriptorSet>& baseDescSets, int pushConstantTransformIndex, bool depthOnly);
		// 提交图按实际 VkBuffer 跟踪跨帧读写，不转移资源所有权。
		// 计数器只在 Compute 内作为间接命令拷贝源，不由绘制节点读取。
		template <typename Visit>
		void ForEachFrameBuffer(uint32_t frameSlot, Visit&& visit) const
		{
			const auto emit = [&visit](const VansVKBuffer& buffer, VansVegetationBufferUse consumer)
			{
				const VkBuffer handle = buffer.GetNativeBuffer();
				if (handle != VK_NULL_HANDLE)
					visit(handle, consumer);
			};
			emit(m_InstanceBuffer, VansVegetationBufferUse::ReadOnlyDraw);
			// 工作表由当前已退休槽上传，剔除和模拟都读取这一槽。
			emit(m_GrassWorkBuffers.at(frameSlot), VansVegetationBufferUse::ComputeRead);
			emit(m_ScatterOffsetUBO, VansVegetationBufferUse::ScatterUniform);
			emit(m_TreeInstanceBuffer, VansVegetationBufferUse::ReadOnlyDraw);
			emit(m_TreeSpeciesInfoBuffer, VansVegetationBufferUse::ComputeRead);
			emit(m_BoneBuffer, VansVegetationBufferUse::ComputeOnly);
			emit(m_BoneMatrixBuffer, VansVegetationBufferUse::Draw);
			emit(m_LodFactorsBuffer, VansVegetationBufferUse::Draw);
			emit(m_VisibilityBuffer, VansVegetationBufferUse::ComputeOnly);
			emit(m_VisibleCountBuffer, VansVegetationBufferUse::ComputeOnly);
			emit(m_VisibleIndexBuffer, VansVegetationBufferUse::Draw);
			emit(m_TreeLodStateBuffer, VansVegetationBufferUse::Draw);
            if(m_TreeWindBoneCount) {
                emit(m_TreeWindStateBuffer,VansVegetationBufferUse::ComputeOnly);
                emit(m_TreeWindPoseBuffer,VansVegetationBufferUse::Draw);
                emit(m_TreeWindOwnerBuffer,VansVegetationBufferUse::Draw);
                emit(m_TreeWindFrames.at(frameSlot).entries,VansVegetationBufferUse::ReadOnlyDraw);
                emit(m_TreeWindFrames.at(frameSlot).slotMap,VansVegetationBufferUse::ReadOnlyDraw);
            }
			emit(m_TreeFrames.at(frameSlot).visibleCounts, VansVegetationBufferUse::ComputeOnly);
			emit(m_TreeFrames.at(frameSlot).visibleIndices, VansVegetationBufferUse::Draw);
			for (const GrassRenderConfigGPU& config : m_RenderConfigsGPU)
			{
				emit(config.boneWeightBuffer, VansVegetationBufferUse::VertexRead);
				emit(config.indirectDrawBuffer, VansVegetationBufferUse::Draw);
				emit(config.shadowIndirectDrawBuffer, VansVegetationBufferUse::Draw);
			}
			emit(m_TreeFrames.at(frameSlot).indirectDrawCommands, VansVegetationBufferUse::Draw);
			ForEachGrassTransferBuffer(visit);
		}

	public:
		// ── Cull distance (set before or after Init) ─────────────────────
		void  SetCullDistance(float d) { m_CullDistance = d; }

		// ── P1: 子叶片距离 LOD 控制 ──────────────────────────────────
		void SetSubBladeLodDistances(float midDist, float farDist) { m_SubBladeLodMidDist = midDist; m_SubBladeLodFarDist = farDist; }
		float GetSubBladeLodMidDist() const { return m_SubBladeLodMidDist; }
		float GetSubBladeLodFarDist() const { return m_SubBladeLodFarDist; }

		// ── Per-config GPU data (for render node to iterate) ──────────
		const std::vector<GrassRenderConfigGPU>& GetRenderConfigsGPU() const { return m_RenderConfigsGPU; }
        struct GrassView { const VansVKBuffer &instances, &poses, &scatter; const VansMesh* blade; };
        GrassView GetGrassView() const { return {m_InstanceBuffer, m_BoneMatrixBuffer, m_ScatterOffsetUBO, m_TemplateMesh}; }
		const std::vector<TreeDrawConfigGPU>& GetTreeDrawConfigsGPU() const { return m_TreeDrawConfigsGPU; }
        const std::vector<TreeInstanceGPU>& GetTreeInstances() const { return m_TreeInstancesCPU; }
        struct TreeWindView
        {
            const std::vector<glm::uvec2>& entries;
            const VansVKBuffer &poses, &slots, &owners;
            uint32_t capacity, bones;
            float fullDistance, exitDistance;
        };
        TreeWindView GetTreeWindView(uint32_t slot) const
        {
            const auto& lod = m_TreeLodSettings.value();
            return {m_TreeWindEntries, m_TreeWindPoseBuffer, m_TreeWindFrames.at(slot).slotMap, m_TreeWindOwnerBuffer,
                m_TreeWindCapacity, m_TreeWindBoneCount, lod.midDistance*(1.f-lod.hysteresis), lod.midDistance*(1.f+lod.hysteresis)};
        }
        const VansRenderAABB& WorldShadowBounds() const { return m_WorldShadowBounds; }
        void DrawWorldShadow(VansVKCommandBuffer& cmd,GlobalStateData state,VansGraphicsShader& shader,
            std::vector<VkDescriptorSetLayout> layouts,std::vector<VkDescriptorSet> sets,uint32_t frameSlot);
        VansRenderBoundsIndex BuildReflectionTreeIndex() const;
        void AppendTreeReceiverBounds(std::vector<VansRenderBoundsIndex::Entry>& entries) const;
        bool RecordReflectionTrees(VansVKCommandBuffer& command, GlobalStateData state,
            std::vector<VkDescriptorSetLayout> layouts, std::vector<VkDescriptorSet> sets,
            VansGraphicsShader& meshShader, VansGraphicsShader& billboardShader,
            const VansRenderBoundsIndex& index, const glm::mat4& worldToClip,
            const glm::vec3* capturePosition, uint32_t frameSlot) const;
        bool HasTrees() const { return m_TreeEnabled && !m_TreeInstancesCPU.empty() && !m_TreeDrawConfigsGPU.empty(); }

		// Bone sim descriptor sets (used by render node)
		VkDescriptorSetLayout m_BoneSimLayout      = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_BoneSimDescSets;

		// Descriptor set layout for draw pass (Set 3: per-config)
		VkDescriptorSetLayout m_VegDrawLayout      = VK_NULL_HANDLE;

		VkDescriptorSetLayout GetVegDrawLayout() const { return m_VegDrawLayout; }

	private:
		// ── Init helpers ────────────────────────────────────────────────
		void CreateInstanceBuffer(VkDevice device);
		void CreateBoneBuffer(VkDevice device);
		void InitializeGrassBones(GrassBone* bones, const GrassInstance* instances,
			uint32_t count, uint32_t stride) const;
		void CreateBoneMatrixBuffer(VkDevice device);
		void CreateGrassWorkBuffers(VkDevice device);
		template <typename Visit>
		void ForEachGrassTransferBuffer(Visit&& visit) const
		{
			for (const auto& upload : m_GrassPageUploads)
			{
				if (upload->accepted) continue;
				visit(upload->staging.GetNativeBuffer(), VansVegetationBufferUse::TransferRead);
				for (const auto* buffer : {&m_InstanceBuffer, &m_BoneBuffer, &m_BoneMatrixBuffer, &m_LodFactorsBuffer})
					visit(buffer->GetNativeBuffer(), VansVegetationBufferUse::TransferWrite);
			}
			if (m_GrassStateTransferAccepted) return;
			for (const auto& group : m_GrassStateSources)
			{
				const auto& source = *group.owner;
				for (const auto* buffer : { &source.m_BoneBuffer, &source.m_BoneMatrixBuffer,
					&source.m_LodFactorsBuffer })
				{
					visit(buffer->GetNativeBuffer(), VansVegetationBufferUse::TransferRead);
					if (source.HasGrassStateTransfer() && !source.m_GrassStateTransferAccepted)
						visit(buffer->GetNativeBuffer(), VansVegetationBufferUse::TransferWrite);
				}
				source.ForEachGrassTransferBuffer(visit);
			}
		}
		void CreateLodFactorsBuffer(VkDevice device);
		void CreateScatterOffsetUBO(VkDevice device);
		void CreateCullBuffers(VkDevice device);
		void CreateDescriptorSets();
		void BindGrassPrograms();
		void WriteBoneSimDescriptors();
		void WriteCullDescriptors();

		// ── Per-config helpers ──────────────────────────────────────────
		void GenerateBoneWeights(GrassRenderConfigGPU& cfg, VansMesh* mesh, const VansMesh* reference);
		void WriteDrawDescriptors(GrassRenderConfigGPU& cfg);
		void CreateTreeDescriptorSets();
		void WriteTreeCullDescriptors();
		void WriteTreeDrawDescriptors(TreeDrawConfigGPU& cfg, uint32_t frameSlot);
        bool FarTreeShadowIntersects(const VansRenderClipFrustum& frustum) const;
		void BindTreePrograms();
        void InitializeTreeWind();
        void InitializeTreeWindVertices(TreeDrawConfigGPU& config);
        void CleanupTreeWind(VkDevice device);

		// ── Configuration ───────────────────────────────────────────────
		uint32_t m_InstanceCount        = 0;
		uint32_t m_BoneCountPerInstance = 0;
		uint32_t m_VertexCount          = 0;     // procedural blade vertex count
		uint32_t m_IndexCount           = 0;     // procedural blade index count
		float    m_BladeHeight          = 0.0f;
		float    m_BladeWidthRoot       = 0.0f;
		uint32_t m_SubBladeCount        = 1;
		uint32_t m_SubBladeScatterSeed = 0;
		float m_RestTipBendDegrees = 0;
		float m_RestRootBendDegrees = 0;
		float    m_SubBladeScatterRadiusMin = 0.0f;
		float    m_SubBladeScatterRadiusMax = 0.0f;
		float     m_InitLeanDeviation   = 0.0f;
		float     m_CullDistance        = 0.0f;  // P0: 最大绘制距离，超出则剔除
		float     m_SubBladeLodMidDist  = 0.0f;   // P1: 中距离子叶片 LOD 阈值
		float     m_SubBladeLodFarDist  = 0.0f;   // P1: 远距离子叶片 LOD 阈值
		std::vector<GrassInstance> m_GrassInstancesCPU;
		std::vector<GrassInstanceRange> m_GrassStorageRanges;
		struct GrassStateSource
		{
			std::shared_ptr<VansVegetationSystem> owner;
			std::vector<GrassStateTransfer> ranges;
		};
		std::vector<GrassStateSource> m_GrassStateSources;
		GrassPageUploads m_GrassPageUploads;
		bool m_GrassStateTransferRecorded = false;
		bool m_GrassStateTransferAccepted = false;

		// ── Per-frame simulation parameters ─────────────────────────────
		float     m_SimStiffness      = 15.0f;
		float     m_SimDamping        = 0.92f;
		float     m_SimSoftness       = 0.2f;
		float     m_SimLodFullDist    = 15.0f;
		float     m_SimLodFadeDist    = 20.0f;

		// ── Render configs ──────────────────────────────────────────────
		std::vector<GrassRenderConfig>    m_RenderConfigs;
		std::vector<GrassRenderConfigGPU> m_RenderConfigsGPU;

		std::vector<TreePartConfig> m_TreeParts;
        uint32_t m_TreeLodCount=1;
        struct TreeLodRuntimeSettings
        {
            float midDistance;
            float farDistance;
            float hysteresis;
        };
        std::optional<TreeLodRuntimeSettings> m_TreeLodSettings;
		bool m_CullEnabled = false;
		bool m_CastShadows = false;
		bool m_TreeEnabled = false;
		std::vector<TreeInstanceGPU> m_TreeInstancesCPU;
        VansRenderAABB m_WorldShadowBounds;
        VansRenderAABB m_TreeMeshShadowBounds;
		std::vector<TreeSpeciesCullInfo> m_TreeSpeciesInfosCPU;
		std::vector<TreeDrawConfigGPU> m_TreeDrawConfigsGPU;
		VansVKBuffer m_TreeInstanceBuffer;
        VansVKBuffer m_TreeWindBoneBuffer,m_TreeWindStateBuffer,m_TreeWindPoseBuffer;
        VansVKBuffer m_TreeWindOwnerBuffer;
        std::shared_ptr<const VansVKBuffer> m_TreeStaticWindVertexBuffer;
        struct TreeWindFrameBuffers
        {
            VansVKBuffer entries,slotMap;
            uint32_t count=0,serial=0;
            bool prepared=false;
        };
        std::array<TreeWindFrameBuffers,VansCommandRecordingConfig::MaximumFramesInFlight> m_TreeWindFrames;
        std::vector<uint32_t> m_TreeWindSlots,m_TreeWindFreeSlots;
        VansTreeWindNeighborhood m_TreeWindNeighborhood;
        std::optional<glm::vec3> m_TreeWindViewPosition;
        double m_TreeWindViewRadius=0;
        std::vector<glm::uvec2> m_TreeWindEntries;
        uint32_t m_TreeWindCapacity=0,m_TreeWindFrameSerial=0;
        VkDescriptorSetLayout m_TreeWindLayout=VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_TreeWindSets;
        VansComputeShader* m_TreeWindShader=nullptr;
        uint32_t m_TreeWindBoneCount=0;
        VansTreeWindFrame m_TreeWindCurrent,m_TreeWindPrevious;
		VansVKBuffer m_TreeLodStateBuffer;
		struct TreeFrameBuffers
		{
			VansVKBuffer visibleCounts;
			VansVKBuffer visibleIndices;
			VansVKBuffer indirectDrawCommands;
		};
		std::array<TreeFrameBuffers, VansCommandRecordingConfig::MaximumFramesInFlight> m_TreeFrames;
		std::vector<VkBufferCopy> m_TreeIndirectCountCopies;
		VansVKBuffer m_TreeSpeciesInfoBuffer;
		VkDescriptorSetLayout m_TreeDrawLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_TreeCullLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_TreeCullDescSets;
		VansGraphicsShader* m_GrassShadowShader = nullptr;
		VansGraphicsShader* m_GrassGBufferShader = nullptr;
		VansGraphicsShader* m_GrassDepthShader = nullptr;
		VansGraphicsShader* m_GrassVisibleShader = nullptr;
        float m_TreeMaximumRenderDistance=0;
        float m_TreeBillboardRadiusRatio=1;
		VansGraphicsShader* m_TreeGBufferShader = nullptr;
        VansGraphicsShader* m_TreeBillboardShader = nullptr;
		VansGraphicsShader* m_TreeShadowShader = nullptr;
        VansGraphicsShader* m_TreeBillboardShadowShader = nullptr;
		VansComputeShader* m_TreeCullShader = nullptr;
		VansComputeShader* m_TreeCullNoHiZShader = nullptr;

		// ── GPU Buffers ─────────────────────────────────────────────────
		VansVKBuffer m_InstanceBuffer;
		VansVKBuffer m_BoneBuffer;
		VansVKBuffer m_BoneMatrixBuffer;
		VansVKBuffer m_LodFactorsBuffer;
		VansVKBuffer m_VisibleIndexBuffer;
        uint32_t m_GrassLodCount=1;
		std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_GrassWorkBuffers;
		std::array<uint32_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_GrassWorkgroupCounts{};
		std::array<std::vector<GrassInstanceRange>, VansCommandRecordingConfig::MaximumFramesInFlight> m_GrassWorkRanges;
		// P6a 优化: 用共享散布偏移 UBO 替换每实例×每子叶片的 SubBladeRoots 大 SSBO
		// 仅 m_SubBladeCount 个 vec4 (XZ 偏移)，节省 ~320 MB 显存
		VansVKBuffer m_ScatterOffsetUBO;

		// ── Procedural template blade mesh (owned by this system) ───────
		VansMesh* m_TemplateMesh = nullptr;

		// ── Compute Shaders ─────────────────────────────────────────────
		VansComputeShader* m_BoneSimShader = nullptr;
		VansComputeShader* m_CullShader    = nullptr;
		VansComputeShader* m_CullNoHiZShader = nullptr;

		// ── P0: GPU Cull Buffers ───────────────────────────────────────
		VansVKBuffer m_VisibilityBuffer;      // uint per instance: 1=visible 0=culled
		VansVKBuffer m_VisibleCountBuffer;    // single uint: atomic counter
		VkDescriptorSetLayout m_CullLayout        = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> m_CullDescSets;

		// ── Global descriptor set (camera UBO, set=0 in bone sim compute) ────
		VkDescriptorSetLayout m_GlobalDescSetLayout = VK_NULL_HANDLE;
		VkDescriptorSet       m_GlobalDescSet       = VK_NULL_HANDLE;

		// ── Hi-Z depth pyramid (optional, 上一帧 max-depth occlusion HZB) ──
		VkImageView m_HiZView        = VK_NULL_HANDLE;
		VkSampler   m_HiZSampler     = VK_NULL_HANDLE;
		uint32_t    m_HiZMipCount    = 0;
		float       m_HiZSampleBias  = 0.2f;   // 单位：米（HIZ 已改为线性深度，原 NDC 偏置 0.005 已不适用）
		bool        m_HiZEnabled     = false;
		VkDevice m_Device = VK_NULL_HANDLE;
	};
}
