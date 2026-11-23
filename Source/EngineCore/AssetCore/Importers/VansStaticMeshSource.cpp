#include "VansStaticMeshSource.h"

#include "VansAssimpFileReader.h"
#include "VansVegetationWindReader.h"
#include "../../Util/VansGeometryAxes.h"

#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/gtc/packing.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Vans
{
namespace
{
	using Vans::Geometry::NormalizeOrFallback;
	using Vans::Geometry::OrthogonalFallback;

	void BuildPackedTangentFrame(
		const aiVector3D& normalValue,
		aiVector3D& tangentValue,
		const aiVector3D& bitangentValue,
		float& handedness)
	{
		const glm::vec3 normal = NormalizeOrFallback(
			glm::vec3(normalValue.x, normalValue.y, normalValue.z),
			glm::vec3(0.0f, 1.0f, 0.0f));
		glm::vec3 tangent(tangentValue.x, tangentValue.y, tangentValue.z);
		tangent -= normal * glm::dot(normal, tangent);
		tangent = NormalizeOrFallback(tangent, OrthogonalFallback(normal));

		const glm::vec3 bitangent(bitangentValue.x, bitangentValue.y, bitangentValue.z);
		handedness = glm::dot(bitangent, bitangent) > 1.0e-8f &&
			glm::dot(glm::cross(normal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
		tangentValue = aiVector3D(tangent.x, tangent.y, tangent.z);
	}

void ProcessNode(const aiNode* node, const aiScene* scene, const aiMatrix4x4& parentTransform,
	VansStaticMeshSource& source, bool importTangents, float scaleFactor)
{
	auto& meshRawData = source.packedVertices;
	auto& meshRawPositionData = source.positionsAndNormals;
	auto& meshRawTexCoordData = source.texCoords;
	auto& meshIndices = source.indices;
	auto& vertexCount = source.vertexCount;
	const aiMatrix4x4 nodeTransform = parentTransform * node->mTransformation;
	aiMatrix3x3 normalTransform(nodeTransform);
	normalTransform.Inverse().Transpose();
	const aiMatrix3x3 directionTransform(nodeTransform);

	for (uint32_t i = 0; i < node->mNumMeshes; i++)
	{
		const aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];
		if (mesh->mNumVertices > static_cast<unsigned>((std::numeric_limits<int>::max)() - vertexCount))
			throw std::runtime_error("Static mesh exceeds the supported vertex count");
		const int baseVertex = vertexCount;
		for (uint32_t i = 0; i < mesh->mNumVertices; i++)
		{
			aiVector3D vertex = nodeTransform * mesh->mVertices[i];
			vertex *= scaleFactor;
			aiVector3D normal = (mesh->mNormals && mesh->mNormals[i].SquareLength() > 1e-6f)
				? mesh->mNormals[i] : aiVector3D(0, 1, 0);
			normal = normalTransform * normal;
			normal.NormalizeSafe();
			aiVector3D tangent(0, 0, 0);
			aiVector3D bitangent(0, 0, 0);
			aiVector3D texCoord(0,0,0);
			if (mesh->mTextureCoords[0]!=nullptr)
			{
				texCoord = mesh->mTextureCoords[0][i];
			}
			meshRawData.emplace_back(glm::packHalf1x16(vertex.x));
			meshRawData.emplace_back(glm::packHalf1x16(vertex.y));
			meshRawData.emplace_back(glm::packHalf1x16(vertex.z));

			meshRawPositionData.emplace_back(vertex.x);
			meshRawPositionData.emplace_back(vertex.y);
			meshRawPositionData.emplace_back(vertex.z);
			meshRawPositionData.emplace_back(0.0f);

			meshRawTexCoordData.emplace_back(texCoord.x);
			meshRawTexCoordData.emplace_back(texCoord.y);

			meshRawData.emplace_back(glm::packHalf1x16(texCoord.x));
			meshRawData.emplace_back(glm::packHalf1x16(texCoord.y));
			meshRawData.emplace_back(glm::packHalf1x16(normal.x));
			meshRawData.emplace_back(glm::packHalf1x16(normal.y));
			meshRawData.emplace_back(glm::packHalf1x16(normal.z));

			meshRawPositionData.emplace_back(normal.x);
			meshRawPositionData.emplace_back(normal.y);
			meshRawPositionData.emplace_back(normal.z);
			meshRawPositionData.emplace_back(0.0f);

			if (importTangents)
			{
				if (mesh->mTangents != nullptr)
				{
					tangent = directionTransform * mesh->mTangents[i];
					tangent.NormalizeSafe();
				}
				if (mesh->mBitangents != nullptr)
				{
					bitangent = directionTransform * mesh->mBitangents[i];
					bitangent.NormalizeSafe();
				}
				float tangentHandedness = 1.0f;
				BuildPackedTangentFrame(normal, tangent, bitangent, tangentHandedness);
				meshRawData.emplace_back(glm::packHalf1x16(tangent.x));
				meshRawData.emplace_back(glm::packHalf1x16(tangent.y));
				meshRawData.emplace_back(glm::packHalf1x16(tangent.z));
				meshRawData.emplace_back(glm::packHalf1x16(tangentHandedness));
			}
		}
		vertexCount += mesh->mNumVertices;
		for (uint32_t i = 0; i < mesh->mNumFaces; i++)
		{
			const aiFace& face = mesh->mFaces[i];
			if (face.mNumIndices != 3)
				throw std::runtime_error("Static mesh contains a non-triangle primitive");
			meshIndices.push_back(baseVertex + face.mIndices[0]);
			meshIndices.push_back(baseVertex + face.mIndices[1]);
			meshIndices.push_back(baseVertex + face.mIndices[2]);
		}
	}

	for (uint32_t i = 0; i < node->mNumChildren; i++)
	{
		ProcessNode(node->mChildren[i], scene, nodeTransform, source, importTangents, scaleFactor);
	}
}

void CollectWindVertexIds(const aiScene& scene, const aiNode& node, std::size_t vertexCount,
	std::vector<std::uint32_t>& ids)
{
	for (unsigned meshIndex = 0; meshIndex < node.mNumMeshes; ++meshIndex)
	{
		const auto& mesh = *scene.mMeshes[node.mMeshes[meshIndex]];
		if (!mesh.HasTextureCoords(1))
			throw std::runtime_error("Wind model lost TEXCOORD_1");
		for (unsigned vertex = 0; vertex < mesh.mNumVertices; ++vertex)
		{
			const float id = mesh.mTextureCoords[1][vertex].x;
			if (!std::isfinite(id) || id < 0.0f || id >= static_cast<float>(vertexCount) || std::floor(id) != id)
				throw std::runtime_error("Wind model has invalid record identity");
			ids.push_back(static_cast<std::uint32_t>(id));
		}
	}
	for (unsigned child = 0; child < node.mNumChildren; ++child)
		CollectWindVertexIds(scene, *node.mChildren[child], vertexCount, ids);
}

} // namespace

bool ReadStaticMeshSource(const std::filesystem::path& sourcePath,
	bool importTangents, float scaleFactor, VansStaticMeshSource& result, std::string& error)
{
	VansStaticMeshSource candidate;
	VansAssimpFileReader importer;
	auto processFlag = aiProcess_Triangulate
		| aiProcess_FlipUVs
		| aiProcess_GenNormals
		| aiProcess_JoinIdenticalVertices
		| aiProcess_ImproveCacheLocality
		| aiProcess_SortByPType
		| aiProcess_ValidateDataStructure;
	if (importTangents)
	{
		processFlag |= aiProcess_CalcTangentSpace;
	}
	const aiScene* scene = importer.ReadFile(sourcePath, processFlag);
	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
	{
		error = importer.GetErrorString();
		return false;
	}
	ProcessNode(scene->mRootNode, scene, aiMatrix4x4(), candidate, importTangents, scaleFactor);

	VansVegetationWindData sourceWind;
	std::string windError;
	if (!ReadVegetationWindGlb(sourcePath, sourceWind, windError))
		throw std::runtime_error("Wind import: " + windError);
	if (!sourceWind.Empty())
	{
		if (scaleFactor != 1.0f)
			throw std::runtime_error("Vegetation wind data requires unit scale");
		std::vector<std::uint32_t> ids;
		ids.reserve(static_cast<std::size_t>(candidate.vertexCount));
		CollectWindVertexIds(*scene, *scene->mRootNode, sourceWind.vertices.size(), ids);
		if (!SelectVegetationWindVertices(sourceWind, ids, candidate.wind, windError))
			throw std::runtime_error(windError);
	}
	result = std::move(candidate);
	error.clear();
	return true;
}

bool ReadStaticMeshTriangles(const std::filesystem::path& sourcePath,
    bool importTangents, float scaleFactor, VansTriangleMeshData& result, std::string& error)
{
    VansStaticMeshSource source;
    if (!ReadStaticMeshSource(sourcePath, importTangents, scaleFactor, source, error))
        return false;
    VansTriangleMeshData triangles;
    if (!AppendRawMeshTriangles(source.vertexCount, source.positionsAndNormals, source.indices,
        sourcePath.u8string(), triangles, error))
        return false;
    result = std::move(triangles);
    return true;
}
} // namespace Vans
