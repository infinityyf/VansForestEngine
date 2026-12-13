#pragma once

#include "VansPostProcessProfile.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <glm/glm.hpp>

namespace VansGraphics
{
struct VansPostProcessPatch
{
    VansPostProcessProfile values;
    std::vector<std::size_t> fields;
    std::optional<glm::vec3> focusTargetWorld;
};

bool VansCompilePostProcessFieldMask(const std::vector<std::string>& fields,
    std::vector<std::size_t>& result,std::string& error);
VansPostProcessPatch VansFullPostProcessPatch(const VansPostProcessProfile& values);

enum class VansPostProcessVolumeShape : std::uint8_t { Box, Sphere, Unbound };
struct VansPostProcessVolumeGeometry
{
    VansPostProcessVolumeShape shape = VansPostProcessVolumeShape::Box;
    glm::vec3 halfExtents{1.0f};
    float radius = 1.0f;
    float blendDistance = 1.0f;
    float weight = 1.0f;
};
float VansPostProcessVolumeWeight(const VansPostProcessVolumeGeometry& volume,
    const glm::mat4& localToWorld, const glm::vec3& cameraPosition);

enum class VansPostProcessLayerStage : std::uint8_t { Spatial, Camera, Transient };
struct VansPostProcessLayer
{
    const VansPostProcessPatch* patch = nullptr;
    float weight = 1.0f;
    VansPostProcessLayerStage stage = VansPostProcessLayerStage::Spatial;
    std::int32_t priority = 0;
    std::string stableId;
    std::uint64_t writeOrder = 0;
};

// Only transient contributions are owned here. The caller owns authoring data.
class VansPostProcessCompositor
{
public:
    static constexpr std::size_t MaximumTransientContributions = 64;
    bool Begin(const std::string& owner, std::int32_t priority,
        std::uint64_t& token, std::string& error);
    bool Update(const std::string& owner, std::uint64_t token,
        VansPostProcessPatch patch, float weight, std::string& error);
    bool UpdateFade(const std::string& owner, std::uint64_t token,
        std::array<float,4> colorAndOpacity, std::string& error);
    bool Release(const std::string& owner, std::uint64_t token, std::string& error);
    void Clear();
    bool Resolve(const VansPostProcessProfile& authoring,
        std::vector<VansPostProcessLayer>& layers,const glm::mat4& worldToView,
        VansPostProcessProfile& result,std::string& error) const;
private:
    struct Contribution
    {
        std::string owner;
        std::uint64_t token = 0;
        std::int32_t priority = 0;
        VansPostProcessPatch patch;
        float weight = 0.0f;
        bool fade = false;
        std::array<float,4> fadeColor{};
        std::uint64_t writeOrder = 0;
    };
    Contribution* Find(const std::string& owner, std::uint64_t token, std::string& error);
    std::vector<Contribution> m_Contributions;
    std::uint64_t m_Serial = 0;
    std::uint64_t m_WriteOrder = 0;
};
}
