#include "../VulkanCore/VansTexture.h"
#include "VansVegetationSystem.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VansMaterial.h"
#include "../VansShaderManager.h"
#include "../BRDFData/VansLightFrameTypes.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../../Util/VansLog.h"
#include <glm/gtc/matrix_transform.hpp>
#include <random>
#include <cmath>
#include <numeric>
#include <algorithm>
#include <functional>
#include <unordered_map>
#include <stdexcept>
#include <limits>
#include <cstring>

using namespace VansGraphics;

namespace
{
    constexpr uint32_t ReflectionTreeChunk = 64;

    bool TreeShadowBoundsIntersect(const VansRenderAABB& bounds, const VansRenderClipFrustum& frustum)
    {
        if (!bounds.IsValid()) return false;
        // 对应 TreeCull 每个实例球体的 1% 加 1 cm 安全边界。
        const glm::vec3 margin = (bounds.max - bounds.min) * .005f + .01f;
        return frustum.IntersectsAABB(bounds.min - margin, bounds.max + margin);
    }

	bool SupportsTreeMaterial(const VansMaterial* material)
	{
		if (!material)
			return false;

		switch (material->m_MaterialType)
		{
		case VansMaterialType::VAN_PBR:
		case VansMaterialType::VAN_EMISSIVE:
		case VansMaterialType::VAN_PBR_EMISSIVE:
		case VansMaterialType::VAN_DECAL:
		case VansMaterialType::VAN_SUBSURFACE:
		case VansMaterialType::VAN_CUSTOM_SHADER:
			return true;
		default:
			return false;
		}
	}

	int ResolveTreeMaterialIndex(const VansMaterial* material)
	{
		return SupportsTreeMaterial(material) ? material->GetGlobalMaterialIndex() : -1;
	}
}

// ============================================================================
// Destructor
// ============================================================================
VansVegetationSystem::~VansVegetationSystem()
{
	// Buffers are cleaned up via Cleanup() called explicitly with a VkDevice
}

// ============================================================================
// Init  - creates all GPU resources for the vegetation system
// ============================================================================
void VansVegetationSystem::Init(VkDevice device, std::vector<GrassInstance> grass,
	std::vector<TreeInstanceGPU> trees, uint32_t boneCountPerInstance,
	std::vector<GrassInstanceRange> grassRanges)
{
	if (!grass.empty() && (boneCountPerInstance < 2 || boneCountPerInstance > 64 ||
		grass.size() > static_cast<size_t>(std::numeric_limits<int>::max()) / (sizeof(glm::mat4) * boneCountPerInstance * 2u) ||
		grass.size() > std::numeric_limits<uint32_t>::max() / m_SubBladeCount))
		throw std::invalid_argument("Vegetation batch exceeds bone/upload/indirect capacity.");
	m_Device = device;
	m_GrassInstancesCPU = std::move(grass);
	m_GrassStorageRanges = std::move(grassRanges);
	BuildGrassWorkgroups(static_cast<uint32_t>(m_GrassInstancesCPU.size()), m_GrassStorageRanges);
    m_TreeInstancesCPU = std::move(trees);
    m_WorldShadowBounds={};
    m_TreeMeshShadowBounds={};
    for (const auto& tree:m_TreeInstancesCPU)
    {
        const auto b=tree.staticBoundsSphere;
        m_WorldShadowBounds.min=glm::min(m_WorldShadowBounds.min,glm::vec3(b)-b.w);
        m_WorldShadowBounds.max=glm::max(m_WorldShadowBounds.max,glm::vec3(b)+b.w);
        const auto windBounds = tree.boundsSphere;
        m_TreeMeshShadowBounds.min = glm::min(m_TreeMeshShadowBounds.min, glm::vec3(windBounds) - windBounds.w);
        m_TreeMeshShadowBounds.max = glm::max(m_TreeMeshShadowBounds.max, glm::vec3(windBounds) + windBounds.w);
    }
    m_TreeMeshShadowBounds.min = glm::min(m_TreeMeshShadowBounds.min, m_WorldShadowBounds.min);
    m_TreeMeshShadowBounds.max = glm::max(m_TreeMeshShadowBounds.max, m_WorldShadowBounds.max);
	if (!m_TreeInstancesCPU.empty() && !m_TreeLodSettings)
		throw std::invalid_argument("Tree instances require explicit Plant LOD settings.");
	m_InstanceCount = static_cast<uint32_t>(m_GrassInstancesCPU.size());
	m_BoneCountPerInstance = boneCountPerInstance;
	if (m_InstanceCount > 0)
	{
		if (std::any_of(m_RenderConfigs.begin(), m_RenderConfigs.end(), [](const auto& part) { return part.proceduralBlade; }))
		{
			m_TemplateMesh = BuildGrassBladeMesh(device, boneCountPerInstance, m_BladeHeight, m_BladeWidthRoot).release();
			m_VertexCount = m_TemplateMesh->GetMeshVertexCount();
			m_IndexCount = m_TemplateMesh->GetIndexCount();
		}
		CreateInstanceBuffer(device);
		CreateBoneBuffer(device);
		CreateBoneMatrixBuffer(device);
		CreateGrassWorkBuffers(device);
		CreateLodFactorsBuffer(device);
		CreateScatterOffsetUBO(device);
        m_GrassLodCount=1;
        for(const auto& part:m_RenderConfigs)m_GrassLodCount=std::max(m_GrassLodCount,part.lod+1);
        if(m_GrassLodCount>3 || uint64_t(m_InstanceCount)*m_GrassLodCount*2>std::numeric_limits<uint32_t>::max())
            throw std::invalid_argument("Grass LOD visible-list capacity exceeded.");
		CreateCullBuffers(device);
		BindGrassPrograms();
		CreateDescriptorSets();
		BuildRenderConfigs();
	}
	if (!m_TreeInstancesCPU.empty())
	{
		BindTreePrograms();
		CreateTreeDescriptorSets();
		BuildTreeResources();
	}
	std::vector<GrassInstance>().swap(m_GrassInstancesCPU);
}

// ============================================================================
// CreateTemplateMesh  - grass blade quad-strip
//
// With default 6 bones (5 segments), we subdivide each segment into
// SUB_DIVS rows so that bone weight interpolation is smooth everywhere.
// Extra rows near the tip ensure no visible normal jump.
//
//        Tip
//         /\
//        /  \          - tip triangle
//      ──────          - sub-row N  (t close to 1.0)
//      |      |
//      ──────         ...intermediate sub-rows...
//      |      |
//      v0────v1        - sub-row 0 (root, t = 0)
// ============================================================================
std::unique_ptr<VansMesh> VansGraphics::BuildGrassBladeMesh(VkDevice device, uint32_t boneCount, float h, float w)
{
	const uint32_t segments = boneCount - 1; // 5 bone segments
	const uint32_t SUB_DIVS = 3;  // subdivisions per segment
	const uint32_t totalRows = segments * SUB_DIVS; // number of left/right pair rows

	std::vector<GrassVertex> vertices;
	vertices.reserve(totalRows * 2 + 1);

	// Raw position data for GenerateBoneWeights (x,y,z per vertex)
	std::vector<float> rawPositions;
	rawPositions.reserve((totalRows * 2 + 1) * 3);

	// Generate left/right pairs from root to just below tip
	for (uint32_t i = 0; i < totalRows; ++i)
	{
		float t = static_cast<float>(i) / static_cast<float>(totalRows);
		float y = t * h;
		float halfW = w * (1.0f - t) * 0.5f; // taper

		GrassVertex left = {};
		left.position = glm::vec3(-halfW, y, 0.0f);
		left.uv       = glm::vec2(0.0f, t);
		left.normal   = glm::vec3(0.0f, 0.0f, 1.0f);
		vertices.push_back(left);
		rawPositions.push_back(-halfW); rawPositions.push_back(y); rawPositions.push_back(0.0f);

		GrassVertex right = {};
		right.position = glm::vec3(halfW, y, 0.0f);
		right.uv       = glm::vec2(1.0f, t);
		right.normal   = glm::vec3(0.0f, 0.0f, 1.0f);
		vertices.push_back(right);
		rawPositions.push_back(halfW); rawPositions.push_back(y); rawPositions.push_back(0.0f);
	}

	// Tip vertex
	GrassVertex tip = {};
	tip.position = glm::vec3(0.0f, h, 0.0f);
	tip.uv       = glm::vec2(0.5f, 1.0f);
	tip.normal   = glm::vec3(0.0f, 0.0f, 1.0f);
	vertices.push_back(tip);
	rawPositions.push_back(0.0f); rawPositions.push_back(h); rawPositions.push_back(0.0f);

	const auto vertexCount = static_cast<uint32_t>(vertices.size());

	// Indices: quads (2 triangles each) for all adjacent rows + tip triangles
	std::vector<uint32_t> indices;
	for (uint32_t i = 0; i < totalRows - 1; ++i)
	{
		uint32_t bl = i * 2;           // bottom-left
		uint32_t br = i * 2 + 1;       // bottom-right
		uint32_t tl = (i + 1) * 2;     // top-left
		uint32_t tr = (i + 1) * 2 + 1; // top-right

		// Quad as 2 triangles
		indices.push_back(bl); indices.push_back(br); indices.push_back(tr);
		indices.push_back(bl); indices.push_back(tr); indices.push_back(tl);
	}

	// Tip triangle
	uint32_t lastLeft  = (totalRows - 1) * 2;
	uint32_t lastRight = (totalRows - 1) * 2 + 1;
	uint32_t tipIdx    = vertexCount - 1;
	indices.push_back(lastLeft);  indices.push_back(lastRight); indices.push_back(tipIdx);

	const auto indexCount = static_cast<uint32_t>(indices.size());

	// GrassVertex、Grass.vert 与标准导入 Mesh 使用相同的顶点语义顺序。
	//   loc 0: vec3 position
	//   loc 1: vec2 uv
	//   loc 2: vec3 normal
	std::vector<VkVertexInputBindingDescription> bindings = {
		{ 0, static_cast<uint32_t>(sizeof(GrassVertex)), VK_VERTEX_INPUT_RATE_VERTEX }
	};
	std::vector<VkVertexInputAttributeDescription> attribs = {
		{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(GrassVertex, position)) },
		{ 1, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<uint32_t>(offsetof(GrassVertex, uv)) },
		{ 2, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(GrassVertex, normal)) },
	};

	// Build a real VansMesh from the generated data
	auto mesh = std::make_unique<VansMesh>(/*needCPUData=*/true);
	mesh->InitFromRawData(
		device,
		vertices.data(), vertexCount, static_cast<uint32_t>(sizeof(GrassVertex)),
		indices.data(), indexCount,
		bindings, attribs,
		rawPositions);
	return mesh;
}

// 只上传 PCG 的确定结果，渲染层不拥有 Mask 或随机摆放规则。
void VansVegetationSystem::CreateInstanceBuffer(VkDevice device)
{
	const VkDeviceSize bytes = sizeof(GrassInstance) * m_GrassInstancesCPU.size();
	if (!m_InstanceBuffer.CreatVulkanBuffer(device, bytes, VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
		!m_InstanceBuffer.SetBufferData(m_GrassInstancesCPU.data(), 0, bytes))
		throw std::runtime_error("Grass instance allocation or upload failed.");
}

// ============================================================================
// CreateBoneBuffer  - initialise rest-pose bones for all instances
// ============================================================================
void VansVegetationSystem::CreateBoneBuffer(VkDevice device)
{
	uint32_t totalBones = m_InstanceCount * m_BoneCountPerInstance;
	std::vector<GrassBone> bones(totalBones);
	for (const auto& range : m_GrassStorageRanges)
		InitializeGrassBones(bones.data() + range.baseInstance * m_BoneCountPerInstance,
			m_GrassInstancesCPU.data() + range.baseInstance, range.instanceCount, range.capacity);

	VkDeviceSize bufferSize = sizeof(GrassBone) * std::max(totalBones, 1u);
	if (!m_BoneBuffer.CreatVulkanBuffer(device, bufferSize, VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
		!m_BoneBuffer.SetBufferData(bones.data(), 0, sizeof(GrassBone) * totalBones))
		throw std::runtime_error("Grass bone allocation or upload failed.");
}

void VansVegetationSystem::InitializeGrassBones(GrassBone* bones, const GrassInstance* instances,
	uint32_t count, uint32_t stride) const
{
	for (uint32_t local = 0; local < count; ++local)
		BuildGrassRestBones(bones + local, stride, instances[local], m_BoneCountPerInstance,
			m_BladeHeight, m_InitLeanDeviation, m_RestTipBendDegrees, m_RestRootBendDegrees);
}

void VansGraphics::BuildGrassRestBones(GrassBone* bones, uint32_t stride, const GrassInstance& instance,
	uint32_t boneCount, float bladeHeight, float leanDeviation, float tipBend, float rootBend)
{
	constexpr float twoPi = 6.28318530718f;
	const float segments = float(boneCount - 1);
	const float segmentLength = (bladeHeight / segments) * glm::length(glm::vec3(instance.modelMatrix[1]));
	const auto up = glm::normalize(glm::vec3(instance.modelMatrix[1]));
	const auto axisX = glm::normalize(glm::vec3(instance.modelMatrix[0]));
	const float rotation = float(instance.randomSeed) / float(UINT32_MAX) * twoPi;
	const float angle = (rotation / twoPi * 2.0f - 1.0f) * leanDeviation;
	glm::vec3 lean(cosf(angle), 0.0f, sinf(angle));
	lean -= up * glm::dot(lean, up);
	lean = glm::length(lean) > 0.0001f ? glm::normalize(lean) : glm::normalize(axisX - up * glm::dot(axisX, up));
	auto position = glm::vec3(instance.modelMatrix[3]);
	for (uint32_t bone = 0; bone < boneCount; ++bone)
	{
		const float tilt = bone == 0 ? glm::radians(rootBend) : glm::radians(tipBend) * (float(bone) / segments);
		const auto offset = glm::normalize(up * cosf(tilt) + lean * sinf(tilt)) * segmentLength;
		if (bone != 0) position += offset;
		bones[bone * stride] = {glm::vec4(position, 1.0f), glm::vec4(position, 0.0f), glm::vec4(offset, 0.0f)};
	}
}

// ============================================================================
// CreateBoneMatrixBuffer - current and previous draw matrices
// ============================================================================
void VansVegetationSystem::CreateBoneMatrixBuffer(VkDevice device)
{
	uint32_t totalMatrices = m_InstanceCount * m_BoneCountPerInstance;
	VkDeviceSize bufferSize = sizeof(glm::mat4) * std::max(totalMatrices * 2u, 2u);

	// Pre-fill with identity matrices so that the first rendered frame (before the
	// first compute dispatch) shows blades in rest-pose instead of at position (0,0,0).
	std::vector<glm::mat4> identities(totalMatrices * 2u, glm::mat4(1.0f));

	if (!m_BoneMatrixBuffer.CreatVulkanBuffer(device, bufferSize, VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
		!m_BoneMatrixBuffer.SetBufferData(identities.data(), 0, sizeof(glm::mat4) * totalMatrices * 2u))
		throw std::runtime_error("Grass matrix allocation or upload failed.");
}

// (CreateSkinnedBuffers and CreateIndirectDrawBuffer removed  - skinning
//  moved to vertex shader; indirect draw buffers are per-config now.)

void VansVegetationSystem::CreateGrassWorkBuffers(VkDevice device)
{
	const VkDeviceSize bytes = sizeof(GrassWorkgroupGPU) *
		std::max<uint64_t>((uint64_t(m_InstanceCount) + GrassWorkgroupWidth - 1u) / GrassWorkgroupWidth, 1u);
	for (uint32_t slot = 0; slot < m_GrassWorkBuffers.size(); ++slot)
	{
		if (!m_GrassWorkBuffers[slot].CreatVulkanBuffer(device, bytes, VK_FORMAT_R32_UINT,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
			throw std::runtime_error("Grass workgroup buffer allocation failed.");
		SetGrassWorkRanges(slot, m_GrassStorageRanges);
	}
}

void VansVegetationSystem::SetGrassWorkRanges(uint32_t frameSlot,
	const std::vector<GrassInstanceRange>& ranges)
{
	const auto& previous = m_GrassWorkRanges.at(frameSlot);
	if (previous.size() == ranges.size() && std::equal(previous.begin(), previous.end(), ranges.begin(),
		[](const auto& a, const auto& b) { return a.baseInstance == b.baseInstance &&
			a.instanceCount == b.instanceCount && a.capacity == b.capacity; })) return;
	const auto groups = BuildGrassWorkgroups(m_InstanceCount, ranges);
	auto& buffer = m_GrassWorkBuffers.at(frameSlot);
	const auto bytes = groups.size() * sizeof(GrassWorkgroupGPU);
	if (bytes > buffer.GetBufferSize())
		throw std::invalid_argument("Grass workgroup table exceeds its allocated capacity.");
	if (!groups.empty() && !buffer.SetBufferData(groups.data(), 0, static_cast<int>(bytes)))
		throw std::runtime_error("Grass workgroup table upload failed.");
	m_GrassWorkgroupCounts.at(frameSlot) = static_cast<uint32_t>(groups.size());
	m_GrassWorkRanges.at(frameSlot) = ranges;
}

void VansVegetationSystem::PreserveGrassState(std::shared_ptr<VansVegetationSystem> source,
	std::vector<GrassStateTransfer> ranges)
{
	if (ranges.empty()) return;
	if (!source || source.get() == this || source->m_BoneCountPerInstance != m_BoneCountPerInstance)
		throw std::invalid_argument("Grass state transfer requires a compatible pool owner.");
	for (const auto& copy : ranges)
	{
		BuildGrassStateCopyRegions(source->m_InstanceCount, m_InstanceCount, m_BoneCountPerInstance,
			copy.source, copy.destination);
	}
	m_GrassStateSources.push_back({ std::move(source), std::move(ranges) });
	m_GrassStateTransferRecorded = false;
	m_GrassStateTransferAccepted = false;
}

VansVegetationSystem::GrassPageUploads VansVegetationSystem::PrepareGrassPageUpdates(
	const std::vector<GrassPageUpdate>& pages) const
{
	if (pages.empty()) return {};
	std::vector<GrassInstanceRange> ranges;
	for (const auto& page : pages)
	{
		if (page.instances.size() != page.range.instanceCount || page.instances.empty())
			throw std::invalid_argument("Grass page upload requires its complete accepted instance data.");
		ranges.push_back(page.range);
	}
	BuildGrassWorkgroups(m_InstanceCount, ranges);
	auto upload = std::shared_ptr<GrassPageUpload>(new GrassPageUpload,
		[device = m_Device](GrassPageUpload* value) mutable
		{ value->staging.DestroyVulkanBuffer(device); delete value; });
	std::vector<uint8_t> bytes;
	for (const auto& page : pages)
	{
		const auto layout = BuildGrassPageUploadLayout(m_InstanceCount, m_BoneCountPerInstance, page.range);
		const auto base = bytes.size();
		if (layout.byteCount > std::numeric_limits<size_t>::max() - base)
			throw std::invalid_argument("Grass page staging exceeds CPU address capacity.");
		bytes.resize(base + static_cast<size_t>(layout.byteCount));
		std::memcpy(bytes.data() + base, page.instances.data(), page.instances.size() * sizeof(GrassInstance));
		std::vector<GrassBone> bones(page.instances.size() * m_BoneCountPerInstance);
		InitializeGrassBones(bones.data(), page.instances.data(), page.range.instanceCount, page.range.instanceCount);
		std::memcpy(bytes.data() + base + layout.boneOffset, bones.data(), bones.size() * sizeof(GrassBone));
		const std::vector<glm::mat4> matrices(page.instances.size() * m_BoneCountPerInstance * 2u, glm::mat4(1));
		std::memcpy(bytes.data() + base + layout.matrixOffset, matrices.data(), matrices.size() * sizeof(glm::mat4));
		// LOD starts at zero; cull/sim establish the new page's first frame value.
		for (auto region : layout.regions)
		{
			region.sourceOffset += base;
			upload->regions.push_back(region);
		}
	}
	VkDevice device = m_Device;
	if (!upload->staging.CreatVulkanBuffer(device, bytes.size(), VK_FORMAT_R32_UINT,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
		!upload->staging.SetBufferData(bytes.data(), 0, bytes.size()))
		throw std::runtime_error("Grass page staging allocation or upload failed.");
	GrassPageUploads result;
	result.push_back(std::move(upload));
	return result;
}

void VansVegetationSystem::CommitGrassPageUpdates(GrassPageUploads&& uploads) noexcept
{
	m_GrassPageUploads.splice(m_GrassPageUploads.end(), uploads);
}

void VansVegetationSystem::RecordGrassStateTransfer(VansVKCommandBuffer& command)
{
	if (!HasGrassStateTransfer()) return;
	// Several authoring updates can replace the same pool before the next submit.
	// Preserve that ordered copy chain instead of reading uninitialised new state.
	for (const auto& group : m_GrassStateSources) group.owner->RecordGrassStateTransfer(command);
	VkMemoryBarrier preceding{};
	preceding.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	preceding.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
	preceding.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
	command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, { preceding });
	if (!m_GrassStateTransferRecorded)
	for (const auto& group : m_GrassStateSources)
	{
		const auto& source = *group.owner;
		for (const auto& copy : group.ranges)
		{
			for (const auto& region : BuildGrassStateCopyRegions(source.m_InstanceCount, m_InstanceCount,
				m_BoneCountPerInstance, copy.source, copy.destination))
			{
				const auto buffer = region.buffer;
				const auto& from = buffer == GrassStateBuffer::Bones ? source.m_BoneBuffer :
					buffer == GrassStateBuffer::Matrices ? source.m_BoneMatrixBuffer : source.m_LodFactorsBuffer;
				const auto& to = buffer == GrassStateBuffer::Bones ? m_BoneBuffer :
					buffer == GrassStateBuffer::Matrices ? m_BoneMatrixBuffer : m_LodFactorsBuffer;
				const VkDeviceSize stride = buffer == GrassStateBuffer::Bones ? sizeof(GrassBone) :
					buffer == GrassStateBuffer::Matrices ? sizeof(glm::mat4) : sizeof(float);
				command.CopyBuffer(from.GetNativeBuffer(), to.GetNativeBuffer(), region.sourceElement * stride,
					region.destinationElement * stride, region.elementCount * stride);
			}
		}
	}
	m_GrassStateTransferRecorded = true;
	for (const auto& upload : m_GrassPageUploads)
	{
		if (upload->recorded) continue;
		// Ordered authoring changes may overwrite the same page before a submit;
		// migration must finish before new-page initialisation replaces its state.
		VkMemoryBarrier ordered{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		ordered.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		ordered.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {ordered});
		for (const auto& region : upload->regions)
		{
			const auto& destination = region.buffer == GrassStateBuffer::Instances ? m_InstanceBuffer :
				region.buffer == GrassStateBuffer::Bones ? m_BoneBuffer :
				region.buffer == GrassStateBuffer::Matrices ? m_BoneMatrixBuffer : m_LodFactorsBuffer;
			command.CopyBuffer(upload->staging.GetNativeBuffer(), destination.GetNativeBuffer(),
				region.sourceOffset, region.destinationOffset, region.byteCount);
		}
		upload->recorded = true;
	}
}

void VansVegetationSystem::RetireGrassStateTransfer(VansVKDevice& device)
{
	if (m_GrassStateTransferAccepted)
	{
		device.EnqueueDeferredDelete([sources = std::move(m_GrassStateSources)]() {});
		m_GrassStateSources.clear();
		m_GrassStateTransferRecorded = false;
		m_GrassStateTransferAccepted = false;
	}
	GrassPageUploads retired;
	for (auto it = m_GrassPageUploads.begin(); it != m_GrassPageUploads.end();)
	{
		auto current = it++;
		if ((*current)->accepted) retired.splice(retired.end(), m_GrassPageUploads, current);
	}
	if (!retired.empty()) device.EnqueueDeferredDelete([uploads = std::move(retired)]() {});
}

void VansVegetationSystem::ResolveGrassStateTransfer(bool submitted)
{
	if (!m_GrassStateTransferAccepted && !m_GrassStateSources.empty())
	{
		for (const auto& group : m_GrassStateSources) group.owner->ResolveGrassStateTransfer(submitted);
		if (submitted && m_GrassStateTransferRecorded) m_GrassStateTransferAccepted = true;
		else if (!submitted) m_GrassStateTransferRecorded = false;
	}
	for (const auto& upload : m_GrassPageUploads)
		if (!upload->accepted)
		{
			if (submitted && upload->recorded) upload->accepted = true;
			else if (!submitted) upload->recorded = false;
		}
}

// ============================================================================
// CreateLodFactorsBuffer  - one float per instance, written by bone sim
// ============================================================================
void VansVegetationSystem::CreateLodFactorsBuffer(VkDevice device)
{
	VkDeviceSize bufferSize = sizeof(float) * std::max(m_InstanceCount, 1u);
	if (!m_LodFactorsBuffer.CreatVulkanBuffer(device, bufferSize, VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
		throw std::runtime_error("Grass LOD allocation failed.");
}

// ============================================================================
// CreateScatterOffsetUBO
//
// P6a 优化: 仅存 - m_SubBladeCount 个共享散布偏 - (vec4)，所有实例复用 -
// Sub-blade 0 = 零偏移（主根 -  1..N-1 = 随机 XZ 散布 -
// 相比原来 2M×10×16B = 320 MB  - SubBladeRoots SSBO，此 UBO  - ~160 字节 -
// Terrain Y 的采样移到了顶点着色器中执行 -
// ============================================================================
std::array<glm::vec4, 32> VansGraphics::BuildGrassScatterOffsets(
	uint32_t count, uint32_t seed, float radiusMin, float radiusMax)
{
	std::array<glm::vec4, 32> offsets;
	offsets.fill(glm::vec4(0.0f));
	std::mt19937 rngTuft(seed);
	std::uniform_real_distribution<float> radiusDist(radiusMin, radiusMax);
	std::uniform_real_distribution<float> angleDist(0.0f, 6.28318530718f);

	for (uint32_t s = 1; s < count; ++s)
	{
		float r   = radiusDist(rngTuft);
		float ang = angleDist(rngTuft);
		offsets[s] = glm::vec4(r * cosf(ang), 0.0f, r * sinf(ang), 0.0f);
	}
	return offsets;
}

void VansVegetationSystem::CreateScatterOffsetUBO(VkDevice device)
{
	const auto offsets = BuildGrassScatterOffsets(m_SubBladeCount, m_SubBladeScatterSeed,
		m_SubBladeScatterRadiusMin, m_SubBladeScatterRadiusMax);
	VkDeviceSize bufferSize = sizeof(glm::vec4) * m_SubBladeCount;
	m_ScatterOffsetUBO.CreatVulkanBuffer(device, bufferSize, VK_FORMAT_R32G32B32A32_SFLOAT,
		VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	m_ScatterOffsetUBO.SetBufferData(offsets.data(), 0, static_cast<int>(bufferSize));

	VANS_LOG("[VegetationSystem] Scatter offset UBO: " << m_SubBladeCount
		<< " sub-blade offsets (" << bufferSize << " bytes)");
}

// ============================================================================
// CreateCullBuffers  - P0: GPU frustum + distance cull buffers
//
// VisibilityBuffer    : uint per instance (1=visible, 0=culled), device local
// VisibleCountBuffer  : 主画面、阴影各一个计数器，在 GPU 命令流内清零
// VisibleIndexBuffer  : compact list of visible instance indices, device local
// ============================================================================
void VansVegetationSystem::CreateCullBuffers(VkDevice device)
{
	// Visibility flags  - one uint per instance
	VkDeviceSize visFlagSize = sizeof(uint32_t) * std::max(m_InstanceCount, 1u);
	if (!m_VisibilityBuffer.CreatVulkanBuffer(device, visFlagSize, VK_FORMAT_R32_UINT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
		throw std::runtime_error("Grass visibility buffer allocation failed.");

	// 两个计数器分别驱动主画面与仅按距离筛选的阴影；每帧在 GPU 上清零。
	// TRANSFER_SRC 用于 GPU  - CopyBuffer  - indirect draw buffer  - instanceCount 字段
	VkDeviceSize countSize = sizeof(uint32_t) * 2 * m_GrassLodCount;
	if (!m_VisibleCountBuffer.CreatVulkanBuffer(device, countSize, VK_FORMAT_R32_UINT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
		throw std::runtime_error("Grass visible-count buffer allocation failed.");

	// Visible index list  - uint per instance (worst case all visible)
	VkDeviceSize idxSize = sizeof(uint32_t) * std::max(m_InstanceCount, 1u) * m_GrassLodCount * (m_CastShadows ? 2u : 1u);
	if (!m_VisibleIndexBuffer.CreatVulkanBuffer(device, idxSize, VK_FORMAT_R32_UINT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
		throw std::runtime_error("Grass visible-index buffer allocation failed.");

	VANS_LOG("[VegetationSystem] Cull buffers created: visibility=" << visFlagSize
		<< "B, visibleIdx=" << idxSize << "B (" << m_InstanceCount << " instances)");
}

// ============================================================================
// Resolve the grass programs when a batch is initialized
// ============================================================================
void VansVegetationSystem::BindGrassPrograms()
{
	const auto& programs = VansShaderManager::Get();
	m_BoneSimShader = programs.FindComputeShader("GrassBoneSim");
	m_CullShader = programs.FindComputeShader("GrassCull");
	m_CullNoHiZShader = programs.FindComputeShader("GrassCullNoHiZ");
	m_GrassShadowShader = programs.FindGraphicsShader("GrassShadow");
	m_GrassGBufferShader = programs.FindGraphicsShader("GrassGBuffer");
	m_GrassDepthShader = programs.FindGraphicsShader("GrassDepth");
	m_GrassVisibleShader = programs.FindGraphicsShader("GrassVisible");
	if (m_GrassGBufferShader && (!m_GrassDepthShader || !m_GrassVisibleShader))
		throw std::invalid_argument("Grass depth and visible programs are unavailable.");
	if (m_CastShadows && !m_GrassShadowShader)
		throw std::invalid_argument("Grass shadow shaders are unavailable.");
	if (!m_BoneSimShader || !m_CullShader || !m_CullNoHiZShader)
		throw std::invalid_argument("Grass simulation or culling shader is unavailable.");
}

void VansVegetationSystem::BindTreePrograms()
{
	const auto& programs = VansShaderManager::Get();
	m_TreeGBufferShader = programs.FindGraphicsShader("TreeGBuffer");
    m_TreeBillboardShader=programs.FindGraphicsShader("TreeBillboard");
	m_TreeShadowShader = programs.FindGraphicsShader("TreeShadow");
    if (m_CastShadows)
    {
        m_TreeBillboardShadowShader = programs.FindGraphicsShader("TreeBillboardShadow");
        if (!m_TreeBillboardShadowShader)
            throw std::runtime_error("Tree billboard shadow shader unavailable.");
    }
	m_TreeCullShader = programs.FindComputeShader("TreeCull");
	m_TreeCullNoHiZShader = programs.FindComputeShader("TreeCullNoHiZ");
	if (!m_TreeGBufferShader)
		VANS_LOG_WARN("[VegetationSystem] TreeGBuffer shader not found.");
	if (!m_TreeShadowShader)
		VANS_LOG_WARN("[VegetationSystem] TreeShadow shader not found.");
	if (!m_TreeCullShader || !m_TreeCullNoHiZShader)
		throw std::invalid_argument("Tree culling shader is unavailable.");
}

// ============================================================================
// CreateDescriptorSets
// ============================================================================
void VansVegetationSystem::CreateDescriptorSets()
{
	VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationBoneSim(m_BoneSimLayout, m_BoneSimDescSets,
		VansCommandRecordingConfig::MaximumFramesInFlight);

	// Draw layout is created here; actual per-config descriptor sets are
	// allocated later in BuildRenderConfigs().
	{
		std::vector<VkDescriptorSet> unused;
		VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationDraw(m_VegDrawLayout, unused, 0);
		// We only need the layout handle; per-config sets are allocated individually.
	}

	// P0: Cull descriptor set (set=1 in GrassCull.comp)
	VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationCull(m_CullLayout, m_CullDescSets,
		VansCommandRecordingConfig::MaximumFramesInFlight);

	WriteBoneSimDescriptors();
	WriteCullDescriptors();
}

void VansVegetationSystem::CreateTreeDescriptorSets()
{
	std::vector<VkDescriptorSet> unused;
	VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeDraw(m_TreeDrawLayout, unused, 0);
	VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeCull(m_TreeCullLayout, m_TreeCullDescSets,
		VansCommandRecordingConfig::MaximumFramesInFlight);
}

void VansVegetationSystem::WriteBoneSimDescriptors()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->BeginDescriptorUpdate();
	for (uint32_t slot = 0; slot < m_BoneSimDescSets.size(); ++slot)
	{
		const VkDescriptorSet set = m_BoneSimDescSets[slot];

		descMgr->WriteBufferDescriptor(
			set, VEG_SIM_BINDING_INSTANCE_DATA,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_InstanceBuffer.GetNativeBuffer(), 0, m_InstanceBuffer.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(
			set, VEG_SIM_BINDING_BONE_DATA,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_BoneBuffer.GetNativeBuffer(), 0, m_BoneBuffer.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(
			set, VEG_SIM_BINDING_BONE_MATRICES,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_BoneMatrixBuffer.GetNativeBuffer(), 0, m_BoneMatrixBuffer.GetBufferSize() }});

		// Terrain heightmap (binding 3)  - always write a valid descriptor


		// LOD factors buffer (binding 4)
		descMgr->WriteBufferDescriptor(set, VEG_SIM_BINDING_LOD_FACTORS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_LodFactorsBuffer.GetNativeBuffer(), 0, m_LodFactorsBuffer.GetBufferSize() }});

		// P6a: Scatter offset UBO (binding 5)  -  - subBladeCount 个共享散布偏 -
		descMgr->WriteBufferDescriptor(set, VEG_SIM_BINDING_SCATTER_OFFSETS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ m_ScatterOffsetUBO.GetNativeBuffer(), 0, m_ScatterOffsetUBO.GetBufferSize() }});

		// Binding 6：读取本帧 cull 输出的可见性标记，用于跳过不可见草实例的模拟。
		descMgr->WriteBufferDescriptor(set, VEG_SIM_BINDING_VISIBILITY_FLAGS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_VisibilityBuffer.GetNativeBuffer(), 0, m_VisibilityBuffer.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(set, VEG_SIM_BINDING_WORKGROUPS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_GrassWorkBuffers[slot].GetNativeBuffer(), 0, m_GrassWorkBuffers[slot].GetBufferSize() }});
	}

	descMgr->CommitDescriptorUpdates();
}

// ============================================================================
// WriteCullDescriptors  - P0: bind cull buffers to cull descriptor set
// ============================================================================
void VansVegetationSystem::WriteCullDescriptors()
{
	if (m_CullDescSets.empty()) return;

	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->BeginDescriptorUpdate();
	for (uint32_t slot = 0; slot < m_CullDescSets.size(); ++slot)
	{
		const VkDescriptorSet set = m_CullDescSets[slot];

		// Binding 0: Instance data (read)
		descMgr->WriteBufferDescriptor(
			set, VEG_CULL_BINDING_INSTANCE_DATA,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_InstanceBuffer.GetNativeBuffer(), 0, m_InstanceBuffer.GetBufferSize() }});

		// Binding 1: Visibility flags (write)
		descMgr->WriteBufferDescriptor(
			set, VEG_CULL_BINDING_VISIBILITY,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_VisibilityBuffer.GetNativeBuffer(), 0, m_VisibilityBuffer.GetBufferSize() }});

		// Binding 2: Visible count (atomic counter)
		descMgr->WriteBufferDescriptor(
			set, VEG_CULL_BINDING_VISIBLE_COUNT,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_VisibleCountBuffer.GetNativeBuffer(), 0, m_VisibleCountBuffer.GetBufferSize() }});

		// Binding 3: Visible index list (write)
		descMgr->WriteBufferDescriptor(
			set, VEG_CULL_BINDING_VISIBLE_INDICES,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_VisibleIndexBuffer.GetNativeBuffer(), 0, m_VisibleIndexBuffer.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(set, VEG_CULL_BINDING_WORKGROUPS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_GrassWorkBuffers[slot].GetNativeBuffer(), 0, m_GrassWorkBuffers[slot].GetBufferSize() }});

		// Binding 4: Terrain heightmap  - 用于采样实例的实际地面高度，修正包围 - Y 位置


		// Binding 5: Hi-Z depth pyramid  - 用于保守遮挡剔除，判断实例是否被地形或建筑物遮挡
		// 注意: HZB 全程保持 VK_IMAGE_LAYOUT_GENERAL ( - HIZ compute  - STORAGE_IMAGE 写入) -
		//       必须与此 - descriptor 声明 - layout 一致，否则 Vulkan 采样结果未定义 -
		if (m_HiZEnabled && m_HiZView != VK_NULL_HANDLE && m_HiZSampler != VK_NULL_HANDLE)
		{
			descMgr->WriteImageDescriptor(
				set, VEG_CULL_BINDING_HIZ,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ m_HiZSampler, m_HiZView, VK_IMAGE_LAYOUT_GENERAL }});
		}
	}
	descMgr->CommitDescriptorUpdates();
}

// (WriteSkinningDescriptors removed  - skinning moved to vertex shader)

void VansVegetationSystem::WriteDrawDescriptors(GrassRenderConfigGPU& cfg)
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->BeginDescriptorUpdate();
	const VkDescriptorSet set = cfg.drawDescSet;

	// Binding 0: Bone matrices (compute output, VS reads)
	descMgr->WriteBufferDescriptor(set, VEG_DRAW_BINDING_BONE_MATRICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_BoneMatrixBuffer.GetNativeBuffer(), 0, m_BoneMatrixBuffer.GetBufferSize() }});

	// Binding 1: Bone weights (static, per-vertex)
	descMgr->WriteBufferDescriptor(set, VEG_DRAW_BINDING_BONE_WEIGHTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ cfg.boneWeightBuffer.GetNativeBuffer(), 0, cfg.boneWeightBuffer.GetBufferSize() }});

	// 一个批次的所有部件使用同一压缩列表，不再按材质拆分随机实例。
	descMgr->WriteBufferDescriptor(set, VEG_DRAW_BINDING_INSTANCE_REMAP,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_VisibleIndexBuffer.GetNativeBuffer(), 0, m_VisibleIndexBuffer.GetBufferSize() }});

	// Binding 3: P6a  - Scatter offset UBO (shared sub-blade XZ offsets)
	descMgr->WriteBufferDescriptor(set, VEG_DRAW_BINDING_SCATTER_OFFSETS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{{ m_ScatterOffsetUBO.GetNativeBuffer(), 0, m_ScatterOffsetUBO.GetBufferSize() }});

	// Binding 4: LOD factors
	descMgr->WriteBufferDescriptor(set, VEG_DRAW_BINDING_LOD_FACTORS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_LodFactorsBuffer.GetNativeBuffer(), 0, m_LodFactorsBuffer.GetBufferSize() }});

	// Binding 5: Instance data (positions, rotations, etc.)
	descMgr->WriteBufferDescriptor(set, VEG_DRAW_BINDING_INSTANCE_DATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_InstanceBuffer.GetNativeBuffer(), 0, m_InstanceBuffer.GetBufferSize() }});

	// Binding 6: P6a  - Terrain heightmap for VS sub-blade Y sampling


	descMgr->CommitDescriptorUpdates();
}

void VansVegetationSystem::WriteTreeCullDescriptors()
{
	if (m_TreeCullDescSets.empty() || !m_TreeEnabled)
		return;

	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->BeginDescriptorUpdate();
	for (uint32_t frameSlot = 0; frameSlot < m_TreeCullDescSets.size(); ++frameSlot)
	{
		const VkDescriptorSet set = m_TreeCullDescSets[frameSlot];
		const auto& frame = m_TreeFrames[frameSlot];
		descMgr->WriteBufferDescriptor(
			set, VEG_TREE_CULL_BINDING_INSTANCES,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_TreeInstanceBuffer.GetNativeBuffer(), 0, m_TreeInstanceBuffer.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(
			set, VEG_TREE_CULL_BINDING_VISIBLE_COUNTS,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ frame.visibleCounts.GetNativeBuffer(), 0, frame.visibleCounts.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(
			set, VEG_TREE_CULL_BINDING_VISIBLE_INDICES,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ frame.visibleIndices.GetNativeBuffer(), 0, frame.visibleIndices.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(
			set, VEG_TREE_CULL_BINDING_SPECIES_INFOS,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_TreeSpeciesInfoBuffer.GetNativeBuffer(), 0, m_TreeSpeciesInfoBuffer.GetBufferSize() }});
		descMgr->WriteBufferDescriptor(
			set, VEG_TREE_CULL_BINDING_LOD_STATE,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ m_TreeLodStateBuffer.GetNativeBuffer(), 0, m_TreeLodStateBuffer.GetBufferSize() }});

		if (m_HiZEnabled && m_HiZView != VK_NULL_HANDLE && m_HiZSampler != VK_NULL_HANDLE)
		{
			descMgr->WriteImageDescriptor(
				set, VEG_TREE_CULL_BINDING_HIZ,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{ m_HiZSampler, m_HiZView, VK_IMAGE_LAYOUT_GENERAL }});
		}
	}

	descMgr->CommitDescriptorUpdates();
}

void VansVegetationSystem::PrepareTreeTemporalView(VkImageView hints,uint64_t generation,uint32_t frameSlot)
{
    if(!m_TreeEnabled)return;
    if(!hints)throw std::invalid_argument("Tree temporal hints require the current GBuffer target.");
    auto* descriptors=VansVKDescriptorManager::GetInstance();descriptors->BeginDescriptorUpdate();
    for(auto& part:m_TreeDrawConfigsGPU)
    {
        if(part.temporalHintViews.at(frameSlot)==hints&&part.temporalHintGenerations.at(frameSlot)==generation)continue;
        descriptors->WriteImageDescriptor(part.drawDescSets.at(frameSlot),VEG_TREE_DRAW_BINDING_TEMPORAL_HINT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,hints,VK_IMAGE_LAYOUT_GENERAL}});
        part.temporalHintViews.at(frameSlot)=hints;part.temporalHintGenerations.at(frameSlot)=generation;
    }
    descriptors->CommitDescriptorUpdates();
}

void VansVegetationSystem::WriteTreeDrawDescriptors(TreeDrawConfigGPU& cfg, uint32_t frameSlot)
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->BeginDescriptorUpdate();

	descMgr->WriteBufferDescriptor(
		cfg.drawDescSets.at(frameSlot), VEG_TREE_DRAW_BINDING_INSTANCES,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_TreeInstanceBuffer.GetNativeBuffer(), 0, m_TreeInstanceBuffer.GetBufferSize() }});
	descMgr->WriteBufferDescriptor(
		cfg.drawDescSets.at(frameSlot), VEG_TREE_DRAW_BINDING_VISIBLE_INDICES,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_TreeFrames.at(frameSlot).visibleIndices.GetNativeBuffer(), 0,
			m_TreeFrames.at(frameSlot).visibleIndices.GetBufferSize() }});

    descMgr->WriteBufferDescriptor(cfg.drawDescSets.at(frameSlot),VEG_TREE_DRAW_BINDING_WIND_VERTICES,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{cfg.windVertexBuffer->GetNativeBuffer(),0,cfg.windVertexBuffer->GetBufferSize()}});
    descMgr->WriteBufferDescriptor(cfg.drawDescSets.at(frameSlot),VEG_TREE_DRAW_BINDING_WIND_POSES,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{m_TreeWindPoseBuffer.GetNativeBuffer(),0,m_TreeWindPoseBuffer.GetBufferSize()}});
    const auto& slots=m_TreeWindFrames.at(frameSlot).slotMap;
    descMgr->WriteBufferDescriptor(cfg.drawDescSets.at(frameSlot),VEG_TREE_DRAW_BINDING_WIND_SLOTS,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{slots.GetNativeBuffer(),0,slots.GetBufferSize()}});
    descMgr->WriteBufferDescriptor(cfg.drawDescSets.at(frameSlot),VEG_TREE_DRAW_BINDING_WIND_OWNERS,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{m_TreeWindOwnerBuffer.GetNativeBuffer(),0,m_TreeWindOwnerBuffer.GetBufferSize()}});
    descMgr->WriteBufferDescriptor(cfg.drawDescSets.at(frameSlot),VEG_TREE_DRAW_BINDING_LOD_STATE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{m_TreeLodStateBuffer.GetNativeBuffer(),0,m_TreeLodStateBuffer.GetBufferSize()}});
    if(cfg.partType==TreePartType::Billboard)
    {
        if(!cfg.visibilityPositive||!cfg.visibilityNegative)throw std::invalid_argument("Billboard visibility textures are required.");
        const auto bind=[&](uint32_t binding,VansTexture* texture){
            auto& image=texture->GetImage();
            descMgr->WriteImageDescriptor(cfg.drawDescSets.at(frameSlot),binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{image.GetSampler(),image.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        };
        bind(VEG_TREE_DRAW_BINDING_VISIBILITY_POSITIVE,cfg.visibilityPositive);
        bind(VEG_TREE_DRAW_BINDING_VISIBILITY_NEGATIVE,cfg.visibilityNegative);
    }
	descMgr->CommitDescriptorUpdates();
}

// ============================================================================
// Grass culling: GPU frustum + distance culling
//
// 1.  - visibleCount 重置 - 0
// 2. Dispatch GrassCull.comp  - 每线程判断一个实例是否可 -
//    每个可见实例 atomicAdd(visibleCount, subBladeCount)，结果即 - indirect instanceCount
// 3. Barrier: compute  - transfer
// 4. CopyBuffer: visibleCount  - 每个 config  - indirect draw buffer instanceCount 字段
// 5. Barrier: transfer  - draw indirect + vertex shader read
// ============================================================================
bool VansVegetationSystem::PrepareGrassCull(VansVKCommandBuffer& computeCmd)
{
	if (m_InstanceCount == 0) return false;
	if (!m_CullShader || m_CullDescSets.empty())
	{
		VANS_LOG_WARN("[VegetationSystem] CullPass skipped: cull shader or descriptor sets not ready.");
		return false;
	}
	// 在命令流中清零，避免 CPU 提前覆写仍被上一帧 GPU 使用的计数器。
	computeCmd.FillBuffer(m_VisibleCountBuffer.GetNativeBuffer(), 0, m_VisibleCountBuffer.GetBufferSize(), 0);
	return true;
}

void VansVegetationSystem::DispatchGrassCull(VansVKCommandBuffer& computeCmd, uint32_t frameSlot, bool producesHZB,
	const VansCameraDataGPU& camera)
{
	// ── Fill push constants ─────────────────────────────────────────
	GrassCullNoHiZPushConstants payload{};
	auto& cullPC = payload.cull;
	cullPC.cullDistance      = m_CullEnabled ? m_CullDistance : -1.0f;
	cullPC.grassHeight       = m_BladeHeight;
	cullPC.instanceCount     = m_InstanceCount;
	cullPC.scatterRadiusMax  = m_SubBladeScatterRadiusMax;
	// 每个可见实例 atomicAdd 此值， - visibleCount = 可见实例 - × subBladeCount
	cullPC.subBladeCount     = m_SubBladeCount;
	// Hi-Z 遮挡剔除参数
	cullPC.hizSampleBias     = m_HiZSampleBias;
	cullPC.hizMipCount       = static_cast<int>(m_HiZMipCount);
	cullPC.hizEnabled        = (producesHZB && m_HiZEnabled && m_HiZView && m_HiZSampler && m_HiZMipCount) ? 1 : 0;
	cullPC.shadowEnabled     = m_CastShadows ? 1u : 0u;
    cullPC.lodCount=m_GrassLodCount;
    cullPC.lodMidDistance=m_SubBladeLodMidDist;cullPC.lodFarDistance=m_SubBladeLodFarDist;

	// ── Ensure pipeline + dispatch ──────────────────────────────────
	// 仅关闭推送常量不能移除对未绑定图像的静态引用。无深度生产者时使用纯缓冲版本。
	auto& cull = cullPC.hizEnabled ? *m_CullShader : *m_CullNoHiZShader;
	const auto local = m_CullDescSets.at(frameSlot);
	if (cullPC.hizEnabled)
		computeCmd.EnsureComputeShader(cull, { m_GlobalDescSetLayout, m_CullLayout });
	else
	{
		payload.eyeXZ = { camera.cameraPosition.x, camera.cameraPosition.z };
		payload.unjitteredVP = camera.unjitteredViewProjectionMatrix;
		computeCmd.EnsureComputeShader(cull, { m_CullLayout });
	}

	const uint32_t groupCount = m_GrassWorkgroupCounts.at(frameSlot);
	for (uint32_t offset = 0; offset < groupCount;)
	{
		const uint32_t count = std::min(groupCount - offset, GrassDispatchGroupLimit);
		cullPC.workgroupOffset = offset;
		if (cullPC.hizEnabled)
			computeCmd.DispatchCompute(cull, count, 1, 1, { m_GlobalDescSet, local }, &cullPC, sizeof(cullPC));
		else
			computeCmd.DispatchCompute(cull, count, 1, 1, { local }, &payload, sizeof(payload));
		offset += count;
	}
}

void VansVegetationSystem::CopyGrassCullCounts(VansVKCommandBuffer& computeCmd)
{
		// ── CopyBuffer: visibleCount  - indirect buffer instanceCount (offset 4) ─
		// VkDrawIndexedIndirectCommand.instanceCount 位于结构体偏 - 4 字节 -
		for (auto& cfg : m_RenderConfigsGPU)
		{
			computeCmd.CopyBuffer(
				m_VisibleCountBuffer.GetNativeBuffer(),
				cfg.indirectDrawBuffer.GetNativeBuffer(),
				sizeof(uint32_t)*cfg.lod,
				offsetof(VkDrawIndexedIndirectCommand, instanceCount), // dst offset = 4
				sizeof(uint32_t));
			if (m_CastShadows && cfg.lod<2)
				computeCmd.CopyBuffer(m_VisibleCountBuffer.GetNativeBuffer(),
					cfg.shadowIndirectDrawBuffer.GetNativeBuffer(), sizeof(uint32_t)*(m_GrassLodCount+cfg.lod),
					offsetof(VkDrawIndexedIndirectCommand, instanceCount), sizeof(uint32_t));
		}
}

bool VansVegetationSystem::PrepareTreeCull(VansVKCommandBuffer& computeCmd, uint32_t frameSlot)
{
	if (!m_TreeEnabled || !m_TreeCullShader || m_TreeCullDescSets.empty())
		return false;
	auto& counts = m_TreeFrames.at(frameSlot).visibleCounts;
	computeCmd.FillBuffer(counts.GetNativeBuffer(), 0, counts.GetBufferSize(), 0);
	return true;
}

bool VansVegetationSystem::FarTreeShadowIntersects(const VansRenderClipFrustum& frustum) const
{
    return !m_CullEnabled || TreeShadowBoundsIntersect(m_WorldShadowBounds, frustum);
}

void VansVegetationSystem::DispatchTreeCull(VansVKCommandBuffer& computeCmd,
	const VansDirectionalLightGPU* light, uint32_t frameSlot, float renderDeltaSeconds, bool producesHZB)
{
	TreeCullPushConstants pc = {};
	pc.shadowDistance=m_CullDistance;
    pc.maximumRenderDistance=m_TreeMaximumRenderDistance;pc.billboardMaximumScreenHeight=240.f;
    pc.billboardRadiusRatio=m_TreeBillboardRadiusRatio;
    pc.renderDeltaSeconds=std::isfinite(renderDeltaSeconds)?std::max(0.f,renderDeltaSeconds):0.f;
    pc.cullingEnabled=m_CullEnabled?1u:0u;
	const auto& lodSettings=m_TreeLodSettings.value();
	pc.lodMidDistance=lodSettings.midDistance;pc.lodFarDistance=lodSettings.farDistance;pc.hysteresis=lodSettings.hysteresis;
	pc.instanceCount = static_cast<uint32_t>(m_TreeInstancesCPU.size());
	pc.lodCount = m_TreeLodCount;
	pc.hizEnabled = (producesHZB && m_HiZEnabled && m_HiZView && m_HiZSampler && m_HiZMipCount) ? 1u : 0u;
	pc.hizSampleBias = m_HiZSampleBias;
	pc.hizMipCount = static_cast<int>(m_HiZMipCount);
	pc.shadowCascadeCount = m_CastShadows ? MeshTreeShadowCascadeCount : 0u;
	pc.shadowViewValid = light ? 1u : 0u;
    if (light && m_TreeBillboardShadowShader)
    {
        for (uint32_t cascade = MeshTreeShadowCascadeCount; cascade < TreeShadowCascadeCount; ++cascade)
            if (FarTreeShadowIntersects(VansRenderClipFrustum(light->m_ShadowMatrix[cascade])))
                pc.farShadowCascadeMask |= 1u << cascade;
    }
	auto& cull = pc.hizEnabled ? *m_TreeCullShader : *m_TreeCullNoHiZShader;
	computeCmd.EnsureComputeShader(cull, { m_GlobalDescSetLayout, m_TreeCullLayout });
	uint32_t groupsX = (pc.instanceCount + 63u) / 64u;
	computeCmd.DispatchCompute(cull, groupsX, 1, 1,
		{ m_GlobalDescSet, m_TreeCullDescSets.at(frameSlot) }, &pc, sizeof(pc));
}

void VansVegetationSystem::CopyTreeCullCounts(VansVKCommandBuffer& computeCmd, uint32_t frameSlot)
{
	const auto& frame = m_TreeFrames.at(frameSlot);
	computeCmd.CopyBufferRegions(frame.visibleCounts.GetNativeBuffer(),
		frame.indirectDrawCommands.GetNativeBuffer(), m_TreeIndirectCountCopies);
}

// ============================================================================
// Update  - dispatches bone sim compute pass (skinning now in vertex shader)
// ============================================================================
void VansVegetationSystem::UpdateGrassSimulation(VansVKCommandBuffer& computeCmd, float deltaTime, float time, const Vans::VansWindSample& wind,
                                 bool useCullVisibilityMask,
                                 bool sameQueueGraphicsConsumer, uint32_t frameSlot)
{
	// 树木独立批次没有草骨骼资源，不参与草的模拟。
	if (m_InstanceCount == 0)
		return;
	if (!m_BoneSimShader || m_BoneSimDescSets.empty())
	{
		VANS_LOG_WARN("[VegetationSystem] Update skipped: shaders or descriptor sets not ready.");
		return;
	}
	// ── Pass 1: Bone Simulation ─────────────────────────────────────
	GrassSimPushConstants simPC = {};
	simPC.deltaTime     = deltaTime;
	simPC.time          = time;
    simPC.windSpeedMetersPerSecond = wind.speedMetersPerSecond;
    simPC.windDirX = wind.direction[0];
    simPC.windDirZ = wind.direction[2];
	simPC.stiffness     = m_SimStiffness;
	simPC.damping       = m_SimDamping;
	simPC.softness      = m_SimSoftness;
	simPC.lodFullDist        = m_SimLodFullDist;
	simPC.lodFadeDist        = m_SimLodFadeDist;
	simPC.subBladeCount      = static_cast<int>(m_SubBladeCount);
	simPC.grassHeight        = m_BladeHeight;
	simPC.cullVisibilityEnabled = useCullVisibilityMask ? 1u : 0u;
	simPC.boneCount          = m_BoneCountPerInstance;

	computeCmd.EnsureComputeShader(*m_BoneSimShader, { m_GlobalDescSetLayout, m_BoneSimLayout });

	const uint32_t groupCount = m_GrassWorkgroupCounts.at(frameSlot);
	for (uint32_t offset = 0; offset < groupCount;)
	{
		const uint32_t count = std::min(groupCount - offset, GrassDispatchGroupLimit);
		simPC.workgroupOffset = offset;
		computeCmd.DispatchCompute(*m_BoneSimShader, count, 1, 1,
			{ m_GlobalDescSet, m_BoneSimDescSets.at(frameSlot) }, &simPC, sizeof(simPC));
		offset += count;
	}

	if (sameQueueGraphicsConsumer)
	{
		// 单队列路径在同一个 command buffer 内直接衔接 vertex consumer。
		VkMemoryBarrier simToDrawBarrier = {};
		simToDrawBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		simToDrawBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		simToDrawBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		computeCmd.PipelineBarrier(
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
			{ simToDrawBarrier });
	}
}

// ============================================================================
// Draw  - issues one indirect indexed draw call per render config
// ============================================================================
void VansVegetationSystem::Draw(VansVKCommandBuffer& graphicsCmd,
                                 GlobalStateData& globalState,
                                 const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
                                 const std::vector<VkDescriptorSet>& baseDescSets,
								  int pushConstantTransformIndex)
{
	DrawGrassPass(graphicsCmd, globalState, baseDescSetLayouts, baseDescSets, pushConstantTransformIndex, false);
}

void VansVegetationSystem::DrawGrassDepth(VansVKCommandBuffer& graphicsCmd, GlobalStateData& globalState,
	const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
	const std::vector<VkDescriptorSet>& baseDescSets, int pushConstantTransformIndex)
{
	DrawGrassPass(graphicsCmd, globalState, baseDescSetLayouts, baseDescSets, pushConstantTransformIndex, true);
}

void VansVegetationSystem::DrawGrassPass(VansVKCommandBuffer& graphicsCmd, GlobalStateData& globalState,
	const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
	const std::vector<VkDescriptorSet>& baseDescSets, int pushConstantTransformIndex, bool depthOnly)
{
	if (m_RenderConfigsGPU.empty()) return;

	for (auto& cfg : m_RenderConfigsGPU)
	{
		if (cfg.assignedInstanceCount == 0) continue;
		auto* passShader = cfg.material->GetPassShader(VansPass::GBUFFER);
		if (!passShader) continue;
		// 自定义草程序保留自己的覆盖规则；仅内建标准程序共享确定的 alpha/depth。
		const bool prepassed = passShader == m_GrassGBufferShader;
		if (depthOnly && !prepassed) continue;
		if (prepassed) passShader = depthOnly ? m_GrassDepthShader : m_GrassVisibleShader;
		auto& shader = *passShader;

		// ── Pipeline creation ───────────────────────────────────────
		// Temporarily swap vertex input state so EnsureGraphicsShader
		// creates / caches the correct pipeline for this mesh's format.
		auto* savedBindings   = globalState.vertexInputBindingDescriptions;
		auto* savedAttributes = globalState.vertexInputAttributeDescriptions;

		globalState.vertexInputBindingDescriptions   = &cfg.mesh->m_VertexInputBindingDescriptions;
		globalState.vertexInputAttributeDescriptions = &cfg.mesh->m_VertexInputAttributeDescriptions;

		// Build full descriptor set layout + set arrays: base sets + draw set (Set 3)
		std::vector<VkDescriptorSetLayout> layouts = baseDescSetLayouts;
		layouts.push_back(m_VegDrawLayout);
		std::vector<VkDescriptorSet> sets = baseDescSets;
		sets.push_back(cfg.drawDescSet);

		// If material provides texture descriptor (Set 4), append it
		auto* grassMat = dynamic_cast<VansGrassMaterial*>(cfg.material);
		if (grassMat)
		{
			if (grassMat->m_GrassOwnedLayout != VK_NULL_HANDLE && !grassMat->m_GrassOwnedDescSets.empty())
			{
				layouts.push_back(grassMat->m_GrassOwnedLayout);
				sets.push_back(grassMat->m_GrassOwnedDescSets[0]);
			}
		}

		graphicsCmd.EnsureGraphicsShader(shader, globalState, layouts);

		// Restore vertex input state
		globalState.vertexInputBindingDescriptions   = savedBindings;
		globalState.vertexInputAttributeDescriptions = savedAttributes;

		graphicsCmd.BindGraphicsPipeline(*shader.GetGraphicsPipeline());
		graphicsCmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, shader, 0, sets, {});

		// Push constants
		if (shader.GetPushConstantSize() > 0)
		{
			GrassDrawPushConstants pc = {};
			pc.materialIndex    = cfg.materialIndex;
			pc.objectIndex      = pushConstantTransformIndex;
			pc.vertexFeatureMask = cfg.mesh == m_TemplateMesh ? 1u : 0u;
			pc.boneCount        = m_BoneCountPerInstance;
			pc.subBladeCount    = m_SubBladeCount;
			pc.grassHeight      = m_BladeHeight;
			pc.lodMidDist           = m_SubBladeLodMidDist;
			pc.lodFarDist           = m_SubBladeLodFarDist;
			pc.aoStrength           = grassMat ? grassMat->m_GrassParams.aoStrength : 1.0f;
			pc.normalStrength = grassMat ? grassMat->m_GrassParams.normalStrength : 1.0f;
			pc.transmissionStrength = grassMat ? grassMat->m_GrassParams.transmissionStrength : 0.5f;
            pc.indirectDiffuseStrength = grassMat ? grassMat->m_GrassParams.indirectDiffuseStrength : 1.0f;
			pc.instanceCount = m_InstanceCount;
            pc.visibleOffset=cfg.lod*m_InstanceCount;
			graphicsCmd.UpdatePushConstants(*shader.GetGraphicsPipeline(),
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, shader.GetPushConstantSize(), &pc);
		}

		// Bind mesh vertex + index buffers (uniform for all configs)
		graphicsCmd.BindMesh(*cfg.mesh, 0, globalState);

		// Issue indirect draw
		graphicsCmd.DrawIndexedIndirect(
			cfg.indirectDrawBuffer.GetNativeBuffer(), 0, 1,
			sizeof(VkDrawIndexedIndirectCommand));
	}
}

void VansVegetationSystem::DrawGrassCascadeShadow(VansVKCommandBuffer& graphicsCmd,
    GlobalStateData& globalState,
    const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
	const std::vector<VkDescriptorSet>& baseDescSets, int cascadeIndex)
{
    auto* shader = m_GrassShadowShader;
    if (!m_CastShadows || !shader || m_RenderConfigsGPU.empty()) return;
    for (const auto& part : m_RenderConfigsGPU)
    {
        auto* material = static_cast<VansGrassMaterial*>(part.material);
        if (part.lod>=2 || !part.assignedInstanceCount || !material || material->m_GrassOwnedDescSets.empty()) continue;
        auto passState = globalState;
        passState.vertexInputBindingDescriptions = &part.mesh->m_VertexInputBindingDescriptions;
        passState.vertexInputAttributeDescriptions = &part.mesh->m_VertexInputAttributeDescriptions;
        auto layouts = baseDescSetLayouts;
        auto sets = baseDescSets;
        layouts.push_back(m_VegDrawLayout); layouts.push_back(material->m_GrassOwnedLayout);
		sets.push_back(part.drawDescSet); sets.push_back(material->m_GrassOwnedDescSets[0]);
        graphicsCmd.EnsureGraphicsShader(*shader, passState, layouts);
        graphicsCmd.BindGraphicsPipeline(*shader->GetGraphicsPipeline());
        graphicsCmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0, sets, {});
        const GrassShadowPushConstants pc{m_BoneCountPerInstance, m_SubBladeCount, cascadeIndex, (m_GrassLodCount+part.lod)*m_InstanceCount};
        graphicsCmd.UpdatePushConstants(*shader->GetGraphicsPipeline(),
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        graphicsCmd.BindMesh(*part.mesh, 0, passState);
		graphicsCmd.DrawIndexedIndirect(part.shadowIndirectDrawBuffer.GetNativeBuffer(), 0, 1,
			sizeof(VkDrawIndexedIndirectCommand));
    }
}

void VansVegetationSystem::DrawTrees(VansVKCommandBuffer& graphicsCmd,
                                      GlobalStateData& globalState,
                                      const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
                                      const std::vector<VkDescriptorSet>& baseDescSets,
									int pushConstantTransformIndex, uint32_t frameSlot)
{
	if (!m_TreeEnabled || !m_TreeGBufferShader || m_TreeDrawConfigsGPU.empty())
		return;

	for (auto& cfg : m_TreeDrawConfigsGPU)
	{
		if (cfg.purpose==TreeDrawPurpose::ShadowOnly || !cfg.mesh || !cfg.material || cfg.instanceCapacity == 0)
			continue;
		const int materialIndex = ResolveTreeMaterialIndex(cfg.material);
		if (materialIndex < 0)
		{
			VANS_LOG_WARN("[VegetationSystem] Tree draw skipped: material '"
				<< cfg.material->m_AssetName << "' has no GPU PBR material index.");
			continue;
		}

		auto* savedBindings = globalState.vertexInputBindingDescriptions;
		auto* savedAttributes = globalState.vertexInputAttributeDescriptions;
		globalState.vertexInputBindingDescriptions = &cfg.mesh->m_VertexInputBindingDescriptions;
		globalState.vertexInputAttributeDescriptions = &cfg.mesh->m_VertexInputAttributeDescriptions;

		std::vector<VkDescriptorSetLayout> layouts = baseDescSetLayouts;
		layouts.push_back(m_TreeDrawLayout);
		std::vector<VkDescriptorSet> sets = baseDescSets;
		sets.push_back(cfg.drawDescSets.at(frameSlot));

        auto* shader=cfg.partType==TreePartType::Billboard?m_TreeBillboardShader:m_TreeGBufferShader;
        if(!shader)throw std::runtime_error("Tree draw shader is unavailable.");
		graphicsCmd.EnsureGraphicsShader(*shader, globalState, layouts);

		globalState.vertexInputBindingDescriptions = savedBindings;
		globalState.vertexInputAttributeDescriptions = savedAttributes;

		graphicsCmd.BindGraphicsPipeline(*shader->GetGraphicsPipeline());
		graphicsCmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0, sets, {});

		TreeDrawPushConstants pc = {};
		pc.materialIndex = materialIndex;
		pc.objectIndex = pushConstantTransformIndex;
		pc.visibleOffset = cfg.visibleOffset;
		pc.alphaTestEnabled = cfg.partType == TreePartType::Leaves ? 1u : 0u;
        pc.windBoneCount=cfg.visibilityGroupIndex==0?m_TreeWindBoneCount:0u;
        pc.windFullDistance=m_TreeLodSettings->midDistance*(1.f-m_TreeLodSettings->hysteresis);
        pc.windExitDistance=m_TreeLodSettings->midDistance*(1.f+m_TreeLodSettings->hysteresis);
        pc.windPhase=m_TreeWindCurrent.phase;pc.previousWindPhase=m_TreeWindPrevious.phase;
        pc.windDirectionSpeed=m_TreeWindCurrent.directionSpeed;
        pc.previousWindDirectionSpeed=m_TreeWindPrevious.directionSpeed;
        pc.billboardAnchorRadius=cfg.billboardAnchorRadius;pc.billboardLayout=cfg.billboardLayout;
		graphicsCmd.UpdatePushConstants(*shader->GetGraphicsPipeline(),
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, shader->GetPushConstantSize(), &pc);

		graphicsCmd.BindMesh(*cfg.mesh, 0, globalState);
		graphicsCmd.DrawIndexedIndirect(
			m_TreeFrames.at(frameSlot).indirectDrawCommands.GetNativeBuffer(), cfg.indirectDrawOffset, 1,
			sizeof(VkDrawIndexedIndirectCommand));
	}
}

void VansVegetationSystem::DrawTreeCascadeShadow(VansVKCommandBuffer& graphicsCmd,
                                                 GlobalStateData& globalState,
                                                 const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
                                                 const std::vector<VkDescriptorSet>& baseDescSets,
												 int pushConstantTransformIndex, uint32_t frameSlot, float alphaFootprintScale,
                                                 const VansRenderClipFrustum* visibilityFrustum)
{
	const int cascade = globalState.cascadeIndex;
	if (!m_CastShadows || !m_TreeEnabled || !m_TreeShadowShader || m_TreeDrawConfigsGPU.empty() ||
		cascade < 0 || cascade >= static_cast<int>(TreeShadowCascadeCount) ||
		cascade > static_cast<int>(MeshTreeShadowCascadeCount))
		return;
    if (m_CullEnabled && visibilityFrustum && !TreeShadowBoundsIntersect(m_TreeMeshShadowBounds, *visibilityFrustum))
        return;

	// 交接处复用最后一级的间接命令和实例列表，投影仍使用目标级联的光源矩阵。
	const uint32_t visibilityCascade = (std::min)(static_cast<uint32_t>(cascade), MeshTreeShadowCascadeCount - 1u);
    const uint32_t visibilityBase = static_cast<uint32_t>(m_TreeInstancesCPU.size()) *
        m_TreeLodCount * (visibilityCascade + 1u);
    auto layouts = baseDescSetLayouts;
    layouts.push_back(m_TreeDrawLayout);
    auto sets = baseDescSets;
    sets.push_back(VK_NULL_HANDLE);
    TreeShadowPushConstants pc{};
    pc.objectIndex = pushConstantTransformIndex;
    pc.cascadeIndex = cascade;
    pc.alphaFootprintScale = alphaFootprintScale;
    pc.windFullDistance = m_TreeLodSettings->midDistance * (1.f - m_TreeLodSettings->hysteresis);
    pc.windExitDistance = m_TreeLodSettings->midDistance * (1.f + m_TreeLodSettings->hysteresis);
    pc.windPhase = m_TreeWindCurrent.phase;
    pc.previousWindPhase = m_TreeWindPrevious.phase;
    pc.windDirectionSpeed = m_TreeWindCurrent.directionSpeed;
    pc.previousWindDirectionSpeed = m_TreeWindPrevious.directionSpeed;
	for (auto& cfg : m_TreeDrawConfigsGPU)
	{
		if(cfg.purpose==TreeDrawPurpose::MainOnly)continue;
		if (!cfg.mesh || !cfg.material || cfg.instanceCapacity == 0)
			continue;

		const int materialIndex = ResolveTreeMaterialIndex(cfg.material);
		if (materialIndex < 0)
		{
			VANS_LOG_WARN("[VegetationSystem] Tree cascade shadow skipped: material '"
				<< cfg.material->m_AssetName << "' has no GPU PBR material index.");
			continue;
		}

		auto* savedBindings = globalState.vertexInputBindingDescriptions;
		auto* savedAttributes = globalState.vertexInputAttributeDescriptions;
		globalState.vertexInputBindingDescriptions = &cfg.mesh->m_VertexInputBindingDescriptions;
		globalState.vertexInputAttributeDescriptions = &cfg.mesh->m_VertexInputAttributeDescriptions;

		sets.back() = cfg.drawDescSets.at(frameSlot);

		graphicsCmd.EnsureGraphicsShader(*m_TreeShadowShader, globalState, layouts);

		globalState.vertexInputBindingDescriptions = savedBindings;
		globalState.vertexInputAttributeDescriptions = savedAttributes;

		graphicsCmd.BindGraphicsPipeline(*m_TreeShadowShader->GetGraphicsPipeline());
		graphicsCmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_TreeShadowShader, 0, sets, {});

		pc.materialIndex = materialIndex;
		pc.visibleOffset = cfg.visibleOffset + visibilityBase;
		pc.alphaTestEnabled = cfg.partType == TreePartType::Leaves ? 1u : 0u;
        pc.windBoneCount=cfg.visibilityGroupIndex==0?m_TreeWindBoneCount:0u;
		graphicsCmd.UpdatePushConstants(*m_TreeShadowShader->GetGraphicsPipeline(),
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, m_TreeShadowShader->GetPushConstantSize(), &pc);

		graphicsCmd.BindMesh(*cfg.mesh, 0, globalState);
		graphicsCmd.DrawIndexedIndirect(m_TreeFrames.at(frameSlot).indirectDrawCommands.GetNativeBuffer(),
			cfg.shadowIndirectDrawOffset + visibilityCascade * sizeof(VkDrawIndexedIndirectCommand),
			1, sizeof(VkDrawIndexedIndirectCommand));
	}
}

void VansVegetationSystem::DrawFarTreeCascadeShadow(VansVKCommandBuffer& graphicsCmd,
    const GlobalStateData& globalState, const std::vector<VkDescriptorSetLayout>& baseDescSetLayouts,
    const std::vector<VkDescriptorSet>& baseDescSets, const VansRenderClipFrustum& frustum, uint32_t frameSlot)
{
    auto* shader = m_TreeBillboardShadowShader;
    if (!m_TreeEnabled || !shader || !FarTreeShadowIntersects(frustum))
        return;

    const uint32_t farIndex = static_cast<uint32_t>(globalState.cascadeIndex) - MeshTreeShadowCascadeCount;
    const uint32_t list = (1u + MeshTreeShadowCascadeCount) * m_TreeLodCount + farIndex;
    const auto& frame = m_TreeFrames.at(frameSlot);
    auto layouts = baseDescSetLayouts;
    layouts.push_back(m_TreeDrawLayout);
    auto sets = baseDescSets;
    sets.push_back(VK_NULL_HANDLE);
    for (const auto& part : m_TreeDrawConfigsGPU)
    {
        if (part.partType != TreePartType::Billboard)
            continue;
        const int material = ResolveTreeMaterialIndex(part.material);
        if (material < 0)
        {
            VANS_LOG_WARN("[VegetationSystem] Tree billboard shadow skipped: material '"
                << part.material->m_AssetName << "' has no GPU PBR material index.");
            continue;
        }
        auto state = globalState;
        state.vertexInputBindingDescriptions = &part.mesh->m_VertexInputBindingDescriptions;
        state.vertexInputAttributeDescriptions = &part.mesh->m_VertexInputAttributeDescriptions;
        sets.back() = part.drawDescSets.at(frameSlot);
        graphicsCmd.EnsureGraphicsShader(*shader, state, layouts);
        graphicsCmd.BindGraphicsPipeline(*shader->GetGraphicsPipeline());
        graphicsCmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0, sets, {});
        const TreeBillboardShadowPushConstants pc{part.billboardAnchorRadius, part.billboardLayout,
            {material, static_cast<int>(list * part.instanceCapacity), globalState.cascadeIndex, 0}};
        graphicsCmd.UpdatePushConstants(*shader->GetGraphicsPipeline(),
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        graphicsCmd.BindMesh(*part.mesh, 0, state);
        graphicsCmd.DrawIndexedIndirect(frame.indirectDrawCommands.GetNativeBuffer(),
            part.shadowIndirectDrawOffset + farIndex * sizeof(VkDrawIndexedIndirectCommand),
            1, sizeof(VkDrawIndexedIndirectCommand));
    }
}

// ============================================================================
// Cleanup
// ============================================================================
void VansVegetationSystem::Cleanup(VkDevice device)
{
	m_GrassPageUploads.clear();
    CleanupTreeWind(device);
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	descriptors->DestroyDescriptorSet(m_BoneSimDescSets);
	descriptors->DestroyDescriptorSet(m_CullDescSets);
	descriptors->DestroyDescriptorSet(m_TreeCullDescSets);
	std::vector<VkDescriptorSet> ownedDrawSets;
	for (auto& part : m_RenderConfigsGPU)
		ownedDrawSets.push_back(part.drawDescSet);
	for (auto& part : m_TreeDrawConfigsGPU)
		for (VkDescriptorSet set : part.drawDescSets) ownedDrawSets.push_back(set);
	descriptors->DestroyDescriptorSet(ownedDrawSets);
	for (auto* layout : { &m_BoneSimLayout, &m_CullLayout, &m_VegDrawLayout, &m_TreeDrawLayout, &m_TreeCullLayout })
		descriptors->ReleaseDescriptorSetLayout(*layout);
	m_InstanceBuffer.DestroyVulkanBuffer(device);
	m_BoneBuffer.DestroyVulkanBuffer(device);
	m_BoneMatrixBuffer.DestroyVulkanBuffer(device);
	if (m_TemplateMesh)
	{
		delete m_TemplateMesh;
		m_TemplateMesh = nullptr;
	}
	m_LodFactorsBuffer.DestroyVulkanBuffer(device);
	m_VisibleIndexBuffer.DestroyVulkanBuffer(device);
	for (auto& buffer : m_GrassWorkBuffers) buffer.DestroyVulkanBuffer(device);
	m_GrassWorkgroupCounts.fill(0);
	for (auto& ranges : m_GrassWorkRanges) ranges.clear();
	m_ScatterOffsetUBO.DestroyVulkanBuffer(device);

	// P0: Cull buffers
	m_VisibilityBuffer.DestroyVulkanBuffer(device);
	m_VisibleCountBuffer.DestroyVulkanBuffer(device);

	// Per-config buffers
	for (auto& cfg : m_RenderConfigsGPU)
	{
		cfg.boneWeightBuffer.DestroyVulkanBuffer(device);
		cfg.indirectDrawBuffer.DestroyVulkanBuffer(device);
		cfg.shadowIndirectDrawBuffer.DestroyVulkanBuffer(device);
	}
	m_RenderConfigsGPU.clear();

	m_TreeDrawConfigsGPU.clear();
	m_TreeIndirectCountCopies.clear();
	m_TreeInstanceBuffer.DestroyVulkanBuffer(device);
	m_TreeLodStateBuffer.DestroyVulkanBuffer(device);
	for (auto& frame : m_TreeFrames)
	{
		frame.visibleCounts.DestroyVulkanBuffer(device);
		frame.visibleIndices.DestroyVulkanBuffer(device);
		frame.indirectDrawCommands.DestroyVulkanBuffer(device);
	}
	m_TreeSpeciesInfoBuffer.DestroyVulkanBuffer(device);
	m_TreeInstancesCPU.clear();
	m_TreeSpeciesInfosCPU.clear();

	// Shader programs are owned by VansShaderManager and survive scene/system
	// resource rebuilds. Only release this subsystem's non-owning references.
	m_BoneSimShader = nullptr;
	m_CullShader = nullptr;
	m_CullNoHiZShader = nullptr;
	m_GrassShadowShader = nullptr;
	m_GrassGBufferShader = nullptr;
	m_GrassDepthShader = nullptr;
	m_GrassVisibleShader = nullptr;
	m_TreeGBufferShader = nullptr;
    m_TreeBillboardShader=nullptr;
	m_TreeShadowShader = nullptr;
    m_TreeBillboardShadowShader = nullptr;
	m_TreeCullShader = nullptr;
	m_TreeCullNoHiZShader = nullptr;
}

// ============================================================================
// BuildRenderConfigs  - partition instances across configs, create GPU resources
// ============================================================================
void VansVegetationSystem::BuildRenderConfigs()
{
	m_RenderConfigsGPU.reserve(m_RenderConfigs.size());
	for (const auto& part : m_RenderConfigs)
	{
		GrassRenderConfigGPU cfg;
        cfg.lod=part.lod;
		cfg.mesh = part.proceduralBlade ? m_TemplateMesh : part.mesh;
		cfg.material = part.material;
		if (!cfg.mesh || !cfg.material || cfg.mesh->GetIndexCount() == 0 ||
			cfg.material->m_MaterialType != VansMaterialType::VAN_GRASS)
			throw std::invalid_argument("Grass part requires drawable geometry and a compatible grass material.");
		cfg.assignedInstanceCount = m_InstanceCount;
		cfg.materialIndex = 0;
		GenerateBoneWeights(cfg, cfg.mesh, part.skinningSource?part.skinningSource:cfg.mesh);
		VkDrawIndexedIndirectCommand command = {};
		command.indexCount = cfg.mesh->GetIndexCount();
		// 第一次 cull 之前保持零实例，避免读取尚未写入的压缩列表。
		cfg.indirectDrawBuffer.CreatVulkanBuffer(m_Device, sizeof(command), VK_FORMAT_R32_UINT,
			VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
		cfg.indirectDrawBuffer.SetBufferData(&command, 0, sizeof(command));
		if (m_CastShadows && cfg.lod<2)
		{
			cfg.shadowIndirectDrawBuffer.CreatVulkanBuffer(m_Device, sizeof(command), VK_FORMAT_R32_UINT,
				VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
			cfg.shadowIndirectDrawBuffer.SetBufferData(&command, 0, sizeof(command));
		}
		std::vector<VkDescriptorSet> sets;
		VansVKDescriptorManager::GetInstance()->AllocateDescriptorSet(
			{ m_VegDrawLayout },
			sets, VansDescriptorLifetimeRole::ScenePersistent);
		cfg.drawDescSet = sets.at(0);
		WriteDrawDescriptors(cfg);
		m_RenderConfigsGPU.push_back(std::move(cfg));
	}
}

void VansVegetationSystem::BuildTreeResources()
{
	const uint32_t count = static_cast<uint32_t>(m_TreeInstancesCPU.size());
	if (count == 0 || m_TreeParts.empty()) return;
	m_TreeLodCount=1;
    for(const auto& part:m_TreeParts)m_TreeLodCount=std::max(m_TreeLodCount,part.lod+1);
    const uint32_t meshShadowCount = m_CastShadows ? MeshTreeShadowCascadeCount : 0u;
    const uint32_t farShadowCount = m_CastShadows ? TreeShadowCascadeCount - MeshTreeShadowCascadeCount : 0u;
    const uint32_t firstFarList = (1u + meshShadowCount) * m_TreeLodCount;
	const uint32_t visibilityListCount = firstFarList + farShadowCount;
	if(m_TreeLodCount>Vans::MaximumModelLodLevelCount+1 ||
		uint64_t(count)*visibilityListCount>std::numeric_limits<uint32_t>::max())
        throw std::invalid_argument("Tree LOD instance capacity exceeded.");
    m_TreeSpeciesInfosCPU.clear();
    for(uint32_t lod=0;lod<m_TreeLodCount;++lod)m_TreeSpeciesInfosCPU.push_back(TreeSpeciesCullInfo{lod*count,count,{0,0}});
	const auto upload = [&](VansVKBuffer& buffer, const void* data, size_t bytes, VkBufferUsageFlags usage) {
		if (bytes > static_cast<size_t>(std::numeric_limits<int>::max()))
			throw std::invalid_argument("Tree batch exceeds the upload capacity.");
        if(!buffer.CreatVulkanBuffer(m_Device, bytes, VK_FORMAT_R32_UINT, usage,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
            !buffer.SetBufferData(data, 0, bytes))
            throw std::runtime_error("Tree batch GPU upload failed.");
	};
	upload(m_TreeInstanceBuffer, m_TreeInstancesCPU.data(), count * sizeof(TreeInstanceGPU),
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	// 实例变换供跨帧绘制只读；滞回 LOD 是顺序更新的计算状态。
	std::vector<TreeLodStateGPU> lodStates(count);
	upload(m_TreeLodStateBuffer, lodStates.data(), lodStates.size() * sizeof(TreeLodStateGPU),
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    InitializeTreeWind();
	std::vector<uint32_t> visibleCounts(visibilityListCount,0);
	std::vector<uint32_t> indices(size_t(count)*visibilityListCount,0);
	for (auto& frame : m_TreeFrames)
	{
		upload(frame.visibleCounts, visibleCounts.data(), visibleCounts.size()*sizeof(uint32_t),
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
		upload(frame.visibleIndices, indices.data(), indices.size()*sizeof(uint32_t),
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	}
    upload(m_TreeSpeciesInfoBuffer,m_TreeSpeciesInfosCPU.data(),m_TreeSpeciesInfosCPU.size()*sizeof(TreeSpeciesCullInfo),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	std::vector<VkDrawIndexedIndirectCommand> commands;
	const auto appendCommand = [&](uint32_t indexCount, uint32_t visibilityCountIndex)
	{
		const VkDeviceSize offset = commands.size() * sizeof(VkDrawIndexedIndirectCommand);
		commands.push_back({indexCount, 0u, 0u, 0, 0u});
		m_TreeIndirectCountCopies.push_back({
			VkDeviceSize(visibilityCountIndex) * sizeof(uint32_t),
			offset + offsetof(VkDrawIndexedIndirectCommand, instanceCount), sizeof(uint32_t)});
		return offset;
	};
	for (const auto& part : m_TreeParts)
	{
		// 场景内容构建早于材质 GPU 表准备；此处只校验材质类型，绘制时读取已分配的索引。
		if (!part.mesh || part.mesh->GetIndexCount() == 0 || !SupportsTreeMaterial(part.material))
			throw std::invalid_argument("Tree part requires drawable geometry and a compatible PBR material.");
		TreeDrawConfigGPU cfg;
		cfg.mesh = part.mesh;
		cfg.material = part.material;
		cfg.materialIndex = ResolveTreeMaterialIndex(part.material);
		cfg.partType = part.type;cfg.purpose=part.purpose;
        cfg.billboardAnchorRadius=part.billboardAnchorRadius;cfg.billboardLayout=part.billboardLayout;
        cfg.visibilityPositive=part.visibilityPositive;cfg.visibilityNegative=part.visibilityNegative;
        cfg.visibilityGroupIndex=part.lod;cfg.visibleOffset=part.lod*count;
        InitializeTreeWindVertices(cfg);
		cfg.instanceCapacity = count;
		const uint32_t indexCount = part.mesh->GetIndexCount();
		if (cfg.purpose != TreeDrawPurpose::ShadowOnly)
			cfg.indirectDrawOffset = appendCommand(indexCount, cfg.visibilityGroupIndex);
		if (m_CastShadows && cfg.purpose != TreeDrawPurpose::MainOnly)
		{
			cfg.shadowIndirectDrawOffset = commands.size() * sizeof(VkDrawIndexedIndirectCommand);
			for (uint32_t cascade = 0; cascade < meshShadowCount; ++cascade)
				appendCommand(indexCount, (cascade + 1u) * m_TreeLodCount + cfg.visibilityGroupIndex);
		}
        if (cfg.partType == TreePartType::Billboard && farShadowCount > 0)
        {
            cfg.shadowIndirectDrawOffset = commands.size() * sizeof(VkDrawIndexedIndirectCommand);
            for (uint32_t cascade = 0; cascade < farShadowCount; ++cascade)
                appendCommand(indexCount, firstFarList + cascade);
        }
		std::vector<VkDescriptorSet> sets;
		VansVKDescriptorManager::GetInstance()->AllocateDescriptorSet(
			std::vector<VkDescriptorSetLayout>(VansCommandRecordingConfig::MaximumFramesInFlight, m_TreeDrawLayout),
			sets, VansDescriptorLifetimeRole::ScenePersistent);
		for (uint32_t frameSlot = 0; frameSlot < VansCommandRecordingConfig::MaximumFramesInFlight; ++frameSlot)
		{
			cfg.drawDescSets[frameSlot] = sets.at(frameSlot);
			WriteTreeDrawDescriptors(cfg, frameSlot);
		}
		m_TreeDrawConfigsGPU.push_back(std::move(cfg));
	}
	if (!commands.empty())
		for (auto& frame : m_TreeFrames)
			upload(frame.indirectDrawCommands, commands.data(), commands.size() * sizeof(commands.front()),
				VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
	m_TreeEnabled = true;
	WriteTreeCullDescriptors();
}

// ============================================================================
// GenerateBoneWeights  - for external meshes: map vertex Y  - dual-bone weights
//
// Each vertex gets: vec4(boneIdx0, boneIdx1, weight0, weight1)
// Y is normalised to [0..1] over the mesh AABB, then mapped to bone segments.
// ============================================================================
void VansVegetationSystem::GenerateBoneWeights(GrassRenderConfigGPU& cfg, VansMesh* mesh, const VansMesh* reference)
{
    // 派生 LOD 与源子网格共享权重高度标尺，避免简化后枝叶弯曲范围改变。
    const auto strideOf=[](const VansMesh* value)->size_t {
        const auto count=value->GetMeshVertexCount();
        const auto size=value->GetMeshRawPositionData().size();
        if(count && (size==size_t(count)*3 || size==size_t(count)*4 || size==size_t(count)*8))return size/count;
        throw std::invalid_argument("Grass skinning requires retained CPU positions for every mesh LOD.");
    };
    const auto& rawPos=mesh->GetMeshRawPositionData();
    const auto& referencePositions=reference->GetMeshRawPositionData();
    const auto vertCount=mesh->GetMeshVertexCount();
    const auto positionStride=strideOf(mesh),referenceStride=strideOf(reference);
    float yMin=FLT_MAX,yMax=-FLT_MAX;
    for(uint32_t i=0;i<reference->GetMeshVertexCount();++i)
    {
        const float y=referencePositions[size_t(i)*referenceStride+1];
        yMin=std::min(yMin,y);yMax=std::max(yMax,y);
    }
	float yRange = (yMax - yMin);
	if (yRange < 1e-6f) yRange = 1.0f;

	uint32_t segments = m_BoneCountPerInstance - 1;
	std::vector<glm::vec4> weights(vertCount);

	for (uint32_t i = 0; i < vertCount; ++i)
	{
		float y = rawPos[static_cast<size_t>(i) * positionStride + 1];
		float t = (y - yMin) / yRange; // normalised [0,1]
		t = glm::clamp(t, 0.0f, 1.0f);

		float boneF   = t * static_cast<float>(segments);
		uint32_t bone0 = static_cast<uint32_t>(floorf(boneF));
		if (bone0 >= segments) bone0 = segments - 1;
		uint32_t bone1 = bone0 + 1;
		if (bone1 >= m_BoneCountPerInstance) bone1 = m_BoneCountPerInstance - 1;

		float frac = boneF - static_cast<float>(bone0);
		weights[i] = glm::vec4(
			static_cast<float>(bone0),
			static_cast<float>(bone1),
			1.0f - frac,
			frac);
	}

	VkDeviceSize sz = sizeof(glm::vec4) * vertCount;
	cfg.boneWeightBuffer.CreatVulkanBuffer(m_Device, sz, VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	cfg.boneWeightBuffer.SetBufferData(weights.data(), 0, static_cast<int>(sz));
}

// ============================================================================
// SetTerrainHeightmap  - connects terrain height data for ground placement
// ============================================================================
void VansVegetationSystem::SetHiZDepth(VkImageView imageView, VkSampler sampler,
                                        uint32_t mipCount, float sampleBias)
{
	if (m_HiZView == imageView && m_HiZSampler == sampler && m_HiZMipCount == mipCount && m_HiZSampleBias == sampleBias)
		return;
	m_HiZView        = imageView;
	m_HiZSampler     = sampler;
	m_HiZMipCount    = mipCount;
	m_HiZSampleBias  = sampleBias;
	m_HiZEnabled     = (imageView != VK_NULL_HANDLE && sampler != VK_NULL_HANDLE && mipCount > 0);

	if (m_TreeEnabled) WriteTreeCullDescriptors();

	// 更新该批次自己的 Hi-Z 绑定。
	if (m_HiZEnabled && !m_CullDescSets.empty())
	{
		WriteCullDescriptors();
	}

	VANS_LOG("[VegetationSystem] Hi-Z depth cull " << (m_HiZEnabled ? "enabled" : "disabled")
		<< " (mips=" << mipCount << ", bias=" << sampleBias << ")");
}

void VansVegetationSystem::DrawWorldShadow(VansVKCommandBuffer& cmd,GlobalStateData state,VansGraphicsShader& shader,
    std::vector<VkDescriptorSetLayout> layouts,std::vector<VkDescriptorSet> sets,uint32_t frameSlot)
{
    if (!m_CastShadows || !HasTrees()) return;
    layouts.push_back(m_TreeDrawLayout);sets.push_back(VK_NULL_HANDLE);
    for (const auto& part:m_TreeDrawConfigsGPU)
    {
        if (part.partType!=TreePartType::Billboard || !part.mesh || !part.instanceCapacity) continue;
        const int material=ResolveTreeMaterialIndex(part.material);
        if (material<0) throw std::runtime_error("Tree world shadow material unavailable");
        state.vertexInputBindingDescriptions=&part.mesh->m_VertexInputBindingDescriptions;
        state.vertexInputAttributeDescriptions=&part.mesh->m_VertexInputAttributeDescriptions;
        sets.back()=part.drawDescSets.at(frameSlot);
        cmd.EnsureGraphicsShader(shader,state,layouts);cmd.BindGraphicsPipeline(*shader.GetGraphicsPipeline());
        cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,shader,0,sets,{});
        const TreeBillboardShadowPushConstants pc{part.billboardAnchorRadius,part.billboardLayout,{material,0,0,0}};
        cmd.UpdatePushConstants(*shader.GetGraphicsPipeline(),VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(pc),&pc);
        cmd.BindMesh(*part.mesh,0,state);
        cmd.DrawIndexed(part.mesh->GetIndexCount(),part.instanceCapacity,0,0,0);
    }
}

void VansVegetationSystem::AppendTreeReceiverBounds(std::vector<VansRenderBoundsIndex::Entry>& entries) const
{
    if (!HasTrees()) return;
    for (const auto& tree : m_TreeInstancesCPU)
    {
        const auto& mesh = tree.boundsSphere;
        const auto& billboard = tree.staticBoundsSphere;
        const glm::vec3 minimum = glm::min(glm::vec3(mesh) - mesh.w, glm::vec3(billboard) - billboard.w);
        const glm::vec3 maximum = glm::max(glm::vec3(mesh) + mesh.w, glm::vec3(billboard) + billboard.w);
        entries.push_back({static_cast<uint32_t>(entries.size()),
            MakeRenderBoundsFromLocalAABB(minimum, maximum, glm::mat4(1.0f)), true});
    }
}

VansRenderBoundsIndex VansVegetationSystem::BuildReflectionTreeIndex() const
{
    std::vector<VansRenderBoundsIndex::Entry> entries;
    const uint32_t count = static_cast<uint32_t>(m_TreeInstancesCPU.size());
    entries.reserve((count + ReflectionTreeChunk - 1) / ReflectionTreeChunk);
    for (uint32_t first = 0; first < count; first += ReflectionTreeChunk)
    {
        VansRenderAABB bounds;
        const uint32_t end = std::min(first + ReflectionTreeChunk, count);
        for (uint32_t index = first; index < end; ++index)
        {
            const auto& instance = m_TreeInstancesCPU[index];
            for (const auto& sphere : {instance.boundsSphere, instance.staticBoundsSphere})
            {
                const glm::vec3 center(sphere), radius(sphere.w);
                bounds.min = glm::min(bounds.min, center - radius);
                bounds.max = glm::max(bounds.max, center + radius);
            }
        }
        entries.push_back({first, MakeRenderBoundsFromLocalAABB(bounds.min, bounds.max, glm::mat4(1.0f)), true});
    }
    VansRenderBoundsIndex index;
    index.Build(std::move(entries));
    return index;
}

bool VansVegetationSystem::RecordReflectionTrees(VansVKCommandBuffer& command, GlobalStateData state,
    std::vector<VkDescriptorSetLayout> layouts, std::vector<VkDescriptorSet> sets,
    VansGraphicsShader& meshShader, VansGraphicsShader& billboardShader,
    const VansRenderBoundsIndex& index, const glm::mat4& worldToClip,
    const glm::vec3* capturePosition, uint32_t frameSlot) const
{
    const bool shadow = capturePosition == nullptr;
    if (!HasTrees() || (shadow && !m_CastShadows)) return true;
    if (!m_TreeLodSettings || !m_TreeDrawLayout || frameSlot >= VansCommandRecordingConfig::MaximumFramesInFlight)
        return false;

    struct InstanceRange { uint32_t first; uint32_t count; };
    std::array<std::vector<InstanceRange>, Vans::MaximumModelLodLevelCount + 1> ranges;
    std::vector<uint32_t> chunks;
    index.QueryClipFrustum(worldToClip, UINT32_MAX, chunks);
    const VansRenderClipFrustum frustum(worldToClip);
    const float midDistance = m_TreeLodSettings->midDistance;
    const float farDistance = m_TreeLodSettings->farDistance;
    const uint32_t count = static_cast<uint32_t>(m_TreeInstancesCPU.size());
    for (const uint32_t first : chunks)
    {
        const uint32_t end = std::min(first + ReflectionTreeChunk, count);
        for (uint32_t tree = first; tree < end; ++tree)
        {
            const auto& instance = m_TreeInstancesCPU[tree];
            uint32_t lod = 2;
            if (!shadow)
            {
                const glm::vec3 delta = glm::vec3(instance.modelMatrix[3]) - *capturePosition;
                const float distanceSquared = glm::dot(delta, delta);
                if (m_CullEnabled && m_TreeMaximumRenderDistance > 0.0f &&
                    distanceSquared > m_TreeMaximumRenderDistance * m_TreeMaximumRenderDistance) continue;
                lod = distanceSquared > farDistance * farDistance ? 2u :
                    distanceSquared > midDistance * midDistance ? 1u : 0u;
            }
            lod = std::min(lod, m_TreeLodCount - 1);
            const auto& bounds = lod == 0 ? instance.boundsSphere : instance.staticBoundsSphere;
            const glm::vec3 center(bounds), radius(bounds.w);
            if (!frustum.IntersectsAABB(center - radius, center + radius)) continue;
            auto& runs = ranges[lod];
            if (!runs.empty() && runs.back().first + runs.back().count == tree)
                ++runs.back().count;
            else
                runs.push_back({tree, 1});
        }
    }

    layouts.push_back(m_TreeDrawLayout);
    sets.push_back(VK_NULL_HANDLE);
    struct alignas(16) CaptureDraw { glm::vec4 anchor, atlas; glm::ivec4 material; };
    static_assert(sizeof(CaptureDraw) == 48);
    for (const auto& part : m_TreeDrawConfigsGPU)
    {
        const bool billboard = part.partType == TreePartType::Billboard;
        if ((shadow && !billboard) || (!shadow && part.purpose == TreeDrawPurpose::ShadowOnly)) continue;
        const auto& runs = ranges[part.visibilityGroupIndex];
        if (runs.empty()) continue;
        const int materialIndex = ResolveTreeMaterialIndex(part.material);
        sets.back() = part.drawDescSets[frameSlot];
        if (!part.mesh || !sets.back() || materialIndex < 0) return false;
        auto& shader = billboard ? billboardShader : meshShader;
        command.BindMesh(*part.mesh, 0, state);
        auto* pipeline = command.EnsureGraphicsShader(shader, state, layouts);
        if (!pipeline) return false;
        command.BindGraphicsPipeline(*pipeline);
        command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, shader, 0, sets, {});
        const CaptureDraw draw{part.billboardAnchorRadius, part.billboardLayout,
            {materialIndex, part.partType == TreePartType::Leaves ? 1 : 0, 0, 0}};
        command.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(draw), &draw);
        for (const auto& run : runs)
            command.DrawIndexed(part.mesh->GetIndexCount(), run.count, 0, 0, run.first);
    }
    return true;
}
