#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include <assimp/matrix4x4.h>

#include "../VansGraphicsBuffer.h"
#include "../VansAsset.h"
#include "../../AssetCore/VansSkeletalMeshImportSettings.h"
#include "../../AssetCore/VansTriangleMeshData.h"
#include "../../AssetCore/VansVegetationWindData.h"
#include "VansVKBuffer.h"
#include "../../AnimationCore/VansAnimationTypes.h"
#include "VansSubMesh.h"
#include <array>
#include <GLM/glm.hpp>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
using namespace VansGraphics;

struct aiScene;
struct aiMesh;
namespace Vans { class VansReadFileLease; struct VansFileFingerprint; }
namespace VansGraphics { class VansVKDevice; class VansVKCommandBuffer; }

namespace VansGraphics
{
	enum class VansMeshCacheBuildStatus
	{
		Current,
		Cooked,
		NotEligible,
		Failed
	};

	struct VansMeshLocalOBB
	{
		glm::vec3 center = glm::vec3(0.0f);
		std::array<glm::vec3, 3> axes = {
			glm::vec3(1.0f, 0.0f, 0.0f),
			glm::vec3(0.0f, 1.0f, 0.0f),
			glm::vec3(0.0f, 0.0f, 1.0f)
		};
		glm::vec3 halfExtent = glm::vec3(0.0f);
		bool valid = false;

		bool IsValid() const
		{
			return valid && glm::all(glm::greaterThanEqual(halfExtent, glm::vec3(0.0f)));
		}
	};

	struct IndexBufferParameters
	{
		VkBuffer Buffer;
		VkDeviceSize MemoryOffset;
		VkIndexType IndexType;
	};

	struct VertexBufferParameters 
	{
		VkBuffer Buffer;
		VkDeviceSize MemoryOffset;
	};

	struct VansMeshLodSkin
	{
		uint64_t paletteSignature = 0;
		uint32_t boneCount = 0;
		uint32_t sourceSection = 0;
		std::vector<VertexBoneData> vertices;

		bool IsValid(size_t vertexCount) const;
		bool Matches(const Skeleton& skeleton, uint32_t section, size_t vertexCount) const;
		static uint64_t PaletteSignature(const Skeleton& skeleton);
	};

	class VansMesh : public VansAsset
	{
		friend class VansVKCommandBuffer;
		friend class VansRayTracing;

	private:
		VansVKBuffer m_VertexBuffer;
		Vans::VansVegetationWindData m_VegetationWind;
		VansMeshLodSkin m_LodSkin;
		std::shared_ptr<const VansVKBuffer> m_VegetationWindVertexBuffer;

		//VansVKBuffer m_VertexPositionBuffer;

		VansVKBuffer m_IndexBuffer;
		mutable std::uint64_t m_CpuTriangleSnapshotHash = 0;
		mutable std::shared_ptr<const Vans::VansTriangleMeshData> m_CpuTriangleSnapshot;

		// GPU 上传时确定实际索引格式。可表示为 16 位的普通网格使用 UINT16；
		// 光追命中着色器仍按 uint[] 读取，因此光追网格继续使用 UINT32。
		VkIndexType m_IndexType = VK_INDEX_TYPE_UINT32;

	public :

		VansMesh(bool needCPUData = false, bool supportRayTracing = false);
		void DiscardRenderImportData();
		bool HasGpuGeometry() const;
		bool RetainsCpuGeometry() const { return m_MeshRawPositionDataEnableCPURead; }

		// Initialise the mesh from raw vertex/index data (no file I/O, no Assimp).
		// Used by procedural generators that want to produce a standard VansMesh
		// compatible with BindMesh / GetMeshRawPositionData / etc.
		void InitFromRawData(
			VkDevice device,
			const void* vertexData, uint32_t vertexCount, uint32_t vertexStride,
			const uint32_t* indexData, uint32_t indexCount,
			const std::vector<VkVertexInputBindingDescription>& bindings,
			const std::vector<VkVertexInputAttributeDescription>& attribs,
			const std::vector<float>& rawPositionData = {});

		VertexBufferParameters GetVertexBufferParameter();

		IndexBufferParameters GetIndexBufferParameter();

		const Vans::VansVegetationWindData& GetVegetationWindData() const { return m_VegetationWind; }
		const VansMeshLodSkin& GetLodSkin() const { return m_LodSkin; }
		const std::vector<uint16_t>& GetPackedImportVertices() const { return m_MeshRawData; }
		// 仅由 GPU 资源创建线程调用；批次持有不可变快照，网格重载不改写旧描述符的数据。
		std::shared_ptr<const VansVKBuffer> CaptureVegetationWindVertexBuffer(VkDevice device);

		uint32_t GetMeshVertexStride() { return m_VertexDataSize; }

		uint32_t GetMeshVertexCount() const { return m_VertexCount; }
		std::uint64_t GetGeometryContentRevision() const { return m_GeometryContentRevision; }
		void NotifyGeometryContentChanged();

		uint32_t GetIndexCount() { return m_IndexCount; }

		// Physics mesh data access
		const std::vector<float>& GetMeshRawPositionData() const { return m_MeshRawPositionData; }
		const std::vector<int>& GetMeshTriangleIndex() const { return m_MeshTriangleIndex; }
		const std::vector<float>& GetMeshRawTexCoordData() const { return m_MeshRawTexCoordData; }
		float GetPrimaryUvSpan() const { return m_PrimaryUvSpan; }
		bool CopyTriangleMeshData(Vans::VansTriangleMeshData& data, std::string& error) const;
		// CPU 几何消费者共享不可变快照；实际源数据变化后才重新分配。
		bool CaptureTriangleMeshData(std::uint64_t maximumBytes,
			std::shared_ptr<const Vans::VansTriangleMeshData>& data, std::string& error) const;
		bool HasLocalBounds() const { return m_HasLocalBounds; }
		glm::vec3 GetLocalBoundsMin() const { return m_LocalBoundsMin; }
		glm::vec3 GetLocalBoundsMax() const { return m_LocalBoundsMax; }
		bool HasLocalOBB() const { return m_LocalOBB.IsValid(); }
		const VansMeshLocalOBB& GetLocalOBB() const { return m_LocalOBB; }
		bool HasCPUPlacementData() const
		{
			return m_MeshRawPositionDataEnableCPURead && m_MeshRawPositionData.size() >= 24;
		}

		VansVKBuffer& GetBLASVertexBuffer() { return m_VertexBuffer; }

		VansVKBuffer& GetIndexBuffer() { return m_IndexBuffer; }



		~VansMesh()
		{
			for (auto* subMesh : m_SubMeshes)
			{
				delete subMesh;
			}
			m_SubMeshes.clear();
			m_VertexBuffer.DestroyVulkanBuffer(m_LogicalDevice);
			//m_VertexPositionBuffer.DestroyVulkanBuffer(m_LogicalDevice);
			m_IndexBuffer.DestroyVulkanBuffer(m_LogicalDevice);
		}

	public:

		//attribute data
		std::vector<VkVertexInputAttributeDescription> m_VertexInputAttributeDescriptions;

		//vertex bind data
		std::vector <VkVertexInputBindingDescription> m_VertexInputBindingDescriptions;

	private:

		//mesh data
		std::vector<uint16_t> m_MeshRawData;

		std::vector<float> m_MeshRawPositionData;

		// Per-vertex UV coordinates (2 floats per vertex: u, v). Kept on CPU when needCPUData=true.
		std::vector<float> m_MeshRawTexCoordData;
		float m_PrimaryUvSpan = 1.0f;

		std::vector<int> m_MeshTriangleIndex;

		bool m_HasLocalBounds = false;
		glm::vec3 m_LocalBoundsMin = glm::vec3(0.0f);
		glm::vec3 m_LocalBoundsMax = glm::vec3(0.0f);
		VansMeshLocalOBB m_LocalOBB;

		//标记CPU数据释放生效
		bool m_MeshRawDataCPULoaded;

		//标记是否需要访问CPU数据
		bool m_MeshRawPositionDataEnableCPURead;

		VkDevice m_LogicalDevice = VK_NULL_HANDLE;

		uint32_t m_VertexDataSize = 0;

		int m_VertexCount = 0;

		int m_IndexCount = 0;
		std::uint64_t m_GeometryContentRevision = 0;

	public:

		void LoadMesh(VkDevice& logic_device, VkQueue& queue, VansVKCommandBuffer* commandbuffer,
			const std::string& file_name, bool import_tangent = false,
			const std::string& cachePath = {},
			bool trustCacheWithoutSource = false,
			float scaleFactor = 1.0f,
			const Vans::VansReadFileLease* cacheFile = nullptr,
			const Vans::VansFileFingerprint* verifiedSource = nullptr,
			bool triangleDataOnly = false);

		// The MTL/FBX material name that was active when this mesh was loaded as a submesh.
		// Empty for whole-mesh loads.
		std::string m_SourceMaterialName;

		// The aiNode name from which this submesh was collected (set by LoadMultiMesh).
		std::string m_SourceNodeName;
		std::string m_SourceNodePath;
		glm::mat4 m_SourceNodeBindModelTransform = glm::mat4(1.0f);

		// ── Animation metadata (set by LoadMultiMesh when FBX contains bones/animations) ──
		bool m_HasAnimation = false;
		bool m_HasNodeTransformAnimation = false;
		VansAnimationImportResult m_AnimImportResult;

		// Optional path to an external FBX that provides animation clips only.
		// When set, animation clips from this file replace the origin model's clips.
		// Bone weights and skeleton come from the origin model.
		std::string m_ExternAnimationPath;

		// Root motion: when true, the root bone's per-frame translation/rotation
		// is extracted and applied to the entity's world-space transform.
		bool m_RootMotion = false;
		std::string m_RootBoneName;  // optional override; empty = auto-detect

		// True if the FBX scene node tree contains a "Bip01" node (Character Studio rig).
		bool m_HasBip01 = false;
		// Per-submesh bone weight arrays (parallel to m_SubMeshes), kept for reference.
		std::vector<std::vector<VertexBoneData>> m_SubMeshBoneData;

		// Multi-mesh support: when true this mesh acts as a container for per-material slices.
		bool m_IsMultiMesh = false;

		// One VansMesh per aiMesh/material group, populated by LoadMultiMesh.
		std::vector<VansMesh*> m_SubMeshes;

		// Per-submesh material info extracted from the FBX/OBJ file (parallel to m_SubMeshes).
		std::vector<FBXSubmeshMaterialInfo> m_SubmeshMaterialInfos;

		const FBXSubmeshMaterialInfo& GetSubmeshMaterialInfo(std::size_t index) const
		{
			static const FBXSubmeshMaterialInfo defaults;
			if (m_SubmeshMaterialInfos.empty())
				return defaults;
			return index < m_SubmeshMaterialInfos.size() ? m_SubmeshMaterialInfos[index] : m_SubmeshMaterialInfos.front();
		}

		// Internal helper to populate this mesh from an already-loaded aiScene/aiMesh (avoids re-reading files per submesh).
		bool LoadMeshSubmeshFromScene(VkDevice& logic_device, VkQueue& queue, VansVKCommandBuffer* commandbuffer,
			const aiScene* scene, aiMesh* mesh, const aiMatrix4x4* meshTransform = nullptr,
			bool import_tangent = false, bool supportRayTracing = false, float scaleFactor = 1.0f,
			bool keepImportDataAfterUpload = false);

		// Loads the whole file then splits it into per-material VansMesh slices stored in m_SubMeshes.
		// Also populates m_SubmeshMaterialInfos with texture paths and material metadata.
		void LoadMultiMesh(VkDevice& logic_device, VkQueue& queue, VansVKCommandBuffer* commandbuffer,
			const std::string& file_name, bool import_tangent = false,
			bool supportRayTracing = false, bool needCPUData = false, float scaleFactor = 1.0f,
			const Vans::VansSkeletalMeshImportSettings& skeletalImport = Vans::VansSkeletalMeshImportSettings{},
			const std::string& cachePath = {},
			bool trustCacheWithoutSource = false,
			bool extractEmbeddedAnimationClips = true,
			const Vans::VansReadFileLease* cacheFile = nullptr,
			const Vans::VansFileFingerprint* verifiedSource = nullptr,
			bool triangleDataOnly = false);

		// Lightweight probe: open the file with Assimp and return the number of aiMeshes
		// without uploading any GPU data.  Used by the scene loader for auto-detection.
		static uint32_t ProbeSubmeshCount(const std::string& file_name);

		static bool IsMeshCacheCurrent(const std::string& cachePath, const std::string& sourcePath,
			bool import_tangent, bool expectMultiMesh, float scaleFactor,
			const Vans::VansFileFingerprint* verifiedSource = nullptr);

		static VansMeshCacheBuildStatus BuildMeshCache(const std::string& file_name, bool import_tangent,
			bool expectMultiMesh, float scaleFactor,
			const Vans::VansSkeletalMeshImportSettings& skeletalImport,
			const std::string& cachePath, std::string& error,
			const Vans::VansFileFingerprint* verifiedSource = nullptr);

		void BuildBLAS(VansVKDevice& device, VansVKCommandBuffer& commandBuffer);

		// 释放 BLAS 加速结构及其 buffer（场景切换时调用，防止资源泄漏）
		void DestroyBLAS(VansVKDevice& device);

		void ReleaseASTempData(VkDevice& logic_device);

		VkAccelerationStructureKHR GetBLAS() { return m_BottomLevelAS; }

		bool m_SupportRayTracing = false;

		// When true this mesh was loaded as a submesh slice; ray tracing is not supported.
		bool m_IsSubmesh = false;

	private:

		//光线追踪blas
		VkAccelerationStructureKHR m_BottomLevelAS = VK_NULL_HANDLE;

		VansVKBuffer m_BottomLevelASBuffer;

		VansVKBuffer m_BLASScratchBuffer;

		//用于记录这个blas在整体中的索引

		void ResetLocalBounds();
		void ExpandLocalBounds(const glm::vec3& point);
		void RebuildLocalBoundsFromRawPositions();
		void RebuildLocalOBBFromPositions(const std::vector<glm::vec3>& positions);
		void ConfigureVertexInputLayout(bool import_tangent);
		bool UploadRawMeshToGpu(VkDevice& logic_device, VkQueue& queue, VansVKCommandBuffer* commandbuffer,
			const char* context, bool keepImportDataAfterUpload = false);
		void ReleaseCpuImportDataAfterUpload();
		bool TryLoadMeshCache(VkDevice& logic_device, VkQueue& queue, VansVKCommandBuffer* commandbuffer,
			const std::string& cachePath, const std::string& sourcePath,
			bool import_tangent, bool supportRayTracing, bool needCPUData,
			bool expectMultiMesh, float scaleFactor,
			bool trustCacheWithoutSource,
			const Vans::VansReadFileLease* cacheFile, const Vans::VansFileFingerprint* verifiedSource,
			bool triangleDataOnly);
		bool SaveMeshCache(const std::string& cachePath, const std::string& sourcePath,
			bool import_tangent, bool expectMultiMesh, float scaleFactor,
			const Vans::VansFileFingerprint* verifiedSource) const;
	};
}
