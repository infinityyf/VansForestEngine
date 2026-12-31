#include "VansVolumeScreen.h"
#include "VansVolumeRenderer.h"
#include "../../../../EngineAssets/Shaders/Smoke/VolumeBindings.h"
#include <algorithm>
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <array>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
struct ScreenPush
{
    glm::vec4 offsets{}; // xy current sample offset, zw previous offset, in integration pixels
    glm::vec4 settings{}; // threshold, history weight, full extent
};
static_assert(sizeof(ScreenPush)==32);

struct Surface
{
    VkDevice device{};
    VansVKImage transport,depth;
    glm::uvec2 size{};
    ~Surface()
    {
        if (transport.HasResources()) transport.DestroyVulkanImage(device);
        if (depth.HasResources()) depth.DestroyVulkanImage(device);
    }
    bool Create(VkDevice owner,glm::uvec2 extent)
    {
        device=owner;
        size=extent;
        for (auto* image:{&transport,&depth})
            if (!image->CreateVulkanImage(owner,{size.x,size.y,1},VK_FORMAT_R16G16B16A16_SFLOAT,1,1,
                VK_IMAGE_TYPE_2D,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE)) return false;
        transport.SetAllocationDiagnosticName("SVT/Transport");
        depth.SetAllocationDiagnosticName("SVT/Interval");
        return true;
    }

    void Barrier(VansVKCommandBuffer& cmd,bool begin)
    {
        std::vector<VkImageMemoryBarrier> barriers;
        for (auto* image:{&transport,&depth})
        {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.image=image->GetImage();
            b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            b.oldLayout=begin ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
            b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
            b.srcAccessMask=begin ? VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT;
            b.dstAccessMask=begin ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
            barriers.push_back(b);
            image->SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        }
        // A later graphics submission can still be reading the retired slot as history.
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{},{},barriers);
    }
};

struct History
{
    uint64_t frame=0,camera=0,cut=0;
    glm::uvec2 full{};
    glm::vec2 offset{};
    std::array<glm::mat4,VOLUME_MAX_INSTANCES> transforms{};
    std::array<uint64_t,VOLUME_MAX_INSTANCES> instances{};
    std::shared_ptr<Surface> image;
    VansSparseVolumeQuality quality;
    bool adaptive=false;
};
}

struct VansVolumeScreen::State
{
    struct Slot
    {
        std::shared_ptr<Surface> current,previous;
        ScreenPush push;
        bool active=false;
    };
    std::array<Slot,VansCommandRecordingConfig::MaximumFramesInFlight> slots;
    VkDescriptorSetLayout layout{};
    std::vector<VkDescriptorSet> sets;
    History last,pending;
    bool recorded=false;
    ~State()
    {
        auto* manager=VansVKDescriptorManager::GetInstance();
        if (!sets.empty()) manager->DestroyDescriptorSet(sets);
        if (layout) manager->ReleaseDescriptorSetLayout(layout);
    }

    uint64_t Bytes() const
    {
        std::array<const Surface*,2*VansCommandRecordingConfig::MaximumFramesInFlight> seen{};
        size_t count=0;
        uint64_t total=0;
        for (const auto& slot:slots)
            for (const auto* item:{slot.current.get(),slot.previous.get()})
            {
                if (!item || std::find(seen.begin(),seen.end(),item)!=seen.end()) continue;
                seen[count++]=item;
                total+=uint64_t(item->size.x)*item->size.y*16u;
            }
        return total;
    }
};

VansVolumeScreen::VansVolumeScreen()=default;
VansVolumeScreen::~VansVolumeScreen()=default;

void VansVolumeScreen::Prepare(VansVKDevice& device,uint32_t index,const VansSparseVolumeQuality& q,
    bool direct,bool continuous,float voxelFootprint,VansVolumeDiagnostics& stats)
{
    const glm::uvec2 full(device.GetRenderWidth(),device.GetRenderHeight());
    const bool enabled=direct && q.resolution!=VansVolumeResolution::Ultra && full.x && full.y;
    stats.screenWidth=direct ? full.x : 0;
    stats.screenHeight=direct ? full.y : 0;
    if (!enabled && !m_State) return;
    if (!m_State) m_State=std::make_unique<State>();
    auto& s=*m_State;
    auto& slot=s.slots.at(index);
    slot.active=false;
    s.recorded=false;
    s.pending={};
    // Only this frame slot is retired. Pin prior inputs through its next fence,
    // including across quality switches, resize and failed submissions.
    auto last=std::move(s.last);
    if (!enabled)
    {
        slot={};
        stats.screenBytes=s.Bytes();
        return;
    }
    glm::uvec2 size(q.Scaled(full.x),q.Scaled(full.y));
    const auto& view=device.GetCurrentRenderViewSnapshot();
    auto& next=s.pending;
    next.camera=view.cameraIdentity;
    next.cut=view.cameraCutSerial;
    next.frame=device.GetCurrentFrameContext().frameNumber;
    next.full=full;
    next.quality=q;
    // Keep at least eight samples per voxel diagonal on entry, seven on
    // exit. The stricter contrast bound still sends sharp edges to full rate.
    const bool keep=last.adaptive && last.camera==next.camera && last.cut==next.cut && last.full==full;
    next.adaptive=voxelFootprint<=(keep ? 1.f/7.f : 1.f/8.f);
    if (next.adaptive) size=(size+1u)/2u;
    const bool temporal=q.temporalReconstruction && q.historyWeight>0;
    bool reuse=temporal && continuous && last.image && last.full==full && last.image->size==size &&
        last.camera==next.camera && last.cut==next.cut && last.frame+1==next.frame &&
        last.quality.resolution==q.resolution && last.quality.shadowStepVoxels==q.shadowStepVoxels &&
        view.historyReset==VansRenderViewHistoryReset::None;
    if (temporal)
    {
        const auto& volumes=device.GetCurrentRenderSceneSnapshot().volumes;
        for (size_t i=0;i<std::min(volumes.size(),next.instances.size());++i)
        {
            next.instances[i]=volumes[i].instance;
            next.transforms[i]=volumes[i].localToWorld;
        }
        reuse=reuse && last.instances==next.instances && last.transforms==next.transforms;
        // Two independently integrated frames, never feed reconstructed pixels back.
        constexpr glm::vec2 pattern[]={{-.1875f,-.0625f},{.1875f,.0625f},{-.0625f,.1875f},{.0625f,-.1875f}};
        if (reuse) next.offset=pattern[next.frame%4];
    }
    if (reuse && slot.current==last.image) slot.current.swap(slot.previous);
    slot.previous=reuse ? last.image : nullptr;
    if (!slot.current || slot.current->size!=size)
    {
        slot.current=std::make_shared<Surface>();
        if (!slot.current->Create(device.GetLogicDevice(),size))
        {
            slot.current.reset();
            slot.previous.reset();
            stats.screenBytes=s.Bytes();
            VANS_LOG_WARN("[SVT] Intermediate images unavailable, using full resolution.");
            return;
        }
    }
    if (!s.layout && !VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
        {0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
        },s.layout,s.sets,static_cast<uint32_t>(s.slots.size())))
        throw std::runtime_error("SVT screen descriptors unavailable");
    auto& prior=reuse ? *slot.previous : *slot.current;
    auto* manager=VansVKDescriptorManager::GetInstance();
    manager->BeginDescriptorUpdate();
    uint32_t binding=0;
    for (auto* image:{&slot.current->transport,&slot.current->depth,&prior.transport,&prior.depth})
        manager->WriteImageDescriptor(s.sets.at(index),binding++,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE,image->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    manager->CommitDescriptorUpdates();
    slot.push.offsets=glm::vec4(next.offset,last.offset);
    slot.push.settings={next.adaptive ? .5f*q.edgeThreshold : q.edgeThreshold,
        reuse?q.historyWeight:0.f,float(full.x),float(full.y)};
    slot.active=true;
    if (temporal && !stats.held && !stats.missing) next.image=slot.current;
    stats.historyUsed=reuse;
    stats.screenWidth=size.x;
    stats.screenHeight=size.y;
    stats.screenBytes=s.Bytes();
}

bool VansVolumeScreen::Record(VansVKCommandBuffer& cmd,const VansScene& scene,uint32_t index,
    VkDescriptorSetLayout layout,VkDescriptorSet background)
{
    if (!m_State || !m_State->slots.at(index).active) return false;
    auto& s=*m_State;
    auto& slot=s.slots[index];
    const auto dispatch=[&](const char* name,glm::uvec2 size)
    {
        auto* shader=VansShaderManager::Get().FindComputeShader(name);
        if (!shader) throw std::runtime_error("SVT screen shader unavailable");
        cmd.EnsureComputeShader(*shader,{scene.GetGlobalDescriptorSetLayout(),layout,s.layout});
        cmd.DispatchCompute(*shader,(size.x+7u)/8u,(size.y+7u)/8u,1u,
            {scene.GetGlobalDescriptorSet(),background,s.sets.at(index)},&slot.push,sizeof(slot.push));
    };
    {
        VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(),"SVT Integrate");
        slot.current->Barrier(cmd,true);
        dispatch("VolumeScreenIntegrate",slot.current->size);
        slot.current->Barrier(cmd,false);
    }
    {
        VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(),"SVT Reconstruct");
        dispatch("VolumeScreenResolve",s.pending.full);
    }
    s.recorded=true;
    return true;
}

void VansVolumeScreen::Resolve(bool submitted)
{
    if (!m_State) return;
    auto& s=*m_State;
    // PrepareRenderingFrame also calls Resolve(NotSubmitted) to clean up an
    // abandoned recording. With no pending dispatch this is a no-op.
    if (!s.recorded) return;
    if (submitted) s.last=std::move(s.pending);
    else s.last={};
    s.pending={};
    s.recorded=false;
}
}
