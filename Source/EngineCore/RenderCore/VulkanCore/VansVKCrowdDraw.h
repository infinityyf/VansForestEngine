#pragma once

#include "../VansCrowdRenderFrame.h"
#include "VansVKBuffer.h"
#include "../../AssetCore/VansModelLod.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
class VansVKCommandBuffer;
class VansVKDevice;
class VansVKImage;
class VansComputeShader;
class VansGraphicsShader;
class VansMesh;
class VansPBRMaterial;
struct GlobalStateData;
struct VansFrameSubmitNode;
struct VertexBoneData;

class VansVKCrowdDraw
{
public:
    VansVKCrowdDraw();
    ~VansVKCrowdDraw();
    VansVKCrowdDraw(const VansVKCrowdDraw&) = delete;
    VansVKCrowdDraw& operator=(const VansVKCrowdDraw&) = delete;

    struct GeometryLod
    {
        struct Section
        {
            VansMesh* mesh;
            const std::vector<VertexBoneData>* skin;
            std::uint32_t materialSlot;
        };
        float minDistanceMeters = 0.f;
        std::vector<Section> sections;
    };
    using MaterialSets = std::vector<std::vector<const VansPBRMaterial*>>;
    bool Initialize(VansVKDevice& device, std::string representationId, const MaterialSets& materials, std::uint32_t count,
        std::uint32_t boneCount, const std::vector<glm::mat4>& baked,
        const std::vector<GeometryLod>& lods, std::string& error);

private:
    friend class VansVKCrowdDrawBatch;
    struct Section;
    struct Frame;
    struct InstanceGPU;

    bool RecordPrepare(VansVKCommandBuffer& command, std::uint32_t frameSlot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        VkImageView hizView, VkSampler hizSampler, int hizMipCount, bool resetHistory,
        const std::vector<VansCrowdRenderInstance>& instances);
    void RecordDraw(VansVKCommandBuffer& command, GlobalStateData state, int cascade,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const;
    void AppendFrameResources(VansFrameSubmitNode& node, bool writes) const;
    void ResolveFrame(bool submitted);
    bool GrowFramesAtIdle(std::uint32_t frameCount);
    void TrimFramesAtIdle(std::uint32_t frameCount);
    bool CreateFrame(Frame& frame);
    void DestroyFrame(Frame& frame);
    void DestroyBuffer(VansVKBuffer& buffer);

    VkDevice m_Device = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_FrameLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_SkinLayout = VK_NULL_HANDLE;
    VansVKBuffer m_Baked;
    std::vector<std::unique_ptr<Section>> m_Sections;
    std::vector<std::unique_ptr<Frame>> m_Frames;
    std::vector<VkDrawIndexedIndirectCommand> m_IndirectDrawTemplate;
    std::vector<VkBufferCopy> m_IndirectCountCopies;
    VansComputeShader* m_PrepareShader = nullptr;
    VansGraphicsShader* m_SurfaceShader = nullptr;
    VansGraphicsShader* m_ShadowShader = nullptr;
    Frame* m_Active = nullptr;
    std::uint32_t m_Count = 0;
    std::uint32_t m_BoneCount = 0;
    std::uint32_t m_LodCount = 1;
    std::array<float,Vans::MaximumModelLodLevelCount> m_LodMinDistances{};
    MaterialSets m_Materials;
    std::string m_ResourcePrefix;
    std::vector<int> m_MaterialIndices;
    std::vector<InstanceGPU> m_InstanceUpload;
    std::vector<VansCrowdRenderInstance> m_Previous;
    std::vector<VansCrowdRenderInstance> m_Pending;
};

class VansVKCrowdDrawBatch
{
public:
    explicit VansVKCrowdDrawBatch(std::uint32_t frameCount) : m_FrameCount(frameCount) {}

    void AddRepresentation(std::unique_ptr<VansVKCrowdDraw> draw);
    bool GrowFramesAtIdle(std::uint32_t frameCount);
    void TrimFramesAtIdle(std::uint32_t frameCount);
    void RecordPrepare(VansVKCommandBuffer& command, std::uint32_t frameSlot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, VansVKImage* hiz, int hizMipCount,
        bool resetHistory, const std::vector<std::vector<VansCrowdRenderInstance>>& instances);
    void RecordDraw(VansVKCommandBuffer& command, const GlobalStateData& state, int cascade,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const;
    bool AppendFrameResources(VansFrameSubmitNode& node, bool writes) const;
    void ResolveFrame(bool submitted);

private:
    std::vector<std::unique_ptr<VansVKCrowdDraw>> m_Draws;
    std::vector<VansVKCrowdDraw*> m_RecordedDraws;
    std::uint32_t m_FrameCount;
};
}
