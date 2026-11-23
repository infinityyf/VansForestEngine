#include "VansMultiMeshSource.h"

#include "VansAssimpFileReader.h"
#include "VansVegetationWindReader.h"
#include "../Storage/VansFileStorage.h"
#include "../../AnimationCore/VansSkinnedMeshLoader.h"
#include "../../Util/VansLog.h"

#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

using namespace VansGraphics;
namespace
{
	struct SkeletalLodGlb
	{
		VansGraphics::VansMeshLodSkin skin;
		std::vector<std::pair<uint32_t,uint32_t>> sections;
	};

	SkeletalLodGlb ReadSkeletalLodGlb(const std::filesystem::path& path)
	{
		if (path.extension()!=".glb") return {};
		Vans::VansScopedIOContext context(Vans::VansIODomain::SourceResource,"Model.ReadSkeletalLod");
		std::string bytes,error;
		if (!Vans::VansFileStorage::ReadAllBytes(path,bytes,error,2ull*1024*1024*1024))
			throw std::runtime_error(error);
		const auto word=[&](size_t offset)
		{
			uint32_t value=0;
			std::memcpy(&value,bytes.data()+offset,sizeof(value));
			return value;
		};
		if (bytes.size()<28 || word(0)!=0x46546c67 || word(4)!=2 || word(8)!=bytes.size() ||
			word(16)!=0x4e4f534a || word(12)>bytes.size()-28)
			throw std::runtime_error("Invalid GLB container.");
		const auto root=nlohmann::json::parse(bytes.data()+20,bytes.data()+20+word(12));
		const auto extensions=root.find("extensions");
		if (extensions==root.end()) return {};
		const auto stream=extensions->find("FOREST_skeletal_lod");
		if (stream==extensions->end()) return {};

		SkeletalLodGlb result;
		auto& skin=result.skin;
		skin.paletteSignature=stream->at("paletteSignature").get<uint64_t>();
		skin.boneCount=stream->at("boneCount").get<uint32_t>();
		const size_t count=stream->at("vertexCount").get<size_t>();
		const size_t binaryHeader=20+word(12),binaryBase=binaryHeader+8,binarySize=word(binaryHeader);
		const auto& view=root.at("bufferViews").at(stream->at("vertexBufferView").get<size_t>());
		const size_t offset=view.value("byteOffset",size_t(0)),size=view.at("byteLength").get<size_t>();
		if (count==0 || count>16000000 || stream->at("vertexStride")!=sizeof(VertexBoneData) ||
			word(binaryHeader+4)!=0x004e4942 || binarySize>bytes.size()-binaryBase || view.at("buffer")!=0 ||
			size!=count*sizeof(VertexBoneData) || offset>binarySize || size>binarySize-offset)
			throw std::runtime_error("Invalid skeletal LOD GLB stream.");
		skin.vertices.resize(count);
		std::memcpy(skin.vertices.data(),bytes.data()+binaryBase+offset,size);
		for (const auto& section:stream->at("sections"))
		{
			const auto first=section.at("firstVertex").get<uint32_t>();
			const auto source=section.at("sourceSection").get<uint32_t>();
			if (first>=count || (result.sections.empty()?first!=0:first<=result.sections.back().first))
				throw std::runtime_error("Invalid skeletal LOD section range.");
			result.sections.emplace_back(first,source);
		}
		if (result.sections.empty() || !skin.IsValid(count))
			throw std::runtime_error("Invalid skeletal LOD skin weights.");
		return result;
	}

	VansGraphics::VansMeshLodSkin RemapSkeletalLodMesh(const SkeletalLodGlb& source,const aiMesh& mesh)
	{
		if (source.sections.empty()) return {};
		if (!mesh.HasTextureCoords(1) || mesh.mNumVertices==0)
			throw std::runtime_error("Skeletal LOD mesh lost its skin record identities.");
		VansGraphics::VansMeshLodSkin skin;
		skin.paletteSignature=source.skin.paletteSignature;
		skin.boneCount=source.skin.boneCount;
		skin.vertices.reserve(mesh.mNumVertices);
		uint32_t sectionBegin=0,sectionEnd=0;
		for (unsigned i=0;i<mesh.mNumVertices;++i)
		{
			const float value=mesh.mTextureCoords[1][i].x;
			if (!std::isfinite(value) || value<0 || value>=float(source.skin.vertices.size()) || std::floor(value)!=value)
				throw std::runtime_error("Invalid skeletal LOD skin record identity.");
			const auto id=uint32_t(value);
			if (i==0)
			{
				const auto next=std::upper_bound(source.sections.begin(),source.sections.end(),id,
					[](uint32_t index,const auto& range){return index<range.first;});
				sectionBegin=std::prev(next)->first;
				sectionEnd=next==source.sections.end()?uint32_t(source.skin.vertices.size()):next->first;
				skin.sourceSection=std::prev(next)->second;
			}
			if (id<sectionBegin || id>=sectionEnd)
				throw std::runtime_error("Skeletal LOD mesh contains skin records from another source section.");
			skin.vertices.push_back(source.skin.vertices[id]);
		}
		return skin;
	}

	void BuildPackedTangentFrame(
		const aiVector3D& normalValue,
		aiVector3D& tangentValue,
		const aiVector3D& bitangentValue,
		float& handedness)
	{
		glm::vec3 normal(normalValue.x, normalValue.y, normalValue.z);
		const float normalLength = glm::length(normal);
		normal = normalLength > 1.0e-6f ? normal / normalLength : glm::vec3(0.0f, 1.0f, 0.0f);

		glm::vec3 tangent(tangentValue.x, tangentValue.y, tangentValue.z);
		tangent -= normal * glm::dot(normal, tangent);
		if (glm::dot(tangent, tangent) <= 1.0e-8f)
		{
			const glm::vec3 reference = std::abs(normal.y) < 0.999f
				? glm::vec3(0.0f, 1.0f, 0.0f)
				: glm::vec3(1.0f, 0.0f, 0.0f);
			tangent = glm::cross(reference, normal);
		}
		tangent = glm::normalize(tangent);

		const glm::vec3 bitangent(bitangentValue.x, bitangentValue.y, bitangentValue.z);
		handedness = glm::dot(bitangent, bitangent) > 1.0e-8f &&
			glm::dot(glm::cross(normal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
		tangentValue = aiVector3D(tangent.x, tangent.y, tangent.z);
	}
}

static uint16_t FloatToHalf(float f)
{
	return glm::packHalf1x16(f);
}

// ---------------------------------------------------------------------------
// Helper: extract texture path from aiMaterial for a given texture type.
// Resolves relative paths against the directory containing the source file.
// ---------------------------------------------------------------------------
static std::string ExtractTexturePath(const aiMaterial* mat, aiTextureType type, const std::string& baseDir)
{
	if (mat->GetTextureCount(type) == 0)
		return {};

	aiString aiPath;
	if (mat->GetTexture(type, 0, &aiPath) != AI_SUCCESS)
		return {};

	std::string raw = aiPath.C_Str();
	if (raw.empty())
		return {};

	// Build absolute path relative to the model file directory
	std::filesystem::path texPath(raw);
	if (texPath.is_relative())
		texPath = std::filesystem::path(baseDir) / texPath;

	// Normalise separators
	return texPath.lexically_normal().string();
}

static float Clamp01(float value)
{
	return std::max(0.0f, std::min(1.0f, value));
}

static float RoughnessFromShininess(float shininess)
{
	if (shininess <= 0.0f)
		return 0.5f;
	return std::max(0.045f, std::min(1.0f, std::sqrt(2.0f / (shininess + 2.0f))));
}

static bool ContainsToken(std::string text, const char* token)
{
	std::transform(text.begin(), text.end(), text.begin(), [](unsigned char value) {
		return static_cast<char>(std::tolower(value));
	});
	return text.find(token) != std::string::npos;
}

// ---------------------------------------------------------------------------
// Helper: build FBXSubmeshMaterialInfo from an aiMaterial.
// ---------------------------------------------------------------------------
static VansGraphics::FBXSubmeshMaterialInfo BuildSubmeshMaterialInfo(const aiScene* scene, const aiMesh* mesh, const std::string& baseDir)
{
	VansGraphics::FBXSubmeshMaterialInfo info;

	if (mesh->mMaterialIndex < scene->mNumMaterials)
	{
		const aiMaterial* mat = scene->mMaterials[mesh->mMaterialIndex];

		aiString matName;
		mat->Get(AI_MATKEY_NAME, matName);
		info.materialName = matName.C_Str();

		// Extract texture paths
		info.diffuseTexPath   = ExtractTexturePath(mat, aiTextureType_BASE_COLOR,         baseDir);
		if (info.diffuseTexPath.empty())
			info.diffuseTexPath = ExtractTexturePath(mat, aiTextureType_DIFFUSE,          baseDir);
		info.normalTexPath    = ExtractTexturePath(mat, aiTextureType_NORMALS,             baseDir);
		if (info.normalTexPath.empty())
			info.normalTexPath = ExtractTexturePath(mat, aiTextureType_HEIGHT,             baseDir);
		info.metallicTexPath  = ExtractTexturePath(mat, aiTextureType_METALNESS,           baseDir);
		info.roughnessTexPath = ExtractTexturePath(mat, aiTextureType_DIFFUSE_ROUGHNESS,   baseDir);
		if (info.roughnessTexPath.empty())
			info.roughnessTexPath = ExtractTexturePath(mat, aiTextureType_SHININESS,       baseDir);
		info.aoTexPath        = ExtractTexturePath(mat, aiTextureType_AMBIENT_OCCLUSION,   baseDir);
		if (info.aoTexPath.empty())
			info.aoTexPath     = ExtractTexturePath(mat, aiTextureType_LIGHTMAP,           baseDir);
		info.opacityTexPath   = ExtractTexturePath(mat, aiTextureType_OPACITY,             baseDir);

		// Scalar parameters
		float val;
		aiColor3D color;
		if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
			info.diffuseColor = { color.r, color.g, color.b };
		if (mat->Get(AI_MATKEY_COLOR_SPECULAR, color) == AI_SUCCESS)
			info.specularColor = { color.r, color.g, color.b };
		if (mat->Get(AI_MATKEY_COLOR_EMISSIVE, color) == AI_SUCCESS)
			info.emissiveColor = { color.r, color.g, color.b };
		if (mat->Get(AI_MATKEY_OPACITY, val) == AI_SUCCESS)
			info.opacity = Clamp01(val);
		if (mat->Get(AI_MATKEY_TRANSPARENCYFACTOR, val) == AI_SUCCESS)
			info.opacity = Clamp01(info.opacity * (1.0f - Clamp01(val)));
		if (mat->Get(AI_MATKEY_METALLIC_FACTOR, val) == AI_SUCCESS)
			info.metallic = Clamp01(val);
		if (mat->Get(AI_MATKEY_ROUGHNESS_FACTOR, val) == AI_SUCCESS)
			info.roughness = std::max(0.045f, Clamp01(val));
		if (mat->Get(AI_MATKEY_SHININESS, val) == AI_SUCCESS)
		{
			info.shininess = val;
			float roughnessCheck;
			if (mat->Get(AI_MATKEY_ROUGHNESS_FACTOR, roughnessCheck) != AI_SUCCESS)
				info.roughness = RoughnessFromShininess(info.shininess);
		}
		if (mat->Get(AI_MATKEY_SHININESS_STRENGTH, val) == AI_SUCCESS)
			info.specularFactor = Clamp01(val);
		if (mat->Get(AI_MATKEY_REFLECTIVITY, val) == AI_SUCCESS)
			info.reflectionFactor = Clamp01(val);

		if (info.metallic <= 0.0f &&
			(ContainsToken(info.materialName, "metal") ||
			 ContainsToken(info.materialName, "chrome") ||
			 ContainsToken(info.materialName, "metallic")))
		{
			info.metallic = 1.0f;
			info.roughness = std::min(info.roughness, 0.35f);
		}
	}

	return info;
}

// ---------------------------------------------------------------------------
// Helper structs and functions for multi-mesh loading
// ---------------------------------------------------------------------------

struct CollectedAiMesh
{
	aiMesh* mesh;
	uint32_t meshIndex;
	aiMatrix4x4 transform;
	std::string nodeName;
	std::string nodePath;
};

static aiVector3D TransformPosition(const aiMatrix4x4& transform, const aiVector3D& position)
{
	return transform * position;
}

static aiVector3D TransformDirection(const aiMatrix4x4& transform, const aiVector3D& direction)
{
	aiMatrix3x3 normalMatrix(transform);
	normalMatrix.Inverse().Transpose();
	aiVector3D transformed = normalMatrix * direction;
	if (transformed.SquareLength() > 0.0f)
	{
		transformed.Normalize();
	}
	return transformed;
}

static aiMatrix4x4 MakeIdentityAiMatrix()
{
	aiMatrix4x4 transform;
	transform.a1 = 1.0f; transform.a2 = 0.0f; transform.a3 = 0.0f; transform.a4 = 0.0f;
	transform.b1 = 0.0f; transform.b2 = 1.0f; transform.b3 = 0.0f; transform.b4 = 0.0f;
	transform.c1 = 0.0f; transform.c2 = 0.0f; transform.c3 = 1.0f; transform.c4 = 0.0f;
	transform.d1 = 0.0f; transform.d2 = 0.0f; transform.d3 = 0.0f; transform.d4 = 1.0f;
	return transform;
}

static glm::mat4 ConvertAiMatrixToGlmScaled(const aiMatrix4x4& transform, float scaleFactor)
{
	glm::mat4 result(
		transform.a1, transform.b1, transform.c1, transform.d1,
		transform.a2, transform.b2, transform.c2, transform.d2,
		transform.a3, transform.b3, transform.c3, transform.d3,
		transform.a4, transform.b4, transform.c4, transform.d4
	);
	result[3].x *= scaleFactor;
	result[3].y *= scaleFactor;
	result[3].z *= scaleFactor;
	return result;
}

static bool IsNearlyIdentityMatrix(const aiMatrix4x4& transform, float epsilon = 1.0e-4f)
{
	const float values[16] = {
		transform.a1, transform.a2, transform.a3, transform.a4,
		transform.b1, transform.b2, transform.b3, transform.b4,
		transform.c1, transform.c2, transform.c3, transform.c4,
		transform.d1, transform.d2, transform.d3, transform.d4
	};
	for (int i = 0; i < 16; ++i)
	{
		const float expected = (i == 0 || i == 5 || i == 10 || i == 15) ? 1.0f : 0.0f;
		if (std::abs(values[i] - expected) > epsilon)
			return false;
	}
	return true;
}

static std::string ToLowerAscii(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	return value;
}

static bool ShouldBakeSkinnedMeshNodeTransform(const Vans::VansSkeletalMeshImportSettings& skeletalImport)
{
	const std::string policy = ToLowerAscii(skeletalImport.meshNodeTransformPolicy);
	return policy == "bakeskinned" ||
		policy == "bakeskinnedmeshes" ||
		policy == "bakeall" ||
		policy == "bakenodetransform";
}

static bool IsAutoMeshNodeTransformPolicy(const Vans::VansSkeletalMeshImportSettings& skeletalImport)
{
	const std::string policy = ToLowerAscii(skeletalImport.meshNodeTransformPolicy);
	return policy.empty() ||
		policy == "auto" ||
		policy == "automatic";
}

static bool ShouldBakeSkinnedMeshNodeTransform(
	const Vans::VansSkeletalMeshImportSettings& skeletalImport,
	const std::vector<CollectedAiMesh>& meshes)
{
	if (ShouldBakeSkinnedMeshNodeTransform(skeletalImport))
		return true;

	if (!IsAutoMeshNodeTransformPolicy(skeletalImport))
		return false;

	for (const CollectedAiMesh& collectedMesh : meshes)
	{
		if (collectedMesh.mesh &&
			collectedMesh.mesh->mNumBones > 0 &&
			!IsNearlyIdentityMatrix(collectedMesh.transform))
		{
			return true;
		}
	}

	return false;
}

static bool HasNodeTransformChannelForMesh(
	const VansGraphics::VansAnimationImportResult& animImport,
	const CollectedAiMesh& collectedMesh)
{
	for (const VansGraphics::VansAnimationClip& clip : animImport.clips)
	{
		for (const VansGraphics::NodeTransformChannel& channel : clip.nodeTransformChannels)
		{
			if (!collectedMesh.nodePath.empty() && channel.nodePath == collectedMesh.nodePath)
				return true;
			if (!collectedMesh.nodeName.empty() && channel.nodeName == collectedMesh.nodeName)
				return true;
		}
	}
	return false;
}

// Preserve depth-first node and material order for runtime section identity.
static void CollectAiMeshes(aiNode* node, const aiScene* scene, const aiMatrix4x4& parentTransform, const std::string& parentPath, std::vector<CollectedAiMesh>& out)
{
	aiMatrix4x4 accumulatedTransform = parentTransform * node->mTransformation;

	std::string name = node->mName.C_Str();
	std::string nodePath = parentPath.empty() ? name : parentPath + "/" + name;
	if (!name.empty() && node->mNumMeshes > 0)
	{
		for (uint32_t i = 0; i < node->mNumMeshes; i++)
		{
			out.push_back({ scene->mMeshes[node->mMeshes[i]], node->mMeshes[i], accumulatedTransform, name, nodePath });
		}
	}
	for (uint32_t i = 0; i < node->mNumChildren; i++)
		CollectAiMeshes(node->mChildren[i], scene, accumulatedTransform, nodePath, out);
}


struct Vans::VansMultiMeshSource::State
{
    VansAssimpFileReader importer;
    const aiScene* scene = nullptr;
    std::vector<CollectedAiMesh> sections;
    std::vector<std::uint32_t> weightOffsets;
    VansAnimationImportResult animation;
    VansVegetationWindData wind;
    SkeletalLodGlb lodSkin;
    std::string baseDir;
    float scaleFactor = 1.f;
    bool importTangents = false;
    bool canWriteStaticCache = false;
    bool bakeSkinnedTransform = false;
    bool hasNodeTransformAnimation = false;
    bool logSkinnedTransform = false;
};

Vans::VansMultiMeshSource::VansMultiMeshSource() = default;
Vans::VansMultiMeshSource::~VansMultiMeshSource() = default;

bool Vans::VansMultiMeshSource::Open(const std::filesystem::path& path,
    bool importTangents, float scaleFactor, const VansSkeletalMeshImportSettings& skeletalImport,
    bool extractEmbeddedAnimationClips, std::string& error)
{
    auto candidate = std::make_unique<State>();
    const std::string file_name = path.string();
    candidate->importTangents = importTangents;
    candidate->scaleFactor = scaleFactor;
	auto processFlag = aiProcess_Triangulate
		| aiProcess_FlipUVs
		| aiProcess_GenNormals
		| aiProcess_GenSmoothNormals
		| aiProcess_SortByPType
		| aiProcess_ValidateDataStructure;
	if (importTangents)
	{
		processFlag |= aiProcess_CalcTangentSpace;
	}
	const aiScene* scene = candidate->importer.ReadFile(path, processFlag);
	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
	{
		error = candidate->importer.GetErrorString();
		return false;
	}

    auto& wind = candidate->wind;
    if (!ReadVegetationWindGlb(path, wind, error))
        return false;
    if (!wind.Empty() && scaleFactor != 1.f)
    {
        error = "Vegetation wind import requires metre units";
        return false;
    }
	// Auto-detect skeletal rigs. Animation clips are optional; bones alone are sufficient.
	// Count total vertices across the canonical scene mesh list (matches ExtractVertexBoneData)
	bool sceneHasBones = false;
	for (uint32_t m = 0; m < scene->mNumMeshes && !sceneHasBones; m++)
		if (scene->mMeshes[m]->mNumBones > 0)
			sceneHasBones = true;

	const auto& lodSkin = candidate->lodSkin = ReadSkeletalLodGlb(path);
	if (!lodSkin.sections.empty() && (sceneHasBones || scene->HasAnimations() || !wind.Empty() || scaleFactor!=1.f))
    {
        error = "Skeletal LOD requires canonical geometry and an external pose palette.";
        return false;
    }

	// Assimp 的 JoinIdenticalVertices 不比较骨骼权重。只对无骨骼网格执行，
	// 避免合并渲染属性相同但蒙皮权重不同的顶点；随后按 GPU 后变换缓存重排索引。
	if (!sceneHasBones)
	{
		scene = candidate->importer.ApplyPostProcessing(
			aiProcess_JoinIdenticalVertices | aiProcess_ImproveCacheLocality);
		if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
		{
			error = candidate->importer.GetErrorString();
			return false;
		}
	}

	// Derive base directory for resolving relative texture paths
	candidate->baseDir = path.parent_path().string();

	aiMatrix4x4 identityTransform = MakeIdentityAiMatrix();
	auto& allMeshes = candidate->sections;
	CollectAiMeshes(scene->mRootNode, scene, identityTransform, "", allMeshes);
	if (allMeshes.empty())
	{
		error = "No model sections found in: " + file_name;
		return false;
	}

	if (wind.Empty() && (sceneHasBones || scene->HasAnimations()))
	{
		uint32_t totalVertices = 0;
		for (uint32_t m = 0; m < scene->mNumMeshes; m++)
			totalVertices += scene->mMeshes[m]->mNumVertices;

		if (extractEmbeddedAnimationClips)
		{
			VansSkinnedMeshLoader::ProcessAnimatedMesh(scene, file_name, totalVertices,
				scaleFactor, candidate->animation, skeletalImport);
		}
		else
		{
			// Extract the rig and weights without materializing embedded clips.
			VansSkinnedMeshLoader::ExtractSkeleton(
				scene, candidate->animation.skeleton, scaleFactor, skeletalImport);
			VansSkinnedMeshLoader::ExtractVertexBoneData(
				scene, candidate->animation.skeleton, totalVertices,
				candidate->animation.vertexBoneData, skeletalImport);
			candidate->animation.clips.clear();
			candidate->animation.hasAnimation = !candidate->animation.skeleton.bones.empty();
		}

		if (candidate->animation.hasAnimation)
		{
			VANS_LOG("[LoadMultiMesh] Skeletal rig detected: "
				<< candidate->animation.skeleton.bones.size() << " bones, "
				<< candidate->animation.clips.size() << " clip(s)"
				<< (scene->HasAnimations() ? "" : " (bind-pose only, no animation clips)"));


            auto& offsets = candidate->weightOffsets;
            offsets.resize(scene->mNumMeshes);
            std::uint32_t offset = 0;
            for (std::uint32_t mesh = 0; mesh < scene->mNumMeshes; ++mesh)
            {
                offsets[mesh] = offset;
                offset += scene->mMeshes[mesh]->mNumVertices;
            }

		}
	}

	candidate->hasNodeTransformAnimation = false;
	for (const VansAnimationClip& clip : candidate->animation.clips)
	{
		if (!clip.nodeTransformChannels.empty())
		{
			candidate->hasNodeTransformAnimation = true;
			break;
		}
	}


    candidate->scene = scene;
    candidate->canWriteStaticCache = (!sceneHasBones || !wind.Empty()) && !scene->HasAnimations();
    candidate->bakeSkinnedTransform = ShouldBakeSkinnedMeshNodeTransform(skeletalImport, allMeshes);
    candidate->logSkinnedTransform = skeletalImport.diagnostics && sceneHasBones;
    m_State = std::move(candidate);
    error.clear();
    return true;
}

std::size_t Vans::VansMultiMeshSource::SectionCount() const
{
    return m_State ? m_State->sections.size() : 0;
}

bool Vans::VansMultiMeshSource::CanWriteStaticCache() const
{
    return m_State->canWriteStaticCache;
}

bool Vans::VansMultiMeshSource::HasNodeTransformAnimation() const
{
    return m_State->hasNodeTransformAnimation;
}

const VansGraphics::VansAnimationImportResult& Vans::VansMultiMeshSource::Animation() const
{
    return m_State->animation;
}

VansGraphics::VansAnimationImportResult Vans::VansMultiMeshSource::TakeAnimation()
{
    auto animation = std::move(m_State->animation);
    std::vector<VertexBoneData>{}.swap(animation.vertexBoneData);
    return animation;
}

bool Vans::VansMultiMeshSource::ReadSection(std::size_t index, VansModelSourceSection& section,
    std::string& error) const
{
    if (!m_State || index >= m_State->sections.size())
    {
        error = "Model section is out of range";
        return false;
    }

    const State& source = *m_State;
	const CollectedAiMesh& collectedMesh = source.sections[index];
	const bool hasNodeTransformChannel =
		HasNodeTransformChannelForMesh(source.animation, collectedMesh);
	// If animated + skinned (has bones): the default policy preserves Assimp's
	//   vertex/bind space. Some multi-skinned-mesh FBX files keep vertices in
	//   each mesh node's local space; "bakeSkinned" normalizes those vertices
	//   into model space and the skeleton loader adjusts inverse-bind offsets
	//   to match.
	// If animated + unskinned (no bones, rigid-bind child of a bone): bake the accumulated
	//   node transform so vertices end up in the same model-space as skinned verts.
	// If static: always bake the node transform.
	const aiMatrix4x4* xform;
	if (hasNodeTransformChannel)
		xform = nullptr;
	else if (source.animation.hasAnimation)
		xform = (collectedMesh.mesh->mNumBones == 0 || source.bakeSkinnedTransform) ? &collectedMesh.transform : nullptr;
	else
		xform = &collectedMesh.transform;

	if (source.logSkinnedTransform)
	{
		VANS_LOG("[SkeletalImport] Submesh[" << index
			<< "] aiMesh=" << collectedMesh.meshIndex
			<< " node=\"" << collectedMesh.nodeName << "\""
			<< " vertices=" << collectedMesh.mesh->mNumVertices
			<< " bones=" << collectedMesh.mesh->mNumBones
			<< " nodeTransform="
			<< (IsNearlyIdentityMatrix(collectedMesh.transform) ? "identity" : "nonIdentity")
			<< " bakedNodeTransform=" << (xform != nullptr ? "true" : "false"));
	}

    auto* mesh = collectedMesh.mesh;
    const auto* scene = source.scene;
    const bool import_tangent = source.importTangents;
    const float scaleFactor = source.scaleFactor;
    VansModelSourceSection candidate;
    auto& data = candidate.geometry;
    if (mesh->mNumVertices > static_cast<std::uint32_t>((std::numeric_limits<int>::max)()))
    {
        error = "Model section exceeds vertex capacity";
        return false;
    }
    if (!RemapVegetationWindMesh(source.wind, *mesh, data.wind, error))
        return false;
    candidate.lodSkin = RemapSkeletalLodMesh(source.lodSkin, *mesh);
    candidate.nodeName = collectedMesh.nodeName;
    candidate.nodePath = collectedMesh.nodePath;
    candidate.nodeBindTransform = ConvertAiMatrixToGlmScaled(collectedMesh.transform, scaleFactor);
    candidate.hasNodeTransformAnimation = hasNodeTransformChannel;
    candidate.material = BuildSubmeshMaterialInfo(scene, mesh, source.baseDir);
    if (!source.weightOffsets.empty())
    {
        const auto& weights = source.animation.vertexBoneData;
        const auto start = source.weightOffsets[collectedMesh.meshIndex];
        const auto end = static_cast<std::size_t>(start) + mesh->mNumVertices;
        if (end <= weights.size())
            candidate.boneWeights.assign(weights.begin() + start, weights.begin() + end);
    }
    const auto* meshTransform = xform;
	aiMatrix4x4 transform = MakeIdentityAiMatrix();
	if (meshTransform)
	{
		transform = *meshTransform;
	}
	// Store source material name
	if (mesh->mMaterialIndex < scene->mNumMaterials)
	{
		aiString matName;
		scene->mMaterials[mesh->mMaterialIndex]->Get(AI_MATKEY_NAME, matName);
		candidate.materialName = matName.C_Str();
	}

	// Pack vertices (indices always start at 0 for a single-mesh load)
	for (uint32_t i = 0; i < mesh->mNumVertices; i++)
	{
		aiVector3D vertex  = mesh->mVertices[i];
		aiVector3D normal  = mesh->mNormals ? mesh->mNormals[i] : aiVector3D(0, 1, 0);
		vertex = TransformPosition(transform, vertex);
		vertex *= scaleFactor;
		normal = TransformDirection(transform, normal);
		aiVector3D texCoord(0, 0, 0);
		if (mesh->mTextureCoords[0])
			texCoord = mesh->mTextureCoords[0][i];

		data.texCoords.push_back(texCoord.x);
		data.texCoords.push_back(texCoord.y);

		data.packedVertices.emplace_back(FloatToHalf(vertex.x));
		data.packedVertices.emplace_back(FloatToHalf(vertex.y));
		data.packedVertices.emplace_back(FloatToHalf(vertex.z));

		data.positionsAndNormals.emplace_back(vertex.x);
		data.positionsAndNormals.emplace_back(vertex.y);
		data.positionsAndNormals.emplace_back(vertex.z);
		data.positionsAndNormals.emplace_back(0.0f);

		data.packedVertices.emplace_back(FloatToHalf(texCoord.x));
		data.packedVertices.emplace_back(FloatToHalf(texCoord.y));
		data.packedVertices.emplace_back(FloatToHalf(normal.x));
		data.packedVertices.emplace_back(FloatToHalf(normal.y));
		data.packedVertices.emplace_back(FloatToHalf(normal.z));

		data.positionsAndNormals.emplace_back(normal.x);
		data.positionsAndNormals.emplace_back(normal.y);
		data.positionsAndNormals.emplace_back(normal.z);
		data.positionsAndNormals.emplace_back(0.0f);

		if (import_tangent)
		{
			aiVector3D tangent(0, 0, 0), bitangent(0, 0, 0);
			if (mesh->mTangents)   tangent   = mesh->mTangents[i];
			if (mesh->mBitangents) bitangent = mesh->mBitangents[i];

			// If tangent length is zero (degenerate UVs or missing tangent data), rebuild an
			// orthonormal tangent frame from the normal to avoid GPU NaNs after normalize().
			if (tangent.SquareLength() < 1e-8f)
			{
				aiVector3D n = mesh->mNormals ? mesh->mNormals[i] : aiVector3D(0.f, 1.f, 0.f);
				// Choose a reference axis that is not parallel to n.
				aiVector3D up = (std::abs(n.y) < 0.999f) ? aiVector3D(0.f, 1.f, 0.f) : aiVector3D(1.f, 0.f, 0.f);
				// tangent = cross(up, n)
				tangent = aiVector3D(
					up.y * n.z - up.z * n.y,
					up.z * n.x - up.x * n.z,
					up.x * n.y - up.y * n.x);
				tangent.NormalizeSafe();
				// bitangent = cross(n, tangent)
				bitangent = aiVector3D(
					n.y * tangent.z - n.z * tangent.y,
					n.z * tangent.x - n.x * tangent.z,
					n.x * tangent.y - n.y * tangent.x);
			}

			tangent = TransformDirection(transform, tangent);
			bitangent = TransformDirection(transform, bitangent);
			float tangentHandedness = 1.0f;
			BuildPackedTangentFrame(normal, tangent, bitangent, tangentHandedness);
			data.packedVertices.emplace_back(FloatToHalf(tangent.x));
			data.packedVertices.emplace_back(FloatToHalf(tangent.y));
			data.packedVertices.emplace_back(FloatToHalf(tangent.z));
			data.packedVertices.emplace_back(FloatToHalf(tangentHandedness));
		}
	}
	data.vertexCount = mesh->mNumVertices;

	for (uint32_t i = 0; i < mesh->mNumFaces; i++)
	{
		if (mesh->mFaces[i].mNumIndices != 3)
			continue;
		data.indices.push_back(mesh->mFaces[i].mIndices[0]);
		data.indices.push_back(mesh->mFaces[i].mIndices[1]);
		data.indices.push_back(mesh->mFaces[i].mIndices[2]);
	}

    section = std::move(candidate);
    error.clear();
    return true;
}

std::uint32_t Vans::ProbeModelSourceSectionCount(const std::filesystem::path& path)
{
	Vans::VansAssimpFileReader importer;
	const aiScene* scene = importer.ReadFile(path,
		aiProcess_Triangulate | aiProcess_GenNormals);
	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
		return 0;

	aiMatrix4x4 identityTransform = MakeIdentityAiMatrix();
	std::vector<CollectedAiMesh> allMeshes;
	CollectAiMeshes(scene->mRootNode, scene, identityTransform, "", allMeshes);
	return static_cast<uint32_t>(allMeshes.size());
}

bool Vans::ReadMultiMeshTriangles(const std::filesystem::path& path, bool importTangents,
    float scaleFactor, const VansSkeletalMeshImportSettings& skeletalImport,
    VansTriangleMeshData& output, std::string& error)
{
    VansMultiMeshSource source;
    if (!source.Open(path, importTangents, scaleFactor, skeletalImport, true, error))
        return false;
    VansTriangleMeshData candidate;
    for (std::size_t index = 0; index < source.SectionCount(); ++index)
    {
        VansModelSourceSection section;
        if (!source.ReadSection(index, section, error) ||
            !AppendRawMeshTriangles(section.geometry.vertexCount, section.geometry.positionsAndNormals,
                section.geometry.indices, section.nodeName, candidate, error))
            return false;
    }
    output = std::move(candidate);
    return true;
}
