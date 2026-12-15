#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include "VansDescriptorSetLayouts.h"
#include <cstdint>
#include <unordered_map>
#include <deque>
#include <memory>
#include <vector>
#include <map>
#include <mutex>


namespace VansGraphics
{
	//用于updating descriptor sets，这里将desc和具体的资源进行关联
	//desc只是一个和pipeline打交道的接口，将GPU和具体的资源绑定解耦
	//sampler and images descriptors
	struct ImageDescriptorInfo 
	{
		//包含这个desc的set
		VkDescriptorSet TargetDescriptorSet;
		uint32_t TargetDescriptorBinding;
		//需要被更新的desc在set中的索引
		uint32_t TargetArrayElement;
		VkDescriptorType TargetDescriptorType;
		std::vector<VkDescriptorImageInfo> ImageInfos;
	};

	//uniform and storage buffrt
	struct BufferDescriptorInfo 
	{
		VkDescriptorSet TargetDescriptorSet;
		uint32_t TargetDescriptorBinding;
		uint32_t TargetArrayElement;
		VkDescriptorType TargetDescriptorType;
		std::vector<VkDescriptorBufferInfo> BufferInfos;
	};

	//uniform and storage texture buffer
	struct TexelBufferDescriptorInfo 
	{
		VkDescriptorSet TargetDescriptorSet;
		uint32_t TargetDescriptorBinding;
		uint32_t TargetArrayElement;
		VkDescriptorType TargetDescriptorType;
		std::vector<VkBufferView> TexelBufferViews;
	};

	struct RayTraceASDescritorInfo
	{
		VkDescriptorSet TargetDescriptorSet;
		uint32_t TargetDescriptorBinding;
		uint32_t TargetArrayElement;
		VkDescriptorType TargetDescriptorType;
		VkAccelerationStructureKHR TargetAS;
	};

	struct CopyDescriptorInfo 
	{
		VkDescriptorSet TargetDescriptorSet;
		uint32_t TargetDescriptorBinding;
		uint32_t TargetArrayElement;
		VkDescriptorSet SourceDescriptorSet;
		uint32_t SourceDescriptorBinding;
		uint32_t SourceArrayElement;
		uint32_t DescriptorCount;
	};

	struct VansDescriptorPoolDiagnostics
	{
		uint32_t standardPoolCount = 0;
		uint32_t updateAfterBindPoolCount = 0;
		uint32_t trackedDescriptorSetCount = 0;
		uint32_t updateAfterBindLayoutCount = 0;
		uint32_t globalPersistentSetCount = 0;
		uint32_t scenePersistentSetCount = 0;
		uint32_t frameTransientSetCount = 0;
		uint32_t passPersistentSetCount = 0;
		uint32_t uploadScratchSetCount = 0;
		uint32_t rayTracingPersistentSetCount = 0;
		uint32_t sharedLayoutCount = 0;
		uint64_t layoutCacheHits = 0;
	};

	enum class VansDescriptorLifetimeRole : uint8_t
	{
		GlobalPersistent,
		ScenePersistent,
		FrameTransient,
		PassPersistent,
		UploadScratch,
		RayTracingPersistent
	};

	class VansVKDescriptorManager
	{
    private:
        using Counts = std::map<VkDescriptorType, uint32_t>;
        struct Layout
        {
            std::shared_ptr<const Counts> descriptors;
            bool updateAfterBind, shared;
        };
        struct Pool
        {
            VkDescriptorPool handle;
            Counts remaining;
            uint32_t sets;
            bool updateAfterBind;
        };
        struct Allocation
        {
            Pool* pool;
            std::shared_ptr<const Counts> descriptors;
            VansDescriptorLifetimeRole role;
        };
        std::deque<Pool> m_Pools;
        std::unordered_map<VkDescriptorSetLayout, Layout> m_Layouts;
        std::unordered_map<VkDescriptorSet, Allocation> m_Allocations;
		//待更新的各种类型的descinfo
		std::vector<BufferDescriptorInfo> m_BufferDescInfos;
		std::vector<ImageDescriptorInfo> m_ImageDescInfos;
		std::vector<TexelBufferDescriptorInfo> m_TexelBufferDescInfos;
		std::vector<CopyDescriptorInfo> m_CopyDescInfos;
		std::vector<RayTraceASDescritorInfo> m_RayTraceASInfos;

	private:
		static VansVKDescriptorManager* instance;

		VansVKDescriptorManager();

	private:
		//device info
		VkPhysicalDevice m_PhysicalDevice;

		VkDevice m_LogicalDevice;

	public:
		static VansVKDescriptorManager* GetInstance()
		{
			if (instance == nullptr)
			{
				instance = new VansVKDescriptorManager();
			}
			return instance;
		}

		void ResetState()
		{
			m_BufferDescInfos.clear();
			m_ImageDescInfos.clear();
			m_TexelBufferDescInfos.clear();
			m_CopyDescInfos.clear();
			m_RayTraceASInfos.clear();
		}

		void BeginDescriptorUpdate() { ResetState(); }
		void WriteImageDescriptor(
			VkDescriptorSet dstSet,
			uint32_t binding,
			VkDescriptorType type,
			const std::vector<VkDescriptorImageInfo>& imageInfos,
			uint32_t firstElement = 0);
		void WriteBufferDescriptor(
			VkDescriptorSet dstSet,
			uint32_t binding,
			VkDescriptorType type,
			const std::vector<VkDescriptorBufferInfo>& bufferInfos,
			uint32_t firstElement = 0);
		void WriteTexelBufferDescriptor(
			VkDescriptorSet dstSet,
			uint32_t binding,
			VkDescriptorType type,
			const std::vector<VkBufferView>& texelBufferViews,
			uint32_t firstElement = 0);
		void WriteAccelerationStructureDescriptor(
			VkDescriptorSet dstSet,
			uint32_t binding,
			VkAccelerationStructureKHR accelerationStructure,
			uint32_t firstElement = 0);
		void CopyDescriptor(
			VkDescriptorSet dstSet,
			uint32_t dstBinding,
			VkDescriptorSet srcSet,
			uint32_t srcBinding,
			uint32_t descriptorCount,
			uint32_t dstArrayElement = 0,
			uint32_t srcArrayElement = 0);
		void CommitDescriptorUpdates();

        void BindDevice(VkPhysicalDevice physical, VkDevice logical)
        {
            m_PhysicalDevice = physical;
            m_LogicalDevice = logical;
        }
        void DestroyDescriptorPool();
		VansDescriptorPoolDiagnostics GetDiagnostics() const;
	private:

		// 布局只描述接口，按完整结构共享并保持到设备销毁；实例仅拥有 descriptor set。
		std::map<std::vector<uint64_t>, VkDescriptorSetLayout> m_SharedLayouts;
		uint64_t m_LayoutCacheHits = 0;
		mutable std::mutex m_LayoutMutex;

	public:

		//对于combined sampler image,shader里市sampler2D
		//一般sampler就声明为sampler
		//image则为texture2D
		
		//对于strorage images，不能使用sampler,shader中对应为image2D

		//对于texturebuffer，可以使用比image更大的内存空间，shader中使用samplerBufffer
		/*
		  Vulkan specification requires every
		driver to support 1D images of at least 4,096 texels. But for texel buffers, this minimal
		required limit goes up to 65,536 elements.
		*/
		//texture buufer分为uniform和storage,uniform是只读的，storage是可读写的
		//uniform 使用samplerbuffer,storage使用imagebuffer

		//对于uniform buffer,也存在dynamic的版本，在descriptor set更新是，可以更新部分uniform buffer
		//shader中使用uniform修饰一个blovk

		//storaget buffer 在shader中就是buffer，但是也有dynamic的版本

		//inputattachemnt则是之前的attachemtn作为输入，通过subpass input在shader中使用

		bool CreateDesciptorSetLayout(const std::vector<VkDescriptorSetLayoutBinding>& bindings, VkDescriptorSetLayout& descriptor_set_layout);

		// 支持 per-binding 标志位的布局创建接口，用于需要 UPDATE_AFTER_BIND 的 bindless 数组。
		// bindingFlags 可为空（全部为 0），否则长度须与 bindings 相同。
		// layoutFlags 通常为 VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT。
		bool CreateDesciptorSetLayoutWithFlags(
			const std::vector<VkDescriptorSetLayoutBinding>& bindings,
			const std::vector<VkDescriptorBindingFlags>&     bindingFlags,
			VkDescriptorSetLayoutCreateFlags                 layoutFlags,
			VkDescriptorSetLayout&                           descriptor_set_layout);
	
		// 释放调用方引用；共享布局留存到设备关闭，含 immutable sampler 的布局立即销毁。
		void ReleaseDescriptorSetLayout(VkDescriptorSetLayout& descriptor_set_layout);

		bool AllocateDescriptorSet(
			const std::vector<VkDescriptorSetLayout>& discriptor_set_layout,
			std::vector<VkDescriptorSet>& descriptor_sets,
			VansDescriptorLifetimeRole lifetimeRole = VansDescriptorLifetimeRole::ScenePersistent);
		
		bool DestroyDescriptorSet(std::vector<VkDescriptorSet>& descriptor_sets);

		void UpdateDescriptorSets();

		// 立即更新已存在的描述符集中的指定 Image 槽位，无需通过批处理队列。
		// 用于运行时切换（如视频源切换）。
		// 目标描述符集须使用 VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT 创建，
		// 以确保在 GPU 执行期间更新是合法的 Vulkan 操作。
		void DirectUpdateImageDescriptors(VkDescriptorSet dstSet,
		                                  uint32_t        binding,
		                                  uint32_t        firstElement,
		                                  const std::vector<VkDescriptorImageInfo>& imageInfos,
		                                  VkDescriptorType type);
	};
}
