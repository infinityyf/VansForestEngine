#pragma once

#include "VansHairSimulation.h"
#include <array>

namespace Vans
{
struct VansHairSurface
{
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<std::uint32_t> triangles;
};

struct VansHairVertexInfluence
{
    std::array<std::uint32_t, 4> segments{};
    std::array<float, 4> weights{};
    float attachmentWeight = 0.0f;
    float rootAttachmentWeight = 0.0f;
};

// CPU authoring/compiler operations. No asset IO, scene state or GPU resources.
class VansHairGuideBinding
{
public:
    static bool CreateAttachment(const VansHairSurface& surface, const std::vector<VansHairGuide>& guides,
        std::uint32_t guideIndex, VansHairAttachmentRegion& region, std::string& error);
    static bool Generate(const VansHairSurface& surface, std::uint32_t maximumGuides,
        std::uint32_t pointsPerGuide, bool rootAtMinimumV,
        std::vector<VansHairGuide>& guides, std::string& error);
    static bool Bind(const VansHairSurface& surface, const std::vector<VansHairGuide>& guides, bool rootAtMinimumV,
        std::vector<VansHairVertexInfluence>& influences, std::string& error,
        const std::vector<VansHairAttachmentRegion>& regions = {},
        float rootAttachmentFalloff = VansHairSimulationSettings{}.rootAttachmentFalloff);
};
}
