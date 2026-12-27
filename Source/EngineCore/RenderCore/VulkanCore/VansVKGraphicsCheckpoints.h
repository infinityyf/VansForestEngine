#pragma once

#include <vulkan/vulkan_core.h>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>
#include <sstream>
#include <string>

namespace VansGraphics
{
// Optional graphics-queue diagnostics. A marker denotes a command boundary,
// not a completion. Only the queue's post-loss response identifies progress.
class VansVKGraphicsCheckpoints
{
public:
    struct Frame
    {
        uint64_t serial = 0;
        uint32_t slot = 0;
    };
    static bool Requested(const char* diagnostics, const char* checkpoints)
    {
        return diagnostics && checkpoints && !std::strcmp(diagnostics,"1") && !std::strcmp(checkpoints,"1");
    }
    static VkPipelineStageFlags Stages(VkPhysicalDevice device, uint32_t family, uint32_t count,
        PFN_vkGetPhysicalDeviceQueueFamilyProperties2 query)
    {
        if (!query || family>=count) return 0;
        std::unique_ptr<VkQueueFamilyProperties2[]> props(new(std::nothrow) VkQueueFamilyProperties2[count]{});
        if (!props) return 0;
        for (uint32_t i=0;i<count;++i) props[i].sType=VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2;
        VkQueueFamilyCheckpointPropertiesNV checkpoints{VK_STRUCTURE_TYPE_QUEUE_FAMILY_CHECKPOINT_PROPERTIES_NV};
        props[family].pNext=&checkpoints;
        query(device,&count,props.get());
        return family<count ? checkpoints.checkpointExecutionStageMask : 0;
    }

    void Configure(uint32_t family, VkPipelineStageFlags mask, PFN_vkCmdSetCheckpointNV mark,
        PFN_vkGetQueueCheckpointDataNV read)
    {
        if (!mask || !mark || !read) return;
        auto markers=std::unique_ptr<Marker[]>(new(std::nothrow) Marker[Capacity]);
        if (!markers) return;
        m_Markers=std::move(markers);
        m_Family=family; m_Mask=mask; m_Mark=mark; m_Read=read;
    }
    bool Enabled() const { return m_Mark!=nullptr; }
    // Record on the render thread, outside render passes. Never recycle a token
    // for another recording, even if command, slot and window are all reused.
    uint32_t Mark(VkCommandBuffer cmd, Frame frame, const char* boundary,
        VkSurfaceKHR surface=VK_NULL_HANDLE, uint32_t windowSlot=0)
    {
        if (!Enabled() || !cmd || !frame.serial || !boundary || m_Queried.load(std::memory_order_relaxed)) return 0;
        const auto index=m_Count.load(std::memory_order_relaxed);
        if (index>=Capacity) { m_Overflow=true; return 0; }
        auto& marker=m_Markers[index];
        marker={cmd,frame,boundary,surface,windowSlot};
        m_Count.store(index+1,std::memory_order_release);
        m_Mark(cmd,&marker);
        return index+1;
    }

    std::string Report(VkResult result, VkQueue queue)
    {
        if (result!=VK_ERROR_DEVICE_LOST || !Enabled() || !queue || m_Queried.exchange(true)) return {};
        std::ostringstream s;
        const auto recorded=m_Count.load(std::memory_order_acquire);
        s<<"queue="<<queue<<" family="<<m_Family<<" mask="<<m_Mask<<" recorded="<<recorded;
        uint32_t count=0;
        m_Read(queue,&count,nullptr);
        VkCheckpointDataNV data[32]{}; // One last marker per stage of the 32-bit mask.
        if (!count || count>32) return s.str()+" progress=unknown count="+std::to_string(count);
        for (uint32_t i=0;i<count;++i) data[i].sType=VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
        const auto requested=count;
        m_Read(queue,&count,data);
        if (!count || count!=requested) return s.str()+" progress=unknown unstable-count";
        if (m_Overflow) s<<" progress=unknown capacity-exhausted";
        for (uint32_t i=0;i<count;++i)
        {
            const auto stage=static_cast<uint32_t>(data[i].stage);
            s<<"\n[Vulkan checkpoint] stage="<<stage;
            const Marker* found=nullptr;
            if (stage && !(stage&(stage-1)) && (m_Mask & stage) && data[i].pCheckpointMarker)
                for (uint32_t j=0;j<recorded;++j)
                    if (&m_Markers[j]==data[i].pCheckpointMarker) { found=&m_Markers[j]; break; }
            // Never dereference a pointer returned by another recorder.
            if (!found) { s<<" progress=unknown"; continue; }
            s<<" lastMarker="<<found->boundary<<" serial="<<found->frame.serial
                <<" slot="<<found->frame.slot<<" cmd="<<found->cmd
                <<" markerId="<<(found-m_Markers.get()+1);
            if (found->surface) s<<" surface="<<found->surface<<" windowSlot="<<found->windowSlot;
        }
        return s.str();
    }

    void ResetAfterDestroy()
    {
        m_Mark=nullptr; m_Read=nullptr; m_Markers.reset();
        m_Count=0; m_Overflow=false; m_Queried=false;
    }
private:
    struct Marker
    {
        VkCommandBuffer cmd;
        Frame frame;
        const char* boundary;
        VkSurfaceKHR surface;
        uint32_t windowSlot;
    };
    static constexpr uint32_t Capacity=4096;
    std::unique_ptr<Marker[]> m_Markers;
    PFN_vkCmdSetCheckpointNV m_Mark=nullptr;
    PFN_vkGetQueueCheckpointDataNV m_Read=nullptr;
    uint32_t m_Family=VK_QUEUE_FAMILY_IGNORED;
    VkPipelineStageFlags m_Mask=0;
    std::atomic_uint32_t m_Count{0};
    std::atomic_bool m_Overflow{false}, m_Queried{false};
};
}
