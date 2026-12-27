#pragma once
#include "VansPathTracingConfig.h"
#include <vulkan/vulkan.h>
#include <vector>
#include <memory>
#include <array>

namespace nrc::vulkan { class Context; }
namespace VansGraphics
{
class VansVKDevice;
struct VansRenderAABB;
class PTNrc
{
public:
    static const char* PrepareInstance(bool& requested, const std::vector<VkExtensionProperties>& available, std::vector<const char*>& enabled);
    static const char* PrepareDevice(const VkPhysicalDeviceVulkan12Features& features,
        const std::vector<VkExtensionProperties>& available, std::vector<const char*>& enabled);
    PTNrc();
    ~PTNrc();
    const char* Open(VansVKDevice& device);
    std::uint64_t Prepare(VansVKDevice& device, VkExtent2D size, const VansRenderAABB& bounds, const VansPathTracingConfig& config);
    void Allocate();
    void Begin(VkCommandBuffer cmd, void* constants);
    void QueryAndTrain(VkCommandBuffer cmd);
    void End(VkQueue queue, bool executed);
    static constexpr unsigned ConstantBytes = 96;
    std::array<VkDescriptorBufferInfo,6> buffers{};
    VkExtent2D training{};
private:
    struct Settings;
    std::unique_ptr<Settings> settings;
    nrc::vulkan::Context* context = nullptr;
    bool initialized = false, pending = false, failed = false;
};
}
