#pragma once

#include "../RayTracingCore/VansRayTracing.h"
#include "../VansRenderBounds.h"
#include <functional>

namespace VansGraphics
{
    class VansRenderNode;

    struct VansGIOffscreenLightInputs
    {
        VkDescriptorImageInfo sunDepth, punctualDepth, ies;
        VkDescriptorBufferInfo sun, punctual;
        VkDescriptorImageInfo rectEmission;
    };

    // Lives for one explicit Editor bake partition, through the last capture fence.
    class VansGIOffscreenBake final
    {
    public:
        using PrepareLights = std::function<bool(const VansRenderAABB&, const VansRenderAABB&)>;
        explicit VansGIOffscreenBake(VansVKDevice& device);
        ~VansGIOffscreenBake();
        bool Prepare(VansScene& scene, VansVKCommandBuffer& command,
            const std::vector<VansRenderNode*>& staticNodes, uint32_t mask, const VansRenderAABB& capture,
            const VansRenderAABB& detail, const VansGIOffscreenLightInputs& lights,
            const PrepareLights& prepareLights, std::string& error);
        std::optional<VansGIConsumerDescriptors> Descriptors() const;

    private:
        VansVKDevice& m_Device;
        std::unique_ptr<VansRayTracingGeometry> m_Geometry;
        VansRayTracing m_Probes;
        std::unique_ptr<VansComputeShader> m_Lighting;
        VkDescriptorSetLayout m_LightLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_LightSets;
    };
}
