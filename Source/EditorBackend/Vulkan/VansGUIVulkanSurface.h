#pragma once

#include "../../EngineCore/RenderCore/VulkanCore/VansVKImage.h"
#include <array>
#include <vector>
#include "../../EngineCore/RenderCore/VulkanCore/VansVKGraphicsCheckpoints.h"

struct ImDrawData;

namespace VansGraphics
{
    class VansVKDevice;

    // Editor 拥有的窗口呈现端。场景帧尾只合成到私有图像，WSI 不进入场景提交图。
    class VansGUIVulkanSurface final
    {
    public:
        static constexpr unsigned FrameCount = 3;
        VansGUIVulkanSurface(VansVKDevice& device, VkSurfaceKHR surface);
        ~VansGUIVulkanSurface();
        VansGUIVulkanSurface(const VansGUIVulkanSurface&) = delete;
        VansGUIVulkanSurface& operator=(const VansGUIVulkanSurface&) = delete;

        void Initialize(VkFormat requiredFormat = VK_FORMAT_UNDEFINED);
        VkFormat Format() const { return m_Format.format; }
        VkRenderPass RenderPass() const { return m_RenderPass; }
        void Record(ImDrawData& drawData);
        // 在同一 RenderThread、场景最终提交之后调用；失败帧不能被呈现。
        // 返回本窗口是否成功入队呈现；不可见/失败窗口不产生呈现计时。
        bool AfterSubmit(bool submitted);

    private:
        friend struct VansGUIVulkanPresentationTestAccess;
        struct Frame
        {
            VansVKImage composition;
            VkFramebuffer framebuffer = VK_NULL_HANDLE;
            VkCommandPool pool = VK_NULL_HANDLE;
            VkCommandBuffer command = VK_NULL_HANDLE;
            VkFence complete = VK_NULL_HANDLE;
            VansVKGraphicsCheckpoints::Frame checkpointFrame;
            uint64_t profilerFrameIndex = UINT64_MAX;
            VkSemaphore acquired = VK_NULL_HANDLE;
            unsigned width = 0, height = 0;
        };
        void Require(VkResult result, const char* operation);
        VkResult WaitPresentCompletions();
        void DestroySwapchain();
        bool UpdateSwapchain(unsigned width, unsigned height);
        void PrepareComposition(Frame& frame, unsigned width, unsigned height);

        VansVKDevice& m_Backend;
        VkInstance m_Instance = VK_NULL_HANDLE;
        VkDevice m_Device = VK_NULL_HANDLE;
        VkSurfaceKHR m_Surface = VK_NULL_HANDLE;
        VkSurfaceFormatKHR m_Format{};
        VkPresentModeKHR m_PresentMode = VK_PRESENT_MODE_FIFO_KHR;
        VkRenderPass m_RenderPass = VK_NULL_HANDLE;
        VkSwapchainKHR m_Swapchain = VK_NULL_HANDLE;
        VkExtent2D m_Extent{};
        std::vector<VkImage> m_Images;
        // 每个交换链图像一枚信号量；重新 acquire 同一图像才允许复用。
        std::vector<VkSemaphore> m_PresentReady;
        // GPU 帧栅栏不覆盖显示系统的资源引用；WSI 独立使用呈现完成栅栏。
        std::vector<VkFence> m_PresentComplete;
        std::vector<unsigned char> m_PresentPending;
        std::array<Frame, FrameCount> m_Frames;
        unsigned m_FrameIndex = 0;
        bool m_Rebuild = true;
        bool m_Recorded = false;
        bool m_Failed = false;
        bool m_ReportedFirstPresent = false;
    };
}
