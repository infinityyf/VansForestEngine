#pragma once

#include "../ShadowCore/VansWorldShadowCache.h"
#include "../BRDFData/VansLightFrameTypes.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../ShadowCore/VansPunctualShadowTypes.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"

#include <array>
#include <map>
#include <vector>

namespace VansGraphics
{
    class VansGraphicsShader;
    class VansRenderNode;
    class VansScene;
    class VansVKCommandBuffer;
    class VansVKDevice;
    struct VansReflectionProbeDesc;
    struct VansReflectionTreeBatch;

    // 显式烘焙事务持有光照与投影工作区，复用场景的静态投影提交。
    class VansReflectionProbeLightCapture final
    {
    public:
        static constexpr uint32_t Resolution = 2048;
        static constexpr uint32_t LayerCount = 2;

        explicit VansReflectionProbeLightCapture(VansVKDevice& device) : m_Device(device) {}
        ~VansReflectionProbeLightCapture();
        VansReflectionProbeLightCapture(const VansReflectionProbeLightCapture&) = delete;
        VansReflectionProbeLightCapture& operator=(const VansReflectionProbeLightCapture&) = delete;

        bool Initialize(const std::vector<VansRenderNode*>& nodes, const std::vector<uint32_t>& lightSlots);
        bool Render(VansScene& scene, VansVKCommandBuffer& command, const VansReflectionProbeDesc& probe,
            const std::vector<VansReflectionTreeBatch>& treeBatches);
        bool Render(VansScene& scene, VansVKCommandBuffer& command, const VansRenderAABB& receivers,
            const VansRenderAABB& detail, uint32_t cullingMask, const std::vector<VansReflectionTreeBatch>& treeBatches);
        VkDescriptorImageInfo DepthDescriptor();
        VkDescriptorBufferInfo LightDescriptor();
        VkDescriptorImageInfo PunctualDepthDescriptor();
        VkDescriptorBufferInfo PunctualLightDescriptor();

        static VansWorldShadowData FitView(const VansRenderAABB& receivers, const VansRenderAABB& casters,
            glm::vec3 light, uint32_t layer);

    private:
        struct Caster
        {
            VansRenderNode* node;
            glm::mat4 model;
            int alphaMaterial;
            uint32_t shadowMask;
        };

        struct PunctualLight
        {
            VansPunctualShadowLightInput light;
            uint32_t cookieSlot;
            float innerCone;
            float iesIndex;
            float iesScale;
            uint32_t viewCount;
        };

        struct RectLight
        {
            VansPunctualShadowLightInput shadow;
            VansRectLightGPU values;
            uint32_t cookieSlot;
            uint32_t viewCount;
        };

        bool RecordCasters(VansScene& scene, VansVKCommandBuffer& command, const glm::mat4& matrix,
            VkRect2D area, uint32_t view, uint32_t cullingMask, uint32_t shadowMask,
            const std::vector<VansReflectionTreeBatch>& treeBatches);

        VansVKDevice& m_Device;
        std::vector<Caster> m_Casters;
        VansRenderBoundsIndex m_CasterBounds;
        std::map<uint32_t, VansWorldShadowInput> m_CasterExtents;
        std::vector<PunctualLight> m_PunctualLights;
        std::vector<RectLight> m_RectLights;
        uint32_t m_ViewCapacity = 0;
        uint32_t m_TileSize = 0;
        uint32_t m_TilesPerRow = 0;
        glm::vec4 m_DirectionIntensity{};
        glm::vec4 m_Color{};
        VansVKImage m_Depth;
        VansVKRenderPass m_Pass;
        std::array<VkImageView, LayerCount> m_Layers{};
        std::array<VansFrameBuffer, LayerCount> m_Framebuffers;
        VkDescriptorSetLayout m_ViewLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_ViewSets;
        VkDeviceSize m_ViewStride = 0;
        VansVKBuffer m_ViewBuffer;
        std::vector<char> m_ViewStaging;
        VansVKBuffer m_LightBuffer;
        VansVKImage m_PunctualDepth;
        VansFrameBuffer m_PunctualFramebuffer;
        VansVKBuffer m_PunctualBuffer;
        VansGraphicsShader* m_MeshShader = nullptr;
    };
}
