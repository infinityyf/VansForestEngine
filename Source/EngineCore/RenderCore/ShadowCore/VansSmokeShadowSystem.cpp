#include "VansSmokeShadowSystem.h"
#include "../AtmosphereCore/VansNearMediaSystem.h"
#include "../VansScene.h"
#include "../Particles/VansParticleRenderSystem.h"
#include "../VansRenderFrame.h"
#include "../VolumeCore/VansSmokeLod.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
struct alignas(16) SmokeView
{
    glm::vec4 originRange;
    glm::vec4 forwardTan; // w=0 为正交投影，其余为半视角的正切
    glm::vec4 rightExtent;
    glm::vec4 up;
    glm::uvec4 tile; // xy 起点，z 分辨率，w 对应灯型的缓冲下标
};
struct alignas(16) SmokeFrame
{
    glm::uvec4 counts{}; // 主光数、点光数、聚光数、总视图数
    glm::vec4 camera{};
    SmokeView views[LIGHT_SMOKE_MAX_VIEWS]{};
};
static_assert(sizeof(SmokeView)==80 && offsetof(SmokeFrame,views)==32);
struct Draw
{
    glm::uvec4 source; // 实例起始字、实例数、是否混帧、是否清零
    glm::vec4 optics; // 浓度、过滤宽度、淡出起止
};
static_assert(sizeof(Draw)==32);

SmokeView MakeView(glm::vec3 origin,float depth,glm::vec3 forward,float tangent,float extent)
{
    const auto axis = std::abs(forward.y) < .999f ? glm::vec3(0,1,0) : glm::vec3(0,0,1);
    const auto right = glm::normalize(glm::cross(forward,axis));
    return {{origin,depth},{forward,tangent},{right,extent},{glm::cross(right,forward),0.f},{}};
}

using PreviousLights = std::array<uint32_t,LIGHT_SMOKE_MAX_POINTS+LIGHT_SMOKE_MAX_SPOTS>;
void SelectViews(SmokeFrame& frame,const VansRenderSceneFrameSnapshot& scene,
    const std::vector<VansPunctualShadowGPU>& metadata,const VansSmokeShadowQuality& q,
    PreviousLights& previous, const std::vector<const VansParticleDrawItem*>& casters,
    const std::vector<VansMediumCaster>& media)
{
    const auto camera = glm::vec3(frame.camera);
    const auto& lights = scene.light;
    if (!lights.directionalLights.empty())
    {
        const auto& sun = lights.directionalLights.front();
        if (sun.m_Intensity>0 && glm::length(sun.m_Direction)>1.e-6f)
        {
            const float extent=q.coverageMeters*.5f;
            const float pitch=q.coverageMeters/q.mainResolution;
            auto& v=frame.views[0];
            const auto direction=glm::normalize(-sun.m_Direction);
            v=MakeView({},q.coverageMeters*2.f,direction,0.f,extent);
            // 将接收范围贴合世界纹素格，镜头绕行时灯光基不会旋转。
            const auto x=glm::vec3(v.rightExtent), y=glm::vec3(v.up);
            const auto center = x*std::round(glm::dot(x,camera)/pitch)*pitch +
                y*std::round(glm::dot(y,camera)/pitch)*pitch + direction*glm::dot(direction,camera);
            v.originRange=glm::vec4(center-direction*q.coverageMeters,q.coverageMeters*2.f);
            v.tile={0,0,q.mainResolution,0};
            frame.counts.x=frame.counts.w=1;
        }
    }
    struct Candidate { const VansPunctualShadowLightInput* input; float score; };
    std::vector<Candidate> candidates;
    for (const auto& light:scene.punctualShadow.lights)
    {
        const auto point=light.type==VansPunctualShadowLightType::Point;
        const auto index=light.gpuLightIndex;
        if ((point ? index>=lights.pointLights.size() : index>=lights.spotLights.size()) ||
            (!point && light.type!=VansPunctualShadowLightType::Spot) ||
            light.radius<=.001f || light.intensity<=0 || !light.settings.affectsVolumetricFog ||
            (!point && glm::length(light.direction)<1.e-6f)) continue;
        const auto meta=point ? lights.pointLights[index].m_ShadowMetaIndex : lights.spotLights[index].m_ShadowMetaIndex;
        constexpr uint32_t mask=VansShadowGPU_HasAtlas|VansShadowGPU_AffectsFog;
        if (meta>=metadata.size() || (metadata[meta].flags&mask)!=mask) continue;
        // GPU 表达式可任意改变位置。没有保守包围体时留给灯光射线精确裁剪。
        bool intersects=false;
        for (const auto* caster:casters)
        {
            if (caster->instanceBuffer || glm::distance(caster->center,light.position)<=light.radius+caster->casterRadius)
            { intersects=true;break; }
        }
        if (!intersects) for (const auto& m:media)
        {
            if (glm::distance(glm::vec3(m.bounds),light.position)<=light.radius+m.bounds.w)
            { intersects=true;break; }
        }
        if (!intersects) continue;
        const auto delta=light.position-camera;
        float score=light.intensity*light.radius*light.radius/std::max(glm::dot(delta,delta),.01f);
        if (std::find(previous.begin(),previous.end(),light.stableLightId)!=previous.end()) score*=1.2f;
        candidates.push_back({&light,score});
    }
    std::sort(candidates.begin(),candidates.end(),[](auto a,auto b){
        return a.score!=b.score ? a.score>b.score : a.input->stableLightId<b.input->stableLightId;
    });
    previous.fill(0);
    const glm::vec3 axes[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for (bool point:{true,false})
    {
        for (const auto& candidate:candidates)
        {
            const auto& light=*candidate.input;
            if (point!=(light.type==VansPunctualShadowLightType::Point)) continue;
            if (point ? frame.counts.y>=q.pointLights : frame.counts.z>=q.spotLights) break;
            previous[frame.counts.y+frame.counts.z]=light.stableLightId;
            if (point) ++frame.counts.y; else ++frame.counts.z;
            const auto tangent=point ? 1.f : std::tan(glm::clamp(light.outerConeRadians,.001f,1.562f));
            for (unsigned face=0;face<(point?6u:1u);++face)
            {
                auto& v=frame.views[frame.counts.w++];
                v=MakeView(light.position,light.radius,point ? axes[face] : glm::normalize(-light.direction),tangent,0.f);
                v.tile.w=light.gpuLightIndex;
            }
        }
    }
}

// Use the whole light sphere, not the caster alone. A shadow can be much
// larger than its source. All faces of a light use one stable resolution.
uint32_t PackLocalViews(SmokeFrame& frame,const VansSmokeShadowQuality& q,
    const VansRenderViewSnapshot& camera,glm::vec2 viewport,uint32_t previous)
{
    const auto worldToClip=camera.projection*camera.view;
    float pixels=0.f;
    for (uint32_t i=frame.counts.x;i<frame.counts.w;++i)
    {
        const auto sphere=frame.views[i].originRange;
        pixels=std::max(pixels,2.f*sphere.w*SmokeLod::PixelsPerMeter(worldToClip,viewport,sphere));
    }
    const auto side=SmokeLod::LocalResolution(q.localResolution,pixels,previous);
    const auto cols=q.mainResolution/side;
    for (uint32_t i=frame.counts.x;i<frame.counts.w;++i)
    {
        const auto tile=i-frame.counts.x;
        auto& pos=frame.views[i].tile;
        pos={tile%cols*side,q.mainResolution+tile/cols*side,side,pos.w};
    }
    return side;
}
}

struct VansSmokeShadowSystem::State
{
    VkDevice device=VK_NULL_HANDLE;
    VansComputeShader* shader=nullptr;
    VansComputeShader* mediumShader=nullptr;
    PreviousLights previous{};
    uint32_t localSide=0;
    uint64_t sceneEpoch=0;
    struct Slot
    {
        VansVKBuffer params;
        VansVKBuffer media;
        VkDescriptorSet global=VK_NULL_HANDLE, fields=VK_NULL_HANDLE;
        uint32_t mediumCount=0;
        uint32_t activeHeight=0;
        VansVKImage atlas;
        VkDescriptorSetLayout layout=VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> sets;
        std::vector<Draw> draws;
        SmokeFrame frame;
        uint32_t idle=0,oversized=0;
        void DropMaps(VkDevice device)
        {
            if (!sets.empty()) VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(sets);
            sets.clear();
            if (layout) VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);
            layout=VK_NULL_HANDLE;
            if (atlas.HasResources()) atlas.DestroyVulkanImage(device);
            if (media.GetNativeBuffer()) media.DestroyVulkanBuffer(device);
        }
    };
    std::array<Slot,VansCommandRecordingConfig::MaximumFramesInFlight> slots;
    std::vector<const VansParticleDrawItem*> casters;
    std::vector<VansMediumCaster> media;

    ~State()
    {
        for (auto& slot:slots)
        {
            slot.DropMaps(device);
            if (slot.params.GetNativeBuffer()) slot.params.DestroyVulkanBuffer(device);
        }
    }
};

VansSmokeShadowSystem::VansSmokeShadowSystem()=default;
VansSmokeShadowSystem::~VansSmokeShadowSystem()=default;
void VansSmokeShadowSystem::ReleaseAtIdle() { m_State.reset(); }

void VansSmokeShadowSystem::Prepare(VansVKDevice& device,const VansSmokeShadowQuality& q,
    const VansRenderViewSnapshot& camera,const VansRenderSceneFrameSnapshot& scene,
    const std::vector<VansPunctualShadowGPU>& shadows,const VansScene& owner,
    const std::vector<VansMediumCaster>& volumes,uint32_t index)
{
    VANS_PROFILE_SCOPE("Smoke::PrepareShadows",Vans::ProfileCategory::RenderPrepare);
    const auto global=owner.GetGlobalDescriptorSet();
    const auto& particles=owner.GetPreparedParticles();
    const bool active=q.enabled && device.GetEffectiveRenderMode()==VansRenderMode::Raster;
    const auto* nearMedia=active ? owner.GetNearMediaSystem() : nullptr;
    if (!m_State) m_State=std::make_unique<State>();
    auto& state=*m_State;
    auto& media=state.media;
    media.clear();
    if (nearMedia)
    {
        media=nearMedia->MediumCasters();
        media.insert(media.end(),volumes.begin(),volumes.end());
    }
    state.device=device.GetLogicDevice();
    if (state.sceneEpoch!=scene.sceneEpoch)
    {
        state.previous.fill(0);
        state.localSide=0;
        state.sceneEpoch=scene.sceneEpoch;
    }
    auto& slot=state.slots.at(index);
    if (!slot.params.GetNativeBuffer() && (!slot.params.CreatVulkanBuffer(state.device,sizeof(SmokeFrame),
        VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) || !slot.params.PersistentMap()))
        throw std::runtime_error("Could not create smoke view buffer");
    slot.draws.clear();
    slot.frame={};
    slot.mediumCount=static_cast<uint32_t>(media.size());
    slot.frame.camera=glm::vec4(camera.position,media.empty()?0.f:1.f);
    state.casters.clear();
    if (active)
        for (const auto& item:particles.DrawItems())
            if (item.material && item.material->SmokeCaster() && item.instanceCount &&
                (item.instanceBuffer || particles.UploadBuffer())) state.casters.push_back(&item);
    if (!state.casters.empty() || !media.empty())
        SelectViews(slot.frame,scene,shadows,q,state.previous,state.casters,media);

    if (slot.frame.counts.w)
    {
        slot.idle=0;
        const glm::vec2 viewport(std::max(device.GetRenderWidth(),camera.viewportWidth),
                                 std::max(device.GetRenderHeight(),camera.viewportHeight));
        state.localSide=PackLocalViews(slot.frame,q,camera,viewport,state.localSide);
        const auto across=q.mainResolution/state.localSide;
        const auto tiles=slot.frame.counts.y*6+slot.frame.counts.z;
        const VkExtent3D extent{q.mainResolution,q.mainResolution+(tiles+across-1)/across*state.localSide,1};
        slot.activeHeight=extent.height;
        if (slot.atlas.HasResources())
        {
            const auto size=slot.atlas.GetImageDimension();
            slot.oversized=size.height>extent.height ? slot.oversized+1u : 0u;
            if (size.width!=extent.width || size.height<extent.height || slot.oversized>=60u)
            {
                slot.DropMaps(state.device);
                slot.oversized=0;
            }
        }
        if (!slot.atlas.HasResources())
        {
            if (!slot.atlas.CreateVulkanImage(state.device,extent,VK_FORMAT_R32G32B32A32_SFLOAT,1,2,
                VK_IMAGE_TYPE_2D,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            {
                slot.DropMaps(state.device);
                VANS_LOG_WARN("[Smoke] Shadow atlas unavailable, keeping geometric shadows.");
                slot.frame.counts={};
            }
            else slot.atlas.SetAllocationDiagnosticName("Smoke/LightMoments");
        }
    }
    if (slot.frame.counts.w)
    {
        const uint32_t count=static_cast<uint32_t>(state.casters.size())+(media.empty()?0u:1u);
        if (slot.sets.size()<count)
        {
            if (!slot.sets.empty()) VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(slot.sets);
            slot.sets.clear();
            if (slot.layout) VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(slot.layout);
            slot.layout=VK_NULL_HANDLE;
            if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
                {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
            },slot.layout,slot.sets,count)) throw std::runtime_error("Smoke shadow descriptors unavailable");
        }
        if (!state.casters.empty())
        {
            state.shader=VansShaderManager::Get().FindComputeShader("SmokeMoments");
            if (!state.shader || !state.shader->GetComputePipeline(state.device,{slot.layout}))
                throw std::runtime_error("Smoke moment shader unavailable");
        }
        if (!media.empty())
        {
            slot.global=global;
            slot.fields=nearMedia->FieldSet(index);
            state.mediumShader=VansShaderManager::Get().FindComputeShader("SmokeMediumMoments");
            if (!state.mediumShader || !state.mediumShader->GetComputePipeline(state.device,
                {owner.GetGlobalDescriptorSetLayout(),nearMedia->FieldLayout(),slot.layout}))
                throw std::runtime_error("Smoke medium moment shader unavailable");
            const size_t bytes=media.size()*sizeof(VansMediumCaster);
            if (!slot.media.GetNativeBuffer() || bytes>slot.media.GetBufferSize())
            {
                if (slot.media.GetNativeBuffer()) slot.media.DestroyVulkanBuffer(state.device);
                const auto capacity=(bytes+4095u)&~size_t(4095u);
                if (!slot.media.CreatVulkanBuffer(state.device,capacity,VK_FORMAT_UNDEFINED,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) || !slot.media.PersistentMap())
                    throw std::runtime_error("Smoke medium caster buffer unavailable");
            }
            slot.media.UpdateMapped(media.data(),0,bytes);
        }
    }
    else if (slot.atlas.HasResources() && slot.atlas.GetImageDimension().width>1 &&
        (slot.atlas.GetImageLayout()==VK_IMAGE_LAYOUT_UNDEFINED || ++slot.idle>120))
        slot.DropMaps(state.device);

    // 即使当前帧没有遮挡体，接收端也会引用矩图的描述符。空闲帧槽只保留两层零值纹理。
    if (!slot.atlas.HasResources())
    {
        if (!slot.atlas.CreateVulkanImage(state.device,{1,1,1},VK_FORMAT_R8G8B8A8_UNORM,1,2,
            VK_IMAGE_TYPE_2D,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            throw std::runtime_error("Could not create empty smoke moments");
        slot.atlas.SetAllocationDiagnosticName("Smoke/EmptyMoments");
    }

    auto* manager=VansVKDescriptorManager::GetInstance();
    slot.params.UpdateMapped(&slot.frame,0,sizeof(slot.frame));
    const VkDescriptorBufferInfo params{slot.params.GetNativeBuffer(),0,sizeof(slot.frame)};
    manager->BeginDescriptorUpdate();
    manager->WriteBufferDescriptor(global,GLOBAL_BINDING_SMOKE_VIEWS,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{params});
    const auto atlas=slot.atlas.GetImageView();
    manager->WriteImageDescriptor(global,GLOBAL_BINDING_SMOKE_MOMENTS,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{slot.atlas.GetSampler(),atlas,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    if (slot.frame.counts.w)
    {
        for (const auto* item:state.casters)
        {
            const auto set=slot.sets[slot.draws.size()];
            const auto& src=*item->material->SmokeCaster();
            const auto base=(item->instanceBuffer ? item->casterOffset : item->instanceOffset)/sizeof(float);
            const auto buffer=item->instanceBuffer ? item->instanceBuffer : particles.UploadBuffer();
            manager->WriteBufferDescriptor(set,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{params});
            manager->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,atlas,VK_IMAGE_LAYOUT_GENERAL}});
            manager->WriteImageDescriptor(set,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{item->material->SmokeCoverage()});
            manager->WriteBufferDescriptor(set,3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{buffer,0,VK_WHOLE_SIZE}});
            slot.draws.push_back({{uint32_t(base),item->instanceCount,src.m_BlendFrames?1u:0u,slot.draws.empty()?1u:0u},
                {src.m_ShadowDensity,src.m_ShadowSoftness,src.m_ShadowFadeStartMeters,src.m_ShadowFadeEndMeters}});
        }
        if (!media.empty())
        {
            const auto set=slot.sets[slot.draws.size()];
            manager->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{{VK_NULL_HANDLE,atlas,VK_IMAGE_LAYOUT_GENERAL}});
            manager->WriteBufferDescriptor(set,3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{slot.media.GetNativeBuffer(),0,VK_WHOLE_SIZE}});
            slot.draws.push_back({{0,slot.mediumCount,0,slot.draws.empty()?1u:0u},{}});
        }
    }
    manager->CommitDescriptorUpdates();
    state.casters.clear();
}

void VansSmokeShadowSystem::DiscardFrame(uint32_t index)
{
    // 录制不等于提交。槽位退役后不能沿用被取消的布局迁移。
    if (m_State) m_State->slots.at(index).atlas.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
}

void VansSmokeShadowSystem::Record(VansVKCommandBuffer& command,uint32_t index)
{
    if (!m_State) return;
    auto& slot=m_State->slots.at(index);
    auto& image=slot.atlas;
    if (slot.draws.empty() && image.GetImageLayout()==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return;
    const auto transition=[&](VkImageLayout from,VkImageLayout to,VkPipelineStageFlags producer,
        VkPipelineStageFlags consumer,VkAccessFlags src,VkAccessFlags dst)
    {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.image=image.GetImage();
        barrier.oldLayout=from;
        barrier.newLayout=to;
        barrier.srcAccessMask=src;
        barrier.dstAccessMask=dst;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,2};
        command.PipelineBarrier(producer,consumer,{},{},{barrier});
    };
    constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (slot.draws.empty())
    {
        transition(VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        command.ClearColorImage(image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VkClearColorValue{},2u,1u);
        transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,compute|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return;
    }
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Smoke Moments");
    transition(VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        compute,0,VK_ACCESS_SHADER_WRITE_BIT);
    for (size_t i=0;i<slot.draws.size();++i)
    {
        if (i) transition(VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,compute,compute,
            VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        const auto dims=image.GetImageDimension();
        if (slot.mediumCount && i+1==slot.draws.size())
            command.DispatchCompute(*m_State->mediumShader,dims.width/8,slot.activeHeight/8,1,
                {slot.global,slot.fields,slot.sets[i]},&slot.draws[i],sizeof(Draw));
        else
            command.DispatchCompute(*m_State->shader,dims.width/8,slot.activeHeight/8,1,
                {slot.sets[i]},&slot.draws[i],sizeof(Draw));
    }
    transition(VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,compute,
        compute|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
}
