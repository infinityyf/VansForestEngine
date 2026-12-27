#pragma once

#include "vulkan/vulkan.h"
#include "VansVKCommandBuffer.h"
#include "VansResourceStateTracker.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace VansGraphics
{
	enum class VansQueueRole : uint8_t
	{
		Graphics,
		Compute
	};

	enum class VansSyncPoint : uint8_t
	{
		VegetationReady,
		DepthReady,
		GBufferMaterialReady,
		SSRReady,
		GITraceReady,
		GIDataReady,
		AtmosphereReady,
		ShadowMapsReady,
		TileLightReady,
		ScreenLightingReady,
		WaterWaveDone,
		WaterInputsReady,
		WaterPrecomputeDone,
		FrameRenderDone
	};

	struct VansQueueCapabilities
	{
		uint32_t graphicsFamily = VK_QUEUE_FAMILY_IGNORED;
		uint32_t computeFamily = VK_QUEUE_FAMILY_IGNORED;
		bool hasDedicatedAsyncComputeQueue = false;
		bool HasValidGraphicsQueue() const;
		bool HasValidComputeQueue() const;
		bool SupportsAsyncCompute() const;
	};

	struct VansSubmitSyncWait
	{
		VansSyncPoint point = VansSyncPoint::FrameRenderDone;
		VkPipelineStageFlags stages = 0;
	};

	struct VansExternalSemaphoreWait
	{
		VkSemaphore semaphore = VK_NULL_HANDLE;
		VkPipelineStageFlags stages = 0;
		uint64_t value = 0;
		bool timeline = false;
	};

	struct VansSubmitResourceAccess
	{
		std::string name;
		VkPipelineStageFlags stages = 0;
		VkAccessFlags access = 0;
		VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
		bool image = false;
		bool write = false;
		bool persistent = false;
		bool hostReadable = false;
		VansPhysicalResourceIdentity physical;
	};

	struct VansFrameSubmitNode
	{
		std::string name;
		VansQueueRole queue = VansQueueRole::Graphics;
		std::vector<VkCommandBuffer> commandBuffers;
		std::vector<VansSubmitSyncWait> waits;
		std::vector<VansSyncPoint> signals;
		std::vector<VansExternalSemaphoreWait> externalWaits;
		std::vector<SignalSemaphoreInfo> externalSignals;
		std::vector<VansSubmitResourceAccess> resources;
		VkFence fence = VK_NULL_HANDLE;
		// Require the last successful signal of this physical queue, even
		// when device-idle retirement has discarded per-resource identities.
		bool waitForPreviousQueueSubmission = false;
	};

	struct VansQueueTimelinePoint
	{
		VkSemaphore semaphore = VK_NULL_HANDLE;
		uint64_t value = 0;
		explicit operator bool() const { return semaphore != VK_NULL_HANDLE && value != 0; }
	};

	// One monotonic timeline per actual VkQueue, shared by all frame-slot graphs.
	// RenderThread serializes allocation and queue submission.
	class VansQueueTimelines final
	{
	public:
		bool Initialize(VkDevice device, VkQueue graphicsQueue, VkQueue computeQueue);
		void Shutdown();
		bool IsReady() const { return m_Graphics.semaphore != VK_NULL_HANDLE; }
		VansQueueTimelinePoint NextSignal(VkQueue queue) const;
		void CommitSignal(VkQueue queue, uint64_t value);

	private:
		struct QueueState
		{
			VkQueue queue = VK_NULL_HANDLE;
			VkSemaphore semaphore = VK_NULL_HANDLE;
			uint64_t lastSubmittedValue = 0;
		};
		const QueueState* Find(VkQueue queue) const;
		QueueState* Find(VkQueue queue);
		VkDevice m_Device = VK_NULL_HANDLE;
		QueueState m_Graphics;
		QueueState m_Compute;
	};

	bool HasSubmitDependencyPath(
		size_t producer,
		size_t consumer,
		const std::vector<std::vector<size_t>>& edges);

	// 属于单个逻辑设备。某一帧的 fence 失败仍须等待整个设备一次。
	// 设备级等待确认丢失后可以销毁子对象，不能再把任何帧当成有效反馈。
	class VansDeviceIdleState
	{
	public:
		VkResult Wait(VkDevice device, bool alreadyLost);
		bool DrainedAfterLoss(VkDevice device) const
		{
			return device != VK_NULL_HANDLE && device == m_Drained;
		}
	private:
		VkDevice m_Drained = VK_NULL_HANDLE;
	};

	class VansFrameSubmitOrchestrator
	{
	public:
		void Bind(
			VkDevice device,
			VkQueue graphicsQueue,
			VkQueue computeQueue);
		void Shutdown(const VansDeviceIdleState* idle = nullptr);
		void Reset();
		void AddNode(VansFrameSubmitNode node);
		// 已提交的前置阶段：所有节点在任意 GPU stage 开始前等待该 timeline。
		void AddExternalPrerequisite(VansQueueTimelinePoint completion);
        // 图构建完成后，为指定队列节点声明共享的采样输入。
        void AddQueueReadResources(VansQueueRole queue, const std::vector<VansSubmitResourceAccess>& resources);
		void SetQueueTimelines(VansQueueTimelines* timelines)
		{
			if (m_QueueTimelines != timelines) ResetValidation();
			m_QueueTimelines = timelines;
		}
		void SetCrossFrameResourceLedger(VansCrossFrameResourceLedger* ledger)
		{
			if (m_CrossFrameResourceLedger != ledger) ResetValidation();
			m_CrossFrameResourceLedger = ledger;
		}

		bool Validate(std::string* error = nullptr) const;
		bool Execute();
		// 提交当前已录制的前段，保留同一帧图，随后只追加新节点。
		bool ExecuteRecordedPrefix();
		bool IsEmpty() const { return m_Nodes.empty(); }
		bool HasSubmittedNodes() const { return m_SubmittedNodeCount != 0; }
        // 帧结果只消费新提交；保留全部节点/Fence/timeline 事实供 GPU 退役与诊断使用。
        bool ConsumeSubmittedWorkForOutcome()
        {
            const bool changed=m_SubmittedNodeCount>m_OutcomeSubmittedNodeCount;
            m_OutcomeSubmittedNodeCount=m_SubmittedNodeCount;
            return changed;
        }
        bool ContainsNode(const char* name) const;
		// Wait for host feedback without retiring fences, leases or edge semaphores.
		bool WaitForSubmittedWork();
		// 提交与完成分离；调用方在复用资源前退役，fence 重置由资源所有者负责。
		bool WaitForCompletion();
		VkResult PollCompletion();
		bool HasPendingWork() const { return !m_PendingFences.empty(); }
		std::string BuildDebugSummary() const;
        // Read-only, on-demand reconstruction from the actual frozen ledger.
        // Reports requirements and published points; it does not time GPU stalls.
        std::string BuildCrossFrameWaitSummary() const;
		const std::string& GetLastError() const { return m_LastError; }
		bool WasDeviceLost() const { return m_DeviceLost; }
		std::optional<VansQueueTimelinePoint> GetSubmittedTimelinePoint(
			std::string_view nodeName) const;

	private:
		void ResetValidation() const;
		bool ValidateRecordedNodes(bool final, std::string* error) const;
		bool ExecuteRecordedNodes(bool final);
		VkQueue ResolveQueue(VansQueueRole role) const;
		bool CreateEdgeSemaphore(VkSemaphore& semaphore);
		void RecycleEdgeSemaphores();
		void DestroyActiveEdgeSemaphores();
		void DestroySemaphorePool();
		void ObserveDeviceResult(VkResult result);
		bool FailCompletion(const char* operation, VkResult result);
		bool Fail(const std::string& message);

		VkDevice m_Device = VK_NULL_HANDLE;
		VkQueue m_GraphicsQueue = VK_NULL_HANDLE;
		VkQueue m_ComputeQueue = VK_NULL_HANDLE;
		// 图末命令完成不代表其他队列的 Fence signal 已完成；退役实际提交的全集。
		std::vector<VkFence> m_PendingFences;
		std::vector<VansFrameSubmitNode> m_Nodes;
		std::size_t m_SubmittedNodeCount = 0;
        std::size_t m_OutcomeSubmittedNodeCount = 0;
		bool m_FrameFinalized = false;
		std::optional<VansCrossFrameResourceLedger> m_FrameStartResources;
		std::vector<VkSemaphore> m_ActiveEdgeSemaphores;
		std::vector<VkSemaphore> m_AvailableEdgeSemaphores;
		VansQueueTimelines* m_QueueTimelines = nullptr;
		VansCrossFrameResourceLedger* m_CrossFrameResourceLedger = nullptr;
		std::vector<std::pair<std::string, VansQueueTimelinePoint>> m_SubmittedTimelinePoints;
		mutable VansResourceStateTracker m_ResourceStateTracker;
		mutable std::size_t m_ValidatedNodeCount = 0;
		mutable std::unordered_set<std::string> m_ValidatedNodeNames;
		mutable std::unordered_map<VansSyncPoint, std::size_t> m_ValidatedProducers;
		mutable std::unordered_map<VkQueue, std::size_t> m_ValidationQueueTail;
		mutable std::vector<std::vector<std::size_t>> m_ValidationDependencyEdges;
		std::string m_LastError;
		bool m_DeviceLost = false;
	};

	const char* ToString(VansQueueRole role);
	const char* ToString(VansSyncPoint point);
}
