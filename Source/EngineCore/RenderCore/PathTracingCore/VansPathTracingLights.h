#pragma once
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>
#include "../../../../EngineAssets/Shaders/PathTracing/PathTracingData.h"

struct VkDescriptorImageInfo;
namespace VansGraphics
{
struct VansRenderLightFrameData;
struct VansRenderPunctualShadowFrameInput;

// Dense order: the single celestial light (if visible), then local analytic lights.
// Triangle and sky indices are relative to the end of this table for a fixed scene.
struct PTLightTable
{
    std::vector<PTLightGPU> lights;
    std::uint64_t cookieRevision{};
    std::uint32_t rectLayers{}, localBegin{};

    void Project(const VansRenderLightFrameData& source, const std::vector<VkDescriptorImageInfo>& cookies,
        const VansRenderPunctualShadowFrameInput* registrations = nullptr);
    bool SameSignal(const PTLightTable& other) const;
    // x: current -> previous, y: previous -> current. Only compare tables in the same scene epoch.
    void Remap(const PTLightTable& previous, std::vector<glm::ivec2>& map) const;

private:
    std::vector<std::uint32_t> ids;
};
}
