#include "VansGUIVulkanSurface.h"
#include "../../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../../EngineCore/Util/VansLog.h"
#include "../../EngineCore/Util/VansProfiler.h"
#include "../../Graphics/Vulkan/VansVKFunctions.h"
#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"
#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

namespace VansGraphics
{
namespace
{
void ImageBarrier(VkCommandBuffer command, VkImage image, VkImageLayout before, VkImageLayout after,
    VkAccessFlags source, VkAccessFlags destination, VkPipelineStageFlags from, VkPipelineStageFlags to)
{
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = before; barrier.newLayout = after;
    barrier.srcAccessMask = source; barrier.dstAccessMask = destination;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(command, from, to, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}
}

VansGUIVulkanSurface::VansGUIVulkanSurface(VansVKDevice& device, VkSurfaceKHR surface)
    : m_Backend(device), m_Instance(device.GetInstance()), m_Device(device.GetLogicDevice()), m_Surface(surface) {}

void VansGUIVulkanSurface::Require(VkResult result, const char* operation)
{
    if (result == VK_SUCCESS) return;
    m_Backend.ReportGraphicsProgress(result,operation);
    m_Failed = true;
    throw std::runtime_error(std::string("Editor presentation ") + operation + ": " + std::to_string(result));
}

void VansGUIVulkanSurface::Initialize(VkFormat requiredFormat)
{
    VANS_ASSERT_RENDER_THREAD();
    if (!m_Backend.HasPresentCompletionFences())
        throw std::runtime_error("Editor requires VK_EXT_swapchain_maintenance1 for safe window retirement");
    VkBool32 supported = VK_FALSE;
    Require(vkGetPhysicalDeviceSurfaceSupportKHR(m_Backend.GetPhysicalDevice(),
        m_Backend.GetGraphicsQueueFamilyIndex(), m_Surface, &supported), "surface support");
    if (!supported) throw std::runtime_error("Editor graphics queue cannot present to this surface");
    unsigned count = 0;
    Require(vkGetPhysicalDeviceSurfaceFormatsKHR(m_Backend.GetPhysicalDevice(), m_Surface, &count, nullptr), "format count");
    std::vector<VkSurfaceFormatKHR> formats(count);
    Require(vkGetPhysicalDeviceSurfaceFormatsKHR(m_Backend.GetPhysicalDevice(), m_Surface, &count, formats.data()), "formats");
    // 与原主窗口的 sRGB 输出一致，不能用 UNORM 改变冻结设计的灰阶。
    for (VkFormat preferred : {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB})
        for (const auto& format : formats)
            if (m_Format.format == VK_FORMAT_UNDEFINED &&
                (requiredFormat == VK_FORMAT_UNDEFINED || requiredFormat == preferred) &&
                (format.format == preferred || format.format == VK_FORMAT_UNDEFINED) &&
                format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                m_Format = {preferred, format.colorSpace};
    if (m_Format.format == VK_FORMAT_UNDEFINED) throw std::runtime_error("Editor requires an sRGB window surface");

    unsigned modeCount = 0;
    Require(vkGetPhysicalDeviceSurfacePresentModesKHR(m_Backend.GetPhysicalDevice(), m_Surface, &modeCount, nullptr), "present mode count");
    std::vector<VkPresentModeKHR> modes(modeCount);
    Require(vkGetPhysicalDeviceSurfacePresentModesKHR(m_Backend.GetPhysicalDevice(), m_Surface, &modeCount, modes.data()), "present modes");
    if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end())
        m_PresentMode = VK_PRESENT_MODE_MAILBOX_KHR;

    VkAttachmentDescription attachment{};
    attachment.format = m_Format.format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{}; subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = 0; dependency.dstSubpass = VK_SUBPASS_EXTERNAL;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; dependency.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass.attachmentCount = 1; pass.pAttachments = &attachment; pass.subpassCount = 1; pass.pSubpasses = &subpass;
    pass.dependencyCount = 1; pass.pDependencies = &dependency;
    Require(vkCreateRenderPass(m_Device, &pass, nullptr, &m_RenderPass), "composition pass");
    for (auto& frame : m_Frames)
    {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = m_Backend.GetGraphicsQueueFamilyIndex();
        Require(vkCreateCommandPool(m_Device, &pool, nullptr, &frame.pool), "command pool");
        VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        command.commandPool = frame.pool; command.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; command.commandBufferCount = 1;
        Require(vkAllocateCommandBuffers(m_Device, &command, &frame.command), "command buffer");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        Require(vkCreateFence(m_Device, &fence, nullptr, &frame.complete), "frame fence");
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        Require(vkCreateSemaphore(m_Device, &semaphore, nullptr, &frame.acquired), "acquire semaphore");
    }
    VANS_LOG("[EditorPresentation] GUI composition and WSI resources owned by Editor; format=" << m_Format.format);
}

void VansGUIVulkanSurface::PrepareComposition(Frame& frame, unsigned width, unsigned height)
{
    VANS_PROFILE_SCOPE("EditorWSI::PrepareComposition", Vans::ProfileCategory::CommandRecord);
    {
        VANS_PROFILE_WAIT("EditorWSI::WaitCompositionSlot");
        Require(vkWaitForFences(m_Device, 1, &frame.complete, VK_TRUE, UINT64_MAX), "frame completion");
        Vans::VansGpuProfiler::Get().RetireGraphicsPostSubmitWork(
            std::exchange(frame.profilerFrameIndex, UINT64_MAX), frame.complete);
    }
    if (frame.width == width && frame.height == height) return;
    if (frame.framebuffer) vkDestroyFramebuffer(m_Device, frame.framebuffer, nullptr);
    frame.framebuffer = VK_NULL_HANDLE;
    frame.composition.DestroyVulkanImage(m_Device);
    if (!frame.composition.CreateVulkanImage(m_Device, {width, height, 1}, m_Format.format, 1, 1,
        VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SAMPLE_COUNT_1_BIT))
        throw std::runtime_error("Editor composition image allocation failed");
    auto view = frame.composition.GetImageView();
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = m_RenderPass; info.attachmentCount = 1; info.pAttachments = &view;
    info.width = width; info.height = height; info.layers = 1;
    Require(vkCreateFramebuffer(m_Device, &info, nullptr, &frame.framebuffer), "composition framebuffer");
    frame.width = width; frame.height = height;
}

void VansGUIVulkanSurface::Record(ImDrawData& drawData)
{
    VANS_ASSERT_RENDER_THREAD();
    VANS_PROFILE_SCOPE("EditorWSI::RecordComposition", Vans::ProfileCategory::CommandRecord);
    if (m_Failed || m_Recorded) throw std::runtime_error("Invalid Editor presentation frame state");
    const int width = static_cast<int>(drawData.DisplaySize.x * drawData.FramebufferScale.x);
    const int height = static_cast<int>(drawData.DisplaySize.y * drawData.FramebufferScale.y);
    if (width <= 0 || height <= 0) return;
    auto& frame = m_Frames[m_FrameIndex];
    PrepareComposition(frame, width, height);
    auto command = m_Backend.GetCommandBuffer().GetVKCommandBuffer();
    if (m_Backend.GraphicsCheckpoints().Enabled())
    {
        frame.checkpointFrame={m_Backend.GetFrameRecordingSerial(),m_Backend.GetFrameResourceSlot()};
        m_Backend.GraphicsCheckpoints().Mark(command,frame.checkpointFrame,"compose.begin",m_Surface,m_FrameIndex);
    }
    const auto before = frame.composition.GetImageLayout();
    ImageBarrier(command, frame.composition.GetImage(), before, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        before == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        before == VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkClearValue clear{}; clear.color.float32[3] = 1;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = m_RenderPass; begin.framebuffer = frame.framebuffer;
    begin.renderArea.extent = {static_cast<unsigned>(width), static_cast<unsigned>(height)};
    begin.clearValueCount = 1; begin.pClearValues = &clear;
    vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(&drawData, command);
    vkCmdEndRenderPass(command);
    m_Backend.GraphicsCheckpoints().Mark(command,frame.checkpointFrame,"compose.end",m_Surface,m_FrameIndex);
    frame.composition.SetTrackedImageLayout(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    m_Recorded = true;
}

VkResult VansGUIVulkanSurface::WaitPresentCompletions()
{
    for (unsigned i = 0; i < m_PresentComplete.size(); ++i)
        if (m_PresentPending[i])
        {
            const auto result = vkWaitForFences(m_Device, 1, &m_PresentComplete[i], VK_TRUE, UINT64_MAX);
            if (result != VK_SUCCESS) return result;
            m_PresentPending[i] = false;
        }
    return VK_SUCCESS;
}

void VansGUIVulkanSurface::DestroySwapchain()
{
    for (auto fence : m_PresentComplete) if (fence) vkDestroyFence(m_Device, fence, nullptr);
    m_PresentComplete.clear(); m_PresentPending.clear();
    for (auto semaphore : m_PresentReady) if (semaphore) vkDestroySemaphore(m_Device, semaphore, nullptr);
    m_PresentReady.clear(); m_Images.clear();
    if (m_Swapchain) vkDestroySwapchainKHR(m_Device, m_Swapchain, nullptr);
    m_Swapchain = VK_NULL_HANDLE;
}

bool VansGUIVulkanSurface::UpdateSwapchain(unsigned width, unsigned height)
{
    VANS_PROFILE_SCOPE("EditorWSI::UpdateSwapchain", Vans::ProfileCategory::VulkanSubmit);
    if (!m_Rebuild && width == m_Extent.width && height == m_Extent.height) return true;
    VkSurfaceCapabilitiesKHR cap{};
    Require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_Backend.GetPhysicalDevice(), m_Surface, &cap), "surface capabilities");
    VkExtent2D extent = cap.currentExtent;
    if (extent.width == UINT32_MAX)
        extent = {std::clamp(width, cap.minImageExtent.width, cap.maxImageExtent.width),
            std::clamp(height, cap.minImageExtent.height, cap.maxImageExtent.height)};
    if (!extent.width || !extent.height) return false;
    if (!m_Rebuild && extent.width == m_Extent.width && extent.height == m_Extent.height) return true;
    if (!(cap.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        throw std::runtime_error("Editor surface does not support composition transfer");
    // 仅 WSI 重建等待；普通帧只等待本窗口的槽位，不修改引擎输出尺寸或历史。
    Require(WaitPresentCompletions(), "resize present completion");
    Require(vkDeviceWaitIdle(m_Device), "resize idle");
    DestroySwapchain();
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = m_Surface; info.minImageCount = std::max(m_PresentMode == VK_PRESENT_MODE_MAILBOX_KHR ? 3u : 2u, cap.minImageCount);
    if (cap.maxImageCount) info.minImageCount = std::min(info.minImageCount, cap.maxImageCount);
    info.imageFormat = m_Format.format; info.imageColorSpace = m_Format.colorSpace;
    info.imageExtent = extent; info.imageArrayLayers = 1; info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; info.preTransform = cap.currentTransform;
    for (auto alpha : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if (cap.supportedCompositeAlpha & alpha) { info.compositeAlpha = alpha; break; }
    info.presentMode = m_PresentMode; info.clipped = VK_TRUE;
    Require(vkCreateSwapchainKHR(m_Device, &info, nullptr, &m_Swapchain), "swapchain creation");
    unsigned count = 0;
    Require(vkGetSwapchainImagesKHR(m_Device, m_Swapchain, &count, nullptr), "swapchain image count");
    m_Images.resize(count); m_PresentReady.resize(count);
    m_PresentComplete.resize(count); m_PresentPending.resize(count, false);
    Require(vkGetSwapchainImagesKHR(m_Device, m_Swapchain, &count, m_Images.data()), "swapchain images");
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto& ready : m_PresentReady) Require(vkCreateSemaphore(m_Device, &semaphore, nullptr, &ready), "present semaphore");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    for (auto& complete : m_PresentComplete) Require(vkCreateFence(m_Device, &fence, nullptr, &complete), "present fence");
    m_Extent = extent; m_Rebuild = false;
    VANS_LOG("[EditorPresentation] Window swapchain=" << extent.width << "x" << extent.height
        << " images=" << count << "; engine output unchanged");
    return true;
}

bool VansGUIVulkanSurface::AfterSubmit(bool submitted)
{
    VANS_ASSERT_RENDER_THREAD();
    VANS_PROFILE_SCOPE("EditorWSI::AfterSubmit", Vans::ProfileCategory::VulkanSubmit);
    if (!m_Recorded) return false;
    m_Recorded = false;
    auto& frame = m_Frames[m_FrameIndex];
    if (!submitted)
    {
        // 失败的场景提交可能仅接受部分命令；不得发布或复用仍在执行的输出。
        Require(vkDeviceWaitIdle(m_Device), "failed frame completion");
        frame.composition.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
        return false;
    }
    bool acquired = false;
    unsigned image = 0;
    if (UpdateSwapchain(frame.width, frame.height))
    {
        VkResult result;
        {
            VANS_PROFILE_WAIT("EditorWSI::AcquireSwapchainImage");
            result = vkAcquireNextImageKHR(m_Device, m_Swapchain, UINT64_MAX, frame.acquired, VK_NULL_HANDLE, &image);
        }
        if (result == VK_ERROR_OUT_OF_DATE_KHR) m_Rebuild = true;
        else { if (result != VK_SUBOPTIMAL_KHR) Require(result, "acquire"); acquired = true; m_Rebuild = result == VK_SUBOPTIMAL_KHR; }
    }
    Require(vkResetCommandPool(m_Device, frame.pool, 0), "command reset");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Require(vkBeginCommandBuffer(frame.command, &begin), "command begin");
    if (acquired)
    {
        VANS_GPU_SCOPE(frame.command, "Editor WSI Transfer");
        m_Backend.GraphicsCheckpoints().Mark(frame.command,frame.checkpointFrame,"window.begin",m_Surface,m_FrameIndex);
        // 同一 graphics queue 上的 barrier 覆盖先前场景提交中的 GUI 合成写入。
        ImageBarrier(frame.command, frame.composition.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        ImageBarrier(frame.command, m_Images[image], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        if (frame.width == m_Extent.width && frame.height == m_Extent.height)
        {
            VkImageCopy copy{}; copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.extent = {frame.width, frame.height, 1};
            vkCmdCopyImage(frame.command, frame.composition.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                m_Images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        }
        else
        {
            // 原生 resize 发生在 UI 快照之后的单帧，下一帧即按真实尺寸合成。
            VkImageBlit blit{}; blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[1] = {static_cast<int>(frame.width), static_cast<int>(frame.height), 1};
            blit.dstOffsets[1] = {static_cast<int>(m_Extent.width), static_cast<int>(m_Extent.height), 1};
            vkCmdBlitImage(frame.command, frame.composition.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                m_Images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        }
        ImageBarrier(frame.command, m_Images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        m_Backend.GraphicsCheckpoints().Mark(frame.command,frame.checkpointFrame,"window.end",m_Surface,m_FrameIndex);
    }
    Require(vkEndCommandBuffer(frame.command), "command end");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    submit.commandBufferCount = 1; submit.pCommandBuffers = &frame.command;
    if (acquired)
    {
        submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &frame.acquired; submit.pWaitDstStageMask = &stage;
        submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &m_PresentReady[image];
    }
    // 即使窗口不可用，也提交完成栅栏，覆盖已提交的合成写入后才能复用槽位。
    Require(vkResetFences(m_Device, 1, &frame.complete), "fence reset");
    {
        VANS_PROFILE_SCOPE("EditorWSI::QueueSubmit", Vans::ProfileCategory::VulkanSubmit);
        Require(vkQueueSubmit(m_Backend.GetGraphicsQueue(), 1, &submit, frame.complete), "submit");
    }
    if (acquired)
    {
        // WSI timestamps are later than the backend's final submission fence.
        frame.profilerFrameIndex = Vans::VansGpuProfiler::Get().TrackGraphicsPostSubmitWork(frame.complete);
    }
    m_FrameIndex = (m_FrameIndex + 1) % FrameCount;
    if (!acquired) return false;
    if (m_PresentPending[image])
    {
        VANS_PROFILE_WAIT("EditorWSI::WaitPresentCompletion");
        Require(vkWaitForFences(m_Device, 1, &m_PresentComplete[image], VK_TRUE, UINT64_MAX), "previous present completion");
        m_PresentPending[image] = false;
        Require(vkResetFences(m_Device, 1, &m_PresentComplete[image]), "present fence reset");
    }
    VkSwapchainPresentFenceInfoEXT completion{VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT};
    completion.swapchainCount = 1; completion.pFences = &m_PresentComplete[image];
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.pNext = &completion;
    present.waitSemaphoreCount = 1; present.pWaitSemaphores = &m_PresentReady[image];
    present.swapchainCount = 1; present.pSwapchains = &m_Swapchain; present.pImageIndices = &image;
    VkResult result;
    {
        VANS_PROFILE_SCOPE("EditorWSI::QueuePresent", Vans::ProfileCategory::VulkanSubmit);
        result = vkQueuePresentKHR(m_Backend.GetGraphicsQueue(), &present);
    }
    // 这些结果仍已入队，包含 semaphore wait 和完成栅栏；OOM/device-lost 不等待未入队栅栏。
    m_PresentPending[image] = result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR ||
        result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR ||
        result == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT;
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) m_Rebuild = true;
    else Require(result, "present");
    if (!m_ReportedFirstPresent && result == VK_SUCCESS)
    {
        // 新窗口第一次呈现时，交换链复制和呈现排在引擎帧栅栏之后。
        // 只在首次 PT 呈现等待，呈现栅栏仍由图像复用路径重置。
        if (m_Backend.NeedsPathTracingScene())
        {
            VANS_PROFILE_WAIT("EditorWSI::FirstPTPresent");
            const VkFence startup[] = {frame.complete, m_PresentComplete[image]};
            Require(vkWaitForFences(m_Device, 2, startup, VK_TRUE, UINT64_MAX), "PT present handoff");
            VANS_LOG("[EditorPresentation] First PT transfer and present fences signaled");
        }
        VANS_LOG("[EditorPresentation] First GUI-owned present; coreWindowPresentation=" << m_Backend.HasWindowPresentation());
        m_ReportedFirstPresent = true;
    }
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
}

VansGUIVulkanSurface::~VansGUIVulkanSurface()
{
    // Host 先排空 RenderThread。GPU idle 与显示系统完成分别确认，析构不抛异常。
    const bool deviceIdle = m_Device && vkDeviceWaitIdle(m_Device) == VK_SUCCESS;
    for (auto& frame : m_Frames)
        Vans::VansGpuProfiler::Get().RetireGraphicsPostSubmitWork(frame.profilerFrameIndex, frame.complete, deviceIdle);
    if (deviceIdle)
    {
        const auto result = WaitPresentCompletions();
        if (result != VK_SUCCESS) VANS_LOG_ERROR("[EditorPresentation] Retirement failed: " << result);
    }
    DestroySwapchain();
    for (auto& frame : m_Frames)
    {
        if (frame.framebuffer) vkDestroyFramebuffer(m_Device, frame.framebuffer, nullptr);
        frame.composition.DestroyVulkanImage(m_Device);
        if (frame.pool) vkDestroyCommandPool(m_Device, frame.pool, nullptr);
        if (frame.complete) vkDestroyFence(m_Device, frame.complete, nullptr);
        if (frame.acquired) vkDestroySemaphore(m_Device, frame.acquired, nullptr);
    }
    if (m_RenderPass) vkDestroyRenderPass(m_Device, m_RenderPass, nullptr);
    if (m_Surface) vkDestroySurfaceKHR(m_Instance, m_Surface, nullptr);
}
}
