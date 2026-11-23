#include "VansMesh.h"

#include "../../AssetCore/Importers/VansMultiMeshSource.h"
#include "../../Util/VansLog.h"

#include <memory>
#include <stdexcept>
#include <utility>

void VansGraphics::VansMesh::LoadMultiMesh(VkDevice& logic_device, VkQueue& queue,
	VansVKCommandBuffer* commandbuffer, const std::string& file_name, bool import_tangent,
	bool supportRayTracing, bool needCPUData, float scaleFactor,
	const Vans::VansSkeletalMeshImportSettings& skeletalImport,
	const std::string& cachePath,
	bool trustCacheWithoutSource,
	bool extractEmbeddedAnimationClips,
	const Vans::VansReadFileLease* cacheFile,
	const Vans::VansFileFingerprint* verifiedSource,
	bool triangleDataOnly)
{
	m_IsMultiMesh = true;
	m_SupportRayTracing = false;
	m_LogicalDevice = logic_device;
	m_MeshRawPositionDataEnableCPURead = needCPUData;

	if (TryLoadMeshCache(logic_device, queue, commandbuffer,
		cachePath, file_name, import_tangent, supportRayTracing,
		needCPUData, true, scaleFactor, trustCacheWithoutSource, cacheFile,
		verifiedSource, triangleDataOnly))
		return;

	if (trustCacheWithoutSource)
	{
		VANS_LOG_ERROR("[MeshCache] Required cooked multi-mesh cache was rejected: " << cachePath);
		return;
	}

    Vans::VansMultiMeshSource source;
    std::string error;
    if (!source.Open(file_name, import_tangent, scaleFactor, skeletalImport,
        extractEmbeddedAnimationClips, error))
    {
        VANS_LOG_ERROR("[ModelImport] " << file_name << ": " << error);
        return;
    }

    m_HasAnimation = source.Animation().hasAnimation;
    m_HasNodeTransformAnimation = source.HasNodeTransformAnimation();
    const bool canWriteStaticCache = !cachePath.empty() && source.CanWriteStaticCache();
    const bool upload = logic_device != VK_NULL_HANDLE && queue != VK_NULL_HANDLE && commandbuffer;
    for (std::size_t index = 0; index < source.SectionCount(); ++index)
    {
        Vans::VansModelSourceSection section;
        if (!source.ReadSection(index, section, error))
            throw std::runtime_error(error);

        auto slice = std::make_unique<VansMesh>(needCPUData, supportRayTracing);
        slice->m_LogicalDevice = logic_device;
        slice->m_IsSubmesh = true;
        slice->m_SourceMaterialName = std::move(section.materialName);
        slice->m_SourceNodeName = std::move(section.nodeName);
        slice->m_SourceNodePath = std::move(section.nodePath);
        slice->m_SourceNodeBindModelTransform = section.nodeBindTransform;
        slice->m_HasNodeTransformAnimation = section.hasNodeTransformAnimation;
        slice->m_VegetationWind = std::move(section.geometry.wind);
        slice->m_LodSkin = std::move(section.lodSkin);
        slice->m_MeshRawData = std::move(section.geometry.packedVertices);
        slice->m_MeshRawPositionData = std::move(section.geometry.positionsAndNormals);
        slice->m_MeshRawTexCoordData = std::move(section.geometry.texCoords);
        slice->m_MeshTriangleIndex = std::move(section.geometry.indices);
        slice->m_VertexCount = section.geometry.vertexCount;
        slice->m_IndexCount = static_cast<int>(slice->m_MeshTriangleIndex.size());
        slice->m_MeshRawDataCPULoaded = true;
        slice->RebuildLocalBoundsFromRawPositions();
        slice->ConfigureVertexInputLayout(import_tangent);
        if (upload && !slice->UploadRawMeshToGpu(logic_device, queue, commandbuffer,
            "LoadMultiMesh", canWriteStaticCache))
            continue;

        m_SubmeshMaterialInfos.push_back(std::move(section.material));
        if (m_HasAnimation)
            m_SubMeshBoneData.push_back(std::move(section.boneWeights));
        m_SubMeshes.push_back(slice.get());
        slice.release();
    }
    m_AnimImportResult = source.TakeAnimation();

    if (canWriteStaticCache)
    {
        SaveMeshCache(cachePath, file_name, import_tangent, true, scaleFactor, verifiedSource);
        if (logic_device != VK_NULL_HANDLE || triangleDataOnly)
            DiscardRenderImportData();
    }

    VANS_LOG("[LoadMultiMesh] Loaded " << m_SubMeshes.size() << " submeshes from: " << file_name);
}
