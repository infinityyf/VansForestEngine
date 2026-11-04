#pragma once
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace VansGraphics
{
struct Skeleton;
struct VansClothBoneInfluence
{
    std::string boneGuid;
    float weight = 1;
};
struct VansClothPinSkinData
{
    struct BoneWeight
    {
        int boneIndex = -1;
        float weight = 0;
        glm::vec3 boneLocalOffset{0};
    };
    std::array<BoneWeight, 4> boneWeights;
    std::uint32_t boneCount = 0;
};
class VansClothBindingResolver final
{
public:
    static bool Resolve(const Skeleton& skeleton,
        const std::vector<VansClothBoneInfluence>& influences,
        const std::vector<glm::mat4>& referenceGlobals,
        const glm::vec3& pinInSourceReference,
        VansClothPinSkinData& output, std::string& error);
};
}
