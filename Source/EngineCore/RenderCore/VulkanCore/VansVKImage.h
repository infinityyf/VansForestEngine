#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif


#include "vulkan/vulkan.h"
#include "VansVKResourceLifetime.h"
#include <cstdint>
#include <vector>

// Forward declare VMA opaque allocation handle.
struct VmaAllocation_T;
typedef struct VmaAllocation_T* VmaAllocation;

namespace VansGraphics
{
	class VansVKCommandBuffer;
	struct ImageTransition 
	{
		VkImage Image;
		VkAccessFlags CurrentAccess;
		VkAccessFlags NewAccess;
		VkImageLayout CurrentLayout;
		VkImageLayout NewLayout;
		uint32_t CurrentQueueFamily;
		uint32_t NewQueueFamily;
		VkImageAspectFlags Aspect;
	};

	struct VansVKImageCreationOptions
	{
		bool createMipViews = true;
		bool dedicatedAllocation = false;
		VkDeviceSize allocationLimit = VK_WHOLE_SIZE;
		VkDeviceSize* requiredAllocationBytes = nullptr;
		VkDeviceSize heapReserveBytes = 0;
		bool* budgetDenied = nullptr;
	};

	class VansVKImage
	{
		friend class VansVKMemoryManager;
		friend class VansVKDevice;
		friend class VansVKCommandBuffer;
		friend class VansRenderPassManager;
		friend class VansVKTextureStreaming;
	private:
		VkImage m_VansVKImage = VK_NULL_HANDLE;
        std::uint64_t m_AllocationRevision = 0;

		// VMA-managed allocation backing the image (replaces raw VkDeviceMemory).
		VmaAllocation m_VansVKImageAllocation = nullptr;
		std::shared_ptr<VansVKResourceLifetime> m_ResourceLifetime;

		//defines additional metadata used for accessing the image. Through it, we can
		//specify the parts of an image that should be accessed by the commands
		//also defines how an image's memory should be interpreted.
		VkImageView m_VansVKImageView = VK_NULL_HANDLE;
		std::vector<VkImageView> m_VansVKImageMipViews;

		// depth+stencil combined attachment view（仅对 D32S8/D24S8 等带 stencil 格式创建）
		// framebuffer attachment 使用此 view 以支持 stencil 操作
		VkImageView m_DepthStencilView = VK_NULL_HANDLE;

		//如果是combined sample image这里持有sampler，可能是空
		VkSampler m_Sampler = VK_NULL_HANDLE;
		std::shared_ptr<const VkSampler> m_SharedSampler;
		std::shared_ptr<const void> m_AllocationLease;

		VkImageCreateInfo m_ImageCreateInfo;

	private:
		VkImageViewType ConvertImageViewType(VkImageType type, bool isCube = false, int layer_num = 1);

		// format 参数用于识别带 stencil 的深度格式（D32S8、D24S8 等）
		VkImageAspectFlags ConvertImageViewAspect(VkFormat format);

	private:
		VkExtent3D m_ImageDimention;

		VkImageLayout m_ImageLayout;

		VkImageAspectFlags m_ImageAspect;

		std::vector<VkImageMemoryBarrier> m_ImageMemoryBarriers;

	public:
		bool CreateVulkanImage(VkDevice& logical_device, VkExtent3D size, VkFormat format, uint32_t mip_num, uint32_t layer_num, VkImageType type, VkImageUsageFlags usage, VkSampleCountFlagBits samples, bool isCube = false, bool need_raw_Data = false, bool combined_sampler = false, VkSamplerAddressMode addressMode = VK_SAMPLER_ADDRESS_MODE_REPEAT, bool comparisonSampler = false, VkCompareOp comparisonOp = VK_COMPARE_OP_LESS_OR_EQUAL, VkImageViewType explicitViewType = VK_IMAGE_VIEW_TYPE_MAX_ENUM, VansVKImageCreationOptions options = {}, const char* origin = __builtin_FUNCTION());

		void DestroyVulkanImage(VkDevice& logical_device);
		VansVKResourceLifetime::Lease RetainNativeResources()
		{ return VansVKResourceLifetime::Retain(m_ResourceLifetime); }
		bool HasResources() const;
		VkDeviceSize GetAllocationSize() const;
        void SetAllocationDiagnosticName(const char* name,bool overwrite = true) const;

		void SetRawImageData(VkDevice& logical_device, void* data, int size);
		
		//设置image memory barrier
		void SetImageMemoryBarrier(VansVKCommandBuffer& commandBuffer, VkPipelineStageFlags generating_stages, VkPipelineStageFlags consuming_stages, ImageTransition imageTransition);

		VkImageView GetImageView();

		// 获取 depth+stencil combined view；若格式无 stencil 则退回 GetImageView()
		VkImageView GetDepthStencilView() const { return m_DepthStencilView != VK_NULL_HANDLE ? m_DepthStencilView : m_VansVKImageView; }

		VkImageView GetImageMipView(int mip);

		// Creates a caller-owned 2D view for one array layer and one mip. Used by
		// editor previews of cubemap-array faces.
		VkImageView CreateLayerMipView(VkDevice device, uint32_t arrayLayer, uint32_t mipLevel, VkComponentMapping components = {}, VkImageAspectFlags aspect = 0);
		VkImageView CreateMipArrayView(VkDevice device, uint32_t mipLevel, uint32_t count = 1) const;
		VkImageView CreateCubeMipView(VkDevice device, uint32_t mipLevel) const;
		static void DestroyImageView(VkDevice device, VkImageView& imageView);

		VkImageLayout GetImageLayout();

		// 仅更新引擎侧记录的布局状态；调用方必须已向目标 command buffer 记录等价 barrier。
		void SetTrackedImageLayout(VkImageLayout layout) { m_ImageLayout = layout; }

		VkSampler GetSampler();

		VkImage GetImage();
        std::uint64_t GetAllocationRevision() const { return m_AllocationRevision; }

		VkImageAspectFlags GetImageAspect();

		VkExtent3D GetImageDimension();

		VkImageCreateInfo& GetImageCreateInfo()
		{
			return m_ImageCreateInfo;
		}

	private:
		void AddTransitionImageAccess(ImageTransition& transition);
	};

}
