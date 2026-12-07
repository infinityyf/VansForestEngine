#pragma once
#include "GeometryCore/VansGeometryKey.h"
#include "VansRenderProxyHandle.h"
#include "VansRenderBootstrapSettings.h"

#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <array>
#include <utility>
#include <vector>

namespace VansGraphics
{
	class VansGraphicsShader;
	class VansMesh;
	class VansRenderNode;
	class VansVKCommandBuffer;
	class VansVKDrawInstanceArena;
	struct GlobalStateData;
    struct VansRenderOpaqueDrawInput;
    struct VansPreparedGraphicsDrawBinding;

	using VansPunctualShadowDrawPlan = std::vector<std::vector<std::uint32_t>>;
	struct VansCascadeShadowDrawPlan
	{
		std::array<std::vector<std::uint32_t>, LIGHT_CASCADE_COUNT> cascades;

        void Clear()
        {
            for (auto& cascade : cascades) cascade.clear();
        }
	};

	// CPU/GPU 共用的逐实例提交记录。字段与 Common/VansDrawSubmission.glsl 保持一致。
	struct alignas(16) VansDrawInstanceDataGPU
	{
		std::int32_t transformIndex = -1;
		std::int32_t materialIndex = -1;
		std::uint32_t vertexFeatureMask = 0;
		std::int32_t passUser0 = 0;
	};

	static_assert(sizeof(VansDrawInstanceDataGPU) == 16,
		"VansDrawInstanceDataGPU must match the std430 GLSL record stride");

	enum class VansDrawSortPolicy
	{
		State,
		StateThenFrontToBack,
		PreserveOrder,
	};

	struct VansDrawState
	{
		VkPipeline pipeline = VK_NULL_HANDLE;
		VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> descriptorSets;
		VansGeometryKey geometry;
		std::uint64_t pipelineHash = 0;
		std::uint64_t descriptorHash = 0;
		std::uint64_t orderGroup = 0;
		void SetDescriptorSets(const std::vector<VkDescriptorSet>& sets);
	};

	struct VansDrawStateLess
	{
		bool operator()(const VansDrawState& lhs,const VansDrawState& rhs) const;
	};

	struct VansDrawStateBatch
	{
		const VansDrawState* state=nullptr;
		std::uint32_t firstInstance=0,instanceCount=0;
	};

	struct VansDrawPacket : VansDrawState
	{
		VansDrawInstanceDataGPU instanceData;
        VansRenderProxyHandle mainCameraProxy; // CPU metadata only; 16B instance ABI stays unchanged.
		std::uint64_t stableOrder = 0;
		float cameraDepth = 0.0f;
		// 清空全部值，仅保留 descriptor 数组容量；不保留任何可绘制状态。
		void Reset();
	};

	// Packet state is frozen after batching until all Record calls finish.
	// Indices survive submission moves/copies and avoid per-batch binding copies.
	struct VansDrawBatch
	{
		std::size_t packetIndex = 0;
		std::uint32_t firstInstance = 0;
		std::uint32_t instanceCount = 0;
	};

	struct VansDrawSubmissionStats
	{
		std::uint32_t packetCount = 0;
		std::uint32_t batchCount = 0;
		std::uint32_t instancedBatchCount = 0;
		std::uint32_t instanceCount = 0;
	};

	// Retains a permutation and ordered source identities only. Every use checks
	// current packet ordering; no resource or instance payload is cached.
	class VansDrawSortCache
	{
	public:
		void Reset() { std::vector<std::size_t>().swap(m_Order); std::vector<std::uint64_t>().swap(m_SortedSources); }
	private:
		friend class VansDrawSubmission;
		std::vector<std::size_t> m_Order;
		std::vector<std::uint64_t> m_SortedSources;
	};

	struct VansDrawSubmissionList
	{
		std::vector<VansDrawPacket> packets;
		std::vector<VansDrawBatch> batches;
		std::vector<VansDrawInstanceDataGPU> instanceData;
		VansDrawSubmissionStats stats;

		void Clear();

	private:
		friend class VansDrawSubmission;
		// A permutation only: all state and instance values still come from this
		// frame's packets. Reuse requires exact ordering validation on every call.
		VansDrawSortCache m_SortCache;
		std::vector<VansDrawPacket> m_SortScratch;
	};

	// 只在构造期间复用 packet 存储，离开作用域后才可排序、上传或录制 submission。
	class VansDrawPacketWriter final
	{
	public:
		explicit VansDrawPacketWriter(std::vector<VansDrawPacket>& packets) : m_Packets(packets) {}
		explicit VansDrawPacketWriter(VansDrawSubmissionList& submission) : m_Packets(submission.packets)
		{
			submission.batches.clear();
			submission.instanceData.clear();
			submission.stats = {};
		}
		~VansDrawPacketWriter() { m_Packets.resize(m_Count); }
		VansDrawPacketWriter(const VansDrawPacketWriter&) = delete;
		VansDrawPacketWriter& operator=(const VansDrawPacketWriter&) = delete;

		template<class BuildPacket>
		void Append(BuildPacket&& build)
		{
			auto& packets = m_Packets;
			if (m_Count == packets.size()) packets.emplace_back();
			else packets[m_Count].Reset();
			if (std::forward<BuildPacket>(build)(packets[m_Count])) ++m_Count;
		}

	private:
		std::vector<VansDrawPacket>& m_Packets;
		std::size_t m_Count = 0;
	};

    // Optional CPU diagnostic callback. No instance/GPU layout field is added.
    struct VansDrawBatchObserver
    {
        void* context = nullptr;
        void (*beforeBatch)(void*, std::size_t) = nullptr;
    };

	class VansDrawSubmission
	{
	public:
        static void BuildPublishedOpaquePacket(const VansRenderOpaqueDrawInput& input,const VansPreparedGraphicsDrawBinding& binding,
            const std::vector<VkDescriptorSet>& sets,const VansGeometryKey& geometry,float depth,VansDrawPacket& packet);
		static bool BuildGeometryPacket(VkDevice& device, VansMesh& mesh, VansGraphicsShader& shader,
			const std::vector<VkDescriptorSetLayout>& layouts, const std::vector<VkDescriptorSet>& sets,
			GlobalStateData globalState, VansDrawPacket& packet);
		static bool BuildPacket(
			VkDevice& device,
			VansRenderNode& node,
			VansGraphicsShader& shader,
			const std::vector<VkDescriptorSetLayout>& descriptorSetLayouts,
			const std::vector<VkDescriptorSet>& descriptorSets,
			GlobalStateData globalState,
			std::int32_t passUser0,
			std::uint64_t orderGroup,
			std::uint64_t stableOrder,
			float cameraDepth,
			VansDrawPacket& packet);

		// CPU-only assembly in current packet order; does not sort or upload.
		static void BuildBatches(VansDrawSubmissionList& submission);

		static bool Finalize(
			VansVKDrawInstanceArena& uploadArena,
			VansDrawSortPolicy sortPolicy,
			VansDrawSubmissionList& submission,
			VansDrawSortCache* sortCache = nullptr);
		static void SortPackets(VansDrawSortPolicy sortPolicy, VansDrawSubmissionList& submission,
			VansDrawSortCache* sortCache = nullptr);

		static void Record(
			VansVKCommandBuffer& commandBuffer,
			const VansDrawSubmissionList& submission,
			std::size_t batchBegin,
			std::size_t batchEnd, const VansDrawBatchObserver* observer = nullptr);

        static void RecordBatches(VansVKCommandBuffer& commandBuffer,const VansDrawSubmissionList& submission,
            const std::vector<VansDrawBatch>& batches,std::size_t batchBegin,std::size_t batchEnd,
            const VansDrawBatchObserver* observer = nullptr);

        // 只接受资源 owner 已发布、实例上传成功的共享状态范围；录制不重验资源。
        static void RecordPreparedStates(VansVKCommandBuffer& commandBuffer,const std::vector<VansDrawStateBatch>& batches);
        static void RecordPreparedOpaque(VansVKCommandBuffer& commandBuffer,const VansDrawSubmissionList& submission,
            std::size_t batchBegin,std::size_t batchEnd);
        static bool IsBatchRecordable(const VansDrawSubmissionList& submission, const VansDrawBatch& batch);
		static bool AreBatchCompatible(const VansDrawPacket& lhs, const VansDrawPacket& rhs);
    private:
        template<bool Observe,bool Validate>
        static void RecordBatchesImpl(VansVKCommandBuffer& commandBuffer,
            const VansDrawSubmissionList& submission, const std::vector<VansDrawBatch>& batches,
            std::size_t batchBegin, std::size_t batchEnd, const VansDrawBatchObserver* observer);

	};
}
