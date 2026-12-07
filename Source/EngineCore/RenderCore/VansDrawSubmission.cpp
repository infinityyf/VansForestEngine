#include "Animation/VansClothRenderBinding.h"
#include "VansDrawSubmission.h"
#include "VansRenderSceneSnapshot.h"

#include "VansMaterial.h"
#include "VansRenderNode.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansPipeline.h"
#include "VulkanCore/VansShader.h"
#include "VulkanCore/VansVKCommandBuffer.h"
#include "VulkanCore/VansVKDrawInstanceArena.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "../RuntimeCore/VansFramePhase.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <numeric>
#include <tuple>

namespace
{
	template<typename T>
	void HashCombine(std::uint64_t& seed, const T& value)
	{
		seed ^= static_cast<std::uint64_t>(std::hash<T>{}(value))
			+ 0x9e3779b97f4a7c15ull + (seed << 6u) + (seed >> 2u);
	}

	std::uint64_t BuildDescriptorHash(const std::vector<VkDescriptorSet>& descriptorSets)
	{
		std::uint64_t result = 0xcbf29ce484222325ull;
		for (VkDescriptorSet descriptorSet : descriptorSets)
			HashCombine(result, descriptorSet);
		return result;
	}

	// 仅显式诊断时抽样；普通路径在编译期移除逐步骤计时，仍执行同一份构建算法。
	template<bool Profile, typename Work>
	decltype(auto) ProfileDrawPacketStep(const char* name, Work&& work)
	{
		if constexpr (Profile)
		{
			Vans::VansCpuScopeTimer timer(name, Vans::ProfileCategory::CommandRecord);
			return std::forward<Work>(work)();
		}
		else
			return std::forward<Work>(work)();
	}

	template<bool Profile>
	bool BuildGeometryPacket(VkDevice& device, VansGraphics::VansMesh& mesh,
		VansGraphics::VansGraphicsShader& shader,
		const std::vector<VkDescriptorSetLayout>& layouts,
		const std::vector<VkDescriptorSet>& sets,
		VansGraphics::GlobalStateData globalState, VansGraphics::VansDrawPacket& packet)
	{
		if (!ProfileDrawPacketStep<Profile>("DrawPacketSample::ValidateBindings", [&]
		{
			if (shader.GetPushConstantSize() != 0 || layouts.empty() || layouts.size() != sets.size()) return false;
			for (std::size_t i = 0; i < sets.size(); ++i) if (!sets[i] || !layouts[i]) return false;
			return true;
		})) return false;
		globalState.vertexInputAttributeDescriptions = &mesh.m_VertexInputAttributeDescriptions;
		globalState.vertexInputBindingDescriptions = &mesh.m_VertexInputBindingDescriptions;
		auto* pipeline = ProfileDrawPacketStep<Profile>("DrawPacketSample::Pipeline", [&]
		{
			return shader.GetGraphicsPipeline(device, globalState, layouts);
		});
		if (!pipeline || !pipeline->GetNativePipeline() || !pipeline->GetNativePipelineLayout()) return false;
		const auto geometry = ProfileDrawPacketStep<Profile>("DrawPacketSample::GeometryParameters", [&]
		{
			return mesh.GetDrawGeometry();
		});
		ProfileDrawPacketStep<Profile>("DrawPacketSample::ResetAndCopyBindings", [&]
		{
			packet.Reset();
			packet.pipeline = pipeline->GetNativePipeline();
			packet.pipelineLayout = pipeline->GetNativePipelineLayout();
			packet.descriptorSets = sets;
		});
		packet.geometry = geometry;
		packet.pipelineHash = pipeline->GetDescriptorKey().hash;
		packet.descriptorHash = ProfileDrawPacketStep<Profile>("DrawPacketSample::DescriptorHash", [&]
		{
			return BuildDescriptorHash(sets);
		});
		return true;
	}

	bool DescriptorSetsLess(
		const std::vector<VkDescriptorSet>& lhs,
		const std::vector<VkDescriptorSet>& rhs)
	{
		return std::lexicographical_compare(
			lhs.begin(), lhs.end(), rhs.begin(), rhs.end(), std::less<VkDescriptorSet>{});
	}

	bool GeometryLess(
		const VansGraphics::VansGeometryKey& lhs,
		const VansGraphics::VansGeometryKey& rhs)
	{
		if (lhs.vertexBuffer != rhs.vertexBuffer)
			return std::less<VkBuffer>{}(lhs.vertexBuffer, rhs.vertexBuffer);
		if (lhs.vertexOffset != rhs.vertexOffset)
			return lhs.vertexOffset < rhs.vertexOffset;
		if (lhs.indexBuffer != rhs.indexBuffer)
			return std::less<VkBuffer>{}(lhs.indexBuffer, rhs.indexBuffer);
		return std::tie(lhs.indexOffset, lhs.indexType, lhs.indexCount, lhs.firstIndex, lhs.vertexBase)
			< std::tie(rhs.indexOffset, rhs.indexType, rhs.indexCount, rhs.firstIndex, rhs.vertexBase);
	}

	int CompareDrawState(const VansGraphics::VansDrawState& lhs,const VansGraphics::VansDrawState& rhs)
	{
		if(lhs.orderGroup!=rhs.orderGroup)return lhs.orderGroup<rhs.orderGroup?-1:1;
		if(lhs.pipelineHash!=rhs.pipelineHash)return lhs.pipelineHash<rhs.pipelineHash?-1:1;
		if(lhs.pipeline!=rhs.pipeline)return std::less<VkPipeline>{}(lhs.pipeline,rhs.pipeline)?-1:1;
		if(lhs.pipelineLayout!=rhs.pipelineLayout)return std::less<VkPipelineLayout>{}(lhs.pipelineLayout,rhs.pipelineLayout)?-1:1;
		if(lhs.descriptorHash!=rhs.descriptorHash)return lhs.descriptorHash<rhs.descriptorHash?-1:1;
		if(lhs.descriptorSets!=rhs.descriptorSets)return DescriptorSetsLess(lhs.descriptorSets,rhs.descriptorSets)?-1:1;
		if(!(lhs.geometry==rhs.geometry))return GeometryLess(lhs.geometry,rhs.geometry)?-1:1;
		return 0;
	}

	bool StateLess(const VansGraphics::VansDrawPacket& lhs,const VansGraphics::VansDrawPacket& rhs,bool compareDepth)
	{
		const auto state=CompareDrawState(lhs,rhs);
		if(state)return state<0;
		if(compareDepth && lhs.cameraDepth!=rhs.cameraDepth)return lhs.cameraDepth<rhs.cameraDepth;
		return lhs.stableOrder<rhs.stableOrder;
	}
}

void VansGraphics::VansDrawState::SetDescriptorSets(const std::vector<VkDescriptorSet>& sets)
{
    descriptorSets=sets;descriptorHash=BuildDescriptorHash(sets);
}

bool VansGraphics::VansDrawStateLess::operator()(const VansDrawState& lhs,const VansDrawState& rhs) const
{
    return CompareDrawState(lhs,rhs)<0;
}

void VansGraphics::VansDrawPacket::Reset()
{
	auto storage = std::move(descriptorSets);
	*this = {};
	descriptorSets = std::move(storage);
	descriptorSets.clear();
}

void VansGraphics::VansDrawSubmissionList::Clear()
{
	packets.clear();
	batches.clear();
	instanceData.clear();
	stats = {};
}

bool VansGraphics::VansDrawSubmission::BuildPacket(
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
	VansDrawPacket& packet)
{
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
	VansMesh* drawMesh = node.GetDrawMesh();
	if (drawMesh == nullptr || node.m_Material == nullptr || node.m_TransfromIndex < 0)
		return false;
	if (shader.GetPushConstantSize() != 0)
	{
		VANS_LOG_ERROR("[VansDrawSubmission] Shader '" << shader.m_AssetName
			<< "' declares per-draw push constants. Submission-managed geometry must use "
				"VansDrawSubmission.glsl and descriptor-backed pass data.");
		return false;
	}
	// 公共几何入口在任何 pipeline 查询或 packet 写入前完整校验绑定。
	if (!BuildGeometryPacket(device, *drawMesh, shader, descriptorSetLayouts, descriptorSets, globalState, packet))
		return false;

    if (node.m_ClothRenderBinding)
    {
        if (!node.m_ClothRenderBinding->ApplyGeometry(packet)) return false;
        packet.descriptorHash=BuildDescriptorHash(packet.descriptorSets);
    }
	const int materialIndex = node.m_Material->GetGlobalMaterialIndex();
	if (materialIndex < 0 && node.m_Material->RequiresGlobalMaterialIndex())
	{
		VANS_LOG_ERROR("[VansDrawSubmission] Material '" << node.m_Material->m_AssetName
			<< "' has no global GPU material index.");
		return false;
	}

	packet.instanceData.transformIndex = node.m_TransfromIndex;
	packet.instanceData.materialIndex = materialIndex;
	packet.instanceData.vertexFeatureMask = node.BuildVertexFeatureMask();
	packet.instanceData.passUser0 = passUser0;
	packet.orderGroup = orderGroup;
	packet.stableOrder = stableOrder;
	packet.cameraDepth = std::isfinite(cameraDepth) ? cameraDepth : 0.0f;
	return true;
}

void VansGraphics::VansDrawSubmission::BuildPublishedOpaquePacket(const VansRenderOpaqueDrawInput& input,const VansPreparedGraphicsDrawBinding& binding,
    const std::vector<VkDescriptorSet>& sets,const VansGeometryKey& geometry,float depth,VansDrawPacket& packet)
{
    packet.pipeline=binding.pipeline;packet.pipelineLayout=binding.pipelineLayout;packet.pipelineHash=binding.pipelineHash;
    packet.descriptorSets=sets;packet.descriptorHash=BuildDescriptorHash(sets);packet.geometry=geometry;
    packet.instanceData=input.instanceData;packet.stableOrder=input.stableOrder;
    packet.cameraDepth=std::isfinite(depth)?depth:0.0f;packet.mainCameraProxy=input.proxy;
}

bool VansGraphics::VansDrawSubmission::BuildGeometryPacket(VkDevice& device, VansMesh& mesh, VansGraphicsShader& shader,
    const std::vector<VkDescriptorSetLayout>& layouts, const std::vector<VkDescriptorSet>& sets,
    GlobalStateData globalState, VansDrawPacket& packet)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
    static const bool profileSamples = []
    {
        const char* value = std::getenv("FORESTENGINE_DRAW_PACKET_PROFILE");
        const bool enabled = value && value[0] == '1' && value[1] == '\0';
        if (enabled)
            VANS_LOG("[DrawPacketProfile] Sampling one geometry packet per 127 calls per thread; diagnostic timings only.");
        return enabled;
    }();
    if (profileSamples)
    {
        // 跨帧连续采样，不给每个 packet 增加事件；抽样不能冒充全帧耗时。
        thread_local std::uint64_t sampleOrdinal = 0;
        if (sampleOrdinal++ % 127u == 0)
            return ProfileDrawPacketStep<true>("DrawPacketSample::Geometry", [&]
            {
                return ::BuildGeometryPacket<true>(device, mesh, shader, layouts, sets, globalState, packet);
            });
    }
    return ::BuildGeometryPacket<false>(device, mesh, shader, layouts, sets, globalState, packet);
}

bool VansGraphics::VansDrawSubmission::AreBatchCompatible(
	const VansDrawPacket& lhs,
	const VansDrawPacket& rhs)
{
	return lhs.orderGroup == rhs.orderGroup
		&& lhs.pipeline == rhs.pipeline
		&& lhs.pipelineLayout == rhs.pipelineLayout
		&& lhs.geometry == rhs.geometry
		&& lhs.descriptorSets == rhs.descriptorSets;
}

void VansGraphics::VansDrawSubmission::SortPackets(
	VansDrawSortPolicy sortPolicy, VansDrawSubmissionList& submission, VansDrawSortCache* sortCache)
{
	if (sortPolicy == VansDrawSortPolicy::PreserveOrder || submission.packets.size() < 2)
		return;
	const bool compareDepth = sortPolicy == VansDrawSortPolicy::StateThenFrontToBack;
	const auto less = [compareDepth](const VansDrawPacket& a, const VansDrawPacket& b)
	{
		return StateLess(a, b, compareDepth);
	};
	auto& packets = submission.packets;
	auto& cache = sortCache ? *sortCache : submission.m_SortCache;
	auto& order = cache.m_Order;
	const auto indexLess = [&](std::size_t a, std::size_t b) { return less(packets[a], packets[b]); };
	bool reusable = order.size() == packets.size();
	bool sourceKeysChanged=false;
	const auto sameSourcesAt=[&](std::size_t a,std::size_t b)
	{
		return cache.m_SortedSources.size()==order.size() &&
			packets[order[a]].stableOrder==cache.m_SortedSources[a] &&
			packets[order[b]].stableOrder==cache.m_SortedSources[b];
	};
	{
		VANS_PROFILE_SCOPE("DrawSubmission::ValidateOrder", Vans::ProfileCategory::CommandRecord);
		// Reject a rotated/replaced state-group order before walking a long
		// still-sorted prefix. Passing this check never replaces full validation.
		if (reusable)
		{
			reusable = less(packets[order.front()], packets[order.back()]);
			if (!reusable) sourceKeysChanged=sameSourcesAt(0,order.size()-1);
		}
		for (std::size_t i = 1; reusable && i < order.size(); ++i)
			// Require strict order. Equal keys must keep the original std::sort
			// behavior instead of acquiring an order from a previous frame/view.
		{
			reusable = less(packets[order[i - 1]], packets[order[i]]);
			if (!reusable) sourceKeysChanged=sameSourcesAt(i-1,i);
		}
	}
	const bool positionOrderReusable=reusable;
	// Small lists and large cardinality changes are cheaper to sort afresh.
	// A failed pair of the same surviving identities proves the old state order
	// is invalid, so do not build an identity lookup just to rediscover that.
	constexpr std::size_t minimumRetargetPackets=512;
	const auto countDelta=packets.size()>order.size()?packets.size()-order.size():order.size()-packets.size();
	if (!reusable && !sourceKeysChanged && packets.size()>=minimumRetargetPackets &&
		countDelta<=packets.size()/8 && sortPolicy == VansDrawSortPolicy::State && !cache.m_SortedSources.empty())
	{
		VANS_PROFILE_SCOPE("DrawSubmission::RetargetOrder", Vans::ProfileCategory::CommandRecord);
		std::vector<std::pair<std::uint64_t, std::size_t>> sources;
		sources.reserve(packets.size());
		for (std::size_t i=0; i<packets.size(); ++i) sources.emplace_back(packets[i].stableOrder, i);
		const auto identityLess=[](const auto& a,const auto& b){return a.first<b.first;};
		if (!std::is_sorted(sources.begin(),sources.end(),identityLess))
			std::sort(sources.begin(),sources.end(),identityLess);
		const bool unique=std::adjacent_find(sources.begin(),sources.end(),
			[](const auto& a,const auto& b){return a.first==b.first;})==sources.end();
		if (unique)
		{
			order.clear();order.reserve(packets.size());
			bool valid=true;
			constexpr auto consumed=std::numeric_limits<std::size_t>::max();
			for (const auto identity:cache.m_SortedSources)
			{
				const auto found=std::lower_bound(sources.begin(),sources.end(),identity,
					[](const auto& source,std::uint64_t value){return source.first<value;});
				if (found==sources.end() || found->first!=identity) continue;
				if (found->second==consumed) {valid=false;break;}
				order.push_back(found->second);found->second=consumed;
			}
			// A subset of last frame's order is reusable only if its current full
			// state keys still compare strictly. Source identity never admits state.
			for (std::size_t i=1; valid && i<order.size(); ++i)
				valid=indexLess(order[i-1],order[i]);
			if (valid)
			{
				const auto retained=order.size();
				for (const auto& source:sources) if (source.second!=consumed) order.push_back(source.second);
				std::sort(order.begin()+retained,order.end(),indexLess);
				std::inplace_merge(order.begin(),order.begin()+retained,order.end(),indexLess);
				reusable=true;
			}
		}
	}
	if (!reusable)
	{
		VANS_PROFILE_SCOPE("DrawSubmission::Sort", Vans::ProfileCategory::CommandRecord);
		order.resize(packets.size());
		std::iota(order.begin(), order.end(), std::size_t{0});
		std::sort(order.begin(), order.end(), indexLess);
		for (std::size_t i = 1; i < order.size(); ++i)
		{
			if (!less(packets[order[i - 1]], packets[order[i]]))
			{
				std::sort(packets.begin(), packets.end(), less);
				order.clear();
				cache.m_SortedSources.clear();
				return;
			}
		}
	}
	if (sortPolicy==VansDrawSortPolicy::State && packets.size()>=minimumRetargetPackets)
	{
		if (!positionOrderReusable || cache.m_SortedSources.empty())
		{
			cache.m_SortedSources.resize(order.size());
			for (std::size_t i=0; i<order.size(); ++i) cache.m_SortedSources[i]=packets[order[i]].stableOrder;
		}
	}
	else cache.m_SortedSources.clear();
	VANS_PROFILE_SCOPE("DrawSubmission::ApplyOrder", Vans::ProfileCategory::CommandRecord);
	auto& scratch = submission.m_SortScratch;
	scratch.resize(packets.size());
	for (std::size_t i = 0; i < order.size(); ++i)
		scratch[i] = std::move(packets[order[i]]);
	packets.swap(scratch);
}

void VansGraphics::VansDrawSubmission::BuildBatches(VansDrawSubmissionList& submission)
{
	submission.batches.clear();
	submission.instanceData.clear();
	submission.instanceData.reserve(submission.packets.size());
	submission.batches.reserve(submission.packets.size());
	const VansDrawPacket* previous = nullptr;
	for (std::size_t index = 0; index < submission.packets.size(); ++index)
	{
		const VansDrawPacket& packet = submission.packets[index];
		if (previous == nullptr || !AreBatchCompatible(*previous, packet))
			submission.batches.push_back({index, static_cast<std::uint32_t>(submission.instanceData.size()), 0});
		submission.instanceData.push_back(packet.instanceData);
		++submission.batches.back().instanceCount;
		previous = &packet;
	}
	submission.stats.packetCount = static_cast<std::uint32_t>(submission.packets.size());
	submission.stats.batchCount = static_cast<std::uint32_t>(submission.batches.size());
	submission.stats.instanceCount = static_cast<std::uint32_t>(submission.instanceData.size());
	submission.stats.instancedBatchCount = static_cast<std::uint32_t>(std::count_if(
		submission.batches.begin(), submission.batches.end(),
		[](const VansDrawBatch& batch) { return batch.instanceCount > 1; }));
}

bool VansGraphics::VansDrawSubmission::Finalize(
	VansVKDrawInstanceArena& uploadArena,
	VansDrawSortPolicy sortPolicy,
	VansDrawSubmissionList& submission,
	VansDrawSortCache* sortCache)
{
	VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
	SortPackets(sortPolicy, submission, sortCache);
	BuildBatches(submission);
	if (submission.packets.empty()) return true;
	std::uint32_t gpuBase;
	{
		VANS_PROFILE_SCOPE("DrawSubmission::UploadInstances", Vans::ProfileCategory::CommandRecord);
		gpuBase = uploadArena.Upload(submission.instanceData);
	}
	if (gpuBase == VansVKDrawInstanceArena::InvalidRecordOffset)
	{
		submission.batches.clear();
		submission.stats = {};
		return false;
	}
	for (VansDrawBatch& batch : submission.batches)
		batch.firstInstance += gpuBase;
	return true;
}

void VansGraphics::VansDrawSubmission::Record(
	VansVKCommandBuffer& commandBuffer,
	const VansDrawSubmissionList& submission,
	std::size_t batchBegin,
	std::size_t batchEnd, const VansDrawBatchObserver* observer)
{
    RecordBatches(commandBuffer,submission,submission.batches,batchBegin,batchEnd,observer);
}


bool VansGraphics::VansDrawSubmission::IsBatchRecordable(
    const VansDrawSubmissionList& submission, const VansDrawBatch& batch)
{
    if (batch.packetIndex >= submission.packets.size()) return false;
    const VansDrawPacket& packet = submission.packets[batch.packetIndex];
    if (packet.pipeline == VK_NULL_HANDLE || packet.pipelineLayout == VK_NULL_HANDLE ||
        packet.descriptorSets.empty() ||
        packet.geometry.vertexBuffer == VK_NULL_HANDLE ||
        packet.geometry.indexBuffer == VK_NULL_HANDLE)
        return false;
    return true;
}

namespace
{
    // 绑定缓存保留为录制循环的局部值；避免每个 batch 经过持有可变成员的 recorder 调用。
    template<bool Observe,bool Validate,class Batch,class Resolve>
    void RecordDrawBatches(VansGraphics::VansVKCommandBuffer& commandBuffer,const std::vector<Batch>& batches,
        std::size_t begin,std::size_t end,const VansGraphics::VansDrawBatchObserver* observer,Resolve&& resolve)
    {
        VkBuffer boundVertex=VK_NULL_HANDLE,boundIndex=VK_NULL_HANDLE;
        VkDeviceSize boundVertexOffset=0,boundIndexOffset=0;
        VkIndexType boundIndexType=VK_INDEX_TYPE_UINT32;
        VkPipeline boundPipeline=VK_NULL_HANDLE;
        VkPipelineLayout boundPipelineLayout=VK_NULL_HANDLE,boundDescriptorLayout=VK_NULL_HANDLE;
        const std::vector<VkDescriptorSet>* boundDescriptors=nullptr;
        for(std::size_t i=begin;i<end;++i)
        {
            const auto& batch=batches[i];
            const auto* ready=resolve(batch);
            if constexpr(Validate)if(!ready)continue;
            const auto& state=*ready;
            if constexpr(Observe)observer->beforeBatch(observer->context,i);
            if(boundVertex!=state.geometry.vertexBuffer || boundVertexOffset!=state.geometry.vertexOffset)
            {
                commandBuffer.BindVertexBuffers(0,1,&state.geometry.vertexBuffer,&state.geometry.vertexOffset);
                boundVertex=state.geometry.vertexBuffer;boundVertexOffset=state.geometry.vertexOffset;
            }
            if(boundIndex!=state.geometry.indexBuffer || boundIndexOffset!=state.geometry.indexOffset || boundIndexType!=state.geometry.indexType)
            {
                commandBuffer.BindIndexBuffer(state.geometry.indexBuffer,state.geometry.indexOffset,state.geometry.indexType);
                boundIndex=state.geometry.indexBuffer;boundIndexOffset=state.geometry.indexOffset;boundIndexType=state.geometry.indexType;
            }
            if(boundPipeline!=state.pipeline || boundPipelineLayout!=state.pipelineLayout)
            {
                if constexpr(Validate)commandBuffer.BindGraphicsPipeline(state.pipeline,state.pipelineLayout);
                else commandBuffer.BindPreparedGraphicsPipeline(state.pipeline,state.pipelineLayout);
                boundPipeline=state.pipeline;boundPipelineLayout=state.pipelineLayout;
            }
            if(boundDescriptorLayout!=state.pipelineLayout || !boundDescriptors || *boundDescriptors!=state.descriptorSets)
            {
                if constexpr(Validate)commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,state.pipelineLayout,0,state.descriptorSets,{});
                else commandBuffer.BindPreparedGraphicsDescriptorSets(state.pipelineLayout,state.descriptorSets);
                boundDescriptorLayout=state.pipelineLayout;boundDescriptors=&state.descriptorSets;
            }
            commandBuffer.DrawIndexed(state.geometry.indexCount,batch.instanceCount,state.geometry.firstIndex,state.geometry.vertexBase,batch.firstInstance);
        }
    }
}

template<bool Observe,bool Validate>
void VansGraphics::VansDrawSubmission::RecordBatchesImpl(VansVKCommandBuffer& commandBuffer,
    const VansDrawSubmissionList& submission,const std::vector<VansDrawBatch>& batches,
    std::size_t batchBegin,std::size_t batchEnd,const VansDrawBatchObserver* observer)
{
#ifdef _DEBUG
    assert(g_CurrentFramePhase==VansFramePhase::GPURecord || g_CurrentFramePhase==VansFramePhase::ParallelGPURecord);
#endif
    const auto end=Validate?(std::min)(batchEnd,batches.size()):batchEnd;
    RecordDrawBatches<Observe,Validate>(commandBuffer,batches,batchBegin,end,observer,[&](const auto& batch)->const VansDrawState*{
        if constexpr(Validate)if(!IsBatchRecordable(submission,batch))return nullptr;
        return &submission.packets[batch.packetIndex];
    });
}

void VansGraphics::VansDrawSubmission::RecordPreparedStates(VansVKCommandBuffer& commandBuffer,
    const std::vector<VansDrawStateBatch>& batches)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
    RecordDrawBatches<false,false>(commandBuffer,batches,0,batches.size(),nullptr,[](const auto& batch){return batch.state;});
}

void VansGraphics::VansDrawSubmission::RecordPreparedOpaque(VansVKCommandBuffer& commandBuffer,
    const VansDrawSubmissionList& submission,std::size_t batchBegin,std::size_t batchEnd)
{
    RecordBatchesImpl<false,false>(commandBuffer,submission,submission.batches,batchBegin,batchEnd,nullptr);
}

void VansGraphics::VansDrawSubmission::RecordBatches(VansVKCommandBuffer& commandBuffer,
    const VansDrawSubmissionList& submission,const std::vector<VansDrawBatch>& batches,
    std::size_t batchBegin,std::size_t batchEnd,const VansDrawBatchObserver* observer)
{
    if (observer && observer->beforeBatch)
        RecordBatchesImpl<true,true>(commandBuffer,submission,batches,batchBegin,batchEnd,observer);
    else
        RecordBatchesImpl<false,true>(commandBuffer,submission,batches,batchBegin,batchEnd,nullptr);
}
