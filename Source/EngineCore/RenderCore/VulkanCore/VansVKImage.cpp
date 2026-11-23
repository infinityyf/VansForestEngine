#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKImage.h"
#include "VansVKCommandBuffer.h"
#include "VansVKMemoryManager.h"
#include "VansVKMemoryAllocator.h"
#include "VansVKSampler.h"
#include "../../Util/VansLog.h"
#include <iostream>
#include <atomic>
#include <cstdlib>

namespace VansGraphics
{
    namespace { std::atomic<std::uint64_t> nextImageAllocationRevision{1}; }
	VkDeviceSize VansVKImage::GetAllocationSize() const
	{
		return VansVKMemoryAllocator::Get().GetAllocationSize(m_VansVKImageAllocation);
	}

	VkImageView VansVKImage::CreateLayerMipView(VkDevice device, uint32_t arrayLayer, uint32_t mipLevel, VkComponentMapping components, VkImageAspectFlags aspect)
	{
		if (arrayLayer >= m_ImageCreateInfo.arrayLayers || mipLevel >= m_ImageCreateInfo.mipLevels)
			return VK_NULL_HANDLE;
		VkImageViewCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		info.image = m_VansVKImage;
		info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		info.format = m_ImageCreateInfo.format;
		info.components = components;
		if (aspect && (aspect & m_ImageAspect)!=aspect) return VK_NULL_HANDLE;
        info.subresourceRange = { aspect ? aspect : m_ImageAspect, mipLevel, 1u, arrayLayer, 1u };
		VkImageView result = VK_NULL_HANDLE;
		if (VansGraphics::vkCreateImageView(device, &info, nullptr, &result) != VK_SUCCESS) return VK_NULL_HANDLE;
		return result;
	}

	VkImageView VansVKImage::CreateCubeMipView(VkDevice device, uint32_t mipLevel) const
	{
		if (mipLevel >= m_ImageCreateInfo.mipLevels || m_ImageCreateInfo.imageType != VK_IMAGE_TYPE_2D ||
			!(m_ImageCreateInfo.flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT)) return VK_NULL_HANDLE;
		VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		info.image = m_VansVKImage;
		info.viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; info.format = m_ImageCreateInfo.format;
		info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mipLevel, 1, 0, m_ImageCreateInfo.arrayLayers};
		VkImageView result = VK_NULL_HANDLE;
		return VansGraphics::vkCreateImageView(device, &info, nullptr, &result) == VK_SUCCESS ? result : VK_NULL_HANDLE;
	}

	VkImageView VansVKImage::CreateMipArrayView(VkDevice device, uint32_t mipLevel) const
	{
		if (mipLevel >= m_ImageCreateInfo.mipLevels) return VK_NULL_HANDLE;
		VkImageViewCreateInfo info{}; info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		info.image = m_VansVKImage; info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; info.format = m_ImageCreateInfo.format;
		info.components = { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };
		info.subresourceRange = { m_ImageAspect, mipLevel, 1u, 0u, m_ImageCreateInfo.arrayLayers };
		VkImageView result = VK_NULL_HANDLE;
		return VansGraphics::vkCreateImageView(device, &info, nullptr, &result) == VK_SUCCESS ? result : VK_NULL_HANDLE;
	}

	void VansVKImage::DestroyImageView(VkDevice device, VkImageView& imageView)
	{
		if (imageView == VK_NULL_HANDLE)
			return;
		VansGraphics::vkDestroyImageView(device, imageView, nullptr);
		imageView = VK_NULL_HANDLE;
	}

    VkImageViewType VansVKImage::ConvertImageViewType(VkImageType type, bool isCube, int layer_num)
    {
        VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_MAX_ENUM;
        if (type < VK_IMAGE_TYPE_MAX_ENUM)
        {
            if (isCube)
            {
                view_type = VK_IMAGE_VIEW_TYPE_CUBE;
            }
            else
            {
                view_type = static_cast<VkImageViewType>(type);
            }

            if (layer_num > 1)
            {
                switch (view_type)
                {
                case VK_IMAGE_VIEW_TYPE_1D:
                    view_type = VK_IMAGE_VIEW_TYPE_1D_ARRAY;
                    break;
                case VK_IMAGE_VIEW_TYPE_2D:
                    view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
                    break;
                case VK_IMAGE_VIEW_TYPE_CUBE:
                    view_type = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
                    break;
                default:
                    break;
                }
            }
        }
        return view_type;
    }

    VkImageAspectFlags VansVKImage::ConvertImageViewAspect(VkFormat format)
    {
        // 平面由格式决定，与 attachment、sampled 或 storage 等用途无关。
        switch (format)
        {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT:
            return VK_IMAGE_ASPECT_DEPTH_BIT;
        case VK_FORMAT_S8_UINT:
            return VK_IMAGE_ASPECT_STENCIL_BIT;
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        default:
            return VK_IMAGE_ASPECT_COLOR_BIT;
        }
    }

    bool VansVKImage::CreateVulkanImage(VkDevice& logical_device, VkExtent3D size, VkFormat format, uint32_t mip_num, uint32_t layer_num, VkImageType type, VkImageUsageFlags usage, VkSampleCountFlagBits samples, bool isCube, bool need_raw_Data, bool combined_sampler, VkSamplerAddressMode addressMode, bool comparisonSampler, VkCompareOp comparisonOp, VkImageViewType explicitViewType, VansVKImageCreationOptions options)
    {
        m_ImageDimention = size;
        //VK_IMAGE_TILING_OPTIMAL : 贴图在内存里的排布往往不是线性的，需要适配硬件快速采样，一般linear的tiling用于直接从COU上初始化或读取

        const auto& sharingFamilies = VansVKMemoryManager::GetInstance()->GetSharingQueueFamilyIndices();
		const bool concurrentSharing = sharingFamilies.size() > 1;

        m_ImageCreateInfo =
        {
             VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
             nullptr,
             isCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0u,
             type,
             format,
             size,
             mip_num,
             isCube ? 6 * layer_num : layer_num,
             samples,
             VK_IMAGE_TILING_OPTIMAL,
             //如果需要被sample需要设置sample bit
             usage,
             concurrentSharing ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
             concurrentSharing ? static_cast<uint32_t>(sharingFamilies.size()) : 0u,
             concurrentSharing ? sharingFamilies.data() : nullptr,
             VK_IMAGE_LAYOUT_UNDEFINED
        };
        //由于image的内存排布是不确定的，就选哟一个stagig resource去read 或者初始化一个image
        m_ImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        /*
        When we want to use an image as a sampled image, before we load data from it inside
        shaders, we need to transition the image's layout to
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL.
        */

        /*
        * Before we can load or store data in storage images from shaders, we must perform a
        transition to a VK_IMAGE_LAYOUT_GENERAL layout. It is the only layout in which these
        operations are supported.
        */

        VkResult result = VK_SUCCESS;

        // Render targets / depth attachments are large, single-purpose, and
        // benefit from a dedicated allocation.
        const bool preferDedicated = options.dedicatedAllocation ||
            (usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                    | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                    | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT)) != 0;

        if (!VansVKMemoryAllocator::Get().CreateImage(
                m_ImageCreateInfo, VansMemoryUsage::GpuOnly,
                preferDedicated, m_VansVKImage, m_VansVKImageAllocation,
                options.allocationLimit, options.requiredAllocationBytes, options.heapReserveBytes, options.budgetDenied))
        {
            if ((!options.budgetDenied || !*options.budgetDenied) &&
                (!options.requiredAllocationBytes || *options.requiredAllocationBytes <= options.allocationLimit))
                VANS_LOG_ERROR("Could not create image / allocate memory (VMA).");
            return false;
        }
        m_AllocationRevision = nextImageAllocationRevision.fetch_add(1, std::memory_order_relaxed);
        static const bool profileResourceIdentities = []
        {
            const char* value = std::getenv("FORESTENGINE_RENDER_RESOURCE_PROFILE");
            return value && value[0] == '1' && value[1] == '\0';
        }();
        // 默认关闭；覆盖未注册到材质管理器的附件和内部图像，关联验证器的真实句柄。
        if (profileResourceIdentities)
        {
            VANS_LOG("[RenderImageIdentity] image=" << m_VansVKImage
                << " extent=" << size.width << 'x' << size.height << 'x' << size.depth
                << " format=" << format << " mips=" << mip_num
                << " layers=" << m_ImageCreateInfo.arrayLayers << " usage=" << usage);
        }
        //create image view
        VkImageViewType view_type = explicitViewType == VK_IMAGE_VIEW_TYPE_MAX_ENUM ? ConvertImageViewType(type, isCube, layer_num) : explicitViewType;
        // m_ImageAspect 包含所有平面（depth+stencil），用于 pipeline barrier 覆盖全部平面
        m_ImageAspect = ConvertImageViewAspect(format);
        // 采样 view 只能有单一 aspect：depth-stencil 图像的采样 view 只用 DEPTH_BIT，
        // 否则 Vulkan 验证层报错（combined aspect view 不可绑定为 sampler2D）
        VkImageAspectFlags viewAspect = m_ImageAspect;
        if ((m_ImageAspect & VK_IMAGE_ASPECT_DEPTH_BIT) && (m_ImageAspect & VK_IMAGE_ASPECT_STENCIL_BIT))
        {
            viewAspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        VkImageViewCreateInfo image_view_create_info =
        {
             VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
             nullptr,
             0,
             m_VansVKImage,
             view_type,
             format,
             {
                 VK_COMPONENT_SWIZZLE_IDENTITY,
                 VK_COMPONENT_SWIZZLE_IDENTITY,
                 VK_COMPONENT_SWIZZLE_IDENTITY,
                 VK_COMPONENT_SWIZZLE_IDENTITY
             },
             {
                 viewAspect,
                 0,
                 VK_REMAINING_MIP_LEVELS,
                 0,
                 VK_REMAINING_ARRAY_LAYERS
             }
        };

#ifdef _DEBUG
        VkDebugUtilsObjectNameInfoEXT nameInfo = {};
        nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
        nameInfo.objectType = VK_OBJECT_TYPE_IMAGE;
        nameInfo.objectHandle = reinterpret_cast<uint64_t>(m_VansVKImage);
        nameInfo.pObjectName = "image";
        VansGraphics::vkSetDebugUtilsObjectNameEXT(logical_device, &nameInfo);
#endif

        //imgee view创建时必须时需要绑定memory
        result = VansGraphics::vkCreateImageView(logical_device, &image_view_create_info, nullptr, &m_VansVKImageView);
        if (VK_SUCCESS != result)
        {
            m_VansVKImageView = VK_NULL_HANDLE;
            if (options.heapReserveBytes && options.budgetDenied && result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
                *options.budgetDenied = true;
            else
                VANS_LOG_ERROR("Could not create an image view.");
            return false;
        }

        // 对 depth+stencil 格式额外创建 combined attachment view（DEPTH|STENCIL），
        // 用于 framebuffer attachment，以支持 stencil 写入/读取操作
        if ((m_ImageAspect & VK_IMAGE_ASPECT_DEPTH_BIT) && (m_ImageAspect & VK_IMAGE_ASPECT_STENCIL_BIT))
        {
            VkImageViewCreateInfo dsViewInfo      = image_view_create_info;
            dsViewInfo.subresourceRange.aspectMask = m_ImageAspect; // DEPTH|STENCIL
            result = VansGraphics::vkCreateImageView(logical_device, &dsViewInfo, nullptr, &m_DepthStencilView);
            if (VK_SUCCESS != result)
            {
                VANS_LOG_ERROR("Could not create depth-stencil attachment image view.");
                return false;
            }
        }

        //创建多个mip的imageview
        if (mip_num > 1 && options.createMipViews)
        {
            m_VansVKImageMipViews.resize(mip_num);
            for (int miplevel = 0; miplevel < mip_num; miplevel++)
            {
                VkImageViewCreateInfo mip_view_create_info =
                {
                     VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                     nullptr,
                     0,
                     m_VansVKImage,
                     view_type,
                     format,
                     {
                         VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY
                     },
                     {
                         m_ImageAspect,
                         miplevel,
                         1,
                         0,
                         VK_REMAINING_ARRAY_LAYERS
                     }
                };
                VansGraphics::vkCreateImageView(logical_device, &mip_view_create_info, nullptr, &m_VansVKImageMipViews[miplevel]);
            }
        }

        m_Sampler = VK_NULL_HANDLE;
        if (combined_sampler)
        {
            const bool result = VansVKSampler::CreateImageSampler(
                logical_device, m_Sampler, addressMode, mip_num, comparisonSampler, comparisonOp);

            if (!result)
            {
                VANS_LOG_ERROR("sampler created failed");
                return false;
            }
        }


        return true;
    }

    bool VansVKImage::HasResources() const
    {
        if (m_VansVKImage != VK_NULL_HANDLE || m_VansVKImageAllocation != nullptr ||
            m_VansVKImageView != VK_NULL_HANDLE || m_DepthStencilView != VK_NULL_HANDLE || m_Sampler != VK_NULL_HANDLE)
            return true;
        for (const auto view : m_VansVKImageMipViews)
            if (view != VK_NULL_HANDLE) return true;
        return false;
    }

    void VansVKImage::BorrowSampledImage(VansVKImage& source, std::shared_ptr<const VkSampler> sampler)
    {
        m_BorrowedImage = source.RetainNativeResources();
        m_VansVKImage = source.m_VansVKImage;
        m_AllocationRevision = source.m_AllocationRevision;
        m_VansVKImageView = source.m_VansVKImageView;
        m_ImageCreateInfo = source.m_ImageCreateInfo;
        m_ImageDimention = source.m_ImageDimention;
        m_ImageLayout = source.m_ImageLayout;
        m_ImageAspect = source.m_ImageAspect;
        m_Sampler = *sampler;
        m_SharedSampler = std::move(sampler);
    }

    void VansVKImage::DestroyVulkanImage(VkDevice& logical_device)
    {
        auto release=[device=logical_device,image=m_VansVKImage,allocation=m_VansVKImageAllocation,
            view=m_VansVKImageView,depthView=m_DepthStencilView,mips=std::move(m_VansVKImageMipViews),
            sampler=m_Sampler,sharedSampler=std::move(m_SharedSampler),
            allocationLease=std::move(m_AllocationLease),borrowed=std::move(m_BorrowedImage)]() mutable
        {
            if (!borrowed)
            {
                if(depthView)VansGraphics::vkDestroyImageView(device,depthView,nullptr);
                if(view)VansGraphics::vkDestroyImageView(device,view,nullptr);
                for(auto mip:mips)if(mip)VansGraphics::vkDestroyImageView(device,mip,nullptr);
                VansVKMemoryAllocator::Get().DestroyImage(image,allocation);
            }
            if(sampler && !sharedSampler)VansVKSampler::DestroySampler(device,sampler);
            sharedSampler.reset();
            allocationLease.reset();
        };
        VansVKResourceLifetime::Retire(m_ResourceLifetime,std::move(release));
        m_VansVKImage=VK_NULL_HANDLE;m_VansVKImageAllocation=nullptr;
        m_AllocationRevision=0;
        m_VansVKImageView=m_DepthStencilView=VK_NULL_HANDLE;m_Sampler=VK_NULL_HANDLE;
        m_VansVKImageMipViews.clear();
    }

    void VansVKImage::SetRawImageData(VkDevice& logical_device, void* data, int size)
    {
        VansVKMemoryAllocator::Get().WriteToAllocation(m_VansVKImageAllocation, 0, size, data);
    }

    void VansVKImage::AddTransitionImageAccess(ImageTransition& transition)
    {
        m_ImageMemoryBarriers.push_back(
            {
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                nullptr,
                transition.CurrentAccess,
                transition.NewAccess,
                transition.CurrentLayout,
                transition.NewLayout,
                transition.CurrentQueueFamily,
                transition.NewQueueFamily,
                transition.Image,
                {
                    transition.Aspect,
                    0,
                    VK_REMAINING_MIP_LEVELS,
                    0,
                    VK_REMAINING_ARRAY_LAYERS
                }
            });
    }


    void VansVKImage::SetImageMemoryBarrier(VansVKCommandBuffer& commandBuffer, VkPipelineStageFlags generating_stages, VkPipelineStageFlags consuming_stages, ImageTransition imageTransition)
    {
        this->AddTransitionImageAccess(imageTransition);
        commandBuffer.PipelineBarrier(generating_stages, consuming_stages, {}, {}, m_ImageMemoryBarriers);
        m_ImageMemoryBarriers.clear();
        //更新下新layout
        m_ImageLayout = imageTransition.NewLayout;
    }

    VkImageView VansVKImage::GetImageView()
    {
        return m_VansVKImageView;
    }

    VkImageView VansVKImage::GetImageMipView(int target_mip)
    {
        if (target_mip >= m_VansVKImageMipViews.size())
        {
            return m_VansVKImageView;
        }

        return m_VansVKImageMipViews[target_mip];
    }

    VkImageLayout VansVKImage::GetImageLayout()
    {
        return m_ImageLayout;
    }

    VkSampler VansVKImage::GetSampler()
    {
        return m_Sampler;
    }

    VkImage VansVKImage::GetImage()
    {
        return m_VansVKImage;
    }

    VkImageAspectFlags VansVKImage::GetImageAspect()
    {
        return m_ImageAspect;
    }

    VkExtent3D VansVKImage::GetImageDimension()
    {
        return m_ImageDimention;
    }
}
