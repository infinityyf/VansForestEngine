#include "FrameSubmitContractTests.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKCascadeShadowReuse.h"
#include "../EngineCore/RenderCore/ShadowCore/VansShadowCasterStability.h"
#include "../EngineCore/RenderCore/GICore/VansSSGIHistory.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPassCatalog.h"
#include "../EngineCore/RenderCore/VulkanCore/VansGIFrameSubmission.h"
#include "../EngineCore/ProjectSystem/Serialization/VansProjectSettingsJsonCodec.h"
#include "../EngineCore/ProjectSystem/VansProjectSettings.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <iostream>
#include <stdexcept>

namespace
{
bool TestResourceValidationCallLocalCachesAndOwnedDiagnostics()
{
    using namespace VansGraphics;
    VansResourceStateTracker tracker;
    std::string error;
    std::vector<VansFrameSubmitNode> nodes(3);
    nodes[0].name = "ProducerCompute";
    nodes[0].queue = VansQueueRole::Compute;
    nodes[0].signals = { VansSyncPoint::VegetationReady };
    nodes[1].name = "ReaderGraphics";
    nodes[1].queue = VansQueueRole::Graphics;
    nodes[1].waits = { { VansSyncPoint::VegetationReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT } };
    nodes[1].signals = { VansSyncPoint::DepthReady };
    nodes[2].name = "RewriteCompute";
    nodes[2].queue = VansQueueRole::Compute;
    nodes[2].waits = { { VansSyncPoint::DepthReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT } };
    const std::string prefix = "ResourceValidation_long_owned_diagnostic_name_";
    for (size_t index = 0; index < 96; ++index)
    {
        const std::string name = prefix + std::to_string(index);
        const auto physical = VansPhysicalResourceIdentity::ForBuffer(
            reinterpret_cast<VkBuffer>(uintptr_t(1000 + index)));
        nodes[0].resources.push_back({ name, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false, physical });
        nodes[1].resources.push_back({ name, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false, physical });
        nodes[2].resources.push_back({ name, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false, physical });
    }
    if (!tracker.ValidateAndBuild(nodes, &error) || tracker.GetStates().size() != 96) return false;
    // 输入在这里销毁；已发布的诊断必须独占数据。
    nodes.clear();
    nodes.shrink_to_fit();
    for (size_t index = 0; index < tracker.GetStates().size(); ++index)
    {
        const auto& state = tracker.GetStates()[index];
        if (state.name != prefix + std::to_string(index) || state.lastNode != "RewriteCompute" ||
            state.lastStages != VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT || state.lastAccess != VK_ACCESS_SHADER_WRITE_BIT ||
            !state.lastAccessWasWrite || !state.persistent || state.hostReadable) return false;
    }
    if (tracker.BuildDebugSummary().find(prefix + "95") == std::string::npos) return false;
    // 修改后的图不能复用上次调用的可达结果。
    nodes.resize(2);
    nodes[0].name = "ChangedProducer";
    nodes[0].queue = VansQueueRole::Compute;
    nodes[1].name = "ChangedReader";
    nodes[1].queue = VansQueueRole::Graphics;
    const auto physical = VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(2000)));
    nodes[0].resources = { { "ChangedResource", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false, physical } };
    nodes[1].resources = { { "ChangedResource", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false, physical } };
    if (tracker.ValidateAndBuild(nodes, &error) || error.find("cross-queue resource hazard") == std::string::npos) return false;
    if (tracker.GetStates().size() != 1 || tracker.GetStates()[0].name != "ChangedResource" || tracker.GetStates()[0].persistent) return false;
    nodes[0].signals = { VansSyncPoint::VegetationReady };
    nodes[1].waits = { { VansSyncPoint::VegetationReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT } };
    if (!tracker.ValidateAndBuild(nodes, &error)) return false;
    nodes[1].resources[0].physical = VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(2001)));
    if (tracker.ValidateAndBuild(nodes, &error) || error.find("inconsistent physical resource identity") == std::string::npos) return false;
    nodes.clear();
    if (!tracker.ValidateAndBuild(nodes, &error) || !tracker.GetStates().empty()) return false;
    nodes.resize(1);
    nodes[0].name = "InvalidAfterEmpty";
    nodes[0].resources = { { "NoAccess", 0, 0 } };
    if (tracker.ValidateAndBuild(nodes, &error) || !tracker.GetStates().empty()) return false;
    return true;
}
bool TestCascadeShadowFrozenSourceKeys()
{
    using namespace VansGraphics;
    VansVKCascadeShadowFrameKeys keys;
    VansDrawPacket packet;packet.pipelineHash=11;packet.geometry.indexCount=9;
    std::vector<VansVKCascadeShadowCasterKey> output;
    int first=0,replacement=0,calls=0;
    const auto build=[&](VansVKCascadeShadowCasterKey& key)
    {
        ++calls;key={};key.proxy={100,1};key.shaderHash=200;key.geometryRevision=3;key.model[3][0]=7;
        return true;
    };
    keys.Begin(5,10,3);
    const VansVKCascadeShadowCasterKey* current=nullptr;
    if (!keys.Observe(1,&first,packet,build,&current) || !current || current->proxy!=VansRenderProxyHandle{100,1} ||
        !keys.Observe(1,&first,packet,build,&current) || !current) return false;
    keys.AppendCurrentView(output);
    if (output.size()!=1 || output[0].proxy.index!=100 || calls!=1) return false;
    keys.Begin(5,10,3);packet.pipelineHash=22;packet.geometry.indexCount=17;
    if (!keys.Observe(1,&first,packet,build)) return false;
    keys.AppendCurrentView(output);
    if (calls!=1 || output.size()!=1 || output[0].pipelineHash!=22 || output[0].geometry.indexCount!=17 || output[0].model[3][0]!=7) return false;
    keys.Begin(5,11,3);
    if (!keys.Observe(1,&first,packet,build) || calls!=2) return false;
    keys.Begin(6,11,3);
    if (!keys.Observe(1,&first,packet,build) || calls!=3) return false;
    if (!keys.Observe(1,&replacement,packet,build) || calls!=4) return false;
    const auto reject=[&](VansVKCascadeShadowCasterKey&) {++calls;return false;};
    if (keys.Observe(1,&first,packet,reject) || keys.Observe(1,&first,packet,reject) || calls!=6) return false;
    keys.AppendCurrentView(output);
    if (!output.empty()) return false;
    keys.Begin(6,12,3);
    if (!keys.Observe(2,&first,packet,[](auto& key){key={};key.proxy={1,1};return true;}) ||
        !keys.Observe(0,&first,packet,[](auto& key){key={};key.proxy={999,1};return true;})) return false;
    keys.AppendCurrentView(output);
    if (output.size()!=2 || output[0].proxy.index!=999 || output[1].proxy.index!=1) return false;
    keys.Begin(6,12,3);keys.AppendCurrentView(output);
    if (!output.empty()) return false;
    keys.Begin(6,12,1);
    if (keys.Observe(2,&first,packet,build)) return false;
    keys.Begin(6,0,3);const int previous=calls;
    if (!keys.Observe(1,&first,packet,build) || !keys.Observe(1,&first,packet,build) || calls!=previous+2) return false;

    // Word boundaries, highest bits, a partial tail word and canonical order.
    keys.Begin(8,20,193);
    for (const std::size_t source : {192u,65u,64u,63u,1u,0u})
        if (!keys.Observe(source,&first,packet,[&](auto& key){key={};key.proxy={static_cast<std::uint32_t>(source+1),1};return true;})) return false;
    keys.AppendCurrentView(output);
    const std::array<std::uint64_t,6> expected{1,2,64,65,66,193};
    if (output.size()!=expected.size()) return false;
    for (std::size_t i=0;i<expected.size();++i) if (output[i].proxy.index!=expected[i]) return false;
    if (keys.Observe(64,&replacement,packet,reject)) return false;
    keys.AppendCurrentView(output);
    if (output.size()!=5 || std::any_of(output.begin(),output.end(),[](const auto& key){return key.proxy.index==65;})) return false;
    keys.Begin(8,20,193);keys.AppendCurrentView(output);
    if (!output.empty()) return false;
    // Every bit position is exercised, including bit 63's unsigned shift.
    for (std::size_t source=64;source<128;++source)
        if (!keys.Observe(source,&replacement,packet,[&](auto& key){key={};key.proxy={static_cast<std::uint32_t>(source+1),1};return true;})) return false;
    keys.AppendCurrentView(output);
    if (output.size()!=64) return false;
    for (std::size_t i=0;i<64;++i) if (output[i].proxy.index!=i+65) return false;
    keys.Begin(8,21,1);
    if (keys.Observe(192,&first,packet,build)) return false;
    keys.AppendCurrentView(output);
    return output.empty();
}

}

bool TestFrameSubmitRetirementContract()
{
    if (!TestResourceValidationCallLocalCachesAndOwnedDiagnostics() || !TestCascadeShadowFrozenSourceKeys())
    {
        std::cerr << "Resource validation or frozen CSM key contract failed" << std::endl;
        return false;
    }
	using namespace VansGraphics;
    {
        VansShadowCasterStability stability;stability.ResetForScene(17);
        const VansRenderProxyHandle proxy{4,2};
        const glm::mat4 original(1.0f);auto moved=original;moved[3][0]=5;
        // Preview 对尚未确认的多个姿态都不得初始化或污染历史。
        if (!stability.Preview(proxy,original) || !stability.Preview(proxy,moved) ||
            !stability.Observe(proxy,original) || stability.Preview(proxy,moved) ||
            !stability.Preview(proxy,original)) return false;
        if (stability.Preview(proxy,moved) || !stability.Preview(proxy,original)) return false;
        if (stability.Observe(proxy,moved) || stability.Preview(proxy,original) ||
            stability.Observe(proxy,moved)) return false;
        const VansRenderProxyHandle next{4,3};
        if (!stability.Preview(next,original) || !stability.Preview(next,moved) ||
            !stability.Observe(next,moved) || !stability.Observe(next,moved) ||
            !stability.Preview(next,moved)) return false;
        std::cout<<"CSM_STABILITY_PREVIEW_PASS preview=readonly observe=confirmed repeat=idempotent\n";
    }
    {
        VansShadowCasterStability stability;
        stability.ResetForScene(1);
        const VansRenderProxyHandle first{3,1},other{4,1};
        const glm::mat4 original(1.0f);auto moved=original;moved[3][0]=2.0f;
        if (stability.Observe({},original) || !stability.Observe(first,original) ||
            !stability.Observe(first,original) || !stability.Observe(other,original)) return false;
        if (stability.Observe(first,moved) || stability.Observe(first,original) ||
            !stability.Observe(other,original)) return false;
        // 运动当帧必须让静态集合的完整键改变，避免保留旧位置的遮挡。
        VansVKCascadeShadowReuse cache;VansVKCascadeShadowKey key;
        key.casters.resize(2);key.casters[0].proxy={1,1};key.casters[1].proxy={2,1};
        if (!cache.Stage(0,key,1)) return false;cache.Commit(1);
        key.casters.erase(key.casters.begin());
        if (!cache.Stage(0,key,2)) return false;cache.Commit(2);
        if (cache.Stage(0,key,3)) return false;
        if (!stability.Observe({3,2},moved)) return false;
        stability.ResetForScene(2);
        if (!stability.Observe(first,original) || !stability.Observe(first,original)) return false;
        const auto originalPose=stability.ObserveSettled(first,original);
        if (!originalPose || stability.ObserveSettled(first,original)!=originalPose ||
            stability.ObserveSettled(first,moved)) return false;
        for (unsigned i=0;i<15;++i)
            if (stability.ObserveSettled(first,moved)) return false;
        const auto movedPose=stability.ObserveSettled(first,moved);
        if (!movedPose || movedPose==originalPose ||
            stability.ObserveSettled(first,moved)!=movedPose ||
            stability.ObserveSettled(first,original)) return false;
        for (unsigned i=0;i<15;++i)
            if (stability.ObserveSettled(first,original)) return false;
        if (stability.ObserveSettled(first,original)!=originalPose ||
            stability.ObserveSettled({3,2},moved)!=movedPose) return false;
        stability.ResetForScene(3);
        if (stability.ObserveSettled(first,moved)!=movedPose) return false;
    }
    {
        VansVKCascadeShadowInput partition;
        VansDrawSubmissionList submission;submission.packets.resize(6);
        const bool selected[]={true,true,false,true,false,false};
        for (std::size_t i=0;i<6;++i) submission.packets[i].isStaticShadowCaster=selected[i];
        submission.batches={{0,100,6}};
        if (!partition.Partition(submission) || partition.staticBatches.size()!=2 || partition.dynamicBatches.size()!=2) return false;
        std::array<int,6> seen{};
        for (const auto* batches:{&partition.staticBatches,&partition.dynamicBatches})
            for (const auto& batch:*batches)
                for (std::uint32_t i=0;i<batch.instanceCount;++i)
                {
                    const auto source=batch.packetIndex+i;
                    if (source>=seen.size() || batch.firstInstance+i!=100+source) return false;
                    ++seen[source];
                }
        submission.batches={{4,0,3}};
        if (!std::all_of(seen.begin(),seen.end(),[](int n){return n==1;}) || partition.Partition(submission)) return false;
        VansVKCascadeShadowReuse cache;VansVKCascadeShadowKey key;
        key.casters.push_back({});key.casters[0].proxy={7,1};key.casters[0].geometryRevision=1;
        if (!cache.Stage(0,key,10)) return false;
        cache.Commit(9);
        if (!cache.Stage(0,key,10)) return false;
        cache.Commit(10);
        if (cache.Stage(0,key,11)) return false;
        auto changed=key;changed.casters[0].model[3][0]=1.0f;
        if (!cache.Stage(0,changed,11)) return false;
        cache.Invalidate();cache.Commit(11);
        if (!cache.Stage(0,key,12)) return false;
        cache.Commit(12);changed=key;++changed.casters[0].geometryRevision;
        if (!cache.Stage(0,changed,13)) return false;
        cache.Commit(13);++changed.imageGeneration;
        if (!cache.Stage(0,changed,14)) return false;
        cache.Commit(14);changed.viewProjection[2][2]=0.5f;
        if (!cache.Stage(0,changed,15)) return false;
        cache.Commit(15);++changed.casters[0].shaderHash;
        if (!cache.Stage(0,changed,16)) return false;
        cache.Commit(16);if (!cache.Stage(1,key,17)) return false;
        cache.Commit(17);cache.InvalidateView(0);
        if (cache.Stage(1,key,18) || !cache.Stage(0,changed,18)) return false;
        VansVKCascadeShadowReuse completeKey;
        if (!completeKey.Stage(0,key,1)) return false;completeKey.Commit(1);
        auto generation=key;++generation.casters[0].proxy.generation;
        if (!completeKey.Stage(0,generation,2)) return false;completeKey.Commit(2);
        auto pipeline=generation;++pipeline.casters[0].pipelineHash;
        if (!completeKey.Stage(0,pipeline,3)) return false;completeKey.Commit(3);
        auto geometry=pipeline;++geometry.casters[0].geometry.vertexOffset;
        if (!completeKey.Stage(0,geometry,4)) return false;
        completeKey.InvalidateView(0);completeKey.Commit(4);
        if (!completeKey.Stage(0,geometry,5)) return false;
    }

	struct Calls
	{
		int submit = 0, wait = 0, reset = 0, idle = 0, created = 0, destroyed = 0, failSubmit = 0;
		int timelineSubmits = 0, timelineCreated = 0;
		int crossFrameWaits = 0;
		VkResult failSubmitResult = VK_ERROR_OUT_OF_HOST_MEMORY;
		VkResult waitResult = VK_SUCCESS;
		VkSemaphore crossFrameWaitSemaphore = VK_NULL_HANDLE;
		uint64_t crossFrameWaitValue = 0;
		VkPipelineStageFlags crossFrameWaitStages = 0;
		bool timelinePayloadValid = true;
		std::vector<VkFence> pendingFences, waitedFences;
		VkBool32 waitAll = VK_FALSE;
        std::vector<std::vector<VkCommandBuffer>> parts;
        std::vector<std::uint32_t> partWaits,partBinarySignals;
		int invalidFenceReuse = 0, invalidFenceReset = 0;
	};
	static Calls calls;
	calls = {};
	struct RestoreFunctions
	{
		PFN_vkQueueSubmit submit = VansGraphics::vkQueueSubmit;
		PFN_vkWaitForFences wait = VansGraphics::vkWaitForFences;
		PFN_vkResetFences reset = VansGraphics::vkResetFences;
		PFN_vkDeviceWaitIdle idle = VansGraphics::vkDeviceWaitIdle;
		PFN_vkCreateSemaphore create = VansGraphics::vkCreateSemaphore;
		PFN_vkDestroySemaphore destroy = VansGraphics::vkDestroySemaphore;
		~RestoreFunctions()
		{
			VansGraphics::vkQueueSubmit = submit; VansGraphics::vkWaitForFences = wait; VansGraphics::vkResetFences = reset;
			VansGraphics::vkDeviceWaitIdle = idle; VansGraphics::vkCreateSemaphore = create; VansGraphics::vkDestroySemaphore = destroy;
		}
	} restore;
	VansGraphics::vkQueueSubmit = [](VkQueue, uint32_t submitCount, const VkSubmitInfo* submits, VkFence fence) -> VkResult
	{
		for (uint32_t i = 0; i < submitCount; ++i)
		{
            std::vector<VkCommandBuffer> part;
            if(submits[i].commandBufferCount)part.assign(submits[i].pCommandBuffers,submits[i].pCommandBuffers+submits[i].commandBufferCount);
            calls.parts.push_back(std::move(part));calls.partWaits.push_back(submits[i].waitSemaphoreCount);
            std::uint32_t binary=submits[i].signalSemaphoreCount;
            if(submits[i].pNext)
            {
                const auto* values=static_cast<const VkTimelineSemaphoreSubmitInfo*>(submits[i].pNext);binary=0u;
                for(std::uint32_t j=0u;j<values->signalSemaphoreValueCount;++j)binary+=values->pSignalSemaphoreValues[j]==0u;
            }
            calls.partBinarySignals.push_back(binary);
			if (submits[i].pNext == nullptr)
				continue;
			++calls.timelineSubmits;
			const auto* values = static_cast<const VkTimelineSemaphoreSubmitInfo*>(submits[i].pNext);
			const bool matchedCounts =
				values->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO &&
				values->waitSemaphoreValueCount == submits[i].waitSemaphoreCount &&
				values->signalSemaphoreValueCount == submits[i].signalSemaphoreCount;
			const bool mixedValues = values->waitSemaphoreValueCount == 2 &&
				values->signalSemaphoreValueCount == 2 &&
				values->pWaitSemaphoreValues[0] == 0 && values->pWaitSemaphoreValues[1] == 17 &&
				values->pSignalSemaphoreValues[0] == 0 && values->pSignalSemaphoreValues[1] == 18;
			const bool queueTimelineValues = values->waitSemaphoreValueCount == 0 &&
				values->signalSemaphoreValueCount == 1 && values->pSignalSemaphoreValues[0] > 0;
			const bool crossFrameValues = values->waitSemaphoreValueCount == 1 &&
				values->signalSemaphoreValueCount == 1 &&
				values->pWaitSemaphoreValues[0] > 0 &&
				values->pSignalSemaphoreValues[0] > 0;
			if (crossFrameValues)
			{
				++calls.crossFrameWaits;
				calls.crossFrameWaitSemaphore = submits[i].pWaitSemaphores[0];
				calls.crossFrameWaitValue = values->pWaitSemaphoreValues[0];
				calls.crossFrameWaitStages = submits[i].pWaitDstStageMask[0];
			}
			calls.timelinePayloadValid = calls.timelinePayloadValid && matchedCounts &&
                (mixedValues || queueTimelineValues || crossFrameValues ||
                    (values->waitSemaphoreValueCount==1u && values->signalSemaphoreValueCount==1u &&
                     values->pWaitSemaphoreValues[0]==0u && values->pSignalSemaphoreValues[0]>0u) ||
                    (values->waitSemaphoreValueCount==0u && values->signalSemaphoreValueCount==2u &&
                     values->pSignalSemaphoreValues[0]==0u && values->pSignalSemaphoreValues[1]>0u));
		}
		const auto result=++calls.submit == calls.failSubmit ? calls.failSubmitResult : VK_SUCCESS;
		if(result==VK_SUCCESS && fence!=VK_NULL_HANDLE)
		{
			if(std::find(calls.pendingFences.begin(),calls.pendingFences.end(),fence)!=calls.pendingFences.end())
			{ ++calls.invalidFenceReuse;return VK_ERROR_VALIDATION_FAILED_EXT; }
			calls.pendingFences.push_back(fence);
		}
		return result;
	};
	VansGraphics::vkWaitForFences = [](VkDevice, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t) -> VkResult
	{
		++calls.wait;calls.waitAll=all;calls.waitedFences.assign(fences,fences+count);
		if(calls.waitResult==VK_SUCCESS)
			for(auto fence:calls.waitedFences)
				calls.pendingFences.erase(std::remove(calls.pendingFences.begin(),calls.pendingFences.end(),fence),calls.pendingFences.end());
		return calls.waitResult;
	};
	VansGraphics::vkResetFences = [](VkDevice, uint32_t count, const VkFence* fences) -> VkResult
	{
		++calls.reset;
		for(uint32_t i=0;i<count;++i)
			if(std::find(calls.pendingFences.begin(),calls.pendingFences.end(),fences[i])!=calls.pendingFences.end())
			{ ++calls.invalidFenceReset;return VK_ERROR_VALIDATION_FAILED_EXT; }
		return VK_SUCCESS;
	};
	VansGraphics::vkDeviceWaitIdle = [](VkDevice) -> VkResult
	{ ++calls.idle;calls.pendingFences.clear();return VK_SUCCESS; };
	VansGraphics::vkCreateSemaphore = [](VkDevice, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks*, VkSemaphore* result) -> VkResult
	{
		if (info->pNext != nullptr)
		{
			const auto* type = static_cast<const VkSemaphoreTypeCreateInfo*>(info->pNext);
			if (type->sType != VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO ||
				type->semaphoreType != VK_SEMAPHORE_TYPE_TIMELINE || type->initialValue != 0)
				return VK_ERROR_INITIALIZATION_FAILED;
			++calls.timelineCreated;
		}
		*result = reinterpret_cast<VkSemaphore>(uintptr_t(100 + ++calls.created));
		return VK_SUCCESS;
	};
	VansGraphics::vkDestroySemaphore = [](VkDevice, VkSemaphore, const VkAllocationCallbacks*) { ++calls.destroyed; };
	VansFrameSubmitOrchestrator graph;
	graph.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)), reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	const auto build = [&](uintptr_t producerFence=6u,uintptr_t consumerFence=7u)
	{
		graph.Reset();
		VansFrameSubmitNode producer;
		producer.name = "Producer";
		producer.queue = VansQueueRole::Compute;
		producer.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(4))};
		producer.signals = {VansSyncPoint::TileLightReady};
		producer.fence = reinterpret_cast<VkFence>(producerFence);
		graph.AddNode(std::move(producer));
		VansFrameSubmitNode consumer;
		consumer.name = "Consumer";
		consumer.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(5))};
		consumer.waits = {{VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT}};
		consumer.fence = reinterpret_cast<VkFence>(consumerFence);
		graph.AddNode(std::move(consumer));
	};
	build();
	bool valid = graph.Execute() && graph.HasPendingWork() && calls.wait == 0 && calls.created == 1;
    VansSSGIHistory screenHistory;
    screenHistory.PrepareFrame(16,9,{});
    const bool firstOutcome=graph.ConsumeSubmittedWorkForOutcome();
    screenHistory.ResolveRecordedFrame(true,firstOutcome);
    const auto acceptedWrite=screenHistory.WriteIndex();
    // 复现真实宿主次序：成功结算后，下一帧 PrepareRenderingFrame 会先做空取消。
    screenHistory.ResolveRecordedFrame(false,graph.ConsumeSubmittedWorkForOutcome());
    valid=valid && firstOutcome && screenHistory.HasHistory() && screenHistory.WriteIndex()==acceptedWrite &&
        graph.HasSubmittedNodes() && graph.HasPendingWork() && calls.wait==0 && calls.reset==0;
	build(16u,17u); // 下一张图已改用另一组 Fence；待退役集必须仍属于上一张图。
    valid=valid && !graph.ConsumeSubmittedWorkForOutcome();
	valid = valid && !graph.Execute() && graph.HasPendingWork() && calls.destroyed == 0;
	valid = valid && graph.WaitForCompletion() && !graph.HasPendingWork() && calls.wait == 1 && calls.reset == 0;
	valid = valid && calls.waitAll==VK_TRUE && calls.waitedFences==std::vector<VkFence>{
		reinterpret_cast<VkFence>(uintptr_t(6)),reinterpret_cast<VkFence>(uintptr_t(7))} && calls.pendingFences.empty();
	valid = valid && graph.Execute() && calls.created == 1; // 已完成的边才复用。
	valid = valid && graph.WaitForCompletion();
	build();
	calls.failSubmit = calls.submit + 2; // 生产者成功，消费者失败；可能已 signal 的边必须销毁。
	valid = valid && !graph.Execute() && !graph.HasPendingWork() && calls.idle == 1 && calls.destroyed == 1;
	build();
	calls.failSubmit = 0;
	valid = valid && graph.Execute() && calls.created == 2;
	graph.Shutdown(); // 关闭也必须等待最后一张提交图。
	const bool singleGraphContract = valid && calls.wait == 3 && calls.destroyed == 2 &&
		calls.timelineSubmits == 0 && calls.invalidFenceReuse==0 && calls.invalidFenceReset==0 && calls.pendingFences.empty();

	// Two frame slots may keep independent submit graphs pending on the same device.
	calls = {};
	VansFrameSubmitOrchestrator firstSlot;
	VansFrameSubmitOrchestrator secondSlot;
	firstSlot.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),
		reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	secondSlot.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),
		reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	const auto addFrame = [](VansFrameSubmitOrchestrator& slotGraph, uintptr_t handle)
	{
		VansFrameSubmitNode frame;
		frame.name = "GraphicsFrame";
		frame.commandBuffers = { reinterpret_cast<VkCommandBuffer>(handle) };
		frame.fence = reinterpret_cast<VkFence>(handle + 2);
		slotGraph.AddNode(std::move(frame));
	};
	addFrame(firstSlot, 10);
	addFrame(secondSlot, 20);
	const bool bothPending = firstSlot.Execute() && secondSlot.Execute() &&
		firstSlot.HasPendingWork() && secondSlot.HasPendingWork() &&
		calls.submit == 2 && calls.wait == 0;
	const bool independentRetirement = firstSlot.WaitForCompletion() &&
		!firstSlot.HasPendingWork() && secondSlot.HasPendingWork() &&
		secondSlot.WaitForCompletion() && !secondSlot.HasPendingWork() &&
		calls.wait == 2;
	firstSlot.Shutdown();
	secondSlot.Shutdown();

	// The binary acquire/present semaphores occupy entries in the timeline
	// value arrays; Vulkan ignores their zero values but requires matching counts.
	calls = {};
	VansFrameSubmitOrchestrator timelineGraph;
	timelineGraph.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),
		reinterpret_cast<VkQueue>(uintptr_t(2)), reinterpret_cast<VkQueue>(uintptr_t(3)));
	VansFrameSubmitNode timelineFrame;
	timelineFrame.name = "TimelineFrame";
	timelineFrame.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(30)) };
	timelineFrame.externalWaits = {
		{ reinterpret_cast<VkSemaphore>(uintptr_t(31)), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0 },
		{ reinterpret_cast<VkSemaphore>(uintptr_t(32)), VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 17, true }
	};
	timelineFrame.externalSignals = {
		{ reinterpret_cast<VkSemaphore>(uintptr_t(33)), 0 },
		{ reinterpret_cast<VkSemaphore>(uintptr_t(34)), 18, true }
	};
	timelineFrame.fence = reinterpret_cast<VkFence>(uintptr_t(35));
	timelineGraph.AddNode(std::move(timelineFrame));
	const bool mixedSemaphoreContract = timelineGraph.Execute() &&
		calls.timelineSubmits == 1 && calls.timelinePayloadValid &&
		timelineGraph.WaitForCompletion();
	timelineGraph.Shutdown();

	// Two slot graphs share the actual queue's timeline counter. Only a
	// successfully submitted node publishes its completion value.
	calls = {};
	VansQueueTimelines queueTimelines;
	const VkDevice fakeDevice = reinterpret_cast<VkDevice>(uintptr_t(1));
	const VkQueue fakeQueue = reinterpret_cast<VkQueue>(uintptr_t(2));
	const bool timelineReady = queueTimelines.Initialize(fakeDevice, fakeQueue, fakeQueue) &&
		calls.timelineCreated == 1 && calls.created == 1 &&
		queueTimelines.NextSignal(fakeQueue).value == 1;
	VansFrameSubmitOrchestrator timelineSlot0;
	VansFrameSubmitOrchestrator timelineSlot1;
	timelineSlot0.Bind(fakeDevice, fakeQueue, fakeQueue);
	timelineSlot1.Bind(fakeDevice, fakeQueue, fakeQueue);
	timelineSlot0.SetQueueTimelines(&queueTimelines);
	timelineSlot1.SetQueueTimelines(&queueTimelines);
	addFrame(timelineSlot0, 40);
	addFrame(timelineSlot1, 50);
	const bool timelineSlotsSubmitted = timelineReady && timelineSlot0.Execute() &&
		timelineSlot1.Execute() && timelineSlot0.HasPendingWork() &&
		timelineSlot1.HasPendingWork() && calls.timelineSubmits == 2 &&
		calls.timelinePayloadValid;
	const auto firstPoint = timelineSlot0.GetSubmittedTimelinePoint("GraphicsFrame");
	const auto secondPoint = timelineSlot1.GetSubmittedTimelinePoint("GraphicsFrame");
	const bool timelineOrder = firstPoint && secondPoint &&
		firstPoint->semaphore == secondPoint->semaphore &&
		firstPoint->value == 1 && secondPoint->value == 2 &&
		queueTimelines.NextSignal(fakeQueue).value == 3;
	const bool timelineSlotsRetired = timelineSlot0.WaitForCompletion() &&
		timelineSlot1.WaitForCompletion();
	timelineSlot0.Reset();
	VansFrameSubmitNode partialFirst;
	partialFirst.name = "PartialFirst";
	partialFirst.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(60)) };
	timelineSlot0.AddNode(std::move(partialFirst));
	VansFrameSubmitNode partialLast;
	partialLast.name = "PartialLast";
	partialLast.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(61)) };
	partialLast.fence = reinterpret_cast<VkFence>(uintptr_t(62));
	timelineSlot0.AddNode(std::move(partialLast));
	calls.failSubmit = calls.submit + 2;
	const bool partialTimelineRollback = !timelineSlot0.Execute() &&
		!timelineSlot0.HasPendingWork() && calls.idle == 1 &&
		timelineSlot0.GetSubmittedTimelinePoint("PartialFirst").has_value() &&
		timelineSlot0.GetSubmittedTimelinePoint("PartialFirst")->value == 3 &&
		!timelineSlot0.GetSubmittedTimelinePoint("PartialLast") &&
		queueTimelines.NextSignal(fakeQueue).value == 4;
	timelineSlot0.Reset();
	addFrame(timelineSlot0, 70);
	const bool recoveredTimelineSubmit = timelineSlot0.Execute() &&
		timelineSlot0.GetSubmittedTimelinePoint("GraphicsFrame").has_value() &&
		timelineSlot0.GetSubmittedTimelinePoint("GraphicsFrame")->value == 4 &&
		timelineSlot0.WaitForCompletion();
	timelineSlot0.Shutdown();
	timelineSlot1.Shutdown();
	queueTimelines.Shutdown();
	const bool aliasedTimelineDestroyedOnce = calls.destroyed == 1;
	calls = {};
	VansQueueTimelines distinctQueueTimelines;
	const VkQueue otherQueue = reinterpret_cast<VkQueue>(uintptr_t(3));
	const bool distinctQueuesHaveDistinctTimelines =
		distinctQueueTimelines.Initialize(fakeDevice, fakeQueue, otherQueue) &&
		calls.timelineCreated == 2 &&
		distinctQueueTimelines.NextSignal(fakeQueue).semaphore !=
			distinctQueueTimelines.NextSignal(otherQueue).semaphore;
	distinctQueueTimelines.Shutdown();
	// A later compute write to the same physical image must wait for the
	// previous frame's graphics read while both frame graphs remain pending.
	calls = {};
	VansQueueTimelines resourceTimelines;
	VansCrossFrameResourceLedger resourceLedger;
	VansFrameSubmitOrchestrator readerGraph;
	VansFrameSubmitOrchestrator writerGraph;
	readerGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	writerGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	const bool resourceTimelinesReady = resourceTimelines.Initialize(fakeDevice, fakeQueue, otherQueue);
	readerGraph.SetQueueTimelines(&resourceTimelines);
	writerGraph.SetQueueTimelines(&resourceTimelines);
	readerGraph.SetCrossFrameResourceLedger(&resourceLedger);
	writerGraph.SetCrossFrameResourceLedger(&resourceLedger);
	const auto imageIdentity = VansPhysicalResourceIdentity::ForImage(
		reinterpret_cast<VkImage>(uintptr_t(80)));
	VansFrameSubmitNode reader;
	reader.name = "PreviousGraphicsRead";
	reader.queue = VansQueueRole::Graphics;
	reader.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(81)) };
	reader.resources = { { "CloudShadow", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
		imageIdentity } };
	reader.fence = reinterpret_cast<VkFence>(uintptr_t(82));
	readerGraph.AddNode(std::move(reader));
	VansFrameSubmitNode writer;
	writer.name = "NextComputeWrite";
	writer.queue = VansQueueRole::Compute;
	writer.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(83)) };
	writer.resources = { { "CloudShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
		imageIdentity } };
    auto alias = writer.resources.front();
    alias.name = "CloudShadowAlias";
    alias.stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
    alias.access = VK_ACCESS_TRANSFER_WRITE_BIT;
    writer.resources.push_back(alias);
	writer.fence = reinterpret_cast<VkFence>(uintptr_t(84));
	writerGraph.AddNode(std::move(writer));
    // A distinctive reader value catches accidental use of the current writer point.
    for (std::uint64_t value = 1; value <= 37; ++value)
        resourceTimelines.CommitSignal(fakeQueue, value);
	const bool physicalResourceWait = resourceTimelinesReady && readerGraph.Execute() &&
		writerGraph.Execute() && readerGraph.HasPendingWork() &&
		writerGraph.HasPendingWork() && calls.wait == 0 &&
		calls.crossFrameWaits == 1 &&
		readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead") &&
		calls.crossFrameWaitSemaphore ==
			readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead")->semaphore &&
		calls.crossFrameWaitValue ==
			readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead")->value &&
		calls.crossFrameWaitStages == (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT) &&
		calls.timelinePayloadValid && resourceLedger.ResourceCount() == 1;
    const auto waitsBeforeAudit = calls.wait;
    const auto submitsBeforeAudit = calls.submit;
    const auto readerBeforeAudit = readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead");
    const auto ledgerCountBeforeAudit = resourceLedger.ResourceCount();
    const auto readerAudit = readerGraph.BuildCrossFrameWaitSummary();
    const auto writerAudit = writerGraph.BuildCrossFrameWaitSummary();
    const bool physicalWaitAudit = physicalResourceWait &&
        readerAudit.find("Node name=\"PreviousGraphicsRead\"") != std::string::npos &&
        readerAudit.find("ResourceWait resource=") == std::string::npos &&
        writerAudit.find("Node name=\"NextComputeWrite\"") != std::string::npos &&
        writerAudit.find("ResourceWait resource=\"CloudShadow\"") != std::string::npos &&
        writerAudit.find("ResourceWaitCombined semaphore=") != std::string::npos &&
        writerAudit.find("ResourceWaitCombined semaphore=") == writerAudit.rfind("ResourceWaitCombined semaphore=") &&
        writerAudit.find("ResourceWait resource=\"CloudShadowAlias\"") != std::string::npos &&
        writerAudit.find(" value=38 stages=0x1800") != std::string::npos &&
        writerAudit.find("value=" + std::to_string(readerBeforeAudit->value)) != std::string::npos &&
        calls.wait == waitsBeforeAudit && calls.submit == submitsBeforeAudit &&
        resourceLedger.ResourceCount() == ledgerCountBeforeAudit &&
        readerGraph.GetSubmittedTimelinePoint("PreviousGraphicsRead")->value == readerBeforeAudit->value;
	const bool physicalGraphsRetired = readerGraph.WaitForCompletion() &&
		writerGraph.WaitForCompletion();
	readerGraph.Reset();
	writerGraph.Reset();
	const auto secondImageIdentity = VansPhysicalResourceIdentity::ForImage(
		reinterpret_cast<VkImage>(uintptr_t(85)));
	VansFrameSubmitNode computeReader;
	computeReader.name = "PreviousComputeRead";
	computeReader.queue = VansQueueRole::Compute;
	computeReader.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(86)) };
	computeReader.resources = { { "CascadeShadowMap", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
		true, false, true, false, secondImageIdentity } };
	computeReader.fence = reinterpret_cast<VkFence>(uintptr_t(87));
	readerGraph.AddNode(std::move(computeReader));
	VansFrameSubmitNode graphicsWriter;
	graphicsWriter.name = "NextGraphicsWrite";
	graphicsWriter.queue = VansQueueRole::Graphics;
	graphicsWriter.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(88)) };
	graphicsWriter.resources = { { "CascadeShadowMap", VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
		true, true, true, false, secondImageIdentity } };
	graphicsWriter.fence = reinterpret_cast<VkFence>(uintptr_t(89));
	writerGraph.AddNode(std::move(graphicsWriter));
	const bool reverseResourceWait = physicalGraphsRetired && readerGraph.Execute() &&
		writerGraph.Execute() && readerGraph.HasPendingWork() &&
		writerGraph.HasPendingWork() && calls.wait == 2 &&
		calls.crossFrameWaits == 2 &&
		readerGraph.GetSubmittedTimelinePoint("PreviousComputeRead") &&
		calls.crossFrameWaitSemaphore ==
			readerGraph.GetSubmittedTimelinePoint("PreviousComputeRead")->semaphore &&
		calls.crossFrameWaitValue ==
			readerGraph.GetSubmittedTimelinePoint("PreviousComputeRead")->value &&
		calls.crossFrameWaitStages == VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT &&
		calls.timelinePayloadValid && resourceLedger.ResourceCount() == 2;
	const bool reverseGraphsRetired = readerGraph.WaitForCompletion() &&
		writerGraph.WaitForCompletion();
	// 同队列相邻帧仍需内存依赖：提交顺序本身不发布 shader 写入。
	const VkSemaphore sameQueueTimeline = reinterpret_cast<VkSemaphore>(uintptr_t(90));
	VansCrossFrameResourceLedger sameQueueWriter;
	sameQueueWriter.PublishAccess(imageIdentity, true, fakeQueue, sameQueueTimeline, 5u);
	std::vector<VansCrossFrameResourceWait> sameQueueReadWaits;
	sameQueueWriter.CollectWaits(imageIdentity, false, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
		sameQueueReadWaits);
	const bool sameQueueReadAfterWrite = sameQueueReadWaits.size() == 1u &&
		sameQueueReadWaits[0].semaphore == sameQueueTimeline &&
		sameQueueReadWaits[0].value == 5u &&
		sameQueueReadWaits[0].stages == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	VansCrossFrameResourceLedger sameQueueReader;
	sameQueueReader.PublishAccess(imageIdentity, false, fakeQueue, sameQueueTimeline, 6u);
	std::vector<VansCrossFrameResourceWait> sameQueueReadReadWaits;
	sameQueueReader.CollectWaits(imageIdentity, false, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		sameQueueReadReadWaits);
	const bool sameQueueReadAfterRead = sameQueueReadReadWaits.empty();
	std::vector<VansCrossFrameResourceWait> sameQueueWriteWaits;
	sameQueueReader.CollectWaits(imageIdentity, true, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		sameQueueWriteWaits);
	const bool sameQueueWriteAfterRead = sameQueueWriteWaits.size() == 1u &&
		sameQueueWriteWaits[0].semaphore == sameQueueTimeline &&
		sameQueueWriteWaits[0].value == 6u &&
		sameQueueWriteWaits[0].stages == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
	readerGraph.Shutdown();
	writerGraph.Shutdown();
	resourceTimelines.Shutdown();
	const bool resourceGraphsCleanedUp = calls.destroyed == 2;
	// A device-lost result from the second submit must survive the partial
	// submit drain and prevent this graph from submitting again.
	calls = {};
	VansFrameSubmitOrchestrator lostGraph;
	lostGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	VansFrameSubmitNode submittedBeforeLoss;
	submittedBeforeLoss.name = "SubmittedBeforeDeviceLoss";
	submittedBeforeLoss.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(100)) };
	submittedBeforeLoss.fence = reinterpret_cast<VkFence>(uintptr_t(101));
	lostGraph.AddNode(std::move(submittedBeforeLoss));
	VansFrameSubmitNode failedOnDeviceLoss;
	failedOnDeviceLoss.name = "DeviceLostSubmit";
	failedOnDeviceLoss.commandBuffers = { reinterpret_cast<VkCommandBuffer>(uintptr_t(102)) };
	failedOnDeviceLoss.fence = reinterpret_cast<VkFence>(uintptr_t(103));
	lostGraph.AddNode(std::move(failedOnDeviceLoss));
	calls.failSubmit = 2;
	calls.failSubmitResult = VK_ERROR_DEVICE_LOST;
	const bool partialDeviceLossDetected = !lostGraph.Execute() &&
		lostGraph.WasDeviceLost() && !lostGraph.HasPendingWork() && calls.idle == 1;
	const int submitsAtLoss = calls.submit;
	lostGraph.Reset();
	addFrame(lostGraph, 104);
	const bool lostGraphRejectsReuse = !lostGraph.Execute() && calls.submit == submitsAtLoss;
	lostGraph.Shutdown();
	calls = {};
	VansFrameSubmitOrchestrator lostFenceGraph;
	lostFenceGraph.Bind(fakeDevice, fakeQueue, otherQueue);
	addFrame(lostFenceGraph, 106);
	const bool submittedBeforeFenceLoss = lostFenceGraph.Execute();
	calls.waitResult = VK_ERROR_DEVICE_LOST;
	const bool fenceDeviceLossDetected = submittedBeforeFenceLoss &&
		!lostFenceGraph.WaitForCompletion() && lostFenceGraph.WasDeviceLost();
	lostFenceGraph.Shutdown();
    calls={};
    VansFrameSubmitOrchestrator feedbackGraph;
    feedbackGraph.Bind(reinterpret_cast<VkDevice>(uintptr_t(1)),reinterpret_cast<VkQueue>(uintptr_t(2)),reinterpret_cast<VkQueue>(uintptr_t(3)));
    addFrame(feedbackGraph,208);
    const bool feedbackSubmitted=feedbackGraph.Execute();
    const bool feedbackWait=feedbackSubmitted && feedbackGraph.WaitForSubmittedWork() &&
        feedbackGraph.HasPendingWork() && calls.wait==1 && calls.reset==0 && calls.destroyed==0;
    const bool feedbackCannotReuse=!feedbackGraph.Execute() && feedbackGraph.HasPendingWork();
    const bool feedbackRetired=feedbackGraph.WaitForCompletion() && !feedbackGraph.HasPendingWork() && calls.wait==2;
    feedbackGraph.Shutdown();
    // 真实提交器的多段生命周期：前段无 host 等待、跨段语义依赖、最终统一退役。
    calls = {};
    VansQueueTimelines pipelineTimelines;
    const bool pipelineTimelineReady = pipelineTimelines.Initialize(fakeDevice, fakeQueue, otherQueue);
    VansFrameSubmitOrchestrator pipeline;
    pipeline.Bind(fakeDevice, fakeQueue, otherQueue);
    pipeline.SetQueueTimelines(&pipelineTimelines);
    VansCrossFrameResourceLedger pipelineLedger;
    pipeline.SetCrossFrameResourceLedger(&pipelineLedger);
    VansFrameSubmitNode first;
    first.name = "PipelineTrace"; first.queue = VansQueueRole::Compute;
    first.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(300))};
    first.fence = reinterpret_cast<VkFence>(uintptr_t(301));
    first.signals = {VansSyncPoint::GITraceReady};
    first.resources = {{"PipelineHit", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
        VansPhysicalResourceIdentity::ForBuffer(reinterpret_cast<VkBuffer>(uintptr_t(309)))}};
    pipeline.AddNode(first);
    const bool firstPrefix = pipelineTimelineReady && pipeline.ExecuteRecordedPrefix() &&
        calls.submit == 1 && calls.wait == 0 && pipeline.HasPendingWork();
    const auto firstCompletion = pipeline.GetSubmittedTimelinePoint(first.name);
    const bool noPrefixReplay = !pipeline.ExecuteRecordedPrefix() && calls.submit == 1;
    VansFrameSubmitNode second;
    second.name = "PipelineGraphics"; second.queue = VansQueueRole::Graphics;
    second.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(302))};
    second.fence = reinterpret_cast<VkFence>(uintptr_t(303));
    second.waits = {{VansSyncPoint::GITraceReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT}};
    second.signals = {VansSyncPoint::DepthReady};
    second.resources = first.resources; second.resources[0].write = false;
    second.resources[0].stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    second.resources[0].access = VK_ACCESS_SHADER_READ_BIT;
    pipeline.AddNode(second);
    const bool secondPrefix = pipeline.ExecuteRecordedPrefix() && calls.submit == 2 && calls.wait == 0 &&
        firstCompletion && calls.crossFrameWaitSemaphore == firstCompletion->semaphore &&
        calls.crossFrameWaitValue == firstCompletion->value &&
        pipeline.GetSubmittedTimelinePoint(first.name)->value == firstCompletion->value;
    VansFrameSubmitNode tail;
    tail.name = "PipelineTail"; tail.queue = VansQueueRole::Compute;
    tail.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(304))};
    tail.fence = reinterpret_cast<VkFence>(uintptr_t(305));
    tail.waits = {{VansSyncPoint::DepthReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT}};
    tail.resources = first.resources;
    pipeline.AddNode(tail);
    const bool prefixOutcome=pipeline.ConsumeSubmittedWorkForOutcome() &&
        !pipeline.ConsumeSubmittedWorkForOutcome() && pipeline.HasSubmittedNodes();
    const bool finalizedPipeline = pipeline.Execute() && calls.submit == 3 && calls.wait == 0 &&
        calls.parts == std::vector<std::vector<VkCommandBuffer>>{first.commandBuffers, second.commandBuffers, tail.commandBuffers} &&
        calls.timelinePayloadValid && calls.invalidFenceReuse == 0 && calls.invalidFenceReset == 0;
    const bool tailOutcome=pipeline.ConsumeSubmittedWorkForOutcome() &&
        !pipeline.ConsumeSubmittedWorkForOutcome() && pipeline.HasPendingWork();
    VansFrameSubmitNode afterFinal = tail; afterFinal.name = "AfterFinal";
    pipeline.AddNode(afterFinal);
    const bool pipelineSealed = !pipeline.ContainsNode("AfterFinal") && !pipeline.Execute() && calls.submit == 3;
    const bool allPipelineFences = pipeline.WaitForSubmittedWork() && pipeline.HasPendingWork() && calls.wait == 1 &&
        calls.waitedFences == std::vector<VkFence>{first.fence, second.fence, tail.fence};
    const bool pipelineRetired = pipeline.WaitForCompletion() && !pipeline.HasPendingWork();
    pipeline.Shutdown();
    // 删除跨段真实资源的依赖时，不能用已发布 timeline 账本偷偷补成合法图。
    calls = {};
    VansFrameSubmitOrchestrator missingEdge;
    missingEdge.Bind(fakeDevice, fakeQueue, otherQueue); missingEdge.SetQueueTimelines(&pipelineTimelines);
    missingEdge.AddNode(first);
    const bool missingProducerSubmitted = missingEdge.ExecuteRecordedPrefix();
    auto noWait = second; noWait.waits.clear(); missingEdge.AddNode(noWait);
    const bool missingDependencyRejected = missingProducerSubmitted && !missingEdge.ExecuteRecordedPrefix() &&
        calls.submit == 1 && missingEdge.GetLastError().find("cross-queue resource hazard") != std::string::npos;
    missingEdge.Shutdown();
    // 第二段提交失败也必须退役第一段，并只发布真正成功的节点。
    calls = {};
    VansFrameSubmitOrchestrator failingPrefix;
    failingPrefix.Bind(fakeDevice, fakeQueue, otherQueue); failingPrefix.SetQueueTimelines(&pipelineTimelines);
    failingPrefix.AddNode(first);
    const bool beforeFailure = failingPrefix.ExecuteRecordedPrefix();
    const auto graphicsCounter = pipelineTimelines.NextSignal(fakeQueue).value;
    failingPrefix.AddNode(second); calls.failSubmit = calls.submit + 1;
    const bool pipelineFailureRetired = beforeFailure && !failingPrefix.ExecuteRecordedPrefix() &&
        !failingPrefix.HasPendingWork() && calls.idle == 1 && calls.pendingFences.empty() &&
        calls.invalidFenceReuse == 0 && calls.invalidFenceReset == 0 &&
        failingPrefix.GetSubmittedTimelinePoint(first.name) && !failingPrefix.GetSubmittedTimelinePoint(second.name) &&
        pipelineTimelines.NextSignal(fakeQueue).value == graphicsCounter;
    failingPrefix.Shutdown(); pipelineTimelines.Shutdown();
    const bool pipelineContract = firstPrefix && noPrefixReplay && secondPrefix && prefixOutcome && finalizedPipeline && tailOutcome &&
        pipelineSealed && allPipelineFences && pipelineRetired && missingDependencyRejected && pipelineFailureRetired;
    // 超过 256 次反馈仍完整继续；批次 fence 退役前不得复用，后缀前不得 signal 消费者。
	return singleGraphContract && bothPending && independentRetirement &&
		mixedSemaphoreContract && timelineSlotsSubmitted && timelineOrder &&
		timelineSlotsRetired && partialTimelineRollback && recoveredTimelineSubmit &&
		aliasedTimelineDestroyedOnce && distinctQueuesHaveDistinctTimelines &&
		physicalResourceWait && physicalGraphsRetired && reverseResourceWait &&
		sameQueueReadAfterWrite && sameQueueReadAfterRead && sameQueueWriteAfterRead &&
		reverseGraphsRetired && resourceGraphsCleanedUp &&
		partialDeviceLossDetected && lostGraphRejectsReuse && fenceDeviceLossDetected &&
        feedbackWait && feedbackCannotReuse && feedbackRetired && pipelineContract && physicalWaitAudit;
}

bool TestAsyncComputeSubmitGraphContract()
{
	using namespace VansGraphics;
    {
        const auto workingLayout = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(901)), 0, 256};
        const auto samplingLayout = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(902)), 0, 256};
        const auto workingState = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(903)), 0, 480};
        const auto samplingState = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(904)), 0, 480};
        const auto previousState = VkDescriptorBufferInfo{reinterpret_cast<VkBuffer>(uintptr_t(905)), 0, 480};
        const auto build = [&](VansGIFrameAccess mode, VkPipelineStageFlags stages)
        {
            VansFrameSubmitNode node;
            VansGIFrameSubmission::AppendProbeLayoutAccess(node, mode, stages, workingLayout, samplingLayout);
            VansGIFrameSubmission::AppendProbeStateAccess(node, mode, stages, "0", workingState, samplingState, previousState);
            return node;
        };
        const auto raster = build(VansGIFrameAccess::Sample, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        if (raster.resources.size() != 2 || std::any_of(raster.resources.begin(), raster.resources.end(),
            [&](const auto& r) { return r.write || (r.physical.buffer != samplingLayout.buffer && r.physical.buffer != samplingState.buffer); })) return false;
        VansCrossFrameResourceLedger ledger;
        for (const auto& r : raster.resources)
            ledger.PublishAccess(r.physical, r.write, reinterpret_cast<VkQueue>(uintptr_t(906)),
                reinterpret_cast<VkSemaphore>(uintptr_t(907)), 17);
        const auto trace = build(VansGIFrameAccess::Trace, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        std::vector<VansCrossFrameResourceWait> traceWaits, updateWaits;
        for (const auto& r : trace.resources) ledger.CollectWaits(r.physical, r.write, r.stages, traceWaits);
        if (!traceWaits.empty() || trace.resources.size() != 3) return false;
        const auto update = build(VansGIFrameAccess::ProbeUpdate, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        for (const auto& r : update.resources) ledger.CollectWaits(r.physical, r.write, r.stages, updateWaits);
        if (updateWaits.size() != 2 || std::any_of(updateWaits.begin(), updateWaits.end(),
            [](const auto& wait) {return wait.value != 17;})) return false;
        const auto receiver = build(VansGIFrameAccess::Receiver, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        if (receiver.resources.size() != 3 || std::any_of(receiver.resources.begin(), receiver.resources.end(),
            [&](const auto& r) {return r.physical.buffer == workingLayout.buffer || r.physical.buffer == workingState.buffer;})) return false;
    }

    {
        const auto command = reinterpret_cast<VkCommandBuffer>(uintptr_t(701));
        const auto fence = reinterpret_cast<VkFence>(uintptr_t(702));
        const auto image = reinterpret_cast<VkImage>(uintptr_t(703));
        VansSubmitResourceAccess video{"VideoTexture0", VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            true, false, true, false, VansPhysicalResourceIdentity::ForImage(image)};
        const auto stable = VansGIFrameSubmission::BuildTrace(command, fence, {video});
        if (!stable.waits.empty() || stable.name != VansGIFrameSubmission::TraceName ||
            stable.signals != std::vector<VansSyncPoint>{VansSyncPoint::GITraceReady}) return false;
        video.write = true;
        const auto streamed = VansGIFrameSubmission::BuildTrace(command, fence, {video});
        constexpr VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
        if (streamed.waits.size() != 1u || streamed.waits[0].point != VansSyncPoint::DepthReady ||
            streamed.waits[0].stages != stages || streamed.resources.size() != 1u ||
            streamed.resources[0].write || streamed.resources[0].access != VK_ACCESS_SHADER_READ_BIT ||
            streamed.resources[0].stages != stages || streamed.resources[0].physical.image != image) return false;
        const auto update = VansGIFrameSubmission::BuildUpdate(command, fence);
        if (update.name != VansGIFrameSubmission::UpdateName || update.waits.size() != 2u ||
            update.waits[0].point != VansSyncPoint::GITraceReady ||
            update.waits[1].point != VansSyncPoint::ShadowMapsReady) return false;
        VansFrameSubmitOrchestrator uploadGraph;
        uploadGraph.Bind(reinterpret_cast<VkDevice>(uintptr_t(704)),
            reinterpret_cast<VkQueue>(uintptr_t(705)), reinterpret_cast<VkQueue>(uintptr_t(706)));
        VansFrameSubmitNode producer;
        producer.name = "GBuffer"; producer.queue = VansQueueRole::Graphics;
        producer.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(707))};
        producer.signals = {VansSyncPoint::DepthReady}; producer.resources = {video};
        VansFrameSubmitNode final;
        final.name = "Final"; final.queue = VansQueueRole::Graphics;
        final.commandBuffers = {reinterpret_cast<VkCommandBuffer>(uintptr_t(708))};
        final.fence = reinterpret_cast<VkFence>(uintptr_t(709));
        final.waits = {{VansSyncPoint::GITraceReady, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT}};
        uploadGraph.AddNode(producer); uploadGraph.AddNode(streamed); uploadGraph.AddNode(final);
        std::string dependencyError;
        if (!uploadGraph.Validate(&dependencyError)) return false;
        uploadGraph.Reset();
        auto missingUploadWait = streamed; missingUploadWait.waits.clear();
        uploadGraph.AddNode(producer); uploadGraph.AddNode(std::move(missingUploadWait)); uploadGraph.AddNode(final);
        if (uploadGraph.Validate(&dependencyError) || dependencyError.find("cross-queue resource hazard") == std::string::npos)
            return false;
        uploadGraph.Reset();
        producer.resources[0].write = false;
        uploadGraph.AddNode(producer); uploadGraph.AddNode(stable); uploadGraph.AddNode(final);
        if (!uploadGraph.Validate(&dependencyError)) return false;
        uploadGraph.Shutdown();
    }
	std::vector<std::string> asyncCatalogErrors;
	if (!VansRenderPassCatalog::AuditAsyncMigrationContracts(asyncCatalogErrors))
		return false;

	VansQueueCapabilities capabilities;
	capabilities.graphicsFamily = 0u;
	capabilities.computeFamily = 0u;
	if (capabilities.SupportsAsyncCompute())
		return false;
	capabilities.computeFamily = 1u;
	capabilities.hasDedicatedAsyncComputeQueue = true;
	if (!capabilities.SupportsAsyncCompute())
		return false;

	Vans::VansProjectRenderSettingsData persistedSettings;
	persistedSettings.commandRecordingSettings.asyncComputeEnabled = true;
	persistedSettings.renderOutputSettings.width = 3840u;
	persistedSettings.renderOutputSettings.height = 2160u;
	const nlohmann::json encodedSettings =
		Vans::VansProjectSettingsJsonCodec::EncodeRenderSettings(persistedSettings);
	if (encodedSettings.value("schemaVersion", 0u) != 2u
		|| encodedSettings.contains("fsr")
		|| encodedSettings["upscaler"].value("backend", "") != "FSR"
		|| encodedSettings["upscaler"].value("quality", "") != "Quality"
		|| encodedSettings["outputResolution"].value("width", 0u) != 3840u
		|| encodedSettings["outputResolution"].value("height", 0u) != 2160u
		|| !encodedSettings.contains("cameraLensLimits")
		|| encodedSettings["cameraLensLimits"].value("minimumNearClip", 0.0f) != 0.1f
		|| !encodedSettings["commandRecording"].value("asyncComputeEnabled", false)
		|| encodedSettings["commandRecording"].value("framesInFlight", 0u) != 1u
		|| encodedSettings["commandRecording"].contains("frameContextRingEnabled")
		|| encodedSettings["commandRecording"].contains("asyncComputeMode")
		|| encodedSettings["commandRecording"].contains("asyncGIEnabled"))
	{
		return false;
	}
	Vans::VansProjectRenderSettingsData decodedSettings;
	std::vector<std::string> warnings;
	std::string codecError;
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		encodedSettings, decodedSettings, warnings, codecError))
	{
		return false;
	}
	if (!decodedSettings.commandRecordingSettings.asyncComputeEnabled
		|| decodedSettings.commandRecordingSettings.framesInFlight != 1u
		|| decodedSettings.renderOutputSettings.width != 3840u
		|| decodedSettings.renderOutputSettings.height != 2160u)
		return false;
	nlohmann::json twoFrameSettings = encodedSettings;
	twoFrameSettings["commandRecording"]["framesInFlight"] = 2u;
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		twoFrameSettings, decodedSettings, warnings, codecError)
		|| decodedSettings.commandRecordingSettings.framesInFlight != 2u)
		return false;
	for (const std::uint32_t invalidCount : { 0u, 3u })
	{
		nlohmann::json invalidFrameCount = encodedSettings;
		invalidFrameCount["commandRecording"]["framesInFlight"] = invalidCount;
		if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
			invalidFrameCount, decodedSettings, warnings, codecError)
			|| codecError != "commandRecording.framesInFlight must be 1 or 2")
			return false;
	}
	nlohmann::json obsoleteRingSettings = encodedSettings;
	obsoleteRingSettings["commandRecording"]["frameContextRingEnabled"] = true;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		obsoleteRingSettings, decodedSettings, warnings, codecError))
		return false;
	Vans::VansProjectSettings projectSettings;
	if (!projectSettings.SetCommandRecordingSettings(true, 2u, false)
		|| projectSettings.SetCommandRecordingSettings(false, 3u, true)
		|| projectSettings.GetCommandRecordingSettings().framesInFlight != 2u
		|| !projectSettings.GetCommandRecordingSettings().parallelEnabled)
		return false;

	nlohmann::json legacyWindowExtentSettings = encodedSettings;
	legacyWindowExtentSettings.erase("outputResolution");
	Vans::VansProjectRenderSettingsData decodedWindowExtentSettings;
	warnings.clear();
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		legacyWindowExtentSettings,
		decodedWindowExtentSettings,
		warnings,
		codecError)
		|| !decodedWindowExtentSettings.renderOutputSettings.UsesWindowExtent())
	{
		return false;
	}

	nlohmann::json invalidOutputSettings = encodedSettings;
	invalidOutputSettings["outputResolution"]["height"] = 0u;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		invalidOutputSettings,
		decodedWindowExtentSettings,
		warnings,
		codecError))
	{
		return false;
	}

	nlohmann::json legacySettings = encodedSettings;
	legacySettings["commandRecording"].erase("asyncComputeEnabled");
	legacySettings["commandRecording"]["asyncComputeMode"] = "Auto";
	Vans::VansProjectRenderSettingsData migratedSettings;
	warnings.clear();
	if (!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		legacySettings, migratedSettings, warnings, codecError)
		|| migratedSettings.commandRecordingSettings.asyncComputeEnabled
		|| !warnings.empty())
	{
		return false;
	}

	nlohmann::json schemaOneSettings = encodedSettings;
	schemaOneSettings["schemaVersion"] = 1;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		schemaOneSettings, migratedSettings, warnings, codecError))
	{
		return false;
	}
	nlohmann::json invalidUpscalerSettings = encodedSettings;
	invalidUpscalerSettings["upscaler"]["backend"] = "UnknownBackend";
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		invalidUpscalerSettings, migratedSettings, warnings, codecError))
	{
		return false;
	}
	nlohmann::json invalidCameraLensSettings = encodedSettings;
	invalidCameraLensSettings["cameraLensLimits"]["minimumNearClip"] = 0.0f;
	if (Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(
		invalidCameraLensSettings, migratedSettings, warnings, codecError))
	{
		return false;
	}

	const VkDevice fakeDevice = reinterpret_cast<VkDevice>(uintptr_t(1));
	const VkQueue fakeGraphicsQueue = reinterpret_cast<VkQueue>(uintptr_t(2));
	const VkQueue fakeComputeQueue = reinterpret_cast<VkQueue>(uintptr_t(3));
	const VkCommandBuffer fakeComputeCmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(4));
	const VkCommandBuffer fakeGraphicsCmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(5));

	VansFrameSubmitOrchestrator graph;
	graph.Bind(fakeDevice, fakeGraphicsQueue, fakeComputeQueue);
	VansFrameSubmitNode producer;
	producer.name = "TileLight";
	producer.queue = VansQueueRole::Compute;
	producer.commandBuffers = { fakeComputeCmd };
	producer.signals = { VansSyncPoint::TileLightReady };
	producer.resources = {
		{ "TileLightLists", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false }
	};
	graph.AddNode(std::move(producer));

	VansFrameSubmitNode consumer;
	consumer.name = "Deferred";
	consumer.queue = VansQueueRole::Graphics;
	consumer.commandBuffers = { fakeGraphicsCmd };
	consumer.waits = {
		{ VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT }
	};
	consumer.resources = {
		{ "TileLightLists", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false }
	};
	consumer.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(consumer));
	std::string validationError;
	if (!graph.Validate(&validationError))
		return false;
	const std::string debugSummary = graph.BuildDebugSummary();
	if (debugSummary.find("TileLightReady") == std::string::npos
		|| debugSummary.find("TileLightLists") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	VansFrameSubmitNode shadowMaps;
	shadowMaps.name = "ShadowMaps";
	shadowMaps.queue = VansQueueRole::Graphics;
	shadowMaps.commandBuffers = { fakeGraphicsCmd };
	shadowMaps.signals = { VansSyncPoint::ShadowMapsReady };
	shadowMaps.resources = {
		{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false },
		{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false }
	};
	graph.AddNode(std::move(shadowMaps));

	VansFrameSubmitNode shadowConsumer;
	shadowConsumer.name = "DualPunctualShadowConsumer";
	shadowConsumer.queue = VansQueueRole::Compute;
	shadowConsumer.commandBuffers = { fakeComputeCmd };
	shadowConsumer.waits = {
		{ VansSyncPoint::ShadowMapsReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }
	};
	shadowConsumer.resources = {
		{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false },
		{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false }
	};
	shadowConsumer.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(shadowConsumer));
	if (!graph.Validate(&validationError))
		return false;
	const std::string dualShadowSummary = graph.BuildDebugSummary();
	if (dualShadowSummary.find("ShadowMapsReady") == std::string::npos
		|| dualShadowSummary.find("PunctualShadowAtlas0") == std::string::npos
		|| dualShadowSummary.find("PunctualShadowAtlas1") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	// Independent SSR and GI branches must join at the final graphics consumer.
	// In particular, the shared GBuffer predecessor does not order HZB -> SSR.
	const auto buildScreenBranches = [&](bool waitHZB, VkPipelineStageFlags hzbStages)
	{
		graph.Reset();
		VansFrameSubmitNode geometry;
		geometry.name = "ScreenGeometry";
		geometry.commandBuffers = { fakeGraphicsCmd };
		geometry.signals = { VansSyncPoint::GBufferMaterialReady };
		graph.AddNode(std::move(geometry));
		VansFrameSubmitNode hzb;
		hzb.name = "ScreenHZB";
		hzb.queue = VansQueueRole::Compute;
		hzb.commandBuffers = { fakeComputeCmd };
		hzb.waits = { { VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT } };
		hzb.signals = { VansSyncPoint::HZBReady };
		hzb.resources = { { "ScreenHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
			VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(101))) } };
		graph.AddNode(std::move(hzb));
		VansFrameSubmitNode ssr;
		ssr.name = "ScreenSSR";
		ssr.commandBuffers = { fakeGraphicsCmd };
		ssr.waits = { { VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT } };
		if (waitHZB) ssr.waits.push_back({ VansSyncPoint::HZBReady, hzbStages });
		ssr.signals = { VansSyncPoint::SSRReady };
		ssr.resources = {
			{ "ScreenHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(101))) },
			{ "ScreenColor", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(102))) },
			{ "ScreenSSRResult", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(103))) }
		};
		graph.AddNode(std::move(ssr));
		VansFrameSubmitNode gi;
		gi.name = "ScreenGI";
		gi.queue = VansQueueRole::Compute;
		gi.commandBuffers = { fakeComputeCmd };
		gi.signals = { VansSyncPoint::ScreenLightingReady };
		gi.resources = { { "ScreenGIResult", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
			VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(104))) } };
		graph.AddNode(std::move(gi));
		VansFrameSubmitNode opaque;
		opaque.name = "ScreenOpaque";
		opaque.commandBuffers = { fakeGraphicsCmd };
		opaque.waits = {
			{ VansSyncPoint::SSRReady, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT },
			{ VansSyncPoint::ScreenLightingReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT }
		};
		opaque.resources = {
			{ "ScreenSSRResult", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(103))) },
			{ "ScreenGIResult", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(104))) },
			{ "ScreenColor", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, true, false,
				VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(102))) }
		};
		opaque.fence = reinterpret_cast<VkFence>(uintptr_t(6));
		graph.AddNode(std::move(opaque));
	};
	buildScreenBranches(true, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
	if (!graph.Validate(&validationError)) return false;
	const auto screenSummary = graph.BuildDebugSummary();
	if (screenSummary.find("HZBReady") == std::string::npos ||
		screenSummary.find("SSRReady") == std::string::npos) return false;
	buildScreenBranches(false, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
	if (graph.Validate(&validationError) ||
		validationError.find("cross-queue resource hazard") == std::string::npos) return false;
	buildScreenBranches(true, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	if (graph.Validate(&validationError) ||
		validationError.find("sync wait stage does not cover") == std::string::npos) return false;

	// Previous SceneColor must be visible to SSR, and its reader must complete
	// before a later slot overwrites it, including when both use the same queue.
	VansCrossFrameResourceLedger screenHistory;
	const auto colorIdentity = VansPhysicalResourceIdentity::ForImage(reinterpret_cast<VkImage>(uintptr_t(102)));
	const auto historyQueue = reinterpret_cast<VkQueue>(uintptr_t(201));
	const auto historyTimeline = reinterpret_cast<VkSemaphore>(uintptr_t(202));
	screenHistory.PublishAccess(colorIdentity, true, historyQueue, historyTimeline, 10);
	std::vector<VansCrossFrameResourceWait> historyWaits;
	screenHistory.CollectWaits(colorIdentity, false, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, historyWaits);
	if (historyWaits.size() != 1 || historyWaits[0].semaphore != historyTimeline ||
		historyWaits[0].value != 10 || historyWaits[0].stages != VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) return false;
	screenHistory.PublishAccess(colorIdentity, false, historyQueue, historyTimeline, 11);
	historyWaits.clear();
	screenHistory.CollectWaits(colorIdentity, true, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, historyWaits);
	if (historyWaits.size() != 2 || historyWaits[0].value != 10 || historyWaits[1].value != 11 ||
		historyWaits[0].semaphore != historyTimeline || historyWaits[1].semaphore != historyTimeline ||
		historyWaits[0].stages != VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT ||
		historyWaits[1].stages != VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) return false;
	screenHistory.Clear();

	graph.Reset();
	VansFrameSubmitNode orphanCompute;
	orphanCompute.name = "OrphanCompute";
	orphanCompute.queue = VansQueueRole::Compute;
	orphanCompute.commandBuffers = { fakeComputeCmd };
	orphanCompute.signals = { VansSyncPoint::WaterWaveDone };
	graph.AddNode(std::move(orphanCompute));
	VansFrameSubmitNode uncoveredFinal;
	uncoveredFinal.name = "UncoveredFinal";
	uncoveredFinal.queue = VansQueueRole::Graphics;
	uncoveredFinal.commandBuffers = { fakeGraphicsCmd };
	uncoveredFinal.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(uncoveredFinal));
	if (graph.Validate(&validationError)
		|| validationError.find("not covered by the final completion fence") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	VansFrameSubmitNode unsafeProducer;
	unsafeProducer.name = "UnsafeProducer";
	unsafeProducer.queue = VansQueueRole::Compute;
	unsafeProducer.commandBuffers = { fakeComputeCmd };
	unsafeProducer.signals = { VansSyncPoint::TileLightReady };
	unsafeProducer.resources = {
		{ "SharedBuffer", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false }
	};
	graph.AddNode(std::move(unsafeProducer));
	VansFrameSubmitNode unsafeConsumer;
	unsafeConsumer.name = "UnsafeConsumer";
	unsafeConsumer.queue = VansQueueRole::Graphics;
	unsafeConsumer.commandBuffers = { fakeGraphicsCmd };
	unsafeConsumer.resources = {
		{ "SharedBuffer", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false }
	};
	unsafeConsumer.fence = reinterpret_cast<VkFence>(uintptr_t(6));
	graph.AddNode(std::move(unsafeConsumer));
	if (graph.Validate(&validationError)
		|| validationError.find("cross-queue resource hazard") == std::string::npos)
	{
		return false;
	}

	graph.Reset();
	VansFrameSubmitNode invalidConsumer;
	invalidConsumer.name = "InvalidConsumer";
	invalidConsumer.queue = VansQueueRole::Graphics;
	invalidConsumer.commandBuffers = { fakeGraphicsCmd };
	invalidConsumer.waits = {
		{ VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT }
	};
	graph.AddNode(std::move(invalidConsumer));
	if (graph.Validate(&validationError))
		return false;

	graph.Shutdown();
	return true;
}

