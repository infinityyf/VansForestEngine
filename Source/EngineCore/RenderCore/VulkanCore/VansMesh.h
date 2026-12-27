#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"

#include "../VansGraphicsBuffer.h"
#include "../VansAsset.h"
#include "../../AssetCore/VansSkeletalMeshImportSettings.h"
#include "../../AssetCore/VansTriangleMeshData.h"
#include "../../AssetCore/VansVegetationWindData.h"
#include "VansVKBuffer.h"
#include "../../AnimationCore/VansAnimationTypes.h"
#include "../../AssetCore/Importers/VansMeshMaterialInfo.h"
#include "../GeometryCore/VansGeometryKey.h"
#include "../GeometryCore/VansMeshLodSkin.h"
#include "../RayTracingCore/VansRayTracingBuildRange.h"
#include <array>
#include <GLM/glm.hpp>
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <memory>
using namespace VansGraphics;

namespace Vans { class VansReadFileLease; struct VansFileFingerprint; }
namespace VansGraphics { class VansVKDevice; class VansVKCommandBuffer; }
namespace VansTests { struct VansRenderNodeBoundsAccess; }

namespace VansGraphics
{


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

	struct VansMeshGpuBuffers
	{
		const VansVKBuffer& vertices;
		const VansVKBuffer& indices;
	};

	class VansMesh;
	struct VansMeshBLAS
	{
		VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
		VansVKBuffer storage, scratch;
		enum class Mode { Static, Dynamic, Refit };
		struct Triangles
		{
			VkFormat positionFormat;
			uint32_t stride, vertexCount, indexCount;
			VkIndexType indexType;
			const std::string& name;
		};
		void Build(VansVKDevice& device, VansVKCommandBuffer& command, Triangles input, VansMeshGpuBuffers buffers, Mode mode);
		void Build(VansVKDevice& device, VansVKCommandBuffer& command, const VkAccelerationStructureGeometryKHR& geometry,
			uint32_t primitiveCount, const std::string& name, Mode mode);
		void Build(VansVKDevice& device, VansVKCommandBuffer& command, const VansMesh& mesh, VansMeshGpuBuffers buffers,
			Mode mode = Mode::Static);
		void Destroy(VansVKDevice& device);
	private:
		VkDeviceSize m_RequiredScratch = 0;
		RayBuild::Layout m_BuildLayout{};
	};

	class VansMesh : public VansAsset
	{
		friend class VansVKCommandBuffer;
		friend class VansRayTracing;
		friend struct VansTests::VansRenderNodeBoundsAccess;

	private:
		VansVKBuffer m_VertexBuffer;
		Vans::VansVegetationWindData m_VegetationWind;
		VansMeshLodSkin m_LodSkin;
		std::shared_ptr<const VansVKBuffer> m_VegetationWindVertexBuffer;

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

		VansGeometryKey GetDrawGeometry() const
		{
			return {m_VertexBuffer.GetNativeBuffer(), 0, m_IndexBuffer.GetNativeBuffer(), 0,
				m_IndexType, GetIndexCount(), 0, 0};
		}
		VansMeshGpuBuffers GetGpuBuffers() const { return {m_VertexBuffer, m_IndexBuffer}; }

		const Vans::VansVegetationWindData& GetVegetationWindData() const { return m_VegetationWind; }
		const VansMeshLodSkin& GetLodSkin() const { return m_LodSkin; }
		const std::vector<uint16_t>& GetPackedImportVertices() const { return m_MeshRawData; }
		// 仅由 GPU 资源创建线程调用；批次持有不可变快照，网格重载不改写旧描述符的数据。
		std::shared_ptr<const VansVKBuffer> CaptureVegetationWindVertexBuffer(VkDevice device);

		uint32_t GetMeshVertexStride() const { return m_VertexDataSize; }

		uint32_t GetMeshVertexCount() const { return m_VertexCount; }
		std::uint64_t GetGeometryContentRevision() const { return m_GeometryContentRevision; }
		void NotifyGeometryContentChanged();
        enum class SourceChange { Bounds, Content, GpuGeometry, Destroyed };
        using SourceChangeObserver=std::function<void(SourceChange)>;
        std::uint64_t AddSourceChangeObserver(SourceChangeObserver observer);
        void RemoveSourceChangeObserver(std::uint64_t token);

		uint32_t GetIndexCount() const { return m_IndexCount; }

		// Physics mesh data access
		const std::vector<float>& GetMeshRawPositionData() const { return m_MeshRawPositionData; }
		const std::vector<int>& GetMeshTriangleIndex() const { return m_MeshTriangleIndex; }
		const std::vector<float>& GetMeshRawTexCoordData() const { return m_MeshRawTexCoordData; }
		bool CopyTriangleMeshData(Vans::VansTriangleMeshData& data, std::string& error) const;
		// CPU 几何消费者共享不可变快照；实际源数据变化后才重新分配。
		bool CaptureTriangleMeshData(std::uint64_t maximumBytes,
			std::shared_ptr<const Vans::VansTriangleMeshData>& data, std::string& error) const;
		glm::vec2 TextureUnitsPerUV() const { return m_TextureUnitsPerUV; }
		bool HasLocalBounds() const { return m_HasLocalBounds; }
		glm::vec3 GetLocalBoundsMin() const { return m_LocalBoundsMin; }
		glm::vec3 GetLocalBoundsMax() const { return m_LocalBoundsMax; }
		bool HasLocalOBB() const { return m_LocalOBB.valid; }
		const VansMeshLocalOBB& GetLocalOBB() const { return m_LocalOBB; }
		std::uint64_t GetLocalOBBRevision() const { return m_LocalOBBRevision; }
		bool HasCPUPlacementData() const
		{
			return m_MeshRawPositionDataEnableCPURead && m_MeshRawPositionData.size() >= 24;
		}

		~VansMesh()
		{
            NotifySourceChanged(SourceChange::Destroyed);
			for (auto* subMesh : m_SubMeshes)
			{
				delete subMesh;
			}
			m_SubMeshes.clear();
			m_VertexBuffer.DestroyVulkanBuffer(m_LogicalDevice);
			m_IndexBuffer.DestroyVulkanBuffer(m_LogicalDevice);
		}

	public:

		//attribute data
		std::vector<VkVertexInputAttributeDescription> m_VertexInputAttributeDescriptions;

		//vertex bind data
		std::vector <VkVertexInputBindingDescription> m_VertexInputBindingDescriptions;

	private:
        std::unordered_map<std::uint64_t,SourceChangeObserver> m_SourceChangeObservers;
        std::uint64_t m_NextSourceChangeObserver=1;
        void NotifySourceChanged(SourceChange change);

		//mesh data
		std::vector<uint16_t> m_MeshRawData;

		std::vector<float> m_MeshRawPositionData;

		// Per-vertex UV coordinates (2 floats per vertex: u, v). Kept on CPU when needCPUData=true.
		std::vector<float> m_MeshRawTexCoordData;
		glm::vec2 m_TextureUnitsPerUV{0.0f};

		std::vector<int> m_MeshTriangleIndex;

		bool m_HasLocalBounds = false;
		glm::vec3 m_LocalBoundsMin = glm::vec3(0.0f);
		glm::vec3 m_LocalBoundsMax = glm::vec3(0.0f);
		VansMeshLocalOBB m_LocalOBB;
		std::uint64_t m_LocalOBBRevision = 0;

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

		// Per-submesh skin weights used by the runtime and authoring tools.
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



		void BuildBLAS(VansVKDevice& device, VansVKCommandBuffer& commandBuffer);

		// 释放 BLAS 加速结构及其 buffer（场景切换时调用，防止资源泄漏）
		void DestroyBLAS(VansVKDevice& device);

		void ReleaseASTempData(VkDevice& logic_device);

		VkAccelerationStructureKHR GetBLAS() const { return m_Blas.handle; }

		bool m_SupportRayTracing = false;

		// When true this mesh was loaded as a submesh slice; ray tracing is not supported.
		bool m_IsSubmesh = false;

	private:

		VansMeshBLAS m_Blas;

		void ResetLocalBounds();
		void PublishLocalOBB(VansMeshLocalOBB bounds);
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
