#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansFrameSubmitOrchestrator.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <exception>
#include <iomanip>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace
{
	struct WaitEdge
	{
		size_t producerNode = 0;
		size_t consumerNode = 0;
		VansGraphics::VansSyncPoint point = VansGraphics::VansSyncPoint::FrameRenderDone;
		VkPipelineStageFlags stages = 0;
		VkSemaphore semaphore = VK_NULL_HANDLE;
	};

}

bool VansGraphics::HasSubmitDependencyPath(
	size_t producer,
	size_t consumer,
	const std::vector<std::vector<size_t>>& edges)
{
	if (producer == consumer)
		return true;
	std::vector<bool> visited(edges.size(), false);
	std::queue<size_t> pending;
	pending.push(producer);
	visited[producer] = true;
	while (!pending.empty())
	{
		const size_t current = pending.front();
		pending.pop();
		for (size_t next : edges[current])
		{
			if (next == consumer)
				return true;
			if (!visited[next])
			{
				visited[next] = true;
				pending.push(next);
			}
		}
	}
	return false;
}

bool VansGraphics::VansQueueCapabilities::HasValidGraphicsQueue() const
{
	return graphicsFamily != VK_QUEUE_FAMILY_IGNORED;
}

bool VansGraphics::VansQueueCapabilities::HasValidComputeQueue() const
{
	return computeFamily != VK_QUEUE_FAMILY_IGNORED;
}

bool VansGraphics::VansQueueCapabilities::SupportsAsyncCompute() const
{
	return HasValidGraphicsQueue() && HasValidComputeQueue() && hasDedicatedAsyncComputeQueue;
}

bool VansGraphics::VansQueueTimelines::Initialize(
	VkDevice device, VkQueue graphicsQueue, VkQueue computeQueue)
{
	Shutdown();
	if (device == VK_NULL_HANDLE || graphicsQueue == VK_NULL_HANDLE ||
		computeQueue == VK_NULL_HANDLE)
		return false;
	m_Device = device;
	m_Graphics.queue = graphicsQueue;
	m_Compute.queue = computeQueue;
	VkSemaphoreTypeCreateInfo typeInfo{};
	typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
	typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
	VkSemaphoreCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	createInfo.pNext = &typeInfo;
	if (VansGraphics::vkCreateSemaphore(device, &createInfo, nullptr,
		&m_Graphics.semaphore) != VK_SUCCESS)
	{
		Shutdown();
		return false;
	}
	if (computeQueue != graphicsQueue &&
		VansGraphics::vkCreateSemaphore(device, &createInfo, nullptr,
			&m_Compute.semaphore) != VK_SUCCESS)
	{
		Shutdown();
		return false;
	}
	return true;
}

void VansGraphics::VansQueueTimelines::Shutdown()
{
	if (m_Device != VK_NULL_HANDLE)
	{
		if (m_Compute.semaphore != VK_NULL_HANDLE)
			VansGraphics::vkDestroySemaphore(m_Device, m_Compute.semaphore, nullptr);
		if (m_Graphics.semaphore != VK_NULL_HANDLE)
			VansGraphics::vkDestroySemaphore(m_Device, m_Graphics.semaphore, nullptr);
	}
	m_Device = VK_NULL_HANDLE;
	m_Graphics = {};
	m_Compute = {};
}

const VansGraphics::VansQueueTimelines::QueueState*
VansGraphics::VansQueueTimelines::Find(VkQueue queue) const
{
	if (queue == m_Graphics.queue)
		return &m_Graphics;
	if (queue == m_Compute.queue)
		return &m_Compute;
	return nullptr;
}

VansGraphics::VansQueueTimelines::QueueState*
VansGraphics::VansQueueTimelines::Find(VkQueue queue)
{
	return const_cast<QueueState*>(
		static_cast<const VansQueueTimelines*>(this)->Find(queue));
}

VansGraphics::VansQueueTimelinePoint
VansGraphics::VansQueueTimelines::NextSignal(VkQueue queue) const
{
	const QueueState* state = Find(queue);
	if (state == nullptr || state->semaphore == VK_NULL_HANDLE ||
		state->lastSubmittedValue == UINT64_MAX)
		return {};
	return { state->semaphore, state->lastSubmittedValue + 1 };
}

void VansGraphics::VansQueueTimelines::CommitSignal(VkQueue queue, uint64_t value)
{
	QueueState* state = Find(queue);
	if (state != nullptr && state->semaphore != VK_NULL_HANDLE &&
		value == state->lastSubmittedValue + 1)
		state->lastSubmittedValue = value;
}

void VansGraphics::VansFrameSubmitOrchestrator::Bind(
	VkDevice device,
	VkQueue graphicsQueue,
	VkQueue computeQueue)
{
	if (m_Device != device || m_GraphicsQueue != graphicsQueue || m_ComputeQueue != computeQueue)
		ResetValidation();
	m_Device = device;
	m_GraphicsQueue = graphicsQueue;
	m_ComputeQueue = computeQueue;
}

VkResult VansGraphics::VansDeviceIdleState::Wait(VkDevice device, bool alreadyLost)
{
	if (DrainedAfterLoss(device)) return VK_ERROR_DEVICE_LOST;
	const auto result = VansGraphics::vkDeviceWaitIdle(device);
	if (result == VK_ERROR_DEVICE_LOST || (alreadyLost && result == VK_SUCCESS))
	{
		m_Drained = device;
		return VK_ERROR_DEVICE_LOST;
	}
	return result;
}

void VansGraphics::VansFrameSubmitOrchestrator::Shutdown(const VansDeviceIdleState* idle)
{
	if (!(idle && idle->DrainedAfterLoss(m_Device)) &&
		!m_DeviceLost && !WaitForCompletion() && m_Device != VK_NULL_HANDLE)
		VansGraphics::vkDeviceWaitIdle(m_Device);
	DestroySemaphorePool();
	m_PendingFences.clear();
	ResetValidation();
	m_Nodes.clear();
	m_SubmittedNodeCount = 0;
    m_OutcomeSubmittedNodeCount = 0;
	m_FrameFinalized = false;
	m_FrameStartResources.reset();
	m_LastError.clear();
	m_DeviceLost = false;
	m_Device = VK_NULL_HANDLE;
	m_GraphicsQueue = VK_NULL_HANDLE;
	m_ComputeQueue = VK_NULL_HANDLE;
	m_QueueTimelines = nullptr;
	m_CrossFrameResourceLedger = nullptr;
	m_SubmittedTimelinePoints.clear();
}

void VansGraphics::VansFrameSubmitOrchestrator::Reset()
{
	// Reset 只开始构建下一张图，不得回收尚由 GPU 使用的同步资源。
	ResetValidation();
	m_Nodes.clear();
	m_SubmittedNodeCount = 0;
    m_OutcomeSubmittedNodeCount = 0;
	m_FrameFinalized = false;
	m_FrameStartResources.reset();
	m_LastError.clear();
	m_SubmittedTimelinePoints.clear();
}

void VansGraphics::VansFrameSubmitOrchestrator::AddNode(VansFrameSubmitNode node)
{
    if (m_FrameFinalized) { Fail("cannot append nodes after frame finalization"); return; }
	m_Nodes.emplace_back(std::move(node));
}
void VansGraphics::VansFrameSubmitOrchestrator::AddExternalPrerequisite(VansQueueTimelinePoint completion)
{
	if (!completion) return;
	if (m_ValidatedNodeCount > m_SubmittedNodeCount) ResetValidation();
	for (std::size_t index = m_SubmittedNodeCount; index < m_Nodes.size(); ++index)
	{
		auto& node = m_Nodes[index];
		auto existing = std::find_if(node.externalWaits.begin(), node.externalWaits.end(),
			[&](const auto& wait) { return wait.timeline && wait.semaphore == completion.semaphore; });
		if (existing == node.externalWaits.end())
			node.externalWaits.push_back({completion.semaphore, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, completion.value, true});
		else { existing->value = std::max(existing->value, completion.value); existing->stages |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; }
	}
}
void VansGraphics::VansFrameSubmitOrchestrator::AddQueueReadResources(VansQueueRole queue, const std::vector<VansSubmitResourceAccess>& resources)
{
    if (resources.empty()) return;
    if (m_ValidatedNodeCount > m_SubmittedNodeCount) ResetValidation();
    for (std::size_t index = m_SubmittedNodeCount; index < m_Nodes.size(); ++index)
        if (m_Nodes[index].queue == queue)
            m_Nodes[index].resources.insert(m_Nodes[index].resources.end(), resources.begin(), resources.end());
}

bool VansGraphics::VansFrameSubmitOrchestrator::Validate(std::string* error) const
{
	return ValidateRecordedNodes(true, error);
}

void VansGraphics::VansFrameSubmitOrchestrator::ResetValidation() const
{
	VANS_PROFILE_SCOPE("SubmitGraph::ResetValidation", Vans::ProfileCategory::VulkanSubmit);
	m_ValidatedNodeCount = 0;
	m_ValidatedNodeNames.clear();
	m_ValidatedProducers.clear();
	m_ValidationQueueTail.clear();
	for (auto& edges : m_ValidationDependencyEdges) edges.clear();
	m_ResourceStateTracker.ResetValidation();
}

bool VansGraphics::VansFrameSubmitOrchestrator::ValidateRecordedNodes(bool final, std::string* error) const
{
    VANS_PROFILE_SCOPE("SubmitGraph::Validate", Vans::ProfileCategory::VulkanSubmit);
	auto setError = [&](const std::string& message)
	{
		// 失败后保留实际提交事实，但不能复用任何部分成功的验证状态。
		ResetValidation();
		if (error != nullptr)
			*error = message;
		return false;
	};

	if (m_Device == VK_NULL_HANDLE)
		return setError("frame submit orchestrator has no Vulkan device");
	if (m_CrossFrameResourceLedger != nullptr &&
		(m_QueueTimelines == nullptr || !m_CrossFrameResourceLedger->IsUsable()))
		return setError("cross-frame resource ledger has no usable queue timeline");
	if (m_Nodes.empty())
		return setError("frame submit graph contains no nodes");
	if ((HasPendingWork() && m_SubmittedNodeCount == 0) || !m_ActiveEdgeSemaphores.empty() || m_FrameFinalized)
		return setError("previous frame still owns active sync semaphores");

	// m_Nodes 独占输入；前缀只能追加，修改尚未提交的已验证节点会先失效缓存。
	for (size_t nodeIndex = m_ValidatedNodeCount; nodeIndex < m_Nodes.size(); ++nodeIndex)
	{
		const VansFrameSubmitNode& node = m_Nodes[nodeIndex];
		if (node.name.empty())
			return setError("frame submit node has an empty name");
		if (!m_ValidatedNodeNames.emplace(node.name).second)
			return setError("duplicate frame submit node name: " + node.name);
		if (ResolveQueue(node.queue) == VK_NULL_HANDLE)
			return setError("frame submit node has no bound queue: " + node.name);
		if (node.commandBuffers.empty())
			return setError("frame submit node has no command buffer: " + node.name);
		if (node.waitForPreviousQueueSubmission && (!m_QueueTimelines || !m_QueueTimelines->IsReady()))
			return setError("ordered frame submission requires a queue timeline: " + node.name);
		for (VkCommandBuffer commandBuffer : node.commandBuffers)
		{
			if (commandBuffer == VK_NULL_HANDLE)
				return setError("frame submit node contains a null command buffer: " + node.name);
		}

		for (const VansExternalSemaphoreWait& wait : node.externalWaits)
		{
			if (wait.semaphore == VK_NULL_HANDLE || wait.stages == 0)
				return setError("frame submit node contains an invalid external wait: " + node.name);
			if (!wait.timeline && wait.value != 0)
				return setError("binary external wait has a timeline value: " + node.name);
		}
		for (const SignalSemaphoreInfo& signal : node.externalSignals)
		{
			if (signal.semaphore == VK_NULL_HANDLE)
				return setError("frame submit node contains a null external signal: " + node.name);
			if (signal.timeline && signal.value == 0)
				return setError("frame submit node has a zero timeline signal value: " + node.name);
			if (!signal.timeline && signal.value != 0)
				return setError("binary external signal has a timeline value: " + node.name);
		}
		for (VansSyncPoint point : node.signals)
		{
			if (!m_ValidatedProducers.emplace(point, nodeIndex).second)
				return setError(std::string("sync point has multiple producers: ") + ToString(point));
		}
	}

	for (size_t nodeIndex = m_ValidatedNodeCount; nodeIndex < m_Nodes.size(); ++nodeIndex)
	{
		for (const VansSubmitSyncWait& wait : m_Nodes[nodeIndex].waits)
		{
			if (wait.stages == 0)
				return setError("sync wait has an empty stage mask: " + m_Nodes[nodeIndex].name);
			const auto producer = m_ValidatedProducers.find(wait.point);
			if (producer == m_ValidatedProducers.end())
				return setError(std::string("sync point has no producer: ") + ToString(wait.point));
			if (producer->second >= nodeIndex)
				return setError(std::string("sync dependency is not topologically ordered: ") + ToString(wait.point));
		}
	}
	if (!final)
	{
		if (m_QueueTimelines == nullptr || !m_QueueTimelines->IsReady())
			return setError("recorded prefix requires queue timelines");
		for (const auto& node : m_Nodes)
			if (node.fence == VK_NULL_HANDLE) return setError("recorded prefix node requires its own completion fence: " + node.name);
	}
	if (m_Nodes.back().fence == VK_NULL_HANDLE)
		return setError("frame submit graph requires a completion fence on the final node");
	std::string resourceError;
	{
		VANS_PROFILE_SCOPE("SubmitGraph::ResourceValidation", Vans::ProfileCategory::VulkanSubmit);
		if (!m_ResourceStateTracker.ValidateAndAppend(m_Nodes, &resourceError))
			return setError(resourceError);
	}

	// 保留图末对所有命令/边的覆盖检查；跨队列 Fence signal 的完成
	// 另由实际提交的 Fence 全集证明，不能从图末 Fence 推断。
	const size_t finalNodeIndex = m_Nodes.size() - 1u;
	m_ValidationDependencyEdges.resize(m_Nodes.size());
	for (size_t nodeIndex = m_ValidatedNodeCount; nodeIndex < m_Nodes.size(); ++nodeIndex)
	{
		m_ValidationDependencyEdges[nodeIndex].clear();
		const VkQueue queue = ResolveQueue(m_Nodes[nodeIndex].queue);
		const auto previous = m_ValidationQueueTail.find(queue);
		if (previous != m_ValidationQueueTail.end())
			m_ValidationDependencyEdges[previous->second].push_back(nodeIndex);
		m_ValidationQueueTail[queue] = nodeIndex;
		for (const VansSubmitSyncWait& wait : m_Nodes[nodeIndex].waits)
			m_ValidationDependencyEdges[m_ValidatedProducers.at(wait.point)].push_back(nodeIndex);
	}
	for (size_t nodeIndex = 0; final && nodeIndex < finalNodeIndex; ++nodeIndex)
	{
		if (!HasSubmitDependencyPath(nodeIndex, finalNodeIndex, m_ValidationDependencyEdges))
			return setError("frame submit node is not covered by the final completion fence: "
				+ m_Nodes[nodeIndex].name);
	}

	m_ValidatedNodeCount = m_Nodes.size();
	return true;
}

std::string VansGraphics::VansFrameSubmitOrchestrator::BuildDebugSummary() const
{
	std::ostringstream stream;
	stream << "FrameSubmitGraph nodes=" << m_Nodes.size() << '\n';
	for (size_t nodeIndex = 0; nodeIndex < m_Nodes.size(); ++nodeIndex)
	{
		const VansFrameSubmitNode& node = m_Nodes[nodeIndex];
		stream << "  [" << nodeIndex << "] " << node.name
			<< " queue=" << ToString(node.queue)
			<< " commandBuffers=" << node.commandBuffers.size() << '\n';
		for (const VansSubmitSyncWait& wait : node.waits)
		{
			stream << "    wait " << ToString(wait.point)
				<< " stages=0x" << std::hex << wait.stages << std::dec << '\n';
		}
		for (VansSyncPoint signal : node.signals)
			stream << "    signal " << ToString(signal) << '\n';
		for (const VansExternalSemaphoreWait& wait : node.externalWaits)
		{
			stream << "    externalWait stages=0x" << std::hex << wait.stages << std::dec
				<< " timeline=" << (wait.timeline ? "true" : "false")
				<< " value=" << wait.value << '\n';
		}
		for (const SignalSemaphoreInfo& signal : node.externalSignals)
			stream << "    externalSignal timeline=" << (signal.timeline ? "true" : "false")
				<< " value=" << signal.value << '\n';
		for (const VansSubmitResourceAccess& resource : node.resources)
		{
			stream << "    resource " << resource.name
				<< " stages=0x" << std::hex << resource.stages
				<< " access=0x" << resource.access << std::dec
				<< " layout=" << static_cast<int>(resource.layout)
				<< " image=" << (resource.image ? "true" : "false")
				<< " write=" << (resource.write ? "true" : "false")
				<< " persistent=" << (resource.persistent ? "true" : "false")
				<< " hostReadable=" << (resource.hostReadable ? "true" : "false") << '\n';
		}
	}
	stream << m_ResourceStateTracker.BuildDebugSummary();
	return stream.str();
}

std::string VansGraphics::VansFrameSubmitOrchestrator::BuildCrossFrameWaitSummary() const
{
    std::ostringstream output;
    output << "SubmittedNodes=" << m_SubmittedNodeCount << " ledgerSnapshot="
        << (m_FrameStartResources.has_value() ? "true" : "false") << '\n';
    for (std::size_t index = 0; index < m_SubmittedNodeCount; ++index)
    {
        const auto& node = m_Nodes[index];
        output << "Node name=" << std::quoted(node.name) << " queue=" << ToString(node.queue);
        if (const auto point = GetSubmittedTimelinePoint(node.name))
            output << " semaphore=" << point->semaphore << " value=" << point->value;
        output << '\n';
        for (const auto& wait : node.externalWaits)
            output << " ExternalWait semaphore=" << wait.semaphore << " value=" << wait.value
                << " timeline=" << wait.timeline << " stages=0x" << std::hex << wait.stages << std::dec << '\n';
        for (const auto& wait : node.waits)
        {
            output << " SemanticWait point=" << ToString(wait.point);
            for (const auto& producer : m_Nodes)
                if (std::find(producer.signals.begin(), producer.signals.end(), wait.point) != producer.signals.end())
                    if (const auto point = GetSubmittedTimelinePoint(producer.name))
                        output << " producer=" << std::quoted(producer.name) << " semaphore=" << point->semaphore
                            << " value=" << point->value;
            output << " stages=0x" << std::hex << wait.stages << std::dec << '\n';
        }
        std::vector<VansCrossFrameResourceWait> combined;
        for (const auto& resource : node.resources)
        {
            if (!m_FrameStartResources) continue;
            std::vector<VansCrossFrameResourceWait> waits;
            m_FrameStartResources->CollectWaits(resource.physical, resource.write, resource.stages, waits);
            for (const auto& wait : waits)
            {
                auto existing = std::find_if(combined.begin(), combined.end(),
                    [&](const auto& item) { return item.semaphore == wait.semaphore; });
                if (existing == combined.end()) combined.push_back(wait);
                else
                {
                    existing->value = std::max(existing->value, wait.value);
                    existing->stages |= wait.stages;
                }
            }
            for (const auto& wait : waits)
                output << " ResourceWait resource=" << std::quoted(resource.name)
                    << " image=" << resource.physical.image << " buffer=" << resource.physical.buffer
                    << " write=" << resource.write << " semaphore=" << wait.semaphore << " value=" << wait.value
                    << " stages=0x" << std::hex << wait.stages << std::dec << '\n';
        }
        for (const auto& wait : combined)
            output << " ResourceWaitCombined semaphore=" << wait.semaphore << " value=" << wait.value
                << " stages=0x" << std::hex << wait.stages << std::dec << '\n';
    }
    return output.str();
}

std::optional<VansGraphics::VansQueueTimelinePoint>
VansGraphics::VansFrameSubmitOrchestrator::GetSubmittedTimelinePoint(
	std::string_view nodeName) const
{
	for (const auto& [name, point] : m_SubmittedTimelinePoints)
	{
		if (name == nodeName)
			return point;
	}
	return std::nullopt;
}

bool VansGraphics::VansFrameSubmitOrchestrator::ContainsNode(const char* name) const
{
    return std::any_of(m_Nodes.begin(), m_Nodes.end(), [name](const auto& node) { return node.name == name; });
}

bool VansGraphics::VansFrameSubmitOrchestrator::Execute()
{
	const bool submitted = ExecuteRecordedNodes(true);
	// 最终提交入队后不再验证本图。只退休 CPU 验证缓存，不触碰图节点、
	// timeline、资源账本或待完成 fence，避免把清理推到下一帧首批提交之前。
	if (submitted) ResetValidation();
	return submitted;
}

bool VansGraphics::VansFrameSubmitOrchestrator::ExecuteRecordedPrefix()
{
    return ExecuteRecordedNodes(false);
}

bool VansGraphics::VansFrameSubmitOrchestrator::ExecuteRecordedNodes(bool final)
{
    VANS_PROFILE_SCOPE("SubmitGraph::Execute", Vans::ProfileCategory::VulkanSubmit);
    m_LastError.clear();
    if (m_DeviceLost) return Fail("frame submit graph cannot continue after device loss");
    std::string error;
    if (!ValidateRecordedNodes(final, &error)) return Fail(error);
    if (m_SubmittedNodeCount == m_Nodes.size()) return Fail("frame graph has no newly recorded nodes");
    const bool timelines = m_QueueTimelines != nullptr;
    m_PendingFences.reserve(m_Nodes.size());
    m_SubmittedTimelinePoints.reserve(m_Nodes.size());
    std::vector<WaitEdge> edges;
    if (!timelines)
    {
        for (size_t consumer = 0; consumer < m_Nodes.size(); ++consumer)
            for (const auto& wait : m_Nodes[consumer].waits)
            {
                WaitEdge edge{m_ValidatedProducers.at(wait.point), consumer, wait.point, wait.stages};
                if (!CreateEdgeSemaphore(edge.semaphore))
                {
                    RecycleEdgeSemaphores();
                    return Fail(std::string("failed to create semaphore for sync point: ") + ToString(wait.point));
                }
                edges.push_back(edge);
            }
    }
    if (!m_FrameStartResources)
    {
        VANS_PROFILE_SCOPE("SubmitGraph::FrameResourceSnapshot", Vans::ProfileCategory::VulkanSubmit);
        m_FrameStartResources = m_CrossFrameResourceLedger ? *m_CrossFrameResourceLedger : VansCrossFrameResourceLedger{};
    }
    const auto abort = [&](const std::string& message)
    {
        if (m_SubmittedNodeCount != 0)
        {
            const auto idle = VansGraphics::vkDeviceWaitIdle(m_Device);
            ObserveDeviceResult(idle);
            // A successful drain cannot undo an earlier lost queue submit.
            // Sibling slots use the same ledger and must not see a clean device.
            const bool reusable = idle == VK_SUCCESS && !m_DeviceLost;
            if (m_CrossFrameResourceLedger)
            {
                if (reusable) m_CrossFrameResourceLedger->Clear();
                else m_CrossFrameResourceLedger->Poison();
            }
            if (reusable && !m_PendingFences.empty())
            {
                const auto reset = VansGraphics::vkResetFences(m_Device,
                    static_cast<uint32_t>(m_PendingFences.size()), m_PendingFences.data());
                ObserveDeviceResult(reset);
            }
        }
        m_PendingFences.clear();
        m_FrameFinalized = true;
        DestroyActiveEdgeSemaphores();
        return Fail(message);
    };
    for (size_t index = m_SubmittedNodeCount; index < m_Nodes.size(); ++index)
    {
        VANS_PROFILE_SCOPE("SubmitGraph::PrepareNode", Vans::ProfileCategory::VulkanSubmit);
        const auto& node = m_Nodes[index];
        std::vector<WaitSemaphoreInfo> waits;
        auto signals = node.externalSignals;
        const auto appendWait = [&](VkSemaphore semaphore, VkPipelineStageFlags stages, uint64_t value, bool timeline)
        {
            auto found = std::find_if(waits.begin(), waits.end(), [&](const auto& item)
                {return item.semaphore == semaphore && item.timeline == timeline;});
            if (found == waits.end()) waits.push_back({semaphore, stages, value, timeline});
            else { found->waiting_stage |= stages; found->value = std::max(found->value, value); }
        };
        for (const auto& wait : node.externalWaits) appendWait(wait.semaphore, wait.stages, wait.value, wait.timeline);
        if (timelines)
        {
            for (const auto& wait : node.waits)
            {
                const auto completion = GetSubmittedTimelinePoint(m_Nodes[m_ValidatedProducers.at(wait.point)].name);
                if (!completion) return abort("sync producer was not submitted: " + node.name);
                appendWait(completion->semaphore, wait.stages, completion->value, true);
            }
        }
        else
        {
            for (const auto& edge : edges)
            {
                if (edge.consumerNode == index) appendWait(edge.semaphore, edge.stages, 0, false);
                if (edge.producerNode == index) signals.push_back({edge.semaphore, 0, false});
            }
        }
        if (m_CrossFrameResourceLedger)
        {
            std::vector<VansCrossFrameResourceWait> resources;
            for (const auto& access : node.resources)
                m_FrameStartResources->CollectWaits(access.physical, access.write, access.stages, resources);
            for (const auto& wait : resources) appendWait(wait.semaphore, wait.stages, wait.value, true);
        }
        auto queue = ResolveQueue(node.queue);
        const auto point = timelines ? m_QueueTimelines->NextSignal(queue) : VansQueueTimelinePoint{};
        if (timelines && !point) return abort("frame phase has no queue timeline: " + node.name);
        if (node.waitForPreviousQueueSubmission && point.value > 1)
        {
            // NextSignal is advanced only after a successful vkQueueSubmit.
            // Merge with the existing wait. Avoid a second wait on one semaphore.
            appendWait(point.semaphore, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, point.value - 1, true);
        }
        if (point) signals.push_back({point.semaphore, point.value, true});
        VkResult result = VK_SUCCESS;
        if (!VansVKCommandBuffer::SubmitCommands(queue, m_Device, node.commandBuffers, waits, signals, node.fence, false, &result))
        {
            ObserveDeviceResult(result);
            return abort("queue submit failed for node: " + node.name);
        }
        // 只有成功提交才推进计数、资源账本和语义完成点；后段不会重放这些节点。
        ++m_SubmittedNodeCount;
        if (node.fence) m_PendingFences.push_back(node.fence);
        if (point)
        {
            VANS_PROFILE_SCOPE("SubmitGraph::PublishResourceAccess", Vans::ProfileCategory::VulkanSubmit);
            m_QueueTimelines->CommitSignal(queue, point.value);
            m_SubmittedTimelinePoints.emplace_back(node.name, point);
            if (m_CrossFrameResourceLedger)
                for (const auto& access : node.resources)
                    m_CrossFrameResourceLedger->PublishAccess(access.physical, access.write, queue, point.semaphore, point.value);
        }

    }
    m_FrameFinalized = final;
    return true;
}

void VansGraphics::VansFrameSubmitOrchestrator::ObserveDeviceResult(VkResult result)
{
	if (result != VK_ERROR_DEVICE_LOST) return;
	m_DeviceLost = true;
	if (m_CrossFrameResourceLedger) m_CrossFrameResourceLedger->Poison();
}

bool VansGraphics::VansFrameSubmitOrchestrator::FailCompletion(const char* operation, VkResult result)
{
	ObserveDeviceResult(result);
	// These are host submission facts. Do not query fences or timeline counters
	// on a lost device, or mistake the last submitted node for a fault location.
	std::ostringstream message;
	message << "failed to wait for submitted frame graph: " << operation
		<< " result=" << result << " fences=" << m_PendingFences.size()
		<< " submitted=" << m_SubmittedNodeCount << "/" << m_Nodes.size();
	for (std::size_t i = 0; i < m_SubmittedNodeCount; ++i)
	{
		const auto& node = m_Nodes[i];
		message << " [" << node.name << " queue=" << ToString(node.queue);
		if (const auto point = GetSubmittedTimelinePoint(node.name))
			message << " signal=" << point->value;
		message << "]";
	}
	return Fail(message.str());
}

bool VansGraphics::VansFrameSubmitOrchestrator::WaitForSubmittedWork()
{
	if (m_DeviceLost) return false;
	if (!HasPendingWork()) return true;
	VANS_PROFILE_WAIT("Vulkan::WaitFence.FrameGraph");
	const VkResult waitResult = VansGraphics::vkWaitForFences(
		m_Device, static_cast<uint32_t>(m_PendingFences.size()), m_PendingFences.data(), VK_TRUE, UINT64_MAX);
	if (waitResult != VK_SUCCESS) return FailCompletion("vkWaitForFences", waitResult);
	return true;
}

bool VansGraphics::VansFrameSubmitOrchestrator::WaitForCompletion()
{
	if (!WaitForSubmittedWork()) return false;
	if (!HasPendingWork()) return true;
	RecycleEdgeSemaphores();
	m_PendingFences.clear();
	return true;
}

VkResult VansGraphics::VansFrameSubmitOrchestrator::PollCompletion()
{
	if (m_DeviceLost) return VK_ERROR_DEVICE_LOST;
	for (const VkFence fence : m_PendingFences)
	{
		const auto status = VansGraphics::vkGetFenceStatus(m_Device, fence);
		if (status == VK_SUCCESS) continue;
		if (status < 0) FailCompletion("vkGetFenceStatus", status);
		return status;
	}
	RecycleEdgeSemaphores();
	m_PendingFences.clear();
	return VK_SUCCESS;
}

VkQueue VansGraphics::VansFrameSubmitOrchestrator::ResolveQueue(VansQueueRole role) const
{
	switch (role)
	{
	case VansQueueRole::Graphics: return m_GraphicsQueue;
	case VansQueueRole::Compute: return m_ComputeQueue;
	}
	return VK_NULL_HANDLE;
}

bool VansGraphics::VansFrameSubmitOrchestrator::CreateEdgeSemaphore(VkSemaphore& semaphore)
{
	if (!m_AvailableEdgeSemaphores.empty())
	{
		semaphore = m_AvailableEdgeSemaphores.back();
		m_AvailableEdgeSemaphores.pop_back();
		m_ActiveEdgeSemaphores.push_back(semaphore);
		return true;
	}

	VkSemaphoreCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	const VkResult result = VansGraphics::vkCreateSemaphore(m_Device, &createInfo, nullptr, &semaphore);
	if (result != VK_SUCCESS)
	{
		ObserveDeviceResult(result);
		semaphore = VK_NULL_HANDLE;
		return false;
	}
	m_ActiveEdgeSemaphores.push_back(semaphore);
	return true;
}

void VansGraphics::VansFrameSubmitOrchestrator::RecycleEdgeSemaphores()
{
	m_AvailableEdgeSemaphores.insert(
		m_AvailableEdgeSemaphores.end(),
		m_ActiveEdgeSemaphores.begin(),
		m_ActiveEdgeSemaphores.end());
	m_ActiveEdgeSemaphores.clear();
}

void VansGraphics::VansFrameSubmitOrchestrator::DestroyActiveEdgeSemaphores()
{
	if (m_Device != VK_NULL_HANDLE)
	{
		for (VkSemaphore semaphore : m_ActiveEdgeSemaphores)
		{
			if (semaphore != VK_NULL_HANDLE)
				VansGraphics::vkDestroySemaphore(m_Device, semaphore, nullptr);
		}
	}
	m_ActiveEdgeSemaphores.clear();
}

void VansGraphics::VansFrameSubmitOrchestrator::DestroySemaphorePool()
{
	DestroyActiveEdgeSemaphores();
	if (m_Device != VK_NULL_HANDLE)
	{
		for (VkSemaphore semaphore : m_AvailableEdgeSemaphores)
		{
			if (semaphore != VK_NULL_HANDLE)
				VansGraphics::vkDestroySemaphore(m_Device, semaphore, nullptr);
		}
	}
	m_AvailableEdgeSemaphores.clear();
}

bool VansGraphics::VansFrameSubmitOrchestrator::Fail(const std::string& message)
{
	m_LastError = message;
	VANS_LOG_ERROR("[FrameSubmitOrchestrator] " << message);
	return false;
}

const char* VansGraphics::ToString(VansQueueRole role)
{
	switch (role)
	{
	case VansQueueRole::Graphics: return "Graphics";
	case VansQueueRole::Compute: return "Compute";
	}
	return "Unknown";
}

const char* VansGraphics::ToString(VansSyncPoint point)
{
	switch (point)
	{
	case VansSyncPoint::VegetationReady: return "VegetationReady";
	case VansSyncPoint::DepthReady: return "DepthReady";
	case VansSyncPoint::GBufferMaterialReady: return "GBufferMaterialReady";
	case VansSyncPoint::SSRReady: return "SSRReady";
	case VansSyncPoint::GITraceReady: return "GITraceReady";
	case VansSyncPoint::GIDataReady: return "GIDataReady";
	case VansSyncPoint::AtmosphereReady: return "AtmosphereReady";
	case VansSyncPoint::ShadowMapsReady: return "ShadowMapsReady";
	case VansSyncPoint::TileLightReady: return "TileLightReady";
	case VansSyncPoint::ScreenLightingReady: return "ScreenLightingReady";
	case VansSyncPoint::WaterWaveDone: return "WaterWaveDone";
	case VansSyncPoint::WaterInputsReady: return "WaterInputsReady";
	case VansSyncPoint::WaterPrecomputeDone: return "WaterPrecomputeDone";
	case VansSyncPoint::FrameRenderDone: return "FrameRenderDone";
	}
	return "Unknown";
}
