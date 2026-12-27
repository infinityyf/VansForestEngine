#pragma once
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include <glm/glm.hpp>
#include "../../../../EngineAssets/Shaders/PathTracing/PathTracingData.h"
#include <array>
#include <cstdint>

namespace VansGraphics
{
inline glm::mat4 VansPathFarPlane(const glm::mat4& unjitteredViewProjection)
{
    // All PT ray generators unproject (x,y,1,1). Fold the two large
    // translation terms before rounding to float, rather than subtracting
    // them per pixel. Keep columns 0 and 1 for PTPrimaryGrad differentials.
    glm::dmat4 farPlane = glm::inverse(glm::dmat4(unjitteredViewProjection));
    farPlane[3] += farPlane[2];
    farPlane[2] = glm::dvec4(0.0);
    return glm::mat4(farPlane);
}

// Recording changes the tracked layout immediately. Only queued graphics
// commands can change the actual guide images, even on a partial submission.
struct VansPathGuideLayouts
{
    std::array<VkImageLayout, 4> before{};
    bool pending = false;
    template<class Guides> void Begin(const Guides& guides)
    {
        for (size_t i = 0; i < before.size(); ++i) before[i] = guides[i]->GetImage().GetImageLayout();
        pending = true;
    }
    template<class Guides> void Resolve(const Guides& guides, bool queued)
    {
        if (pending && !queued)
            for (size_t i = 0; i < before.size(); ++i) guides[i]->GetImage().SetTrackedImageLayout(before[i]);
        pending = false;
    }
};

// Host writes survive discarded command buffers. Only a successful submission
// advances the corresponding TLAS. A retry must reproject even unchanged pages.
struct VansPathFrameGeometry
{
    static constexpr auto slots = VansCommandRecordingConfig::MaximumFramesInFlight;
    std::array<std::uint64_t, slots> submittedTransforms{}, uploadedInstances{};
    std::uint64_t transformRevision = 0, instanceRevision = 1;
    bool replay = false;

    // 反弹命中的颜色和透射会影响屏幕上其他接收面，不能只靠当前像素的材质拒绝。
    template<class Table> static void TrackMipSignals(Table& table, const glm::uvec4& row)
    {
        const auto flags = row.z;
        const auto base = flags >> PT_TEXTURE_SHIFT;
        if (flags & PT_GLASS)
        {
            for (unsigned k = 0; k < 6; ++k) table.TrackMipSignal(base + k);
            return;
        }
        table.TrackMipSignal(base);
        if (flags & PT_GRASS) table.TrackMipSignal(base + 3u);
        else if ((flags & PT_TREE) || (row.w && !(flags & PT_UNLIT))) table.TrackMipSignal(base + 4u);
        if (flags & (PT_HAIR | PT_CLOTH)) table.TrackMipSignal(base + 2u);
    }

    bool NeedsBuild(std::uint32_t slot) const { return submittedTransforms[slot] != transformRevision; }
    void Prepare(bool instancesChanged, bool geometryChanged)
    {
        if (instancesChanged || replay) ++instanceRevision;
        if (geometryChanged || (replay && transformRevision)) ++transformRevision;
    }
    void Accept(std::uint32_t slot)
    {
        submittedTransforms[slot] = transformRevision;
        replay = false;
    }
    void Discard()
    {
        uploadedInstances.fill(0);
        replay = true;
    }

    void AppendBlas(VansFrameSubmitNode& node, std::string name, VkBuffer storage, std::uint32_t slot, bool update) const
    {
        const VkPipelineStageFlags build = update || NeedsBuild(slot) ? VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR : 0u;
        const VkAccessFlags write = update ? VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR : 0u;
        node.resources.push_back({std::move(name), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | build,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | write, VK_IMAGE_LAYOUT_UNDEFINED, false, update, true, false,
            VansPhysicalResourceIdentity::ForBuffer(storage)});
    }
    static void AppendIndices(VansFrameSubmitNode& node, std::size_t index, VkBuffer buffer, VkPipelineStageFlags stages, bool deform)
    {
        if (deform) stages |= VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        node.resources.push_back({"PathTracingIndices/" + std::to_string(index), stages, VK_ACCESS_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false, VansPhysicalResourceIdentity::ForBuffer(buffer)});
    }
};
}
