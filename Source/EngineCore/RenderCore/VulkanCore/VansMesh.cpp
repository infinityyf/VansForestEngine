#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansMesh.h"
#include "../TextureStreaming/VansTextureStreamDemand.h"
#include "../../AssetCore/Importers/VansStaticMeshSource.h"
#include "../../AssetCore/Importers/VansMeshCacheFormat.h"
#include "../../AssetCore/Importers/VansMeshCacheWriter.h"
#include "../../AssetCore/Importers/VansVegetationWindReader.h"
#include <atomic>
#include "VansVKCommandBuffer.h"
#include "VansVKDevice.h"
#include "../RayTracingCore/VansRayTracingBuild.h"
#include "../GeometryCore/VansTriangleUpload.h"
#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../Util/VansGeometryAxes.h"
#include "../../Util/VansLog.h"
#include <iostream>

#include <GLM/glm.hpp>
#include <GLM/gtc/packing.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <type_traits>

namespace
{
	using Vans::Geometry::NormalizeOrFallback;
	using Vans::Geometry::OrthogonalFallback;

	glm::vec3 PowerIterateSymmetric(const glm::mat3& matrix, const glm::vec3& seed)
	{
		glm::vec3 axis = NormalizeOrFallback(seed, glm::vec3(1.0f, 0.0f, 0.0f));
		for (uint32_t i = 0; i < 18; ++i)
		{
			const glm::vec3 next = matrix * axis;
			const float len = glm::length(next);
			if (len <= 1.0e-8f)
				break;
			axis = next / len;
		}
		return axis;
	}

	glm::vec3 MaxDiagonalAxis(const glm::mat3& matrix)
	{
		if (matrix[1][1] >= matrix[0][0] && matrix[1][1] >= matrix[2][2])
			return glm::vec3(0.0f, 1.0f, 0.0f);
		if (matrix[2][2] >= matrix[0][0])
			return glm::vec3(0.0f, 0.0f, 1.0f);
		return glm::vec3(1.0f, 0.0f, 0.0f);
	}

	glm::mat3 DeflateSymmetric(const glm::mat3& matrix, const glm::vec3& axis, float eigenValue)
	{
		glm::mat3 result = matrix;
		for (int c = 0; c < 3; ++c)
		{
			for (int r = 0; r < 3; ++r)
			{
				result[c][r] -= eigenValue * axis[c] * axis[r];
			}
		}
		return result;
	}

	std::array<glm::vec3, 3> MakeOrthonormalBasis(glm::vec3 axis0, glm::vec3 axis1)
	{
		axis0 = NormalizeOrFallback(axis0, glm::vec3(1.0f, 0.0f, 0.0f));
		axis1 = axis1 - axis0 * glm::dot(axis1, axis0);
		axis1 = NormalizeOrFallback(axis1, OrthogonalFallback(axis0));
		glm::vec3 axis2 = NormalizeOrFallback(glm::cross(axis0, axis1), glm::vec3(0.0f, 0.0f, 1.0f));
		axis1 = NormalizeOrFallback(glm::cross(axis2, axis0), axis1);
		return { axis0, axis1, axis2 };
	}

	VansGraphics::VansMeshLocalOBB BuildOBBForBasis(
		const std::vector<glm::vec3>& positions,
		const std::array<glm::vec3, 3>& axes)
	{
		VansGraphics::VansMeshLocalOBB obb;
		if (positions.empty())
			return obb;

		glm::vec3 minProj((std::numeric_limits<float>::max)());
		glm::vec3 maxProj(-(std::numeric_limits<float>::max)());
		for (const glm::vec3& p : positions)
		{
			const glm::vec3 proj(glm::dot(p, axes[0]), glm::dot(p, axes[1]), glm::dot(p, axes[2]));
			minProj = glm::min(minProj, proj);
			maxProj = glm::max(maxProj, proj);
		}

		const glm::vec3 centerProj = (minProj + maxProj) * 0.5f;
		obb.center = axes[0] * centerProj.x + axes[1] * centerProj.y + axes[2] * centerProj.z;
		obb.axes = axes;
		obb.halfExtent = glm::max((maxProj - minProj) * 0.5f, glm::vec3(0.0f));
		obb.valid = true;
		return obb;
	}

	float OBBVolumeScore(const VansGraphics::VansMeshLocalOBB& obb)
	{
		if (!obb.IsValid())
			return (std::numeric_limits<float>::max)();
		const glm::vec3 e = glm::max(obb.halfExtent, glm::vec3(1.0e-5f));
		return e.x * e.y * e.z;
	}

	using namespace Vans::MeshCacheFormat;

	class VansMeshCacheReader
	{
	public:
		explicit VansMeshCacheReader(const Vans::VansReadFileLease& file) : m_File(file) {}

		uint64_t Remaining() const { return m_File.Size() - m_Offset; }

		bool Skip(uint64_t size)
		{
			if (size > Remaining())
				return false;
			m_Offset += size;
			return true;
		}

		bool Read(void* destination, size_t size)
		{
			if (size == 0)
				return true;
			if (size > Remaining())
				return false;
			if (size >= m_Buffer.size())
			{
				if (Vans::VansReadAt(m_File, m_Offset, destination, size))
					return false;
				m_Offset += size;
				return true;
			}
			if (m_Offset - m_BufferStart > m_BufferSize ||
				size > m_BufferSize - (m_Offset - m_BufferStart))
			{
				m_BufferStart = m_Offset;
				m_BufferSize = static_cast<size_t>(std::min<uint64_t>(m_Buffer.size(), Remaining()));
				if (Vans::VansReadAt(m_File, m_BufferStart, m_Buffer.data(), m_BufferSize))
				{
					m_BufferSize = 0;
					return false;
				}
			}
			std::memcpy(destination, m_Buffer.data() + (m_Offset - m_BufferStart), size);
			m_Offset += size;
			return true;
		}

	private:
		const Vans::VansReadFileLease& m_File;
		uint64_t m_Offset = 0;
		uint64_t m_BufferStart = 0;
		size_t m_BufferSize = 0;
		std::array<char, 4096> m_Buffer;
	};

	template<typename T>
	bool ReadPod(VansMeshCacheReader& in, T& value)
	{
		static_assert(std::is_trivially_copyable_v<T>);
		return in.Read(&value, sizeof(T));
	}

	bool ReadString(VansMeshCacheReader& in, std::string& value)
	{
		uint32_t size = 0;
		if (!ReadPod(in, size) || size > in.Remaining() || size > value.max_size())
			return false;
		value.resize(size);
		return in.Read(value.data(), size);
	}

	template<typename T>
	bool ReadVector(VansMeshCacheReader& in, std::vector<T>& values, bool skip = false)
	{
		static_assert(std::is_trivially_copyable_v<T>);
		uint64_t count = 0;
		if (!ReadPod(in, count) || count > kMeshCacheMaxVectorItems ||
			count > in.Remaining() / sizeof(T) || count > values.max_size())
			return false;
		if (skip)
			return in.Skip(count * sizeof(T));
		values.resize(static_cast<size_t>(count));
		return in.Read(values.data(), values.size() * sizeof(T));
	}

	bool ReadMaterialInfo(VansMeshCacheReader& in, VansGraphics::FBXSubmeshMaterialInfo& info)
	{
		return ReadString(in, info.materialName)
			&& ReadString(in, info.diffuseTexPath)
			&& ReadString(in, info.normalTexPath)
			&& ReadString(in, info.metallicTexPath)
			&& ReadString(in, info.roughnessTexPath)
			&& ReadString(in, info.aoTexPath)
			&& ReadString(in, info.opacityTexPath)
			&& ReadPod(in, info.diffuseColor)
			&& ReadPod(in, info.specularColor)
			&& ReadPod(in, info.emissiveColor)
			&& ReadPod(in, info.opacity)
			&& ReadPod(in, info.metallic)
			&& ReadPod(in, info.roughness)
			&& ReadPod(in, info.specularFactor)
			&& ReadPod(in, info.shininess)
			&& ReadPod(in, info.reflectionFactor);
	}

	bool HasMeshGpuUploadTarget(
		VkDevice logic_device,
		VkQueue queue,
		VansGraphics::VansVKCommandBuffer* commandbuffer)
	{
		return logic_device != VK_NULL_HANDLE &&
			queue != VK_NULL_HANDLE &&
			commandbuffer != nullptr;
	}
}

void VansGraphics::VansMesh::ResetLocalBounds()
{
	m_TextureUnitsPerUV = glm::vec2(0.0f);
	m_HasLocalBounds = false;
	m_LocalBoundsMin = glm::vec3(0.0f);
	m_LocalBoundsMax = glm::vec3(0.0f);
	PublishLocalOBB({});
}

void VansGraphics::VansMesh::PublishLocalOBB(VansMeshLocalOBB bounds)
{
	bounds.valid = bounds.IsValid();
	const auto sameVector = [](const glm::vec3& a, const glm::vec3& b) {
		return std::memcmp(&a.x, &b.x, 3 * sizeof(float)) == 0;
	};
	if (m_LocalOBB.valid == bounds.valid && sameVector(m_LocalOBB.center, bounds.center) &&
		sameVector(m_LocalOBB.halfExtent, bounds.halfExtent) &&
		std::equal(m_LocalOBB.axes.begin(), m_LocalOBB.axes.end(), bounds.axes.begin(), sameVector))
		return;
	m_LocalOBB = bounds;
	// 即使 mesh 内存地址复用，已发布的有效 OBB 仍具有独立身份。
	static std::atomic<std::uint64_t> next{1};
	m_LocalOBBRevision = next.fetch_add(1, std::memory_order_relaxed);
    NotifySourceChanged(SourceChange::Bounds);
}

void VansGraphics::VansMesh::ExpandLocalBounds(const glm::vec3& point)
{
	if (!m_HasLocalBounds)
	{
		m_LocalBoundsMin = point;
		m_LocalBoundsMax = point;
		m_HasLocalBounds = true;
		return;
	}

	m_LocalBoundsMin = glm::min(m_LocalBoundsMin, point);
	m_LocalBoundsMax = glm::max(m_LocalBoundsMax, point);
}

void VansGraphics::VansMesh::RebuildLocalBoundsFromRawPositions()
{
	ResetLocalBounds();
	if (m_VertexCount <= 0 || m_MeshRawPositionData.empty())
	{
		return;
	}

	size_t stride = 0;
	const size_t vertexCount = static_cast<size_t>(m_VertexCount);
	if (m_MeshRawPositionData.size() >= vertexCount * 8)
		stride = 8;
	else if (m_MeshRawPositionData.size() >= vertexCount * 4)
		stride = 4;
	else if (m_MeshRawPositionData.size() >= vertexCount * 3)
		stride = 3;
	else
		return;

	std::vector<glm::vec3> positions;
	positions.reserve(vertexCount);
	for (size_t i = 0; i < vertexCount; ++i)
	{
		const size_t offset = i * stride;
		const glm::vec3 position(
			m_MeshRawPositionData[offset + 0],
			m_MeshRawPositionData[offset + 1],
			m_MeshRawPositionData[offset + 2]);
		ExpandLocalBounds(position);
		positions.push_back(position);
	}
	m_TextureUnitsPerUV = VansGraphics::TextureUnitsPerUV(positions, m_MeshRawTexCoordData, m_MeshTriangleIndex);
	RebuildLocalOBBFromPositions(positions);
}

void VansGraphics::VansMesh::RebuildLocalOBBFromPositions(const std::vector<glm::vec3>& positions)
{
	if (positions.empty())
	{
		PublishLocalOBB({});
		return;
	}

	glm::vec3 mean(0.0f);
	for (const glm::vec3& p : positions)
		mean += p;
	mean /= static_cast<float>(positions.size());

	glm::mat3 covariance(0.0f);
	for (const glm::vec3& p : positions)
	{
		const glm::vec3 d = p - mean;
		covariance[0][0] += d.x * d.x;
		covariance[0][1] += d.x * d.y;
		covariance[0][2] += d.x * d.z;
		covariance[1][0] += d.y * d.x;
		covariance[1][1] += d.y * d.y;
		covariance[1][2] += d.y * d.z;
		covariance[2][0] += d.z * d.x;
		covariance[2][1] += d.z * d.y;
		covariance[2][2] += d.z * d.z;
	}
	covariance /= static_cast<float>(positions.size());

	std::array<std::array<glm::vec3, 3>, 2> candidateAxes = {
		std::array<glm::vec3, 3>{
			glm::vec3(1.0f, 0.0f, 0.0f),
			glm::vec3(0.0f, 1.0f, 0.0f),
			glm::vec3(0.0f, 0.0f, 1.0f)
		},
		std::array<glm::vec3, 3>{
			glm::vec3(1.0f, 0.0f, 0.0f),
			glm::vec3(0.0f, 1.0f, 0.0f),
			glm::vec3(0.0f, 0.0f, 1.0f)
		}
	};

	const glm::vec3 axis0 = PowerIterateSymmetric(covariance, MaxDiagonalAxis(covariance));
	const float eigen0 = glm::dot(axis0, covariance * axis0);
	const glm::mat3 deflated = DeflateSymmetric(covariance, axis0, eigen0);
	const glm::vec3 axis1Seed = OrthogonalFallback(axis0);
	const glm::vec3 axis1 = PowerIterateSymmetric(deflated, axis1Seed);
	candidateAxes[1] = MakeOrthonormalBasis(axis0, axis1);

	VansMeshLocalOBB best;
	float bestScore = (std::numeric_limits<float>::max)();
	for (const auto& axes : candidateAxes)
	{
		VansMeshLocalOBB candidate = BuildOBBForBasis(positions, axes);
		const float score = OBBVolumeScore(candidate);
		if (score < bestScore)
		{
			best = candidate;
			bestScore = score;
		}
	}
	PublishLocalOBB(best);
}

void VansGraphics::VansMesh::ConfigureVertexInputLayout(bool import_tangent)
{
	m_VertexDataSize = 8 * sizeof(uint16_t);
	if (import_tangent)
		m_VertexDataSize += 4 * sizeof(uint16_t);

	m_VertexInputBindingDescriptions =
	{
		{
			0,
			m_VertexDataSize,
			VK_VERTEX_INPUT_RATE_VERTEX
		}
	};

	m_VertexInputAttributeDescriptions =
	{
		{
			 0,
			 0,
			 VK_FORMAT_R16G16B16_SFLOAT,
			 0
		 },
		 {
			 1,
			 0,
			 VK_FORMAT_R16G16_SFLOAT,
			 3 * sizeof(uint16_t)
		 },
		 {
			 2,
			 0,
			 VK_FORMAT_R16G16B16_SFLOAT,
			 5 * sizeof(uint16_t)
		 }
	};
	if (import_tangent)
	{
		m_VertexInputAttributeDescriptions.push_back(
			{
				3,
				0,
				VK_FORMAT_R16G16B16A16_SFLOAT,
				8 * sizeof(uint16_t)
			}
		);
	}
}

void VansGraphics::VansMesh::ReleaseCpuImportDataAfterUpload()
{
	decltype(m_MeshRawData){}.swap(m_MeshRawData);
	if (!m_MeshRawPositionDataEnableCPURead)
	{
		decltype(m_MeshRawPositionData){}.swap(m_MeshRawPositionData);
		decltype(m_MeshRawTexCoordData){}.swap(m_MeshRawTexCoordData);
		decltype(m_MeshTriangleIndex){}.swap(m_MeshTriangleIndex);
	}
}

void VansGraphics::VansMesh::DiscardRenderImportData()
{
	ReleaseCpuImportDataAfterUpload();
	for (auto* slice : m_SubMeshes)
		slice->ReleaseCpuImportDataAfterUpload();
}

bool VansGraphics::VansMesh::HasGpuGeometry() const
{
	if (!m_IsMultiMesh)
		return m_VertexBuffer.GetNativeBuffer() && m_IndexBuffer.GetNativeBuffer();
	return !m_SubMeshes.empty() && std::all_of(m_SubMeshes.begin(), m_SubMeshes.end(),
		[](const VansMesh* slice) { return slice->HasGpuGeometry(); });
}

bool VansGraphics::VansMesh::UploadRawMeshToGpu(
	VkDevice& logic_device,
	VkQueue& queue,
	VansVKCommandBuffer* commandbuffer,
	const char* context,
	bool keepImportDataAfterUpload)
{
	NotifyGeometryContentChanged();
	const char* label = context ? context : "VansMesh";
	if (commandbuffer == nullptr || m_MeshRawData.empty() || m_MeshTriangleIndex.empty())
	{
		VANS_LOG_ERROR("[" << label << "] Cannot upload empty mesh data");
		return false;
	}

	VkDeviceSize vertexBufferSize = m_MeshRawData.size() * sizeof(uint16_t);

	// 源数据和缓存仍保持 32 位，只压缩 GPU 上传，避免影响 CPU 物理数据。
	// 光追命中着色器把索引缓冲声明为 uint[]，所以光追网格不参与压缩。
	std::vector<uint16_t> compactIndexData;
	if (const char* reason = PrepareTriangleUpload(m_VertexCount, m_VertexDataSize,
		m_MeshRawData.size(), m_IndexCount, m_MeshTriangleIndex, !m_SupportRayTracing, compactIndexData))
	{
		VANS_LOG_ERROR("[" << label << "] Rejected mesh " << m_AssetName << " before upload: " << reason);
		return false;
	}
	const bool canUseUint16 = !compactIndexData.empty();

	const VkIndexType uploadIndexType = canUseUint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	const VkFormat uploadIndexFormat = canUseUint16 ? VK_FORMAT_R16_UINT : VK_FORMAT_R32_UINT;
	const VkDeviceSize indexElementSize = canUseUint16 ? sizeof(uint16_t) : sizeof(uint32_t);
	const VkDeviceSize indexBufferSize = m_MeshTriangleIndex.size() * indexElementSize;
	const void* indexUploadData = canUseUint16
		? static_cast<const void*>(compactIndexData.data())
		: static_cast<const void*>(m_MeshTriangleIndex.data());

	VansVKBuffer stagingVertexBuffer;
	if (!stagingVertexBuffer.CreatVulkanBuffer(logic_device,
		vertexBufferSize,
		VK_FORMAT_UNDEFINED,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to create vertex staging buffer. bytes=" << vertexBufferSize);
		return false;
	}

	VansVKBuffer stagingIndexBuffer;
	if (!stagingIndexBuffer.CreatVulkanBuffer(logic_device,
		indexBufferSize,
		VK_FORMAT_UNDEFINED,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to create index staging buffer. bytes=" << indexBufferSize);
		stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
		return false;
	}

	if (!stagingVertexBuffer.SetBufferData(m_MeshRawData.data(), 0, vertexBufferSize) ||
		!stagingIndexBuffer.SetBufferData(indexUploadData, 0, indexBufferSize))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to upload staging mesh data");
		stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
		stagingIndexBuffer.DestroyVulkanBuffer(logic_device);
		return false;
	}

	// 排布工具按需读取当前 GPU 几何，无须常驻一份 CPU 顶点副本或重新访问导入源文件。
	VkBufferUsageFlags vertexUsage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	VkBufferUsageFlags indexUsage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	if (m_SupportRayTracing)
	{
		vertexUsage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
			| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
			| VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		indexUsage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
			| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
			| VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	}

	if (!m_VertexBuffer.CreatVulkanBuffer(logic_device,
		vertexBufferSize,
		VK_FORMAT_R16_SFLOAT,
		vertexUsage,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to create GPU vertex buffer. bytes=" << vertexBufferSize);
		stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
		stagingIndexBuffer.DestroyVulkanBuffer(logic_device);
		return false;
	}

	if (!m_IndexBuffer.CreatVulkanBuffer(logic_device,
		indexBufferSize,
		uploadIndexFormat,
		indexUsage,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to create GPU index buffer. bytes=" << indexBufferSize);
		stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
		stagingIndexBuffer.DestroyVulkanBuffer(logic_device);
		return false;
	}

	if (!commandbuffer->BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to begin mesh GPU upload command buffer");
		stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
		stagingIndexBuffer.DestroyVulkanBuffer(logic_device);
		return false;
	}

	commandbuffer->CopyBuffer(stagingVertexBuffer.GetNativeBuffer(), m_VertexBuffer.GetNativeBuffer(), 0, 0, vertexBufferSize);
	commandbuffer->CopyBuffer(stagingIndexBuffer.GetNativeBuffer(), m_IndexBuffer.GetNativeBuffer(), 0, 0, indexBufferSize);

	if (!commandbuffer->EndCommandBufferRecord()
		|| !VansVKCommandBuffer::SubmitCommands(queue, logic_device, { commandbuffer->GetVKCommandBuffer() }, {}, {}, commandbuffer->m_CommandBufferFinishSubmitFence)
		|| !commandbuffer->ResetCommandBuffer(false))
	{
		VANS_LOG_ERROR("[" << label << "] Failed to submit mesh GPU upload");
		stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
		stagingIndexBuffer.DestroyVulkanBuffer(logic_device);
		return false;
	}

	stagingVertexBuffer.DestroyVulkanBuffer(logic_device);
	stagingIndexBuffer.DestroyVulkanBuffer(logic_device);
	m_IndexType = uploadIndexType;
    m_VertexBuffer.SetAllocationDiagnosticName(("Mesh/Vertex/" + m_AssetName).c_str());
    m_IndexBuffer.SetAllocationDiagnosticName(("Mesh/Index/" + m_AssetName).c_str());

	if (!keepImportDataAfterUpload)
		ReleaseCpuImportDataAfterUpload();
    NotifySourceChanged(SourceChange::GpuGeometry);
	return true;
}

bool VansGraphics::VansMesh::TryLoadMeshCache(
	VkDevice& logic_device,
	VkQueue& queue,
	VansVKCommandBuffer* commandbuffer,
	const std::string& cachePath,
	const std::string& sourcePath,
	bool import_tangent,
	bool supportRayTracing,
	bool needCPUData,
	bool expectMultiMesh,
	float scaleFactor,
	bool trustCacheWithoutSource,
	const Vans::VansReadFileLease* cacheFile,
	const Vans::VansFileFingerprint* verifiedSource,
	bool triangleDataOnly)
{
	if (cachePath.empty() || (cacheFile && !*cacheFile))
		return false;

	Vans::VansFileFingerprint sourceStamp;
	if (!trustCacheWithoutSource &&
		!Vans::ComputeFileFingerprint(sourcePath, sourceStamp, nullptr, verifiedSource))
		return false;

	Vans::VansReadFileLease file;
	if (!cacheFile && Vans::VansOpenRead(cachePath, file))
		return false;

	VansMeshCacheReader in(cacheFile ? *cacheFile : file);
	MeshCacheHeader header{};
	if (!ReadPod(in, header) ||
		!MeshCacheHeaderMatches(header, sourceStamp, import_tangent, expectMultiMesh, scaleFactor, trustCacheWithoutSource))
	{
		return false;
	}

	for (auto* subMesh : m_SubMeshes)
		delete subMesh;
	m_SubMeshes.clear();
	m_SubmeshMaterialInfos.clear();
	m_HasAnimation = false;
	m_AnimImportResult = {};

	auto readMeshChunk = [&](VansMesh& mesh) -> bool
	{
		MeshCacheChunkHeader chunk{};
		if (!ReadPod(in, chunk) || chunk.vertexCount <= 0 || chunk.indexCount <= 0 ||
			(chunk.flags & ~kMeshChunkHasLodSkin) != 0)
			return false;

		mesh.m_VertexCount = chunk.vertexCount;
		mesh.m_IndexCount = chunk.indexCount;
		mesh.m_LogicalDevice = logic_device;
		mesh.m_MeshRawPositionDataEnableCPURead = needCPUData;
		mesh.m_SupportRayTracing = supportRayTracing;
		mesh.m_MeshRawDataCPULoaded = true;
		if (!ReadString(in, mesh.m_SourceMaterialName) ||
			!ReadString(in, mesh.m_SourceNodeName) ||
			!ReadString(in, mesh.m_SourceNodePath) ||
			!ReadPod(in, mesh.m_SourceNodeBindModelTransform) ||
			!ReadVector(in, mesh.m_MeshRawData, triangleDataOnly) ||
			!ReadVector(in, mesh.m_MeshRawPositionData) ||
			!ReadVector(in, mesh.m_MeshRawTexCoordData, triangleDataOnly) ||
			!ReadVector(in, mesh.m_MeshTriangleIndex) ||
            !ReadVector(in, mesh.m_VegetationWind.bones) ||
            !ReadVector(in, mesh.m_VegetationWind.vertices) ||
            !ReadPod(in, mesh.m_VegetationWind.maximumDisplacement))
		{
			return false;
		}

        std::string windError;
        if (!Vans::ValidateVegetationWindData(mesh.m_VegetationWind, windError) ||
            (!mesh.m_VegetationWind.Empty() && mesh.m_VegetationWind.vertices.size()!=size_t(mesh.m_VertexCount))) return false;
		mesh.m_LodSkin={};
		auto& skin=mesh.m_LodSkin;
		std::vector<VansGraphics::VansSkinInfluenceRow> skinRows;
		if ((chunk.flags & kMeshChunkHasLodSkin) &&
			(!mesh.m_VegetationWind.Empty() || !expectMultiMesh ||
			 !ReadPod(in,skin.paletteSignature) || !ReadPod(in,skin.boneCount) ||
			 !ReadPod(in,skin.sourceSection) || !ReadVector(in,skinRows) ||
			 !VansGraphics::VansSkinInfluenceRow::Unpack(skinRows,size_t(chunk.vertexCount),skin.vertices) ||
			 !skin.IsValid(size_t(chunk.vertexCount))))
			return false;
		mesh.ConfigureVertexInputLayout(import_tangent);
		if (chunk.vertexDataSize != 0 && chunk.vertexDataSize != mesh.m_VertexDataSize)
			return false;
		mesh.RebuildLocalBoundsFromRawPositions();
		if (!HasMeshGpuUploadTarget(logic_device, queue, commandbuffer))
			return true;
		return mesh.UploadRawMeshToGpu(logic_device, queue, commandbuffer, "MeshCache", false);
	};

	if (expectMultiMesh)
	{
		m_IsMultiMesh = true;
		m_SupportRayTracing = false;
		for (uint32_t i = 0; i < header.submeshCount; ++i)
		{
			VansMesh* slice = new VansMesh(needCPUData, supportRayTracing);
			slice->m_IsSubmesh = true;
			if (!readMeshChunk(*slice))
			{
				delete slice;
				for (auto* subMesh : m_SubMeshes)
					delete subMesh;
				m_SubMeshes.clear();
				m_SubmeshMaterialInfos.clear();
				return false;
			}
			FBXSubmeshMaterialInfo info;
			if (!ReadMaterialInfo(in, info))
			{
				delete slice;
				for (auto* subMesh : m_SubMeshes)
					delete subMesh;
				m_SubMeshes.clear();
				m_SubmeshMaterialInfos.clear();
				return false;
			}
			m_SubMeshes.push_back(slice);
			m_SubmeshMaterialInfos.push_back(std::move(info));
		}
	}
	else
	{
		m_IsMultiMesh = false;
		m_SupportRayTracing = supportRayTracing;
		if (!readMeshChunk(*this))
			return false;
	}

	VANS_LOG("[MeshCache] Hit " << cachePath);
	return true;
}

bool VansGraphics::VansMesh::SaveMeshCache(
	const std::string& cachePath,
	const std::string& sourcePath,
	bool import_tangent,
	bool expectMultiMesh,
	float scaleFactor,
	const Vans::VansFileFingerprint* verifiedSource) const
{
	if (cachePath.empty())
		return false;

	Vans::VansFileFingerprint sourceStamp;
	if (!Vans::ComputeFileFingerprint(sourcePath, sourceStamp, nullptr, verifiedSource))
		return false;

    const std::size_t sectionCount = expectMultiMesh ? m_SubMeshes.size() : 1;
    Vans::VansMeshCacheWriter writer;
    std::string error;
    if (!writer.Open(cachePath, sourceStamp, import_tangent, expectMultiMesh, scaleFactor, sectionCount, error))
        return false;
    for (std::size_t index = 0; index < sectionCount; ++index)
    {
        const auto* mesh = expectMultiMesh ? m_SubMeshes[index] : this;
        if (!mesh)
            return false;
        const auto* material = index < m_SubmeshMaterialInfos.size() ? &m_SubmeshMaterialInfos[index] : nullptr;
        const Vans::VansMeshCacheSection view{
            mesh->m_VertexCount, mesh->m_IndexCount, mesh->m_VertexDataSize,
            mesh->m_SourceMaterialName, mesh->m_SourceNodeName, mesh->m_SourceNodePath,
            mesh->m_SourceNodeBindModelTransform, mesh->m_MeshRawData, mesh->m_MeshRawPositionData,
            mesh->m_MeshRawTexCoordData, mesh->m_MeshTriangleIndex, mesh->m_VegetationWind,
            &mesh->m_LodSkin, material
        };
        if (!writer.Append(view, error))
            return false;
    }
    return writer.Commit(error);
}



void VansGraphics::VansMesh::NotifyGeometryContentChanged()
{
    m_VegetationWindVertexBuffer.reset();
    static std::atomic<std::uint64_t> next{1};
    m_GeometryContentRevision=next.fetch_add(1,std::memory_order_relaxed);
    NotifySourceChanged(SourceChange::Content);
}

std::uint64_t VansGraphics::VansMesh::AddSourceChangeObserver(SourceChangeObserver observer)
{
    const auto token=m_NextSourceChangeObserver++;
    m_SourceChangeObservers.emplace(token,std::move(observer));return token;
}

void VansGraphics::VansMesh::RemoveSourceChangeObserver(std::uint64_t token)
{ m_SourceChangeObservers.erase(token); }

void VansGraphics::VansMesh::NotifySourceChanged(SourceChange change)
{
    // 资源写入边界允许依赖者更换其订阅；仅在真实变更时复制回调。
    std::vector<SourceChangeObserver> observers;observers.reserve(m_SourceChangeObservers.size());
    for(const auto& observer:m_SourceChangeObservers)observers.push_back(observer.second);
    for(const auto& observer:observers)observer(change);
}

std::shared_ptr<const VansVKBuffer> VansGraphics::VansMesh::CaptureVegetationWindVertexBuffer(VkDevice device)
{
    if(device==VK_NULL_HANDLE || device!=m_LogicalDevice)
        throw std::runtime_error("Wind vertex buffer requires the mesh's Vulkan device");
    if(m_VegetationWindVertexBuffer)return m_VegetationWindVertexBuffer;
    const Vans::VansVegetationWindVertex empty;
    const auto& wind=m_VegetationWind;
    const size_t bytes=wind.Empty()?sizeof(empty):wind.vertices.size()*sizeof(empty);
    if(bytes>size_t(std::numeric_limits<int>::max()))
        throw std::runtime_error("Vegetation wind buffer exceeds upload capacity");
    // 所有批次共享静态顶点数据；最后一个网格/在途批次释放后再销毁底层分配。
    auto buffer=std::shared_ptr<VansVKBuffer>(new VansVKBuffer,[device](VansVKBuffer* value) mutable {
        value->DestroyVulkanBuffer(device);
        delete value;
    });
    if(!buffer->CreatVulkanBuffer(device,bytes,VK_FORMAT_R32_SFLOAT,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
        !buffer->SetBufferData(wind.Empty()?static_cast<const void*>(&empty):wind.vertices.data(),0,bytes))
        throw std::runtime_error("Vegetation wind vertex buffer upload failed");
    buffer->SetAllocationDiagnosticName(("Vegetation/WindVertex/" + m_AssetName).c_str());
    m_VegetationWindVertexBuffer=std::move(buffer);
    return m_VegetationWindVertexBuffer;
}

VansGraphics::VansMesh::VansMesh(bool needCPUData, bool supportRayTracing)
{
    NotifyGeometryContentChanged();
	m_MeshRawPositionDataEnableCPURead = needCPUData;
	m_SupportRayTracing = supportRayTracing;
}

bool VansGraphics::VansMesh::CaptureTriangleMeshData(std::uint64_t maximumBytes,
	std::shared_ptr<const Vans::VansTriangleMeshData>& output,std::string& error) const
try
{
	std::uint64_t hash=Vans::VANS_FNV1A64_OFFSET_BASIS,bytes=0;
	const auto append=[&](const VansMesh& mesh)
	{
		hash=Vans::ContinueMemoryFnv1a64(hash,&mesh.m_VertexCount,sizeof(mesh.m_VertexCount));
		const auto vertices=mesh.m_MeshRawPositionData.size(),indices=mesh.m_MeshTriangleIndex.size();
		hash=Vans::ContinueMemoryFnv1a64(hash,&vertices,sizeof(vertices));
		hash=Vans::ContinueMemoryFnv1a64(hash,&indices,sizeof(indices));
		hash=Vans::ContinueMemoryFnv1a64(hash,mesh.m_MeshRawPositionData.data(),vertices*sizeof(float));
		hash=Vans::ContinueMemoryFnv1a64(hash,mesh.m_MeshTriangleIndex.data(),indices*sizeof(int));
		bytes+=vertices*sizeof(float)+indices*sizeof(std::uint32_t);
	};
	if(m_IsMultiMesh)
	{
		for(const auto* part:m_SubMeshes)
		{ if(!part) { error="CPU snapshot contains a missing submesh"; return false; } append(*part); }
	}
	else append(*this);
	if(bytes>maximumBytes) { error="CPU triangle snapshot exceeds the consumer memory budget"; return false; }
	if(m_CpuTriangleSnapshot && m_CpuTriangleSnapshotHash==hash)
	{ output=m_CpuTriangleSnapshot; error.clear(); return true; }
	auto candidate=std::make_shared<Vans::VansTriangleMeshData>();
	if(!CopyTriangleMeshData(*candidate,error)) return false;
	m_CpuTriangleSnapshot=std::move(candidate); m_CpuTriangleSnapshotHash=hash;
	output=m_CpuTriangleSnapshot; error.clear(); return true;
}
catch(const std::bad_alloc&) { error="CPU triangle snapshot allocation failed"; return false; }

bool VansGraphics::VansMesh::CopyTriangleMeshData(
	Vans::VansTriangleMeshData& output,
	std::string& error) const
{
	Vans::VansTriangleMeshData data;
	const auto append = [&data, &error](const VansMesh& mesh)
	{
		return Vans::AppendRawMeshTriangles(mesh.m_VertexCount, mesh.m_MeshRawPositionData,
			mesh.m_MeshTriangleIndex, mesh.m_AssetName, data, error);
	};

	if (m_IsMultiMesh)
	{
		if (m_SubMeshes.empty())
		{
			error = "Multi-mesh has no submeshes: " + m_AssetName;
			return false;
		}
		for (const VansMesh* subMesh : m_SubMeshes)
		{
			if (!subMesh || !append(*subMesh)) return false;
		}
	}
	else if (!append(*this))
	{
		return false;
	}

	output = std::move(data);
	error.clear();
	return true;
}

void VansGraphics::VansMesh::LoadMesh(VkDevice& logic_device, VkQueue& queue,
	VansVKCommandBuffer* commandbuffer, const std::string& file_name, bool import_tangent,
	const std::string& cachePath, bool trustCacheWithoutSource, float scaleFactor,
	const Vans::VansReadFileLease* cacheFile,
	const Vans::VansFileFingerprint* verifiedSource,
	bool triangleDataOnly)
{
	NotifyGeometryContentChanged();
	VANS_LOG("Load Mesh : " << file_name);
	m_LogicalDevice = logic_device;
	m_MeshRawDataCPULoaded = false;
	m_VertexCount = 0;
	ResetLocalBounds();
	if (TryLoadMeshCache(logic_device, queue, commandbuffer,
		cachePath, file_name, import_tangent, m_SupportRayTracing,
		m_MeshRawPositionDataEnableCPURead, false, scaleFactor, trustCacheWithoutSource, cacheFile,
		verifiedSource, triangleDataOnly))
	{
		return;
	}
	if (trustCacheWithoutSource)
	{
		VANS_LOG_ERROR("[MeshCache] Required cooked mesh cache was rejected: " << cachePath);
		return;
	}
	Vans::VansStaticMeshSource imported;
	std::string error;
	if (!Vans::ReadStaticMeshSource(file_name, import_tangent, scaleFactor, imported, error))
	{
		VANS_LOG_ERROR("[MeshImport] " << error);
		return;
	}
	m_MeshRawData = std::move(imported.packedVertices);
	m_MeshRawPositionData = std::move(imported.positionsAndNormals);
	m_MeshRawTexCoordData = std::move(imported.texCoords);
	m_MeshTriangleIndex = std::move(imported.indices);
	m_VertexCount = imported.vertexCount;
	m_IndexCount = m_MeshTriangleIndex.size();
	m_VegetationWind = std::move(imported.wind);
	RebuildLocalBoundsFromRawPositions();
	m_MeshRawDataCPULoaded = true;

	ConfigureVertexInputLayout(import_tangent);
	SaveMeshCache(cachePath, file_name, import_tangent, false, scaleFactor, verifiedSource);
	if (!HasMeshGpuUploadTarget(logic_device, queue, commandbuffer))
		return;
	UploadRawMeshToGpu(logic_device, queue, commandbuffer, "VansMesh", false);
}

void VansGraphics::VansMesh::BuildBLAS(VansVKDevice& device, VansVKCommandBuffer& commandBuffer)
{
	m_Blas.Build(device, commandBuffer, *this, GetGpuBuffers());
}

void VansGraphics::VansMesh::DestroyBLAS(VansVKDevice& device)
{
	m_Blas.Destroy(device);
}

void VansGraphics::VansMesh::ReleaseASTempData(VkDevice& logic_device)
{
	m_Blas.scratch.DestroyVulkanBuffer(logic_device);
}

void VansGraphics::VansMeshBLAS::Build(VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
	const VansMesh& mesh, VansMeshGpuBuffers buffers, Mode mode)
{
	Build(device, commandBuffer, RayBuild::Mesh(mesh), buffers, mode);
}

void VansGraphics::VansMeshBLAS::Build(VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
	Triangles input, VansMeshGpuBuffers buffers, Mode mode)
{
	const auto elementBytes = input.indexType == VK_INDEX_TYPE_UINT16 ? 2u :
		input.indexType == VK_INDEX_TYPE_UINT32 ? 4u : 0u;
	if (!TriangleBuffersFit(input.vertexCount, input.stride, buffers.vertices.GetBufferSize(),
		input.indexCount, elementBytes, buffers.indices.GetBufferSize()) ||
		!buffers.vertices.GetNativeBuffer() || !buffers.indices.GetNativeBuffer())
		throw std::runtime_error("BLAS triangle buffers do not cover the geometry for " + input.name);
	VkDevice logic_device = device.GetLogicDevice();
	auto geometry = RayBuild::Triangles(input);
	geometry.geometry.triangles.vertexData.deviceAddress = buffers.vertices.GetDeviceAddress(logic_device);
	geometry.geometry.triangles.indexData.deviceAddress = buffers.indices.GetDeviceAddress(logic_device);
	const auto component = input.positionFormat == VK_FORMAT_R16G16B16A16_SFLOAT ? 2u : 4u;
	if (input.stride % component || input.stride < 3 * component ||
		!RayBuild::AddressRange(geometry.geometry.triangles.vertexData.deviceAddress,
			VkDeviceSize(input.vertexCount) * input.stride, component) ||
		!RayBuild::AddressRange(geometry.geometry.triangles.indexData.deviceAddress,
			VkDeviceSize(input.indexCount) * elementBytes, elementBytes))
		throw std::runtime_error("Invalid BLAS triangle address, stride or range for " + input.name);
	Build(device, commandBuffer, geometry, input.indexCount / 3, input.name, mode);
}

void VansGraphics::VansMeshBLAS::Build(VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
	const VkAccelerationStructureGeometryKHR& geometry, uint32_t primitiveCount, const std::string& name, Mode mode)
{
	VkDevice logic_device = device.GetLogicDevice();
	auto buildGeometryInfo = RayBuild::Describe(geometry, mode != Mode::Static);
	const auto layout = RayBuild::DescribeLayout(geometry, primitiveCount, buildGeometryInfo.flags);
	if (!primitiveCount || (mode == Mode::Refit && !handle) || (handle && !(layout == m_BuildLayout)))
		throw std::runtime_error("BLAS build is incompatible with its allocated geometry for " + name);
	if (mode == Mode::Refit)
	{
		buildGeometryInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
		buildGeometryInfo.srcAccelerationStructure = handle;
	}

	VkAccelerationStructureBuildRangeInfoKHR buildRangeInfo{};
	buildRangeInfo.firstVertex = 0;
	buildRangeInfo.primitiveCount = primitiveCount;
	buildRangeInfo.primitiveOffset = 0;
	buildRangeInfo.transformOffset = 0;

	if (!handle)
	{
		const auto sizes = RayBuild::Measure(device, buildGeometryInfo, primitiveCount);
		m_RequiredScratch = sizes.requiredScratch;
		m_BuildLayout = layout;

		if (!storage.CreatVulkanBuffer(
			logic_device,
			sizes.storage,
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) throw std::runtime_error("BLAS buffer allocation failed");

		VkAccelerationStructureCreateInfoKHR accelCreateInfo = {};
		accelCreateInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		accelCreateInfo.buffer = storage.GetNativeBuffer();
		accelCreateInfo.size = sizes.storage;
		accelCreateInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

		device.CreateAccelerationStructure(&accelCreateInfo, &handle);
		if (!handle) throw std::runtime_error("BLAS creation failed");

		if (!scratch.CreatVulkanBuffer(
			logic_device,
			sizes.scratch,
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) throw std::runtime_error("BLAS buffer allocation failed");
		storage.SetAllocationDiagnosticName(("AS/BLAS/Storage/"+name).c_str());
		scratch.SetAllocationDiagnosticName(("AS/BLAS/BuildScratch/"+name).c_str());
	}
	buildGeometryInfo.dstAccelerationStructure = handle;
	buildGeometryInfo.scratchData.deviceAddress = RayBuild::CheckedScratch(device, scratch, m_RequiredScratch);

	// Create acceleration structure.
	const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &buildRangeInfo;
	commandBuffer.BuildAccelerationStructures(&buildGeometryInfo, pRangeInfo);
}

void VansGraphics::VansMeshBLAS::Destroy(VansVKDevice& device)
{
	VkDevice logic_device = device.GetLogicDevice();
	if (handle != VK_NULL_HANDLE)
	{
		device.DestroyAccelerationStructure(handle);
		handle = VK_NULL_HANDLE;
	}
	storage.DestroyVulkanBuffer(logic_device);
	scratch.DestroyVulkanBuffer(logic_device);
}

// ============================================================================
// InitFromRawData: build a mesh from pre-computed vertex and index arrays.
// ============================================================================
void VansGraphics::VansMesh::InitFromRawData(
	VkDevice device,
	const void* vertexData, uint32_t vertexCount, uint32_t vertexStride,
	const uint32_t* indexData, uint32_t indexCount,
	const std::vector<VkVertexInputBindingDescription>& bindings,
	const std::vector<VkVertexInputAttributeDescription>& attribs,
	const std::vector<float>& rawPositionData)
{
	NotifyGeometryContentChanged();
	m_LogicalDevice = device;
	m_VertexCount   = static_cast<int>(vertexCount);
	m_IndexCount    = static_cast<int>(indexCount);
	m_VertexDataSize = vertexStride;
	m_IndexType = VK_INDEX_TYPE_UINT32;

	m_VertexInputBindingDescriptions   = bindings;
	m_VertexInputAttributeDescriptions = attribs;

	if (!rawPositionData.empty())
	{
		m_MeshRawPositionData = rawPositionData;
		// 程序化上传不保留 CPU 索引表，不借用先前导入几何的索引作为覆盖证明。
		RebuildLocalBoundsFromRawPositions();
	}
	else
	{
		ResetLocalBounds();
	}

	// Vertex buffer
	VkDeviceSize vbSize = static_cast<VkDeviceSize>(vertexStride) * vertexCount;
	m_VertexBuffer.CreatVulkanBuffer(device, vbSize, VK_FORMAT_R32_SFLOAT,
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	m_VertexBuffer.SetBufferData(vertexData, 0, vbSize);

	// Index buffer
	VkDeviceSize ibSize = sizeof(uint32_t) * indexCount;
	m_IndexBuffer.CreatVulkanBuffer(device, ibSize, VK_FORMAT_R32_UINT,
		VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	m_IndexBuffer.SetBufferData(indexData, 0, ibSize);
    m_VertexBuffer.SetAllocationDiagnosticName(("Mesh/Vertex/" + m_AssetName).c_str());
    m_IndexBuffer.SetAllocationDiagnosticName(("Mesh/Index/" + m_AssetName).c_str());
    NotifySourceChanged(SourceChange::GpuGeometry);
}
