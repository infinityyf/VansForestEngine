#include "VansResourceStateTracker.h"

#include "VansFrameSubmitOrchestrator.h"

#include <sstream>
#include <unordered_map>

void VansGraphics::VansCrossFrameResourceLedger::CollectWaits(
	const VansPhysicalResourceIdentity& identity,
	bool write, VkPipelineStageFlags stages,
	std::vector<VansCrossFrameResourceWait>& waits) const
{
	if (!identity.IsValid() || m_Poisoned)
		return;
	const auto found = m_Entries.find(identity);
	if (found == m_Entries.end())
		return;
	const Entry& entry = found->second;
	const auto append = [&](const Completion& completion)
	{
		// 同一 VkQueue 的提交顺序不提供跨提交内存可见性；timeline
		// signal/wait 同样覆盖它，避免共享 history 的下一帧读到旧内容。
		if (completion.semaphore != VK_NULL_HANDLE && completion.value != 0)
			waits.push_back({ completion.semaphore, completion.value, stages });
	};
	append(entry.writer);
	if (write)
	{
		for (const Completion& reader : entry.readers)
			append(reader);
	}
}

void VansGraphics::VansCrossFrameResourceLedger::PublishAccess(
	const VansPhysicalResourceIdentity& identity,
	bool write, VkQueue queue, VkSemaphore semaphore, uint64_t value)
{
	if (!identity.IsValid() || m_Poisoned || queue == VK_NULL_HANDLE ||
		semaphore == VK_NULL_HANDLE || value == 0)
		return;
	Entry& entry = m_Entries[identity];
	const Completion completion{ queue, semaphore, value };
	if (write)
	{
		entry.writer = completion;
		entry.readers.clear();
		return;
	}
	for (Completion& reader : entry.readers)
	{
		if (reader.queue == queue)
		{
			reader = completion;
			return;
		}
	}
	entry.readers.push_back(completion);
}

void VansGraphics::VansCrossFrameResourceLedger::Clear()
{
	m_Entries.clear();
	m_Poisoned = false;
}

bool VansGraphics::VansResourceStateTracker::ValidateAndBuild(
	const std::vector<VansFrameSubmitNode>& nodes,
	std::string* error)
{
	ResetValidation();
	return ValidateAndAppend(nodes, error);
}

void VansGraphics::VansResourceStateTracker::ResetValidation()
{
	m_ValidatedNodeCount = 0;
	m_LastAccesses.clear();
	m_SyncProducers.clear();
	m_PreviousQueueNode.clear();
	for (auto& edges : m_DependencyEdges) edges.clear();
}

bool VansGraphics::VansResourceStateTracker::ValidateAndAppend(
	const std::vector<VansFrameSubmitNode>& nodes,
	std::string* error)
{
	size_t stateCount = m_LastAccesses.size();
	auto fail = [&](const std::string& message)
	{
		m_States.resize(stateCount);
		if (error != nullptr)
			*error = message;
		return false;
	};

	m_SyncProducers.reserve(nodes.size());
	for (size_t nodeIndex = m_ValidatedNodeCount; nodeIndex < nodes.size(); ++nodeIndex)
	{
		for (VansSyncPoint point : nodes[nodeIndex].signals)
			m_SyncProducers.emplace(point, nodeIndex);
	}

	m_DependencyEdges.resize(nodes.size());
	for (size_t nodeIndex = m_ValidatedNodeCount; nodeIndex < nodes.size(); ++nodeIndex)
	{
		m_DependencyEdges[nodeIndex].clear();
		const auto previous = m_PreviousQueueNode.find(nodes[nodeIndex].queue);
		if (previous != m_PreviousQueueNode.end())
			m_DependencyEdges[previous->second].push_back(nodeIndex);
		m_PreviousQueueNode[nodes[nodeIndex].queue] = nodeIndex;
		for (const VansSubmitSyncWait& wait : nodes[nodeIndex].waits)
		{
			const auto producer = m_SyncProducers.find(wait.point);
			if (producer != m_SyncProducers.end())
				m_DependencyEdges[producer->second].push_back(nodeIndex);
		}
	}

	// 资源名独占存储，历史访问通过节点／资源下标定位已冻结的声明。
	m_LastAccesses.reserve(m_States.capacity());
	std::pmr::vector<std::pmr::unordered_map<size_t, bool>> dependencyPaths{ &m_ScratchAllocator };
	dependencyPaths.resize(nodes.size());
	const auto hasDependencyPath = [&](size_t producer, size_t consumer)
	{
		auto& targets = dependencyPaths[producer];
		const auto found = targets.find(consumer);
		if (found != targets.end()) return found->second;
		const bool reachable = HasSubmitDependencyPath(producer, consumer, m_DependencyEdges);
		targets.emplace(consumer, reachable);
		return reachable;
	};
	for (size_t nodeIndex = m_ValidatedNodeCount; nodeIndex < nodes.size(); ++nodeIndex)
	{
		const VansFrameSubmitNode& node = nodes[nodeIndex];
		for (size_t resourceIndex = 0; resourceIndex < node.resources.size(); ++resourceIndex)
		{
			const VansSubmitResourceAccess& access = node.resources[resourceIndex];
			if (access.name.empty() || access.stages == 0 || access.access == 0)
				return fail("invalid resource contract in submit node: " + node.name);
			if (access.image && access.layout == VK_IMAGE_LAYOUT_UNDEFINED)
				return fail("image resource contract has undefined layout: " + access.name);
			if ((access.physical.image != VK_NULL_HANDLE && access.physical.buffer != VK_NULL_HANDLE) ||
				(access.physical.image != VK_NULL_HANDLE && !access.image) ||
				(access.physical.buffer != VK_NULL_HANDLE && access.image))
				return fail("physical resource identity does not match access type: " + access.name);
			if (access.write && access.hostReadable && node.fence == VK_NULL_HANDLE)
				return fail("host-readable resource writer has no completion fence: " + access.name);

			auto previous = m_LastAccesses.find(access.name);
			if (previous != m_LastAccesses.end())
			{
				const ResourceAccessState& prior = previous->second;
				const auto& priorNode = nodes[prior.nodeIndex];
				const VansSubmitResourceAccess& priorAccess = priorNode.resources[prior.resourceIndex];
				if ((priorAccess.physical.IsValid() || access.physical.IsValid()) &&
					!(priorAccess.physical == access.physical))
					return fail("submit graph uses inconsistent physical resource identity: " + access.name);
				const bool hazard = priorAccess.write || access.write;
				if (hazard && priorNode.queue != node.queue
					&& !hasDependencyPath(prior.nodeIndex, nodeIndex))
				{
					return fail("cross-queue resource hazard has no sync path: " + access.name
						+ " (" + nodes[prior.nodeIndex].name + " -> " + node.name + ")");
				}
				if (hazard && priorNode.queue != node.queue)
				{
					bool directWait = false;
					bool stageCovered = false;
					for (const VansSubmitSyncWait& wait : node.waits)
					{
						const auto producer = m_SyncProducers.find(wait.point);
						if (producer != m_SyncProducers.end() && producer->second == prior.nodeIndex)
						{
							directWait = true;
							stageCovered = stageCovered || ((wait.stages & access.stages) != 0);
						}
					}
					if (directWait && !stageCovered)
						return fail("sync wait stage does not cover resource consumer: " + access.name);
				}
				if (access.image && priorAccess.image
					&& priorAccess.layout != access.layout
					&& priorNode.queue != node.queue)
				{
					return fail("cross-queue image layout contract mismatch: " + access.name);
				}
			}

			if (previous == m_LastAccesses.end())
			{
				previous = m_LastAccesses.emplace(access.name,
					ResourceAccessState{ nodeIndex, resourceIndex, stateCount }).first;
				if (stateCount == m_States.size()) m_States.emplace_back();
				auto& state = m_States[stateCount++];
				state.name = access.name;
				state.persistent = false;
				state.hostReadable = false;
			}
			else
			{
				previous->second.nodeIndex = nodeIndex;
				previous->second.resourceIndex = resourceIndex;
			}
			VansTrackedResourceState& state = m_States[previous->second.stateIndex];
			state.lastStages = access.stages;
			state.lastAccess = access.access;
			state.currentLayout = access.image ? access.layout : VK_IMAGE_LAYOUT_UNDEFINED;
			state.lastAccessWasWrite = access.write;
			state.persistent = state.persistent || access.persistent;
			state.hostReadable = state.hostReadable || access.hostReadable;
			state.lastNode = node.name;
		}
	}

	m_States.resize(stateCount);
	m_ValidatedNodeCount = nodes.size();
	return true;
}

std::string VansGraphics::VansResourceStateTracker::BuildDebugSummary() const
{
	std::ostringstream stream;
	stream << "ResourceStateTracker resources=" << m_States.size() << '\n';
	for (const VansTrackedResourceState& state : m_States)
	{
		stream << "  " << state.name
			<< " lastNode=" << state.lastNode
			<< " stages=0x" << std::hex << state.lastStages
			<< " access=0x" << state.lastAccess << std::dec
			<< " layout=" << static_cast<int>(state.currentLayout)
			<< " write=" << (state.lastAccessWasWrite ? "true" : "false")
			<< " persistent=" << (state.persistent ? "true" : "false")
			<< " hostReadable=" << (state.hostReadable ? "true" : "false") << '\n';
	}
	return stream.str();
}
