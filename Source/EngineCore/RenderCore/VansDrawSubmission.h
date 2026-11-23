#pragma once
#include "ShadowCore/VansWorldShadowCache.h"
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

	struct VansShadowDrawCandidate
	{
		VansRenderNode* node = nullptr;
		std::uint64_t stableOrder = 0;
	};
	using VansPunctualShadowDrawPlan =
		std::vector<std::vector<VansShadowDrawCandidate>>;
	struct VansCascadeShadowDrawPlan
	{
		std::array<std::vector<VansShadowDrawCandidate>, LIGHT_CASCADE_COUNT> cascades;
		std::vector<VansShadowDrawCandidate> withoutCascade;
        std::vector<VansShadowDrawCandidate> worldStatic;
        VansWorldShadowInput worldInput;

        void Clear()
        {
            for (auto& cascade : cascades) cascade.clear();
            withoutCascade.clear();
            worldStatic.clear();
            worldInput = {};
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

	struct VansGeometryKey
	{
		VkBuffer vertexBuffer = VK_NULL_HANDLE;
		VkDeviceSize vertexOffset = 0;
		VkBuffer indexBuffer = VK_NULL_HANDLE;
		VkDeviceSize indexOffset = 0;
		VkIndexType indexType = VK_INDEX_TYPE_UINT32;
		std::uint32_t indexCount = 0;
		std::uint32_t firstIndex = 0;
		std::int32_t vertexBase = 0;

		bool operator==(const VansGeometryKey& rhs) const;
	};

	enum class VansDrawSortPolicy
	{
		State,
		StateThenFrontToBack,
		PreserveOrder,
	};

	struct VansDrawPacket
	{
		VkPipeline pipeline = VK_NULL_HANDLE;
		VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSet> descriptorSets;
		VansGeometryKey geometry;
		VansDrawInstanceDataGPU instanceData;
        VansRenderProxyHandle mainCameraProxy; // CPU metadata only; 16B instance ABI stays unchanged.
		std::uint64_t pipelineHash = 0;
		std::uint64_t descriptorHash = 0;
		std::uint64_t orderGroup = 0;
		std::uint64_t stableOrder = 0;
		float cameraDepth = 0.0f;
		bool isStaticShadowCaster = false; // 仅 CPU 分批分类，不进入实例 ABI 或排序键。
		// 清空全部值，仅保留 descriptor 数组容量；不保留任何可绘制状态。
		void Reset();
	};

	// RT-only reuse within one frozen recording frame, never across frames.
	// Stable source positions identify nodes; every view still owns its packet
	// and passUser0. Failed builders are retried to preserve rejection diagnostics.
	class VansDrawPacketFrameReuse final
	{
	public:
		struct Context
		{
			std::uint64_t sceneEpoch = 0, recordingSerial = 0;
			VkRenderPass renderPass = VK_NULL_HANDLE;
			std::uint32_t subpass = 0;
			VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
			VkBool32 sampleShading = VK_FALSE;
			float minSampleShading = 1.0f;
			const VkSampleMask* sampleMask = nullptr;
			bool operator==(const Context& rhs) const
			{
				return sceneEpoch == rhs.sceneEpoch && recordingSerial == rhs.recordingSerial &&
					renderPass == rhs.renderPass && subpass == rhs.subpass && samples == rhs.samples &&
					sampleShading == rhs.sampleShading && minSampleShading == rhs.minSampleShading && sampleMask == rhs.sampleMask;
			}
		};
		void Begin(Context context, std::size_t sourceCount)
		{
			if (!(context == m_Context) || context.recordingSerial == 0)
			{
				m_Context = context;
				if (++m_Generation == 0)
				{
					m_Entries.clear();
					m_Generation = 1;
				}
			}
			m_Entries.resize(sourceCount);
		}
		const VansDrawPacket* FindReusable(std::size_t source, const void* identity) const
		{
			if (source >= m_Entries.size() || m_Context.recordingSerial == 0) return nullptr;
			const auto& entry = m_Entries[source];
			return entry.generation == m_Generation && entry.identity == identity ? &entry.packet : nullptr;
		}
		struct PreparedPacket
		{
			const VansDrawPacket* packet = nullptr;
			bool outputPrepared = false;
		};
		template<class BuildPacket>
		PreparedPacket Prepare(std::size_t source, const void* identity,
			BuildPacket&& build, VansDrawPacket& scratch)
		{
			if (const auto* ready = FindReusable(source, identity)) return {ready, false};
			if (source >= m_Entries.size() || m_Context.recordingSerial == 0)
				return std::forward<BuildPacket>(build)(scratch) ? PreparedPacket{&scratch, true} : PreparedPacket{};
			auto& entry = m_Entries[source];
			entry.generation = 0;
			if (!std::forward<BuildPacket>(build)(scratch)) return {};
			entry.packet = scratch; entry.identity = identity; entry.generation = m_Generation;
			return {&entry.packet, true};
		}
		template<class BuildPacket>
		bool Build(std::size_t source, const void* identity, std::int32_t view,
			BuildPacket&& build, VansDrawPacket& packet)
		{
			const auto prepared = Prepare(source, identity, std::forward<BuildPacket>(build), packet);
			if (!prepared.packet) return false;
			if (!prepared.outputPrepared) packet = *prepared.packet;
			packet.instanceData.passUser0 = view;
			return true;
		}
	private:
		struct Entry
		{
			VansDrawPacket packet;
			const void* identity = nullptr;
			std::uint64_t generation = 0;
		};
		Context m_Context;
		std::uint64_t m_Generation = 1;
		std::vector<Entry> m_Entries;
	};

	enum class VansShadowPacketMaterialization { All, DynamicOnly };
	// 仅连接当前 view 的准备与物化；冻结源仍由原 frame-reuse owner 持有。
	struct VansPreparedShadowDraw
	{
		struct StabilityObservation { VansRenderProxyHandle proxy; glm::mat4 model; };
		struct Source
		{
			const VansDrawPacket* frozen = nullptr;
			std::size_t ownedIndex = 0;
			bool isStatic = false;
		};
		std::vector<Source> sources;
		std::vector<VansDrawPacket> ownedPackets;
		std::vector<StabilityObservation> stabilityObservations;
		std::uint64_t sceneEpoch = 0, recordingSerial = 0;
		bool ready = false;
		const VansDrawPacket* Resolve(const Source& source) const
		{
			return source.frozen ? source.frozen :
				(source.ownedIndex < ownedPackets.size() ? &ownedPackets[source.ownedIndex] : nullptr);
		}
		void ReleaseReferences() { sources.clear(); stabilityObservations.clear(); ready = false; }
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

	// Only source-position indices are retained. Every use validates the full
	// ordering against current packets; no resource or instance payload is cached.
	class VansDrawSortCache
	{
	public:
		void Reset() { std::vector<std::size_t>().swap(m_Order); }
	private:
		friend class VansDrawSubmission;
		std::vector<std::size_t> m_Order;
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
		std::size_t Count() const { return m_Count; }
		VansDrawPacketWriter(const VansDrawPacketWriter&) = delete;
		VansDrawPacketWriter& operator=(const VansDrawPacketWriter&) = delete;

		// The frozen packet replaces every field and can reuse destination descriptor storage.
		void AppendReused(const VansDrawPacket& frozen, std::int32_t view)
		{
			auto& packets = m_Packets;
			if (m_Count == packets.size())
				packets.push_back(frozen);
			else
				packets[m_Count] = frozen;
			packets[m_Count].instanceData.passUser0 = view;
			++m_Count;
		}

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
		static bool MaterializeShadowPackets(const VansPreparedShadowDraw& prepared,
			VansShadowPacketMaterialization mode, std::int32_t view, VansDrawSubmissionList& submission);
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

        static bool IsBatchRecordable(const VansDrawSubmissionList& submission, const VansDrawBatch& batch);
		static bool AreBatchCompatible(const VansDrawPacket& lhs, const VansDrawPacket& rhs);
    private:
        template<bool Observe>
        static void RecordBatchesImpl(VansVKCommandBuffer& commandBuffer,
            const VansDrawSubmissionList& submission, const std::vector<VansDrawBatch>& batches,
            std::size_t batchBegin, std::size_t batchEnd, const VansDrawBatchObserver* observer);

	};
}
