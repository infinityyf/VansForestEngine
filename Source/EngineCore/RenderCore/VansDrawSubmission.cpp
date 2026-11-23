#include "Animation/VansClothRenderBinding.h"
#include "VansDrawSubmission.h"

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
		const auto buffers = ProfileDrawPacketStep<Profile>("DrawPacketSample::GeometryParameters", [&]
		{
			const auto vertex = mesh.GetVertexBufferParameter();
			const auto index = mesh.GetIndexBufferParameter();
			return std::make_pair(vertex, index);
		});
		ProfileDrawPacketStep<Profile>("DrawPacketSample::ResetAndCopyBindings", [&]
		{
			packet.Reset();
			packet.pipeline = pipeline->GetNativePipeline();
			packet.pipelineLayout = pipeline->GetNativePipelineLayout();
			packet.descriptorSets = sets;
		});
		const auto& vertex = buffers.first;
		const auto& index = buffers.second;
		packet.geometry = {vertex.Buffer,vertex.MemoryOffset,index.Buffer,index.MemoryOffset,index.IndexType,mesh.GetIndexCount(),0,0};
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

	bool RequiresGlobalMaterialIndex(VansGraphics::VansMaterialType materialType)
	{
		using namespace VansGraphics;
		switch (materialType)
		{
		case VAN_HAIR:
        case VAN_PBR:
		case VAN_COAT:
		case VAN_SKIN:
		case VAN_CLOTH:
		case VAN_SUBSURFACE:
		case VAN_EMISSIVE:
		case VAN_PBR_EMISSIVE:
		case VAN_DECAL:
		case VAN_CUSTOM_SHADER:
		case VAN_PBR_TRANSMISSION:
			return true;
		default:
			return false;
		}
	}

	bool StateLess(
		const VansGraphics::VansDrawPacket& lhs,
		const VansGraphics::VansDrawPacket& rhs,
		bool compareDepth)
	{
		if (lhs.orderGroup != rhs.orderGroup)
			return lhs.orderGroup < rhs.orderGroup;
		if (lhs.pipelineHash != rhs.pipelineHash)
			return lhs.pipelineHash < rhs.pipelineHash;
		if (lhs.pipeline != rhs.pipeline)
			return std::less<VkPipeline>{}(lhs.pipeline, rhs.pipeline);
		if (lhs.pipelineLayout != rhs.pipelineLayout)
			return std::less<VkPipelineLayout>{}(lhs.pipelineLayout, rhs.pipelineLayout);
		if (lhs.descriptorHash != rhs.descriptorHash)
			return lhs.descriptorHash < rhs.descriptorHash;
		if (lhs.descriptorSets != rhs.descriptorSets)
			return DescriptorSetsLess(lhs.descriptorSets, rhs.descriptorSets);
		if (!(lhs.geometry == rhs.geometry))
			return GeometryLess(lhs.geometry, rhs.geometry);
		if (compareDepth && lhs.cameraDepth != rhs.cameraDepth)
			return lhs.cameraDepth < rhs.cameraDepth;
		return lhs.stableOrder < rhs.stableOrder;
	}
}

bool VansGraphics::VansGeometryKey::operator==(const VansGeometryKey& rhs) const
{
	return vertexBuffer == rhs.vertexBuffer
		&& vertexOffset == rhs.vertexOffset
		&& indexBuffer == rhs.indexBuffer
		&& indexOffset == rhs.indexOffset
		&& indexType == rhs.indexType
		&& indexCount == rhs.indexCount
		&& firstIndex == rhs.firstIndex
		&& vertexBase == rhs.vertexBase;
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
	if (materialIndex < 0 && RequiresGlobalMaterialIndex(node.m_Material->m_MaterialType))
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
	auto& order = (sortCache ? *sortCache : submission.m_SortCache).m_Order;
	bool reusable = order.size() == packets.size();
	{
		VANS_PROFILE_SCOPE("DrawSubmission::ValidateOrder", Vans::ProfileCategory::CommandRecord);
		// Reject a rotated/replaced state-group order before walking a long
		// still-sorted prefix. Passing this check never replaces full validation.
		if (reusable)
			reusable = less(packets[order.front()], packets[order.back()]);
		for (std::size_t i = 1; reusable && i < order.size(); ++i)
			// Require strict order. Equal keys must keep the original std::sort
			// behavior instead of acquiring an order from a previous frame/view.
			reusable = less(packets[order[i - 1]], packets[order[i]]);
	}
	if (!reusable)
	{
		VANS_PROFILE_SCOPE("DrawSubmission::Sort", Vans::ProfileCategory::CommandRecord);
		order.resize(packets.size());
		std::iota(order.begin(), order.end(), std::size_t{0});
		std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
		{
			return less(packets[a], packets[b]);
		});
		for (std::size_t i = 1; i < order.size(); ++i)
		{
			if (!less(packets[order[i - 1]], packets[order[i]]))
			{
				std::sort(packets.begin(), packets.end(), less);
				order.clear();
				return;
			}
		}
	}
	VANS_PROFILE_SCOPE("DrawSubmission::ApplyOrder", Vans::ProfileCategory::CommandRecord);
	auto& scratch = submission.m_SortScratch;
	scratch.resize(packets.size());
	for (std::size_t i = 0; i < order.size(); ++i)
		scratch[i] = std::move(packets[order[i]]);
	packets.swap(scratch);
}

bool VansGraphics::VansDrawSubmission::MaterializeShadowPackets(const VansPreparedShadowDraw& prepared,
    VansShadowPacketMaterialization mode, std::int32_t view, VansDrawSubmissionList& submission)
{
    if (!prepared.ready)
    {
        submission.Clear();
        return false;
    }
    bool valid = true;
    {
        VansDrawPacketWriter writer(submission);
        for (const auto& source : prepared.sources)
        {
            if (mode == VansShadowPacketMaterialization::DynamicOnly && source.isStatic) continue;
            const auto* packet = prepared.Resolve(source);
            if (!packet) { valid = false; break; }
            writer.AppendReused(*packet, view);
            submission.packets[writer.Count() - 1].isStaticShadowCaster = source.isStatic;
        }
    }
    if (!valid) submission.Clear();
    return valid;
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

template<bool Observe>
void VansGraphics::VansDrawSubmission::RecordBatchesImpl(VansVKCommandBuffer& commandBuffer,
    const VansDrawSubmissionList& submission,const std::vector<VansDrawBatch>& batches,
    std::size_t batchBegin,std::size_t batchEnd,const VansDrawBatchObserver* observer)
{
#ifdef _DEBUG
	assert(g_CurrentFramePhase == VansFramePhase::GPURecord ||
		g_CurrentFramePhase == VansFramePhase::ParallelGPURecord);
#endif
	const std::size_t clampedEnd = (std::min)(batchEnd, batches.size());
	VkBuffer boundVertex=VK_NULL_HANDLE,boundIndex=VK_NULL_HANDLE;
	VkDeviceSize boundVertexOffset=0u,boundIndexOffset=0u;
	VkIndexType boundIndexType=VK_INDEX_TYPE_UINT32;
	VkPipeline boundPipeline=VK_NULL_HANDLE;
	VkPipelineLayout boundPipelineLayout=VK_NULL_HANDLE,boundDescriptorLayout=VK_NULL_HANDLE;
	const std::vector<VkDescriptorSet>* boundDescriptors=nullptr;
	for (std::size_t batchIndex = batchBegin; batchIndex < clampedEnd; ++batchIndex)
	{
		const VansDrawBatch& batch = batches[batchIndex];
		if (!IsBatchRecordable(submission, batch)) continue;
		const VansDrawPacket& packet = submission.packets[batch.packetIndex];
        if constexpr (Observe) observer->beforeBatch(observer->context, batchIndex);
		if(boundVertex!=packet.geometry.vertexBuffer || boundVertexOffset!=packet.geometry.vertexOffset)
		{
			commandBuffer.BindVertexBuffers(0, 1, &packet.geometry.vertexBuffer, &packet.geometry.vertexOffset);
			boundVertex=packet.geometry.vertexBuffer;boundVertexOffset=packet.geometry.vertexOffset;
		}
		if(boundIndex!=packet.geometry.indexBuffer || boundIndexOffset!=packet.geometry.indexOffset || boundIndexType!=packet.geometry.indexType)
		{
			commandBuffer.BindIndexBuffer(packet.geometry.indexBuffer,packet.geometry.indexOffset,packet.geometry.indexType);
			boundIndex=packet.geometry.indexBuffer;boundIndexOffset=packet.geometry.indexOffset;boundIndexType=packet.geometry.indexType;
		}
		if(boundPipeline!=packet.pipeline || boundPipelineLayout!=packet.pipelineLayout)
		{
			commandBuffer.BindGraphicsPipeline(packet.pipeline, packet.pipelineLayout);
			boundPipeline=packet.pipeline;boundPipelineLayout=packet.pipelineLayout;
		}
		if(boundDescriptorLayout!=packet.pipelineLayout || !boundDescriptors || *boundDescriptors!=packet.descriptorSets)
		{
			commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,packet.pipelineLayout,0,packet.descriptorSets,{});
			boundDescriptorLayout=packet.pipelineLayout;boundDescriptors=&packet.descriptorSets;
		}
		commandBuffer.DrawIndexed(
			packet.geometry.indexCount,
			batch.instanceCount,
			packet.geometry.firstIndex,
			packet.geometry.vertexBase,
			batch.firstInstance);
	}
}


void VansGraphics::VansDrawSubmission::RecordBatches(VansVKCommandBuffer& commandBuffer,
    const VansDrawSubmissionList& submission,const std::vector<VansDrawBatch>& batches,
    std::size_t batchBegin,std::size_t batchEnd,const VansDrawBatchObserver* observer)
{
    if (observer && observer->beforeBatch)
        RecordBatchesImpl<true>(commandBuffer,submission,batches,batchBegin,batchEnd,observer);
    else
        RecordBatchesImpl<false>(commandBuffer,submission,batches,batchBegin,batchEnd,nullptr);
}
