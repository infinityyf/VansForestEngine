#pragma once

#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../../../../External/NRD/Include/NRD.h"
#include <array>
#include <deque>

namespace VansGraphics
{
struct VansCameraDataGPU;

// Owned by the realtime integrator. All images stay on its graphics queue in GENERAL.
class PTDenoiser
{
public:
    ~PTDenoiser();
    std::uint64_t Prepare(VansVKDevice& owner, VkExtent2D size, unsigned slots);
    void Allocate(VansVKDevice& owner);
    void Record(VansVKCommandBuffer& command, unsigned slot, const VansCameraDataGPU& camera, bool reset);
    void Resolve(bool submitted);
    // The last image stores camera-segment fog. NRD only sees surface signals.
    static constexpr unsigned Signals = 8;
    static constexpr unsigned Binding(unsigned index) { return index==Signals-1 ? 53 : 38+index; }
    VansVKImage& Signal(unsigned index) { return textures[index].GetImage(); }

private:
    VkDevice device{};
    VkExtent2D extent{};
    nrd::Instance* instance{};
    const nrd::InstanceDesc* desc{};
    nrd::CommonSettings settings{};
    std::vector<nrd::TextureDesc> specifications;
    std::deque<VansTexture> textures;
    std::vector<VkPipeline> pipelines;
    VkSampler samplers[2]{};
    VkPipelineLayout pipelineLayout{};
    VkDescriptorSetLayout layouts[2]{};
    VkDescriptorPool pool{};
    std::vector<VkDescriptorSet> resources, constants;
    VansVKBuffer uniforms;
    unsigned stride{}, capacity{};
    bool valid{};
    VkPipeline Pipeline(unsigned index);
};
}
