#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace VansGraphics;
uint64_t creates = 0, destroys = 0;
std::vector<VkDescriptorSetLayoutBinding> createdBindings;
constexpr uint32_t sampledSetLimit = 128;
constexpr uint32_t sampledStageLimit = 64;
constexpr uint32_t updateAfterBindSetLimit = 256;
constexpr uint32_t updateAfterBindStageLimit = 128;
VKAPI_ATTR void VKAPI_CALL GetProperties(VkPhysicalDevice, VkPhysicalDeviceProperties2* properties)
{
    auto& limits = properties->properties.limits;
    limits.maxDescriptorSetSamplers = sampledSetLimit;
    limits.maxDescriptorSetSampledImages = sampledSetLimit;
    limits.maxPerStageDescriptorSamplers = sampledStageLimit;
    limits.maxPerStageDescriptorSampledImages = sampledStageLimit;
    auto* indexing = static_cast<VkPhysicalDeviceDescriptorIndexingProperties*>(properties->pNext);
    indexing->maxDescriptorSetUpdateAfterBindSamplers = updateAfterBindSetLimit;
    indexing->maxDescriptorSetUpdateAfterBindSampledImages = updateAfterBindSetLimit;
    indexing->maxPerStageDescriptorUpdateAfterBindSamplers = updateAfterBindStageLimit;
    indexing->maxPerStageDescriptorUpdateAfterBindSampledImages = updateAfterBindStageLimit;
}
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkDescriptorSetLayoutCreateInfo* info,
    const VkAllocationCallbacks*, VkDescriptorSetLayout* result)
{
    createdBindings.assign(info->pBindings, info->pBindings + info->bindingCount);
    *result = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(++creates));
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) { ++destroys; }
void Check(bool result, const char* message) { if (!result) throw std::runtime_error(message); }
}

bool TestDescriptorLayoutSharingContract()
{
    using namespace VansGraphics;
    const auto create = VansGraphics::vkCreateDescriptorSetLayout;
    const auto destroy = VansGraphics::vkDestroyDescriptorSetLayout;
    const auto getProperties = VansGraphics::vkGetPhysicalDeviceProperties2;
    auto* manager = VansVKDescriptorManager::GetInstance();
    struct Restore
    {
        PFN_vkCreateDescriptorSetLayout create;
        PFN_vkDestroyDescriptorSetLayout destroy;
        PFN_vkGetPhysicalDeviceProperties2 getProperties;
        ~Restore()
        {
            VansVKDescriptorManager::GetInstance()->DestroyDescriptorPool();
            VansGraphics::vkCreateDescriptorSetLayout = create;
            VansGraphics::vkDestroyDescriptorSetLayout = destroy;
            VansGraphics::vkGetPhysicalDeviceProperties2 = getProperties;
        }
    } restore{create, destroy, getProperties};
    VansGraphics::vkCreateDescriptorSetLayout = Create;
    VansGraphics::vkDestroyDescriptorSetLayout = Destroy;
    VansGraphics::vkGetPhysicalDeviceProperties2 = GetProperties;
    VkPhysicalDevice physical{}; VkDevice device{};
    manager->BindDevice(physical, device);
    creates = destroys = 0;
    try
    {
		Check(MAX_BINDLESS_TEXTURES == 65536,
			"Global bindless capacity no longer covers large material scenes");
		Check(IsBindlessTextureCountSupported(MAX_BINDLESS_TEXTURES)
			&& !IsBindlessTextureCountSupported(
				static_cast<std::uint64_t>(MAX_BINDLESS_TEXTURES) + 1u),
			"Bindless descriptor capacity guard is not exact");
        std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}};
        VkDescriptorSetLayout shared{};
        Check(manager->CreateDesciptorSetLayout(bindings, shared), "First layout failed");
        // 覆盖整池首次使用、乱序 binding、释放所有实例后再次启用。
        for (int i=0; i<256; ++i)
        {
            VkDescriptorSetLayout layout{};
            std::reverse(bindings.begin(), bindings.end());
            Check(manager->CreateDesciptorSetLayoutWithFlags(bindings, {0,0}, 0, layout)
                && layout == shared, "Equivalent definitions did not share a layout");
            manager->ReleaseDescriptorSetLayout(layout);
            Check(!layout && destroys == 0, "Releasing one instance destroyed the shared layout");
        }
        auto changed = bindings;
        const auto different = [&](const std::vector<VkDescriptorSetLayoutBinding>& value,
            const std::vector<VkDescriptorBindingFlags>& flags, VkDescriptorSetLayoutCreateFlags layoutFlags)
        {
            VkDescriptorSetLayout layout{};
            Check(manager->CreateDesciptorSetLayoutWithFlags(value,flags,layoutFlags,layout)
                && layout != shared, "Incompatible definitions were merged");
            manager->ReleaseDescriptorSetLayout(layout);
        };
        changed[0].descriptorCount = 4; different(changed, {}, 0);
        changed = bindings; changed[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; different(changed, {}, 0);
        changed = bindings; changed[0].stageFlags |= VK_SHADER_STAGE_COMPUTE_BIT; different(changed, {}, 0);
        changed = bindings; changed[0].binding = 8; different(changed, {}, 0);
        different(bindings, {VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT,0}, 0);
        different(bindings, {VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT,0}, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT);
        Check(manager->GetDiagnostics().updateAfterBindLayoutCount == 1, "Bindless pool classification was lost");
        VkDescriptorSetLayout invalid{};
        Check(!manager->CreateDesciptorSetLayoutWithFlags(bindings,{0},0,invalid), "Mismatched flags accepted");
        changed = bindings; changed[1].binding = changed[0].binding;
        Check(!manager->CreateDesciptorSetLayout(changed,invalid), "Duplicate bindings accepted");
        // 带 immutable sampler 的布局保留调用方生命周期，不能留存失效采样器引用。
        const VkSampler sampler = reinterpret_cast<VkSampler>(uintptr_t(42));
        changed = bindings; changed[0].pImmutableSamplers = &sampler;
        VkDescriptorSetLayout immutable{};
        Check(manager->CreateDesciptorSetLayout(changed,immutable), "Immutable sampler layout failed");
        manager->ReleaseDescriptorSetLayout(immutable);
        Check(destroys == 1, "Immutable sampler layout did not release with its owner");
        const auto saved = shared;
        manager->ReleaseDescriptorSetLayout(shared);
        Check(manager->CreateDesciptorSetLayout(bindings,shared) && shared == saved, "Repeated effect recreated its layout");
        const auto stats = manager->GetDiagnostics();
        Check(stats.sharedLayoutCount == 7 && stats.layoutCacheHits == 257, "Layout cache grew per instance");
        // 容量查询属于布局创建边界；分别验证每阶段和整集合上限，且不能调用 Vulkan 创建。
        for (const bool updateAfterBind : {false, true})
        {
            const uint32_t stageLimit = updateAfterBind ? updateAfterBindStageLimit : sampledStageLimit;
            std::vector<VkDescriptorSetLayoutBinding> atCapacity{
                {40, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, stageLimit, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
                {41, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, stageLimit, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
            const std::vector<VkDescriptorBindingFlags> capacityFlags(atCapacity.size(),
                updateAfterBind ? VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT : 0);
            VkDescriptorSetLayout allowed{};
            Check(manager->CreateDesciptorSetLayoutWithFlags(atCapacity, capacityFlags,
                updateAfterBind ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT : 0, allowed),
                "Exact sampled descriptor capacity was rejected");
            manager->ReleaseDescriptorSetLayout(allowed);
            const auto expectRejected = [&](const std::vector<VkDescriptorSetLayoutBinding>& value)
            {
                const auto createsBefore = creates;
                VkDescriptorSetLayout rejected{};
                const std::vector<VkDescriptorBindingFlags> flags(value.size(),
                    updateAfterBind ? VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT : 0);
                Check(!manager->CreateDesciptorSetLayoutWithFlags(value, flags,
                    updateAfterBind ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT : 0,
                    rejected) && !rejected && creates == createsBefore,
                    "Sampled descriptor capacity overflow reached Vulkan layout creation");
            };
            expectRejected({{40, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, stageLimit + 1,
                VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}});
            atCapacity.push_back({42, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
            expectRejected(atCapacity);
        }
        // 检查实际 Deferred 工厂到 Vulkan 边界的布局，冻结当前 Shader ABI。
        VkDescriptorSetLayout deferred{};
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_DeferredLighting(deferred, sets, 0);
        Check(deferred && sets.empty() && createdBindings.size() == 33, "Deferred layout lost bindings or filled reserved slots");
        uint32_t index = 0;
        for (uint32_t binding = 0; binding <= 40; ++binding)
        {
            if (binding == 13 || (binding >= 23 && binding <= 29)) continue;
            const auto& value = createdBindings.at(index++);
            const auto type = binding == 5 || binding == 7 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                binding == 22 || binding == 33 || binding == 34 || binding == 40 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER :
                binding == 18 || binding == 19 || binding == 38 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER :
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            const uint32_t count = binding == 33 ? GI_PROBE_LAYOUT_BUFFER_COUNT :
                binding == 9 ? 2u : binding >= 20 && binding <= 22 ? 16u : 1u;
            Check(value.binding == binding && value.descriptorType == type && value.descriptorCount == count &&
                value.stageFlags == (binding == 40 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT) && !value.pImmutableSamplers,
                "Deferred binding/type/count/stage/sampler differs from the supported Shader ABI");
        }
        std::cout << "[DeferredLayout]";
        for (const auto& value : createdBindings)
            std::cout << ' ' << value.binding << ':' << value.descriptorType << ':' << value.descriptorCount << ':' << value.stageFlags;
        std::cout << '\n';
        manager->ReleaseDescriptorSetLayout(deferred);
        VkDescriptorSetLayout shadow{};
        VansDescriptorSetLayoutFactory::CreateAndAllocate_ScreenSpaceShadow(shadow, sets, 0);
        // Slot 11 is reserved. Shader binding numbers are not vector indices.
        Check(shadow && sets.empty() && createdBindings.size() == 12 && createdBindings[10].binding == 10,
            "Screen-space shadow layout changed or filled reserved slot 11");
        const auto& tiles = createdBindings.back();
        Check(tiles.binding == 12 &&
            tiles.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && tiles.descriptorCount == 1 &&
            tiles.stageFlags == VK_SHADER_STAGE_COMPUTE_BIT && !tiles.pImmutableSamplers, "Surface classification output ABI changed");
        manager->ReleaseDescriptorSetLayout(shadow);
        manager->DestroyDescriptorPool();
        Check(destroys == creates && manager->GetDiagnostics().sharedLayoutCount == 0, "Device teardown leaked or double-destroyed layouts");
        std::cout << "[DescriptorSharing] PASS: 256 equivalent instances; reordered bindings; independent release; incompatible flags/types/counts/stages; repeated effects; device cleanup\n";
        return true;
    }
    catch (const std::exception& e) { std::cerr << "[DescriptorSharing] " << e.what() << '\n'; return false; }
}
