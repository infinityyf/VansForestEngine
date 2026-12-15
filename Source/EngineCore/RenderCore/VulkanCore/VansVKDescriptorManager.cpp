#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDescriptorManager.h"
#include "../../Util/VansLog.h"
#include <iostream>
#include <unordered_map>
#include <algorithm>
#include <numeric>
#include <array>

namespace
{
	bool ValidateSampledDescriptorCapacity(VkPhysicalDevice physicalDevice,
		const std::vector<VkDescriptorSetLayoutBinding>& bindings, VkDescriptorSetLayoutCreateFlags flags)
	{
		VkPhysicalDeviceDescriptorIndexingProperties indexing{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
		VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
		properties.pNext = &indexing;
		VansGraphics::vkGetPhysicalDeviceProperties2(physicalDevice, &properties);
		const bool updateAfterBind = (flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT) != 0;
		const auto& limits = properties.properties.limits;
		const uint64_t samplerSetLimit = updateAfterBind ? indexing.maxDescriptorSetUpdateAfterBindSamplers : limits.maxDescriptorSetSamplers;
		const uint64_t imageSetLimit = updateAfterBind ? indexing.maxDescriptorSetUpdateAfterBindSampledImages : limits.maxDescriptorSetSampledImages;
		const uint64_t samplerStageLimit = updateAfterBind ? indexing.maxPerStageDescriptorUpdateAfterBindSamplers : limits.maxPerStageDescriptorSamplers;
		const uint64_t imageStageLimit = updateAfterBind ? indexing.maxPerStageDescriptorUpdateAfterBindSampledImages : limits.maxPerStageDescriptorSampledImages;
		uint64_t samplers = 0, images = 0;
		std::array<uint64_t, 32> stageSamplers{}, stageImages{};
		for (const auto& binding : bindings)
		{
			const bool sampler = binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER ||
				binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			const bool image = binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
				binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
				binding.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
			samplers += sampler ? binding.descriptorCount : 0u;
			images += image ? binding.descriptorCount : 0u;
			for (uint32_t bit = 0; bit < 32; ++bit)
				if (binding.stageFlags & (VkShaderStageFlags(1u) << bit))
				{
					stageSamplers[bit] += sampler ? binding.descriptorCount : 0u;
					stageImages[bit] += image ? binding.descriptorCount : 0u;
				}
		}
		// 全局 Cookie 与 bindless 等 binding 一并计数，不单独检查扩大的 Cookie 数字。
		if (samplers > samplerSetLimit || images > imageSetLimit ||
			*std::max_element(stageSamplers.begin(), stageSamplers.end()) > samplerStageLimit ||
			*std::max_element(stageImages.begin(), stageImages.end()) > imageStageLimit)
		{
			VANS_LOG_ERROR("[Descriptors] Sampled descriptor capacity exceeded: samplers=" << samplers
				<< "/" << samplerSetLimit << " images=" << images << "/" << imageSetLimit
				<< " updateAfterBind=" << updateAfterBind);
			return false;
		}
		return true;
	}
}

VansGraphics::VansVKDescriptorManager* VansGraphics::VansVKDescriptorManager::instance = nullptr;

VansGraphics::VansVKDescriptorManager::VansVKDescriptorManager()
{
}

VansGraphics::VansDescriptorPoolDiagnostics VansGraphics::VansVKDescriptorManager::GetDiagnostics() const
{
	std::lock_guard<std::mutex> lock(m_LayoutMutex);
	VansDescriptorPoolDiagnostics diagnostics{};
    for (const auto& pool : m_Pools)
        ++(pool.updateAfterBind ? diagnostics.updateAfterBindPoolCount : diagnostics.standardPoolCount);
    diagnostics.trackedDescriptorSetCount = static_cast<uint32_t>(m_Allocations.size());
    for (const auto& entry : m_Layouts)
        diagnostics.updateAfterBindLayoutCount += entry.second.updateAfterBind;
	diagnostics.sharedLayoutCount = static_cast<uint32_t>(m_SharedLayouts.size());
	diagnostics.layoutCacheHits = m_LayoutCacheHits;
	for (const auto& descriptorRole : m_Allocations)
	{
		switch (descriptorRole.second.role)
		{
		case VansDescriptorLifetimeRole::GlobalPersistent:
			++diagnostics.globalPersistentSetCount;
			break;
		case VansDescriptorLifetimeRole::ScenePersistent:
			++diagnostics.scenePersistentSetCount;
			break;
		case VansDescriptorLifetimeRole::FrameTransient:
			++diagnostics.frameTransientSetCount;
			break;
		case VansDescriptorLifetimeRole::PassPersistent:
			++diagnostics.passPersistentSetCount;
			break;
		case VansDescriptorLifetimeRole::UploadScratch:
			++diagnostics.uploadScratchSetCount;
			break;
		case VansDescriptorLifetimeRole::RayTracingPersistent:
			++diagnostics.rayTracingPersistentSetCount;
			break;
		}
	}
	return diagnostics;
}

void VansGraphics::VansVKDescriptorManager::DestroyDescriptorPool()
{
    std::lock_guard<std::mutex> lock(m_LayoutMutex);
    for (const auto& pool : m_Pools)
        vkDestroyDescriptorPool(m_LogicalDevice, pool.handle, nullptr);
    m_Allocations.clear();
    m_Pools.clear();
    for (const auto& entry : m_Layouts)
        vkDestroyDescriptorSetLayout(m_LogicalDevice, entry.first, nullptr);
    m_Layouts.clear();
    m_SharedLayouts.clear();
	m_LayoutCacheHits = 0;
}


bool VansGraphics::VansVKDescriptorManager::CreateDesciptorSetLayout(const std::vector<VkDescriptorSetLayoutBinding>& bindings, VkDescriptorSetLayout& descriptor_set_layout)
{
	return CreateDesciptorSetLayoutWithFlags(bindings, {}, 0, descriptor_set_layout);
}

bool VansGraphics::VansVKDescriptorManager::CreateDesciptorSetLayoutWithFlags(
	const std::vector<VkDescriptorSetLayoutBinding>& bindings,
	const std::vector<VkDescriptorBindingFlags>&     bindingFlags,
	VkDescriptorSetLayoutCreateFlags                 layoutFlags,
	VkDescriptorSetLayout&                           descriptor_set_layout)
{
	descriptor_set_layout = VK_NULL_HANDLE;
	if (!bindingFlags.empty() && bindingFlags.size() != bindings.size()) return false;
	std::lock_guard<std::mutex> lock(m_LayoutMutex);
	std::vector<size_t> order(bindings.size());
	std::iota(order.begin(), order.end(), size_t(0));
	std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return bindings[a].binding < bindings[b].binding; });
	std::vector<uint64_t> key{layoutFlags, static_cast<uint64_t>(bindings.size())};
	bool shareable = true;
	for (size_t n = 0; n < order.size(); ++n)
	{
		const size_t i = order[n];
		const auto& binding = bindings[i];
		if (n && binding.binding == bindings[order[n-1]].binding) return false;
		key.insert(key.end(), {binding.binding, static_cast<uint64_t>(binding.descriptorType),
			binding.descriptorCount, binding.stageFlags, bindingFlags.empty() ? 0u : bindingFlags[i]});
		// immutable sampler 由调用方管理寿命，含此类引用的布局随调用方释放。
		if (binding.pImmutableSamplers && binding.descriptorCount) shareable = false;
	}
	if (shareable)
	{
		const auto found = m_SharedLayouts.find(key);
		if (found != m_SharedLayouts.end())
		{
			descriptor_set_layout = found->second;
			++m_LayoutCacheHits;
			return true;
		}
	}
	if (!ValidateSampledDescriptorCapacity(m_PhysicalDevice, bindings, layoutFlags)) return false;
	// flags 与各 binding 成对参与完整结构比较，不把不同 bindless 语义合并。
	VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
	flagsInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
	flagsInfo.bindingCount = static_cast<uint32_t>(bindingFlags.size());
	flagsInfo.pBindingFlags = bindingFlags.data();

	VkDescriptorSetLayoutCreateInfo layoutCI{};
	layoutCI.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	layoutCI.pNext        = bindingFlags.empty() ? nullptr : &flagsInfo;
	layoutCI.flags        = layoutFlags;
	layoutCI.bindingCount = static_cast<uint32_t>(bindings.size());
	layoutCI.pBindings    = bindings.data();

	VkResult result = VansGraphics::vkCreateDescriptorSetLayout(m_LogicalDevice, &layoutCI, nullptr, &descriptor_set_layout);
	if (VK_SUCCESS != result)
	{
		VANS_LOG_ERROR("Could not create descriptor set layout with binding flags.");
		return false;
	}
    auto counts = std::make_shared<Counts>();
    for (const auto& binding : bindings)
        (*counts)[binding.descriptorType] += binding.descriptorCount;
    m_Layouts.emplace(descriptor_set_layout, Layout{counts,
        (layoutFlags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT) != 0, shareable});
    if (shareable) m_SharedLayouts.emplace(std::move(key), descriptor_set_layout);
	return true;
}

void VansGraphics::VansVKDescriptorManager::ReleaseDescriptorSetLayout(VkDescriptorSetLayout& descriptor_set_layout)
{
	std::lock_guard<std::mutex> lock(m_LayoutMutex);
	if (VK_NULL_HANDLE != descriptor_set_layout) 
	{
        auto found = m_Layouts.find(descriptor_set_layout);
        if (found != m_Layouts.end() && !found->second.shared)
        {
            m_Layouts.erase(found);
			VansGraphics::vkDestroyDescriptorSetLayout(m_LogicalDevice, descriptor_set_layout, nullptr);
		}
		descriptor_set_layout = VK_NULL_HANDLE;
	}
}

bool VansGraphics::VansVKDescriptorManager::AllocateDescriptorSet(
    const std::vector<VkDescriptorSetLayout>& layouts, std::vector<VkDescriptorSet>& sets,
    VansDescriptorLifetimeRole lifetimeRole)
{
    sets.clear();
    if (layouts.empty()) return true;
    std::lock_guard<std::mutex> lock(m_LayoutMutex);
    Counts required;
    bool update = false;
    for (auto layout : layouts)
    {
        const auto found = m_Layouts.find(layout);
        if (found == m_Layouts.end()) return false;
        update |= found->second.updateAfterBind;
        for (const auto& [type, count] : *found->second.descriptors)
        {
            if (count > UINT32_MAX - required[type]) return false;
            required[type] += count;
        }
    }
    if (required.count(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR))
        lifetimeRole = VansDescriptorLifetimeRole::RayTracingPersistent;

    // 一次 vkAllocateDescriptorSets 的所有布局必须能同时放入同一个池。
    const auto batch = static_cast<uint32_t>(layouts.size());
    const auto allocate = [&](Pool& pool)
    {
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
            pool.handle, batch, layouts.data()};
        sets.resize(batch);
        const auto result = vkAllocateDescriptorSets(m_LogicalDevice, &info, sets.data());
        if (result != VK_SUCCESS)
        {
            sets.clear();
            return result;
        }
        pool.sets -= batch;
        for (const auto& [type, count] : required) pool.remaining.at(type) -= count;
        for (size_t i = 0; i < batch; ++i)
            m_Allocations.emplace(sets[i], Allocation{&pool, m_Layouts.at(layouts[i]).descriptors, lifetimeRole});
        return result;
    };
    for (auto& pool : m_Pools)
    {
        if (pool.updateAfterBind != update || pool.sets < batch) continue;
        if (std::any_of(required.begin(), required.end(), [&](const auto& need) {
            const auto found = pool.remaining.find(need.first);
            return found == pool.remaining.end() || found->second < need.second;
        })) continue;
        const auto result = allocate(pool);
        if (result == VK_SUCCESS) return true;
        if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
        {
            VANS_LOG_ERROR("[Descriptors] Allocation failed: " << result);
            return false;
        }
    }

    Pool pool{VK_NULL_HANDLE, required, (std::max)(batch, 1024u), update};
    std::vector<VkDescriptorPoolSize> sizes;
    for (auto& [type, count] : pool.remaining)
    {
        count = (std::max)(count, type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR ? 16u : 2048u);
        sizes.push_back({type, count});
    }
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    if (update) info.flags |= VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    info.maxSets = pool.sets;
    info.poolSizeCount = static_cast<uint32_t>(sizes.size());
    info.pPoolSizes = sizes.data();
    auto result = vkCreateDescriptorPool(m_LogicalDevice, &info, nullptr, &pool.handle);
    if (result == VK_SUCCESS)
    {
        m_Pools.push_back(std::move(pool));
        result = allocate(m_Pools.back());
        if (result == VK_SUCCESS) return true;
        vkDestroyDescriptorPool(m_LogicalDevice, m_Pools.back().handle, nullptr);
        m_Pools.pop_back();
    }
    VANS_LOG_ERROR("[Descriptors] Cannot allocate batch of " << batch << " sets, UAB=" << update << " result=" << result);
    return false;
}

bool VansGraphics::VansVKDescriptorManager::DestroyDescriptorSet(std::vector<VkDescriptorSet>& sets)
{
    std::lock_guard<std::mutex> lock(m_LayoutMutex);
    std::unordered_map<Pool*, std::vector<VkDescriptorSet>> groups;
    for (auto set : sets)
    {
        if (!set) continue;
        auto found = m_Allocations.find(set);
        if (found == m_Allocations.end()) return false;
        groups[found->second.pool].push_back(set);
    }
    for (auto& [pool, group] : groups)
    {
        if (vkFreeDescriptorSets(m_LogicalDevice, pool->handle, static_cast<uint32_t>(group.size()), group.data()) != VK_SUCCESS)
        {
            VANS_LOG_ERROR("[Descriptors] Failed to free descriptor sets");
            return false;
        }
        for (auto set : group)
        {
            for (const auto& [type, count] : *m_Allocations.at(set).descriptors)
                pool->remaining.at(type) += count;
            ++pool->sets;
            m_Allocations.erase(set);
        }
    }
    sets.clear();
    return true;
}
void VansGraphics::VansVKDescriptorManager::WriteImageDescriptor(
	VkDescriptorSet dstSet,
	uint32_t binding,
	VkDescriptorType type,
	const std::vector<VkDescriptorImageInfo>& imageInfos,
	uint32_t firstElement)
{
	if (dstSet == VK_NULL_HANDLE || imageInfos.empty())
		return;

	m_ImageDescInfos.push_back({ dstSet, binding, firstElement, type, imageInfos });
}

void VansGraphics::VansVKDescriptorManager::WriteBufferDescriptor(
	VkDescriptorSet dstSet,
	uint32_t binding,
	VkDescriptorType type,
	const std::vector<VkDescriptorBufferInfo>& bufferInfos,
	uint32_t firstElement)
{
	if (dstSet == VK_NULL_HANDLE || bufferInfos.empty())
		return;

	m_BufferDescInfos.push_back({ dstSet, binding, firstElement, type, bufferInfos });
}

void VansGraphics::VansVKDescriptorManager::WriteTexelBufferDescriptor(
	VkDescriptorSet dstSet,
	uint32_t binding,
	VkDescriptorType type,
	const std::vector<VkBufferView>& texelBufferViews,
	uint32_t firstElement)
{
	if (dstSet == VK_NULL_HANDLE || texelBufferViews.empty())
		return;

	m_TexelBufferDescInfos.push_back({ dstSet, binding, firstElement, type, texelBufferViews });
}

void VansGraphics::VansVKDescriptorManager::WriteAccelerationStructureDescriptor(
	VkDescriptorSet dstSet,
	uint32_t binding,
	VkAccelerationStructureKHR accelerationStructure,
	uint32_t firstElement)
{
	if (dstSet == VK_NULL_HANDLE || accelerationStructure == VK_NULL_HANDLE)
		return;

	m_RayTraceASInfos.push_back({
		dstSet,
		binding,
		firstElement,
		VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
		accelerationStructure
	});
}

void VansGraphics::VansVKDescriptorManager::CopyDescriptor(
	VkDescriptorSet dstSet,
	uint32_t dstBinding,
	VkDescriptorSet srcSet,
	uint32_t srcBinding,
	uint32_t descriptorCount,
	uint32_t dstArrayElement,
	uint32_t srcArrayElement)
{
	if (dstSet == VK_NULL_HANDLE || srcSet == VK_NULL_HANDLE || descriptorCount == 0)
		return;

	m_CopyDescInfos.push_back({
		dstSet,
		dstBinding,
		dstArrayElement,
		srcSet,
		srcBinding,
		srcArrayElement,
		descriptorCount
	});
}

void VansGraphics::VansVKDescriptorManager::CommitDescriptorUpdates()
{
	UpdateDescriptorSets();
	ResetState();
}

void VansGraphics::VansVKDescriptorManager::UpdateDescriptorSets()
{
	std::vector<VkWriteDescriptorSet> write_descriptors;
	std::vector<VkWriteDescriptorSetAccelerationStructureKHR> acceleration_structure_writes;
	write_descriptors.reserve(
		m_ImageDescInfos.size()
		+ m_BufferDescInfos.size()
		+ m_TexelBufferDescInfos.size()
		+ m_RayTraceASInfos.size());
	// VkWriteDescriptorSet::pNext must remain valid until vkUpdateDescriptorSets
	// consumes the complete batch. Keep every AS extension structure in stable
	// storage instead of pointing at a loop-local temporary.
	acceleration_structure_writes.reserve(m_RayTraceASInfos.size());
	//TargetArrayElement is the starting element in that array.
	//If the descriptor binding identified by dstSet and dstBinding has a descriptor type of 
	//VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK then dstArrayElement specifies the starting byte offset within the binding.
	for (auto& image_descriptor : m_ImageDescInfos)
	{
		write_descriptors.push_back(
			{
				VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
				nullptr,
				image_descriptor.TargetDescriptorSet,
				image_descriptor.TargetDescriptorBinding,
				image_descriptor.TargetArrayElement,
				static_cast<uint32_t>(image_descriptor.ImageInfos.size()),
				image_descriptor.TargetDescriptorType,
				image_descriptor.ImageInfos.data(),
				nullptr,
				nullptr
			});
	}
	for (auto& buffer_descriptor : m_BufferDescInfos)
	{
		write_descriptors.push_back(
			{
				VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
				nullptr,
				buffer_descriptor.TargetDescriptorSet,
				buffer_descriptor.TargetDescriptorBinding,
				buffer_descriptor.TargetArrayElement,
				static_cast<uint32_t>(buffer_descriptor.BufferInfos.size()),
				buffer_descriptor.TargetDescriptorType,
				nullptr,
				buffer_descriptor.BufferInfos.data(),
				nullptr
			});
	}
	for (auto& texel_buffer_descriptor : m_TexelBufferDescInfos)
	{
		write_descriptors.push_back(
			{
				VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
				nullptr,
				texel_buffer_descriptor.TargetDescriptorSet,
				texel_buffer_descriptor.TargetDescriptorBinding,
				texel_buffer_descriptor.TargetArrayElement,
				static_cast<uint32_t>(texel_buffer_descriptor.TexelBufferViews.size()),
				texel_buffer_descriptor.TargetDescriptorType,
				nullptr,
				nullptr,
				texel_buffer_descriptor.TexelBufferViews.data()
			});
	}
	for (auto& as_descriptor : m_RayTraceASInfos)
	{
		acceleration_structure_writes.push_back({});
		auto& tlasWrite = acceleration_structure_writes.back();
		tlasWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
		tlasWrite.accelerationStructureCount = 1;
		tlasWrite.pAccelerationStructures = &as_descriptor.TargetAS;

		write_descriptors.push_back(
			{
				VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
				&tlasWrite,
				as_descriptor.TargetDescriptorSet,
				as_descriptor.TargetDescriptorBinding,
				as_descriptor.TargetArrayElement,
				1, // 需要和accelerationStructureCount保持一致
				as_descriptor.TargetDescriptorType,
				nullptr,
				nullptr,
				nullptr
			});
	}

	std::vector<VkCopyDescriptorSet> copy_descriptors;
	for (auto& copy_descriptor : m_CopyDescInfos)
	{
		copy_descriptors.push_back(
			{
				VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET,
				nullptr,
				copy_descriptor.SourceDescriptorSet,
				copy_descriptor.SourceDescriptorBinding,
				copy_descriptor.SourceArrayElement,
				copy_descriptor.TargetDescriptorSet,
				copy_descriptor.TargetDescriptorBinding,
				copy_descriptor.TargetArrayElement,
				copy_descriptor.DescriptorCount
			});
	}

	VansGraphics::vkUpdateDescriptorSets(m_LogicalDevice, static_cast<uint32_t>(write_descriptors.size()), write_descriptors.data(), static_cast<uint32_t>(copy_descriptors.size()), copy_descriptors.data());
}

void VansGraphics::VansVKDescriptorManager::DirectUpdateImageDescriptors(
	VkDescriptorSet dstSet,
	uint32_t        binding,
	uint32_t        firstElement,
	const std::vector<VkDescriptorImageInfo>& imageInfos,
	VkDescriptorType type)
{
	if (dstSet == VK_NULL_HANDLE || imageInfos.empty())
		return;

	VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
	write.dstSet          = dstSet;
	write.dstBinding      = binding;
	write.dstArrayElement = firstElement;
	write.descriptorCount = static_cast<uint32_t>(imageInfos.size());
	write.descriptorType  = type;
	write.pImageInfo      = imageInfos.data();

	VansGraphics::vkUpdateDescriptorSets(m_LogicalDevice, 1, &write, 0, nullptr);
}

