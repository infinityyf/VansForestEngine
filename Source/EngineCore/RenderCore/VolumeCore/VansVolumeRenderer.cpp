#include "VansVolumeRenderer.h"
#include "VansVolumeScreen.h"
#include "VansVolumeStream.h"
#include "VansSmokeLod.h"
#include "../VansRenderFrame.h"
#include "../VansRenderSceneSnapshot.h"
#include "../AtmosphereCore/VansNearMediaSystem.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <unordered_map>

namespace VansGraphics
{
namespace
{
struct alignas(16) VolumeGPU
{
    glm::mat4 toLocal, toWorld;
    glm::vec4 albedoExtinction, emissionPower;
    glm::vec4 optics; // interpolation, g, world step in voxels, cast
    glm::uvec4 grid; // xyz fine extent, w inject into NearMedia
    glm::uvec4 links; // xy pool indices, zw page offsets or UINT_MAX
    glm::vec4 lower,upper; // xyz union of both frames in local coordinates, lower.w shadow stride
};
struct alignas(16) VolumeTable
{
    glm::uvec4 counts{}; // all, injected, directly marched, lighting grid side
    VolumeGPU items[VOLUME_MAX_INSTANCES]{};
};
static_assert(sizeof(VolumeGPU)==240 && sizeof(VolumeTable)==16+VOLUME_MAX_INSTANCES*240);

// Largest diagonal of a quarter-resolution pixel in voxel coordinates at
// the back of the entire clip. Use the same bound for High and Medium so
// High never samples more sparsely than Medium. Animated brick bounds would
// cause the sampling rate to change as individual wisps appear and vanish.
float InteriorVoxelFootprint(const VolumeTable& table,const VansRenderViewSnapshot& camera,glm::uvec2 full)
{
    if (table.counts.x!=1u || table.counts.z!=1u || !full.x || !full.y) return 1.f;
    const auto& v=table.items[0];
    const auto eye=glm::vec3(v.toLocal*glm::vec4(camera.position,1.f));
    if (glm::any(glm::greaterThanEqual(glm::abs(eye),glm::vec3(.5f))) ||
        glm::any(glm::notEqual(glm::vec3(v.emissionPower),glm::vec3(0.f)))) return 1.f;
    const auto& p=camera.projection;
    if (std::abs(p[2][3])!=1.f || p[3][3]!=0.f || p[0][1]!=0.f || p[1][0]!=0.f ||
        p[0][0]==0.f || p[1][1]==0.f) return 1.f;
    const auto depth=glm::transpose(p*camera.view*v.toWorld)[3];
    const float farW=depth.w+.5f*(std::abs(depth.x)+std::abs(depth.y)+std::abs(depth.z));
    const auto toLocal=glm::mat3(v.toLocal)*glm::transpose(glm::mat3(camera.view));
    const auto scale=glm::vec3(v.grid)*(8.f*farW);
    const auto dx=scale*toLocal[0]/(p[0][0]*full.x);
    const auto dy=scale*toLocal[1]/(p[1][1]*full.y);
    return std::max(glm::length(dx+dy),glm::length(dx-dy));
}

void EnsureBuffer(VkDevice device,VansVKBuffer& buffer,VkDeviceSize size,VkBufferUsageFlags usage)
{
    if (buffer.GetNativeBuffer() && buffer.GetBufferSize()>=size) return;
    if (buffer.GetNativeBuffer()) buffer.DestroyVulkanBuffer(device);
    if (!buffer.CreatVulkanBuffer(device,(size+4095u)&~VkDeviceSize(4095u),VK_FORMAT_UNDEFINED,usage,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) || !buffer.PersistentMap())
        throw std::runtime_error("SVT: frame buffer allocation failed");
}

struct Pool
{
    VkDevice device{};
    VansVKImage image;
    std::shared_ptr<const VansVolumePayload> data;
    bool accepted=false;
    ~Pool() { if (image.HasResources()) image.DestroyVulkanImage(device); }
};
struct Upload
{
    std::shared_ptr<Pool> pool;
    VkDeviceSize offset;
};
struct Track
{
    std::unique_ptr<VansVolumeStream> stream;
    uint64_t epoch=0;
};
struct LastPair
{
    std::shared_ptr<const Vans::VansContentLocator> source;
    VansVolumePair pair;
    uint64_t touched=0;
    bool distant=false;
};

glm::vec4 VolumeBounds(const glm::mat4& transform)
{
    float radius=0;
    for (int j=0;j<8;++j)
    {
        const auto corner=glm::vec3(j&1,(j>>1)&1,j>>2)-.5f;
        radius=std::max(radius,glm::length(glm::mat3(transform)*corner));
    }
    return {glm::vec3(transform[3]),radius};
}

bool MayCastShadow(glm::vec4 sphere,const VansSmokeShadowQuality& q,
    const VansRenderViewSnapshot& camera,const VansRenderSceneFrameSnapshot& scene)
{
    if (!q.enabled) return false;
    const auto center=glm::vec3(sphere);
    // Main volume covers +/- coverage in depth and half coverage laterally.
    // Enclose the snapped box, including the half-texel displacement.
    if (!scene.light.directionalLights.empty() &&
        glm::distance(center,camera.position)<=1.25f*q.coverageMeters+sphere.w) return true;
    for (const auto& light:scene.punctualShadow.lights)
    {
        if (!light.settings.affectsVolumetricFog || light.intensity<=0) continue;
        if ((light.type==VansPunctualShadowLightType::Point && q.pointLights) ||
            (light.type==VansPunctualShadowLightType::Spot && q.spotLights))
            if (glm::distance(center,light.position)<=light.radius+sphere.w) return true;
    }
    return false;
}
}

struct VansVolumeRenderer::State
{
    struct Slot
    {
        VansVKBuffer params,stage;
        VansVKImage light;
        std::vector<Upload> uploads;
        std::vector<std::shared_ptr<Pool>> leases;
        uint32_t count=0, idle=0,lightSide=0,oversized=0;
        bool recorded=false;
        void Drop(VkDevice device)
        {
            leases.clear();
            uploads.clear();
            if (light.HasResources()) light.DestroyVulkanImage(device);
            if (stage.GetNativeBuffer()) stage.DestroyVulkanBuffer(device);
        }
    };
    std::array<Slot,VansCommandRecordingConfig::MaximumFramesInFlight> slots;
    VkDevice device{};
    VansVKDevice* owner=nullptr;
    std::shared_ptr<Vans::VansAsyncIO> io;
    Vans::VansIOQuota quota;
    std::shared_ptr<std::atomic_size_t> budget=std::make_shared<std::atomic_size_t>(0);
    std::unordered_map<const Vans::VansContentLocator*,Track> tracks;
    std::unordered_map<uint64_t,LastPair> last;
    std::unordered_map<const VansVolumePayload*,std::weak_ptr<Pool>> resident;
    uint64_t epoch=0,sceneEpoch=0;
    VansVolumeDiagnostics stats;
    VansVolumeScreen screen;
    std::vector<VansMediumCaster> casters;
    std::vector<uint32_t> pages;

    ~State()
    {
        for (auto& slot:slots)
        {
            slot.Drop(device);
            if (slot.params.GetNativeBuffer()) slot.params.DestroyVulkanBuffer(device);
        }
    }

    std::shared_ptr<Pool> Acquire(const std::shared_ptr<const VansVolumePayload>& payload)
    {
        auto& ref=resident[payload.get()];
        if (auto found=ref.lock()) return found;
        auto result=std::make_shared<Pool>();
        result->device=device;
        result->data=payload;
        const auto d=payload->dimensions;
        if (!result->image.CreateVulkanImage(device,{d.x,d.y,d.z},VK_FORMAT_R8G8_UNORM,1,1,VK_IMAGE_TYPE_3D,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_SAMPLE_COUNT_1_BIT,
            false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE)) return {};
        result->image.SetAllocationDiagnosticName("SVT/BrickPool");
        ref=result;
        return result;
    }

    void Publish(const VansVolumeFrame& v,const VansVolumePair& pair,Slot& slot,VolumeTable& table,
        glm::vec4 bounds,bool casts,bool distant,float shadowStep)
    {
        auto a=Acquire(pair.a),b=Acquire(pair.b);
        if (!a || !b) { ++stats.missing;return; }
        const auto& cfg=v.settings;
        auto& out=table.items[table.counts.x];
        out.toWorld=v.localToWorld;
        out.toLocal=glm::inverse(out.toWorld);
        out.albedoExtinction={cfg.albedo[0],cfg.albedo[1],cfg.albedo[2],cfg.extinctionPerMeter};
        out.emissionPower={cfg.emission[0],cfg.emission[1],cfg.emission[2],cfg.emissionPower};
        out.optics={pair.fraction,cfg.anisotropy,cfg.stepVoxels,cfg.castSmokeShadow?1.f:0.f};
        out.grid={pair.extent,cfg.nearMedia?1u:0u};
        out.lower={pair.lower,shadowStep>0.f?shadowStep:cfg.stepVoxels};
        out.upper={pair.upper,0.f};
        if (cfg.nearMedia) ++table.counts.y; else ++table.counts.z;
        for (uint32_t i=0;i<2;++i)
        {
            const auto& pool=i?b:a;
            const auto& data=*pool->data;
            out.links[i]=uint32_t(slot.leases.size());
            out.links[i+2]=pair.coarse ? UINT32_MAX : uint32_t(pages.size());
            pages.insert(pages.end(),data.pages.begin(),data.pages.end());
            if (!pool->accepted && std::find(slot.leases.begin(),slot.leases.end(),pool)==slot.leases.end())
            {
                const auto offset=(stats.uploadBytes+255u)&~uint64_t(255u);
                slot.uploads.push_back({pool,offset});
                stats.uploadBytes=offset+data.texels.size();
            }
            slot.leases.push_back(pool);
        }
        if (casts) casters.push_back({bounds,{},{},{2u,table.counts.x,0u,0u}});
        if (distant) ++stats.distant;
        if (!cfg.nearMedia)
            table.counts.w=std::max(table.counts.w,distant ? VOLUME_LIGHT_SIZE/2u : uint32_t(VOLUME_LIGHT_SIZE));
        if (!table.counts.x)
        {
            stats.firstFrame=pair.frame;
            stats.nextFrame=pair.next;
            stats.fraction=pair.fraction;
        }
        ++table.counts.x;
        if (pair.coarse) ++stats.coarse;else ++stats.fine;
    }
};
VansVolumeRenderer::VansVolumeRenderer()=default;
VansVolumeRenderer::~VansVolumeRenderer()=default;
void VansVolumeRenderer::ReleaseAtIdle() {m_State.reset();}
VansVolumeDiagnostics VansVolumeRenderer::Diagnostics() const
{
    return m_State?m_State->stats:VansVolumeDiagnostics{};
}
const std::vector<VansMediumCaster>& VansVolumeRenderer::Casters() const
{
    static const std::vector<VansMediumCaster> empty;
    return m_State?m_State->casters:empty;
}

void VansVolumeRenderer::Prepare(VansVKDevice& device,const VansScene& scene,
    const VansRenderStartupResources& resources,std::shared_ptr<Vans::VansAsyncIO> io,uint32_t index)
{
    VANS_PROFILE_SCOPE("Volume::Prepare",Vans::ProfileCategory::RenderPrepare);
    if (!m_State) m_State=std::make_unique<State>();
    auto& s=*m_State;
    s.device=device.GetLogicDevice();
    s.owner=&device;
    const auto& snapshot=device.GetCurrentRenderSceneSnapshot();
    bool continuous=s.io==io && s.sceneEpoch==snapshot.sceneEpoch && s.last.size()==snapshot.volumes.size();
    if (s.io!=io || s.sceneEpoch!=snapshot.sceneEpoch)
    {
        s.tracks.clear();
        s.last.clear();
        s.sceneEpoch=snapshot.sceneEpoch;
        s.io=std::move(io);
        if (s.io) s.quota=s.io->CreateQuota({6,8,8u<<20});
    }
    auto& slot=s.slots.at(index);
    slot.recorded=false;
    slot.uploads.clear();
    // Retain the previous lease until new descriptors are acquired even in single-buffer mode.
    auto retired=std::move(slot.leases);
    slot.leases.clear();
    s.pages.clear();
    s.casters.clear();
    s.stats={};
    ++s.epoch;
    for (auto it=s.resident.begin();it!=s.resident.end();)
        if (it->second.expired()) it=s.resident.erase(it); else ++it;
    VolumeTable table{};
    VansVolumeStreamStats ioStats;
    if (s.io && device.GetEffectiveRenderMode()==VansRenderMode::Raster && scene.GetNearMediaSystem())
    {
        const auto& camera=device.GetCurrentRenderViewSnapshot();
        const auto worldToClip=camera.projection*camera.view;
        const glm::vec2 viewport(std::max(device.GetRenderWidth(),camera.viewportWidth),
                                 std::max(device.GetRenderHeight(),camera.viewportHeight));
        for (const auto& v:snapshot.volumes)
        {
            if (table.counts.x==VOLUME_MAX_INSTANCES) { ++s.stats.missing; continue; }
            auto& track=s.tracks[v.source.get()];
            if (!track.stream)
                track.stream=std::make_unique<VansVolumeStream>(*s.io,s.quota,v.source,s.budget);
            if (track.epoch!=s.epoch)
            {
                track.stream->Begin(s.epoch,ioStats);
                track.epoch=s.epoch;
            }
            auto& previous=s.last[v.instance];
            const auto bounds=VolumeBounds(v.localToWorld);
            const bool casts=v.settings.castSmokeShadow && v.settings.extinctionPerMeter>0 &&
                MayCastShadow(bounds,resources.smokeShadows,camera,snapshot);
            // A small on-screen plume can still cast a large nearby shadow.
            // Never treat a transient I/O fallback as a chosen LOD.
            const bool wasDistant=previous.source==v.source && previous.distant;
            const auto ppm=SmokeLod::PixelsPerMeter(worldToClip,viewport,bounds);
            // A high-resolution source may resolve to many screen pixels even
            // when every voxel is subpixel. Protect the 16-wide light grid too.
            const bool distant=!v.settings.nearMedia && !casts &&
                2.f*bounds.w*ppm < (wasDistant ? 16.f : 12.f) &&
                SmokeLod::SubpixelCells(v.localToWorld,track.stream->Extent(),ppm,wasDistant);
            const bool coarseOnly=distant && SmokeLod::CanAverageDensity(
                2.f*bounds.w,v.settings.extinctionPerMeter,v.settings.emission);
            auto pair=track.stream->Request(v,coarseOnly);
            // Resolve the request even while hidden, but don't allocate draw
            // or lighting work for a medium with neither absorption nor emission.
            if (v.settings.extinctionPerMeter == 0.f && v.settings.emission == std::array<float,3>{})
                continue;
            continuous=continuous && pair && previous.pair && previous.source==v.source &&
                previous.touched+1==s.epoch && previous.distant==distant && previous.pair.coarse==pair.coarse &&
                (pair.frame==previous.pair.frame || pair.frame==previous.pair.next);
            if (pair)
                previous={v.source,pair,s.epoch,distant};
            else if (previous.source==v.source && previous.pair && previous.touched+1==s.epoch &&
                !track.stream->Error() && (!v.settings.nearMedia || previous.pair.coarse))
            {
                // A seek may skip the entire prefetch window. Keep the visible sample
                // and its shadow in lockstep until both target frames are available.
                pair=previous.pair;
                previous.touched=s.epoch;
                ++s.stats.held;
            }
            if (pair) s.Publish(v,pair,slot,table,bounds,casts,distant,resources.sparseVolume.shadowStepVoxels);
            else ++s.stats.missing;
        }
    }
    for (auto it=s.last.begin();it!=s.last.end();)
        if (it->second.touched!=s.epoch) it=s.last.erase(it);else ++it;
    std::vector<VansVolumeStream*> activeStreams;
    for (auto it=s.tracks.begin();it!=s.tracks.end();)
        if (it->second.epoch!=s.epoch) it=s.tracks.erase(it);
        else { activeStreams.push_back(it->second.stream.get()); ++it; }
    VansVolumeStream::Submit(activeStreams,ioStats);
    s.stats.waitUs=ioStats.waitUs;
    s.stats.decodeUs=ioStats.decodeUs;
    s.stats.readBytes=ioStats.readBytes;
    s.stats.requestedBytes=ioStats.requestedBytes;
    s.stats.reads=ioStats.reads;
    s.stats.canceled=ioStats.canceled;
    s.stats.corrupt=ioStats.corrupt;
    s.stats.throttled=ioStats.throttled;
    const auto& quality=resources.sparseVolume;
    const float footprint=quality.adaptiveSampling && quality.AllowsAdaptiveSampling() && !s.stats.missing ?
        InteriorVoxelFootprint(table,device.GetCurrentRenderViewSnapshot(),{device.GetRenderWidth(),device.GetRenderHeight()}) : 1.f;
    s.screen.Prepare(device,index,quality,table.counts.z!=0 && !snapshot.reflectionProbeIsolatedDebugOutput,
        continuous && !s.stats.held && !s.stats.missing,footprint,s.stats);
    slot.count=table.counts.x;
    slot.lightSide=table.counts.w;

    const size_t paramBytes=sizeof(table)+4*s.pages.size();
    EnsureBuffer(s.device,slot.params,paramBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    slot.params.UpdateMapped(&table,0,sizeof(table));
    if (!s.pages.empty()) slot.params.UpdateMapped(s.pages.data(),sizeof(table),4*s.pages.size());
    if (s.stats.uploadBytes)
    {
        EnsureBuffer(s.device,slot.stage,s.stats.uploadBytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        for (const auto& upload:slot.uploads)
        {
            const auto& texels=upload.pool->data->texels;
            slot.stage.UpdateMapped(texels.data(),upload.offset,texels.size());
        }
    }

    if (slot.lightSide)
    {
        slot.idle=0;
        const auto lightSide=slot.lightSide;
        const VkExtent3D extent{lightSide,lightSide,lightSide*slot.count};
        if (slot.light.HasResources())
        {
            const auto size=slot.light.GetImageDimension();
            slot.oversized=size.width>extent.width || size.depth>extent.depth ? slot.oversized+1u : 0u;
            if (size.width<extent.width || size.depth<extent.depth || slot.oversized>=60u)
            {
                slot.light.DestroyVulkanImage(s.device);
                slot.oversized=0;
            }
        }
        if (!slot.light.HasResources())
        {
            if (!slot.light.CreateVulkanImage(s.device,extent,VK_FORMAT_R16G16B16A16_SFLOAT,1,1,
                    VK_IMAGE_TYPE_3D,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT,VK_SAMPLE_COUNT_1_BIT,
                    false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
                throw std::runtime_error("SVT lighting texture allocation failed");
            slot.light.SetAllocationDiagnosticName("SVT/Lighting");
        }
    }
    else if (++slot.idle==60)
    {
        if (slot.light.HasResources()) slot.light.DestroyVulkanImage(s.device);
        if (!slot.count) slot.Drop(s.device);
        slot.idle=0;
    }

    const auto global=scene.GetGlobalDescriptorSet();
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteBufferDescriptor(global,VOLUME_PARAMS_BINDING,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{slot.params.GetNativeBuffer(),0,paramBytes}});
    if (slot.count)
    {
        std::vector<VkDescriptorImageInfo> pools;
        for (auto& lease:slot.leases) pools.push_back({lease->image.GetSampler(),lease->image.GetImageView(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        descriptors->WriteImageDescriptor(global,VOLUME_POOLS_BINDING,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,pools);
    }
    if (slot.lightSide)
    {
        descriptors->WriteImageDescriptor(global,VOLUME_LIGHTING_BINDING,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{slot.light.GetSampler(),slot.light.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->WriteImageDescriptor(global,VOLUME_WRITE_BINDING,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE,slot.light.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    }
    descriptors->CommitDescriptorUpdates();
    retired.clear();
    s.stats.hostBytes=s.budget->load();
    for (const auto& entry:s.resident)
        if (auto pool=entry.second.lock()) s.stats.textureBytes+=pool->data->texels.size();
    for (auto& active:s.slots)
    {
        s.stats.stagingBytes+=active.stage.GetBufferSize();
        s.stats.tableBytes+=active.params.GetBufferSize();
        if (active.light.HasResources())
        {
            const auto size=active.light.GetImageDimension();
            s.stats.lightingBytes+=uint64_t(size.depth)*size.width*size.height*8u;
        }
    }
}

void VansVolumeRenderer::RecordUploads(VansVKCommandBuffer& cmd,uint32_t index)
{
    auto& s=*m_State;
    auto& slot=s.slots.at(index);
    if (slot.uploads.empty()) return;
    VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(),"SVT Upload");
    for (const auto& upload:slot.uploads)
    {
        auto& image=upload.pool->image;
        if (!s.owner->RecordDeviceImageBufferData(image,cmd,slot.stage,upload.offset,{},image.GetImageDimension(),0,0))
            throw std::runtime_error("SVT upload recording failed");
    }
    slot.recorded=true;
}

void VansVolumeRenderer::ResolveUploads(uint32_t index,bool accepted)
{
    if (!m_State) return;
    auto& slot=m_State->slots.at(index);
    if (!slot.recorded) return;
    for (const auto& upload:slot.uploads)
    {
        upload.pool->accepted=accepted;
        if (!accepted) upload.pool->image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
    }
    slot.recorded=false;
}

bool VansVolumeRenderer::RecordScreen(VansVKCommandBuffer& cmd,const VansScene& scene,uint32_t index,
    VkDescriptorSetLayout layout,VkDescriptorSet background)
{
    return m_State && m_State->screen.Record(cmd,scene,index,layout,background);
}

void VansVolumeRenderer::ResolveScreen(bool submitted)
{
    if (m_State) m_State->screen.Resolve(submitted);
}

void VansVolumeRenderer::RecordLighting(VansVKCommandBuffer& cmd,const VansScene& scene,uint32_t index)
{
    if (!m_State) return;
    auto& slot=m_State->slots.at(index);
    if (!slot.lightSide) return;
    const auto lightSide=slot.lightSide;
    VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(),"SVT Lighting");
    auto* shader=VansShaderManager::Get().FindComputeShader("VolumeLighting");
    if (!shader) throw std::runtime_error("SVT lighting shader unavailable");
    auto* fields=scene.GetNearMediaSystem();
    cmd.EnsureComputeShader(*shader,{scene.GetGlobalDescriptorSetLayout(),fields->FieldLayout()});
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image=slot.light.GetImage();
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
    barrier.dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    cmd.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{},{},{barrier});
    cmd.DispatchCompute(*shader,lightSide/4,lightSide/4,slot.count*(lightSide/4),
        {scene.GetGlobalDescriptorSet(),fields->FieldSet(index)});
    barrier.oldLayout=VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{},{},{barrier});
    slot.light.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
}
}
