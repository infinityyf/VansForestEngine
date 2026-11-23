#pragma once

#include "VansMeshMaterialInfo.h"
#include "../VansSkeletalMeshImportSettings.h"
#include "../VansVegetationWindData.h"
#include "../../RenderCore/GeometryCore/VansMeshLodSkin.h"
#include "../../Util/VansFileFingerprint.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace Vans
{
enum class VansMeshCacheBuildStatus { Current, Cooked, NotEligible, Failed };

struct VansMeshCacheSection
{
    std::int32_t vertexCount;
    std::int32_t indexCount;
    std::uint32_t vertexDataSize;
    const std::string& materialName;
    const std::string& nodeName;
    const std::string& nodePath;
    const glm::mat4& nodeBindTransform;
    const std::vector<std::uint16_t>& packedVertices;
    const std::vector<float>& positionsAndNormals;
    const std::vector<float>& texCoords;
    const std::vector<int>& indices;
    const VansVegetationWindData& wind;
    const VansGraphics::VansMeshLodSkin* lodSkin = nullptr;
    const VansGraphics::FBXSubmeshMaterialInfo* material = nullptr;
};

class VansMeshCacheWriter final
{
public:
    ~VansMeshCacheWriter();

    bool Open(const std::filesystem::path& cache, const VansFileFingerprint& source,
        bool importTangent, bool multiMesh, float scale, std::size_t sections, std::string& error);
    bool Append(const VansMeshCacheSection& section, std::string& error);
    bool Commit(std::string& error);

private:
    std::ofstream m_Output;
    std::filesystem::path m_Temporary;
    std::filesystem::path m_Target;
    std::size_t m_Remaining = 0;
    bool m_MultiMesh = false;
};

bool IsMeshCacheCurrent(const std::string& cachePath, const std::string& sourcePath,
    bool importTangent, bool expectMultiMesh, float scaleFactor,
    const VansFileFingerprint* verifiedSource = nullptr);

VansMeshCacheBuildStatus BuildMeshCache(const std::string& sourcePath, bool importTangent,
    bool multiMesh, float scaleFactor, const VansSkeletalMeshImportSettings& skeletalImport,
    const std::string& cachePath, std::string& error, const VansFileFingerprint* verifiedSource = nullptr);
}
