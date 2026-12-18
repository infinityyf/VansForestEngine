#pragma once
#include "../../RuntimeUI/Public/VansUIDrawFrame.h"
#include <vulkan/vulkan_core.h>

namespace VansGraphics
{
    // 当前录制的提交槽和所有驻留槽的逻辑字节数，排除驱动、VMA 对齐与 PSO。
    struct VansVKUIStats
    {
        std::uint64_t writtenBytes=0, atlasBytes=0, bufferBytes=0;
        std::uint32_t draws=0, pages=0;
    };

    // 每个提交槽只在该槽 GPU 已完成后改写。预览使用独立实例。
    class VansVKUIRenderer
    {
    public:
        VansVKUIRenderer();
        ~VansVKUIRenderer();
        VansVKUIRenderer(const VansVKUIRenderer&)=delete;
        bool Prepare(VkDevice device,VkCommandBuffer cmd,VkRenderPass pass,
            std::uint32_t slot,const VansRuntime::VansUIFrameList& frames);
        void Draw(VkCommandBuffer cmd);
        VansVKUIStats Stats() const;
        void ShutdownAtIdle();
        void Submitted(bool success);
    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}
