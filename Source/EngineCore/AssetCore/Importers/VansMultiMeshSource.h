#pragma once

#include "VansMeshMaterialInfo.h"
#include "VansStaticMeshSource.h"
#include "../VansSkeletalMeshImportSettings.h"
#include "../../AnimationCore/VansAnimationTypes.h"
#include "../../RenderCore/GeometryCore/VansMeshLodSkin.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Vans
{
struct VansModelSourceSection
{
    VansStaticMeshSource geometry;
    VansGraphics::VansMeshLodSkin lodSkin;
    std::vector<VansGraphics::VertexBoneData> boneWeights;
    VansGraphics::FBXSubmeshMaterialInfo material;
    std::string materialName;
    std::string nodeName;
    std::string nodePath;
    glm::mat4 nodeBindTransform{1.0f};
    bool hasNodeTransformAnimation = false;
};

// Holds the decoded Assimp scene while callers consume one canonical section
// at a time. Vulkan uploads and offline tools can release the section promptly.
class VansMultiMeshSource final
{
public:
    VansMultiMeshSource();
    ~VansMultiMeshSource();

    bool Open(const std::filesystem::path& path, bool importTangents, float scaleFactor,
        const VansSkeletalMeshImportSettings& skeletalImport, bool extractEmbeddedAnimationClips,
        std::string& error);
    std::size_t SectionCount() const;
    bool CanWriteStaticCache() const;
    bool HasNodeTransformAnimation() const;
    const VansGraphics::VansAnimationImportResult& Animation() const;
    VansGraphics::VansAnimationImportResult TakeAnimation();

    bool ReadSection(std::size_t index, VansModelSourceSection& section, std::string& error) const;

private:
    struct State;
    std::unique_ptr<State> m_State;
};

std::uint32_t ProbeModelSourceSectionCount(const std::filesystem::path& path);
bool ReadMultiMeshTriangles(const std::filesystem::path& path, bool importTangents,
    float scaleFactor, const VansSkeletalMeshImportSettings& skeletalImport,
    VansTriangleMeshData& output, std::string& error);
}

