#include "VansClothBindingResolver.h"
#include "VansAnimationTypes.h"
#include <cmath>
#include <set>

namespace VansGraphics
{
bool VansClothBindingResolver::Resolve(const Skeleton& skeleton,
    const std::vector<VansClothBoneInfluence>& influences,
    const std::vector<glm::mat4>& referenceGlobals,
    const glm::vec3& pinInSourceReference,
    VansClothPinSkinData& output, std::string& error)
{
    error.clear();
    if (influences.empty() || influences.size() > 4 || referenceGlobals.size() != skeleton.bones.size() ||
        !std::isfinite(pinInSourceReference.x)||!std::isfinite(pinInSourceReference.y)||!std::isfinite(pinInSourceReference.z))
    { error = "Cloth pin requires 1-4 influences and a complete reference pose"; return false; }
    VansClothPinSkinData next;
    float sum = 0;
    std::set<std::string> bones;
    for (const auto& authored : influences)
    {
        const auto boneIndex=skeleton.FindBoneIndex(authored.boneGuid);
        if (boneIndex < 0 || std::size_t(boneIndex)>=referenceGlobals.size() ||
            skeleton.bones[boneIndex].guid!=authored.boneGuid || !bones.insert(authored.boneGuid).second ||
            !std::isfinite(authored.weight) || authored.weight <= 0 || authored.weight > 1)
        { error = "Cloth pin references a missing/duplicate bone GUID or invalid weight: " + authored.boneGuid; return false; }
        const auto& boneModel=referenceGlobals[boneIndex];
        const float determinant = glm::determinant(boneModel);
        if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-12f)
        { error = "Cloth reference bone transform is singular"; return false; }
        auto& target = next.boneWeights[next.boneCount++];
        target.boneIndex = boneIndex;
        target.weight = authored.weight;
        target.boneLocalOffset = glm::vec3(glm::inverse(boneModel) * glm::vec4(pinInSourceReference, 1));
        sum += authored.weight;
    }
    if (std::abs(sum - 1.0f) > 1.0e-4f)
    { error = "Cloth pin weights must sum to one"; return false; }
    output = next;
    return true;
}
}
