#pragma once
#include "VansFrameSubmitOrchestrator.h"
#include "../RayTracingCore/VansGIFrameAccess.h"
#include <algorithm>
#include <utility>

namespace VansGraphics
{
    // GI 提交的真实依赖由生产构建器定义，测试直接调用同一入口。
    class VansGIFrameSubmission final
    {
    public:
        static constexpr const char* TraceName = "GITrace";
        static constexpr const char* UpdateName = "GIProbeUpdate";

        static void AppendProbeLayoutAccess(VansFrameSubmitNode& node, VansGIFrameAccess mode,
            VkPipelineStageFlags stages, VkDescriptorBufferInfo working, VkDescriptorBufferInfo sampling,
            VkDescriptorBufferInfo topology,bool transportRequests=false)
        {
            const bool trace = mode == VansGIFrameAccess::Trace || mode == VansGIFrameAccess::Combined;
            const bool update = mode == VansGIFrameAccess::ProbeUpdate || mode == VansGIFrameAccess::Combined;
            const bool receiver = mode == VansGIFrameAccess::Receiver || mode == VansGIFrameAccess::Combined;
            const bool sample = mode == VansGIFrameAccess::Sample || receiver;
            AppendBuffer(node,"GIProbeTopology",topology,stages,VK_ACCESS_SHADER_READ_BIT,false);
            if (trace || update)
                AppendBuffer(node, "GIProbeLayoutWorking", working, stages,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                    (trace ? VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT : 0u) |
                    (update && transportRequests?VK_ACCESS_SHADER_WRITE_BIT:0u),trace || (update && transportRequests));
            if (update || sample)
                AppendBuffer(node, "GIProbeLayout", sampling, stages,
                    VK_ACCESS_SHADER_READ_BIT | (update ? VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT : 0u), update);
        }

        static void AppendProbeStateAccess(VansFrameSubmitNode& node, VansGIFrameAccess mode,
            VkPipelineStageFlags stages, const std::string& suffix, VkDescriptorBufferInfo working,
            VkDescriptorBufferInfo sampling, VkDescriptorBufferInfo previous)
        {
            const bool trace = mode == VansGIFrameAccess::Trace || mode == VansGIFrameAccess::Combined;
            const bool update = mode == VansGIFrameAccess::ProbeUpdate || mode == VansGIFrameAccess::Combined;
            const bool receiver = mode == VansGIFrameAccess::Receiver || mode == VansGIFrameAccess::Combined;
            const bool sample = mode == VansGIFrameAccess::Sample || receiver;
            if (trace || update)
                AppendBuffer(node, "GIRegionWorkingProbeState" + suffix, working, stages,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, true);
            if (update || sample)
                AppendBuffer(node, "GIRegionProbeState" + suffix, sampling, stages,
                    VK_ACCESS_SHADER_READ_BIT | (update ? VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT : 0u) |
                    (receiver ? VK_ACCESS_TRANSFER_READ_BIT : 0u), update);
            if (trace || receiver)
                AppendBuffer(node, "GIRegionPreviousProbeState" + suffix, previous, stages,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, true);
        }

        static VansFrameSubmitNode BuildTrace(VkCommandBuffer command, VkFence fence,
            std::vector<VansSubmitResourceAccess> videoUploads)
        {
            constexpr VkPipelineStageFlags stages =
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
            VansFrameSubmitNode node;
            node.name = TraceName;
            node.queue = VansQueueRole::Compute;
            node.commandBuffers = {command};
            node.fence = fence;
            node.signals = {VansSyncPoint::GITraceReady};
            // 原视频上传保留在 GBuffer；只有实际写入的帧才需要等待它。
            if (std::any_of(videoUploads.begin(), videoUploads.end(),
                    [](const VansSubmitResourceAccess& access) { return access.write; }))
                node.waits.push_back({VansSyncPoint::DepthReady, stages});
            for (auto& access : videoUploads)
            {
                access.stages = stages;
                access.access = VK_ACCESS_SHADER_READ_BIT;
                access.write = false;
                node.resources.push_back(std::move(access));
            }
            return node;
        }

        static VansFrameSubmitNode BuildUpdate(VkCommandBuffer command, VkFence fence)
        {
            VansFrameSubmitNode node;
            node.name = UpdateName;
            node.queue = VansQueueRole::Compute;
            node.commandBuffers = {command};
            node.fence = fence;
            node.waits = {
                {VansSyncPoint::GITraceReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT},
                {VansSyncPoint::ShadowMapsReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT}
            };
            return node;
        }
    private:
        static void AppendBuffer(VansFrameSubmitNode& node, const std::string& name,
            VkDescriptorBufferInfo info, VkPipelineStageFlags stages, VkAccessFlags access, bool write)
        {
            if (info.buffer == VK_NULL_HANDLE) return;
            node.resources.push_back({name, stages, access, VK_IMAGE_LAYOUT_UNDEFINED, false, write,
                true, false, VansPhysicalResourceIdentity::ForBuffer(info.buffer)});
        }
    };
}
