#include "VansParticleSurfaceBounds.h"
#include <chrono>
#include <map>
#include "../VulkanCore/VansTexture.h"
#include <cmath>
#include "VansParticleRenderSystem.h"
#include "VansParticleSurfaceMotion.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansRenderFrame.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../RayTracingCore/VansRayTracing.h"
#include "../../../../EngineAssets/Shaders/GI/GIProbeLayoutBindings.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include "../TransparencyCore/VansTransparencyGPU.h"

namespace VansGraphics
{
namespace
{
constexpr std::size_t MaxUploadBytes = 16u*1024u*1024u;

// Keep a common period for both maps and every emitter that shares either
// texture. The vertex and smoke shaders then use their existing mod(phase,N).
class FramePlan
{
    struct Group
    {
        Group* parent=nullptr;
        uint64_t mask=0;
        uint32_t minimum=4, demand=0;
        // With a power-of-two period, every frame and its interpolated
        // successor map to the same phase as on the uncompressed sheet.
        void Measure(uint32_t count)
        {
            if (demand) return;
            demand=count;
            for (uint32_t n=4;n<count;n*=2)
            {
                const auto bits=(uint64_t(1)<<n)-1;
                uint64_t occupied=0,left=mask;
                for (;left;left>>=n)
                {
                    const auto chunk=left&bits;
                    if (occupied&chunk) break;
                    occupied|=chunk;
                }
                if (!left) { demand=n; break; }
            }
            minimum=demand;
        }
        Group& Root()
        {
            auto* g=this;
            while (g->parent) g=g->parent;
            if (g!=this) parent=g;
            return *g;
        }
    };
    using Key=std::tuple<uint64_t,uint32_t,uint32_t>;
    std::map<Key,Group> groups;
    static uint64_t Frames(const VansParticleFrameData& data,const VansParticleOutputRange& out,
                           uint32_t count,bool blend)
    {
        uint64_t mask=0;
        auto add=[&](glm::vec2 phase) {
            if (!(phase.x>=-1 && phase.y>=phase.x && phase.y<65536.f) || phase.y-phase.x>=count)
                return false;
            const int end=int(std::floor(phase.y))+int(blend);
            for (int i=int(std::floor(phase.x));i<=end;++i)
                mask|=uint64_t(1)<<(uint32_t(i)&(count-1));
            return true;
        };
        if (out.gpuBatch!=UINT32_MAX)
        {
            if (out.gpuBatchCount>128) return UINT64_MAX;
            for (uint32_t b=0;b<out.gpuBatchCount;++b)
            {
                glm::vec2 bounds;
                if (!data.gpuBatches[out.gpuBatch+b].FrameRange(bounds) || !add(bounds)) return UINT64_MAX;
            }
        }
        else
        {
            if (out.surfaceCount>256) return UINT64_MAX;
            for (uint32_t i=0;i<out.surfaceCount;++i)
                if (!add(glm::vec2(data.instances[out.surfaceFirst+i].m_FrameIndex))) return UINT64_MAX;
        }
        return mask ? mask : UINT64_MAX;
    }
public:
    FramePlan(const std::vector<VansRenderParticleFrameData>& frames,const VansParticleFrameArray::Cache& arrays)
    {
        using Slot=VansParticleTextureSlot;
        for (const auto& frame:frames)
        {
            if (!frame.asset || !frame.data || !frame.asset->definition) continue;
            const auto& def=*frame.asset->definition;
            for (const auto& out:frame.data->outputs)
            {
                if (!out.surfaceCount || out.emitterIndex>=def.m_Emitters.size() ||
                    out.emitterIndex>=frame.asset->firstOutput.size()) continue;
                const auto& emitter=def.m_Emitters[out.emitterIndex];
                if (!emitter || out.outputIndex>=emitter->m_Outputs.size()) continue;
                const auto& c=emitter->m_Outputs[out.outputIndex];
                if (!c.m_SpriteSheetEnabled || c.m_LightingMode!=VansParticleLightingMode::SixWayLit) continue;
                const uint32_t cols=c.m_SpriteColumns,rows=c.m_SpriteRows,count=cols*rows;
                const size_t i=frame.asset->firstOutput[out.emitterIndex]+out.outputIndex;
                if (count<8 || count>64 || (count&(count-1)) || i>=frame.asset->textures.size()) continue;
                const auto& t=frame.asset->textures[i];
                if (!t[Slot::PositiveAxes] || !t[Slot::NegativeAxes]) continue;
                auto& p=t[Slot::PositiveAxes]->GetImage();
                auto& n=t[Slot::NegativeAxes]->GetImage();
                auto& group=groups[{p.GetAllocationRevision(),cols,rows}].Root();
                auto& other=groups[{n.GetAllocationRevision(),cols,rows}].Root();
                if (&other!=&group) { other.parent=&group; group.mask|=other.mask; }
                group.mask|=Frames(*frame.data,out,count,c.m_SixWayLighting.m_BlendFrames);
            }
        }
        for (auto& [key,group]:groups)
            group.Root().Measure(std::get<1>(key)*std::get<2>(key));
        for (auto& weak:arrays) if (auto a=weak.lock())
        {
            const auto found=groups.find({a->SourceRevision(),a->Columns(),a->Rows()});
            if (found==groups.end()) continue;
            auto& g=found->second.Root();
            g.minimum=std::max(g.minimum,a->RetainedLayers(g.demand));
        }
    }
    VansParticleFrameRequest Get(const VansParticleRendererConfig& config,const VansParticleTextureBindings& t)
    {
        auto* image=t[VansParticleTextureSlot::PositiveAxes];
        if (!image || !config.m_SpriteSheetEnabled || config.m_LightingMode!=VansParticleLightingMode::SixWayLit)
            return {};
        const uint32_t cols=config.m_SpriteColumns,rows=config.m_SpriteRows,count=cols*rows;
        const auto found=groups.find({image->GetImage().GetAllocationRevision(),cols,rows});
        if (found==groups.end()) return {};
        auto& g=found->second.Root();
        if (g.minimum>=count) return {};
        return {g.minimum,g.mask};
    }
};

bool HasWorldParticleProbes(const VansRayTracing& tracing)
{
    const auto& settings=tracing.GetAppliedSettings();
    if (settings.mode!=VansGIMode::ClipmapDDGI || !settings.world.enabled) return false;
    for (uint32_t i=0;i<tracing.GetGIRegionCount();++i)
        if (const auto* region=tracing.GetGIRegionResolved(i); region && region->worldOnly) return true;
    return false;
}
std::size_t AllocateBytes(std::vector<std::uint8_t>& staging, std::size_t count)
{
    const std::size_t offset = (staging.size()+15u)&~std::size_t(15u);
    staging.resize(offset+count);
    return offset;
}
VkDeviceSize AppendBytes(std::vector<std::uint8_t>& staging, const void* bytes, std::size_t count)
{
    const auto offset = AllocateBytes(staging,count);
    if (count) std::memcpy(staging.data()+offset,bytes,count);
    return offset;
}
struct Bounds
{
    glm::vec3 minimum{std::numeric_limits<float>::max()}, maximum{-std::numeric_limits<float>::max()};
    void Add(const glm::vec3& position, float radius)
    { minimum = glm::min(minimum,position-glm::vec3(radius)); maximum = glm::max(maximum,position+glm::vec3(radius)); }
    glm::vec3 Center() const { return (minimum+maximum)*0.5f; }
};
}
VansParticleRenderSystem::~VansParticleRenderSystem() { Shutdown(); }
void VansParticleRenderSystem::Shutdown()
{
    RequestLightingView(0);
    m_Gpu.Shutdown();
    m_DrawItems.clear(); m_Materials.clear(); m_Staging.clear();
    m_FrameArrays.clear();
    if (!m_ProbeSets.empty()) VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(m_ProbeSets);
    if (m_ProbeLayout) VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(m_ProbeLayout);
    m_ProbeSets.clear(); m_ProbeLayout = VK_NULL_HANDLE; m_UsesProbeLighting = false;
    m_DepthOrder.clear(); m_HistoryStaging.clear();
    m_History.Clear();m_MotionEnabled=false;m_HistoryError.clear();
    for (auto& upload : m_Uploads) if (upload && upload->buffer.GetNativeBuffer()) upload->buffer.DestroyVulkanBuffer(m_Device);
    m_Uploads.clear(); m_Device = VK_NULL_HANDLE;
	m_GBufferTargetGeneration = 0;
    m_Diagnostics = {};
    std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); m_PublishedDiagnostics = {};
}
bool VansParticleRenderSystem::BindProbeLighting(VansVKDevice& device)
{
    // One shared, read-only set per retired frame slot. Never cache a descriptor from another mode or scene.
    const auto resources = device.GetRayTracingContext().BuildGIConsumerDescriptors();
    if (!resources || resources->radiance.size() != kGIMaximumRegionCount ||
        resources->visibility.size() != kGIMaximumRegionCount || resources->probeState.size() != kGIMaximumRegionCount ||
        resources->layout.size() != GI_PROBE_LAYOUT_BUFFER_COUNT) return false;
    if (!m_ProbeLayout)
    {
        const std::vector<VkDescriptorSetLayoutBinding> bindings = {
            {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,kGIMaximumRegionCount,VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,kGIMaximumRegionCount,VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,kGIMaximumRegionCount,VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,GI_PROBE_LAYOUT_BUFFER_COUNT,VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}
        };
        if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_ProbeLayout,m_ProbeSets,
            VansCommandRecordingConfig::MaximumFramesInFlight)) return false;
    }
    if (m_FrameSlot >= m_ProbeSets.size()) return false;
    const VkDescriptorSet set = m_ProbeSets[m_FrameSlot];
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(set,0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,resources->radiance);
    descriptors->WriteImageDescriptor(set,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,resources->visibility);
    descriptors->WriteBufferDescriptor(set,2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,resources->probeState);
    descriptors->WriteBufferDescriptor(set,3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,resources->layout);
    descriptors->CommitDescriptorUpdates();
    return true;
}
VkBuffer VansParticleRenderSystem::UploadBuffer() const
{ return m_FrameSlot < m_Uploads.size() && m_Uploads[m_FrameSlot] ? m_Uploads[m_FrameSlot]->buffer.GetNativeBuffer() : VK_NULL_HANDLE; }
std::uint64_t VansParticleRenderSystem::MotionResourceBytesPerSlot() const
{
    std::uint64_t bytes=0;
    for(const auto& item:m_DrawItems)
    {
        if (item.instanceBuffer) continue;
        if (!bytes) bytes=16u;
        bytes=(bytes+15u)&~std::uint64_t(15u);
        bytes+=item.ribbon ? std::uint64_t(item.vertexCount)*16u : std::uint64_t(item.instanceCount)*52u;
    }
    if(bytes) bytes+=m_HistoryAlignment-1u+65535u;
    for(const auto& upload:m_Uploads) if(upload) bytes=std::max(bytes,upload->motionReservation);
    return bytes+m_Gpu.MotionResourceBytesPerSlot();
}
VansRenderOBB VansParticleRenderSystem::QueryCaptureBounds(const VansParticleDrawItem& item, const VansRenderViewSnapshot& view,
    std::uint32_t instanceIndex) const
{
    if (!item.material || item.instanceBuffer || instanceIndex>=item.instanceCount) return {};
    if (!item.ribbon)
    {
        if (item.instanceOffset>m_Staging.size() || item.instanceCount>(m_Staging.size()-item.instanceOffset)/sizeof(VansParticleInstanceData)) return {};
        return item.material->CaptureBillboardBounds(m_Staging.data()+item.instanceOffset+
            std::size_t(instanceIndex)*sizeof(VansParticleInstanceData),1u,view.view);
    }
    if (item.ribbonCaptureBounds.IsValid()) return item.ribbonCaptureBounds;
    if (!item.vertexCount || item.vertexOffset>m_Staging.size() || item.vertexCount>(m_Staging.size()-item.vertexOffset)/sizeof(VansPolylineVertex)) return {};
    glm::vec3 low(std::numeric_limits<float>::max()),high(-std::numeric_limits<float>::max());
    for (std::uint32_t i=0; i<item.vertexCount; ++i)
    {
        VansPolylineVertex vertex;
        std::memcpy(&vertex,m_Staging.data()+item.vertexOffset+std::size_t(i)*sizeof(vertex),sizeof(vertex));
        for (int c=0; c<3; ++c) if (!std::isfinite(vertex.position[c])) return {};
        low=glm::min(low,vertex.position); high=glm::max(high,vertex.position);
    }
    VansRenderOBB result;
    result.center=low*0.5f+high*0.5f; result.halfExtent=high*0.5f-low*0.5f; result.valid=true;
    return result;
}
void VansParticleRenderSystem::RecordGpuBatches(VansVKCommandBuffer& cmd,uint32_t slot)
{
    for (auto& weak : m_FrameArrays)
        if (auto frames = weak.lock()) frames->Record(cmd);
    m_Gpu.Record(cmd,slot);
}

void VansParticleRenderSystem::Prepare(VansVKDevice& device, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
    const VansRenderViewSnapshot& view, const std::vector<VansRenderParticleFrameData>& particles)
{
    const auto started = std::chrono::steady_clock::now();
    const VansFrameResourceSelection frameResources = device.GetCurrentFrameResourceSelection();
    m_Device = device.GetLogicDevice(); m_FrameSlot = frameResources.frameSlot;
    m_DrawItems.clear(); m_Staging.clear(); m_Diagnostics = {};m_HistoryError.clear();
    m_UsesProbeLighting = false;
    VansParticleFrameBindings bindings{globalSet, m_FrameSlot, frameResources.gbufferTargetSlot};
    bindings.lightingView=m_LightingView.load(std::memory_order_relaxed);
    bool probesChecked = false, probesUnavailable = false;
    auto* passes = VansRenderPassManager::GetInstance();
	const std::uint32_t depthTargetCount = passes->GetGBufferFrameTargetCount();
	if (depthTargetCount == 0 ||
		depthTargetCount > VansCommandRecordingConfig::MaximumFramesInFlight)
	{
		VANS_LOG_ERROR("[Particle] GBuffer target count exceeds frame descriptor capacity");
		return;
	}
	const std::uint64_t targetGeneration = passes->GetGBufferFrameTargetGeneration();
    const bool motion=device.GetTransparencyConfig().enabled && device.GetEffectiveRenderMode()==VansRenderMode::Raster;
    if(m_MotionEnabled && (!motion || targetGeneration!=m_GBufferTargetGeneration || m_Uploads.size()>device.GetEffectiveFramesInFlight()))
    {
        if(!device.WaitForDevice()) { m_HistoryError="Cannot retire particle motion readers";return; }
        for(auto& upload:m_Uploads) if(upload && upload->buffer.GetNativeBuffer()) upload->buffer.DestroyVulkanBuffer(m_Device);
        m_Uploads.clear();m_History.Clear();
    }
    m_MotionEnabled=motion;
    const bool allowBatch=device.GetEffectiveRenderMode()==VansRenderMode::Raster;
    const bool gpu=m_Gpu.Prepare(device,m_FrameSlot,allowBatch,view.view,particles,m_Diagnostics,
        motion,view.historyReset!=VansRenderViewHistoryReset::None);
    if (!gpu && allowBatch) VANS_LOG_ERROR("[Particle] GPU batch resources unavailable, using analytical CPU expansion");
    m_HistoryAlignment=std::max<std::uint64_t>(16u,device.GetDeviceProperties().limits.minStorageBufferOffsetAlignment);
    if(motion) m_History.BeginFrame(view.position,view.historyReset!=VansRenderViewHistoryReset::None);else m_History.Clear();
    auto& history = m_HistoryStaging;
    history.clear();
    const auto beginHistory=[&]()
    {
        if(history.empty()) { const glm::vec4 camera(m_History.PreviousCameraPosition(),1.0f);AppendBytes(history,&camera,sizeof(camera)); }
    };

	if (m_GBufferTargetGeneration != targetGeneration)
    {
        for (auto& entry : m_Materials) device.EnqueueDeferredDelete([retired=std::move(entry.second)] {});
        m_Materials.clear();
		m_GBufferTargetGeneration = targetGeneration;
    }
    for (auto& [key, entry] : m_Materials)
    {
        entry->used = false;
        for (auto& surface : entry->materials) { surface.bound = false; surface.gpuHistory = VK_NULL_HANDLE; }
    }
    // 同一上传区包含静态四边形、Billboard 实例和 Ribbon 网格，按真正的帧槽隔离。
    const float quad[] = {-0.5f,-0.5f,0,1, 0.5f,-0.5f,1,1, 0.5f,0.5f,1,0, -0.5f,0.5f,0,0};
    const std::uint32_t quadIndices[] = {0,1,2,2,3,0};
    VkDeviceSize quadVertexOffset = 0, quadIndexOffset = 0;
    bool hasQuad = false;
    FramePlan plan(particles,m_FrameArrays);
    for (const auto& frame : particles)
    {
        if (!frame.asset || !frame.asset->definition || !frame.data) continue;
        const auto& definition = *frame.asset->definition;
        VansParticleFrameData expanded;
        const bool expand=!gpu && !frame.data->gpuBatches.empty();
        if (expand) frame.data->ExpandGpuBatches(expanded);
        const auto& data = expand ? expanded : *frame.data;
        auto found = m_Materials.find(frame.asset.get());
        if (found == m_Materials.end())
        {
            auto entry = std::make_shared<MaterialEntry>(); entry->asset = frame.asset;
            entry->materials.resize(frame.asset->textures.size());
            found = m_Materials.emplace(frame.asset.get(),std::move(entry)).first;
        }
        auto& entry = *found->second;
        entry.used = true;
        const VansParticleOutputRange* priorRange = nullptr;
        VkDeviceSize priorOffset = 0;
        for (const auto& range : data.outputs)
        {
            if (!range.surfaceCount && !range.ribbonCount) continue;
            const auto emitter = range.emitterIndex;
            if (emitter >= definition.m_Emitters.size() || emitter >= frame.asset->firstOutput.size() ||
                !definition.m_Emitters[emitter] || range.outputIndex >= definition.m_Emitters[emitter]->m_Outputs.size())
            {
                ++m_Diagnostics.droppedDraws;
                VANS_LOG_ERROR("[Particle] Missing surface definition or texture bindings");
                continue;
            }
            const auto i = frame.asset->firstOutput[emitter] + range.outputIndex;
            if (i >= entry.materials.size()) { ++m_Diagnostics.droppedDraws; continue; }
            const auto& config = definition.m_Emitters[emitter]->m_Outputs[range.outputIndex];
            if (config.m_Type==VansParticleRendererType::Distortion && device.GetEffectiveRenderMode()!=VansRenderMode::Raster)
            {
                // PT does not publish the opaque raster radiance snapshot.
                ++m_Diagnostics.unsupportedOutputs;
                continue;
            }
            auto& surface = entry.materials[i];
            auto& material = surface.renderer;
            const auto request=plan.Get(config,frame.asset->textures[i]);
            if (material && !surface.bound && !material->PrepareFrameArrays(frame.asset->textures[i],request))
                device.EnqueueDeferredDelete([retired=std::shared_ptr<VansParticleSurfaceRenderer>(std::move(material))] {});
            if (!material)
            {
                auto renderer = std::make_unique<VansParticleSurfaceRenderer>(config);
                if (!renderer->Initialize(device,m_FrameArrays,globalLayout,frame.asset->textures[i],request))
                {
                    ++m_Diagnostics.droppedDraws;
                    VANS_LOG_ERROR("[Particle] Surface material initialization failed");
                    continue;
                }
                material = std::move(renderer);
            }
            if (!surface.bound)
            {
                if (!probesChecked && material->ReceivesIndirect())
                {
                    probesChecked = true;
                    if (device.GetEffectiveRenderMode() == VansRenderMode::Raster && device.SupportsRayTracing() &&
                        HasWorldParticleProbes(device.GetRayTracingContext()))
                    {
                        probesUnavailable = !BindProbeLighting(device);
                        if (!probesUnavailable)
                        {
                            bindings.giLayout = m_ProbeLayout;
                            bindings.giSet = m_ProbeSets[m_FrameSlot];
                        }
                    }
                }
                if ((material->ReceivesIndirect() && probesUnavailable) || !material->BindFrame(bindings))
                {
                    ++m_Diagnostics.droppedDraws;
                    VANS_LOG_ERROR("[Particle] Failed to bind frame-local surface material");
                    continue;
                }
                surface.bound = true;
                if (material->ReceivesIndirect() && bindings.giSet) m_UsesProbeLighting = true;
            }
            VansParticleDrawItem item; item.material = material.get();
            if (range.gpuBatch!=UINT32_MAX)
            {
                if (!m_Gpu.Locate(range,item))
                {
                    ++m_Diagnostics.droppedDraws;
                    VANS_LOG_ERROR("[Particle] Missing GPU particle page");
                    continue;
                }
                if (!hasQuad)
                {
                    quadVertexOffset=AppendBytes(m_Staging,quad,sizeof(quad));
                    quadIndexOffset=AppendBytes(m_Staging,quadIndices,sizeof(quadIndices));
                    hasQuad=true;
                }
                const auto* mesh=frame.asset->textures[i].mesh.get();
                if (motion && !surface.gpuHistory)
                {
                    surface.gpuHistory=item.indirectBuffer;
                    if (!material->BindCaptureHistory(surface.gpuHistory,0,VK_WHOLE_SIZE,m_FrameSlot))
                    { m_HistoryError="Particle batch history binding failed"; m_DrawItems.clear(); return; }
                }
                ++m_Diagnostics.indirectDraws;
                item.vertexOffset=quadVertexOffset;
                item.indexOffset=quadIndexOffset;
                item.vertexCount=mesh ? mesh->vertices : 4;
                item.indexCount=mesh ? mesh->geometry.indexCount : 6;
                item.instanceCount=range.surfaceCount;
                m_DrawItems.push_back(item);
                continue;
            }
            const auto* previous=motion ? m_History.Previous(frame.instance,i,frame.asset) : nullptr;
            auto* pending=motion ? &m_History.Stage(frame.instance,i,frame.asset) : nullptr;

            if (range.surfaceCount && range.surfaceFirst <= data.instances.size() && range.surfaceCount <= data.instances.size()-range.surfaceFirst)
            {
                const bool oriented=config.UsesViewAxis();
                if (oriented && (range.axisFirst>data.axes.size() || range.surfaceCount>data.axes.size()-range.axisFirst))
                {
                    ++m_Diagnostics.droppedDraws;
                    VANS_LOG_ERROR("[Particle] Missing world axes for emitter " << emitter << " output " << range.outputIndex);
                    continue;
                }
                const std::size_t bytes = sizeof(VansParticleInstanceData)*range.surfaceCount;
                const bool reuse = priorRange && priorRange->surfaceFirst == range.surfaceFirst &&
                    priorRange->surfaceCount == range.surfaceCount && priorRange->renderSortMode == range.renderSortMode;
                if (!reuse && m_Staging.size()+bytes+128 > MaxUploadBytes) { ++m_Diagnostics.droppedDraws; continue; }
                const auto* mesh=frame.asset->textures[i].mesh.get();
                if (!mesh && !hasQuad)
                {
                    quadVertexOffset = AppendBytes(m_Staging,quad,sizeof(quad));
                    quadIndexOffset = AppendBytes(m_Staging,quadIndices,sizeof(quadIndices)); hasQuad = true;
                }
                const bool sorted = range.renderSortMode == VansParticleRenderSortMode::ByDistance;
                Bounds bounds;
                if (reuse) item.instanceOffset = priorOffset;
                else if (sorted)
                {
                    m_DepthOrder.resize(range.surfaceCount);
                    for (std::uint32_t j=0; j<range.surfaceCount; ++j)
                    {
                        const auto index = range.surfaceFirst+j;
                        const float depth = (view.view*glm::vec4(data.instances[index].m_WorldPosition,1)).z;
                        m_DepthOrder[j] = {std::isfinite(depth) ? depth : 0.f,index};
                    }
                    std::sort(m_DepthOrder.begin(),m_DepthOrder.end(),[](const DepthKey& a,const DepthKey& b) {
                        return a.depth == b.depth ? a.source < b.source : a.depth < b.depth;
                    });
                    item.instanceOffset = AllocateBytes(m_Staging,bytes);
                }
                else if (oriented) item.instanceOffset = AllocateBytes(m_Staging,bytes);
                else item.instanceOffset = AppendBytes(m_Staging,data.instances.data()+range.surfaceFirst,bytes);
                const auto buildViewAxes = [&]()
                {
                    for (uint32_t j=0;j<range.surfaceCount;++j)
                    {
                        const auto source=sorted ? m_DepthOrder[j].source : range.surfaceFirst+j;
                        auto instance=data.instances[source];
                        if (!VansProjectParticleAxis(config,view.view,data.axes[range.axisFirst+(source-range.surfaceFirst)],instance))
                            return false;
                        std::memcpy(m_Staging.data()+item.instanceOffset+j*sizeof(instance),&instance,sizeof(instance));
                    }
                    return true;
                };
                if (oriented && !reuse && !buildViewAxes())
                {
                    ++m_Diagnostics.droppedDraws;
                    VANS_LOG_ERROR("[Particle] Invalid projected extent for emitter " << emitter << " output " << range.outputIndex);
                    continue;
                }
                constexpr std::size_t historyStride = sizeof(VansParticleInstanceData)+sizeof(std::uint32_t);
                static_assert(historyStride == 13u*sizeof(std::uint32_t));
                std::size_t recordOffset = 0;
                if(motion)
                {
                    if(!frame.instance.IsValid() || data.surfaceIdentities.size()!=data.instances.size())
                    { m_HistoryError="Particle surface snapshot has no stable identity";m_DrawItems.clear();return; }
                    beginHistory();
                    recordOffset = AllocateBytes(history,range.surfaceCount*historyStride);
                    item.motionOffsetWords = static_cast<std::uint32_t>(recordOffset/4u);
                    item.motionDataAvailable = true;
                    pending->surfaces.reserve(range.surfaceCount);
                }
                for (std::size_t j=0; j<range.surfaceCount; ++j)
                {
                    const auto source = sorted ? m_DepthOrder[j].source : range.surfaceFirst+j;
                    VansParticleInstanceData projected;
                    if (oriented && motion)
                        std::memcpy(&projected,m_Staging.data()+item.instanceOffset+j*sizeof(projected),sizeof(projected));
                    const auto& current = oriented && motion ? projected : data.instances[source];
                    bounds.Add(current.m_WorldPosition,current.m_Size*0.5f);
                    if (sorted && !reuse && !oriented)
                        std::memcpy(m_Staging.data()+item.instanceOffset+j*sizeof(current),&current,sizeof(current));
                    if (!motion) continue;
                    const auto id = data.surfaceIdentities[source];
                    const auto* old = previous ? previous->FindSurface(id) : nullptr;
                    auto* record = history.data()+recordOffset+j*historyStride;
                    std::memcpy(record,old ? old : &current,sizeof(current));
                    std::uint32_t policy=old ? VANS_TRANSPARENCY_MOTION_VALID : 0u;
                    if(old && VansParticleSurfaceInputsChanged(config,*old,current)) policy|=VANS_TRANSPARENCY_MOTION_UNSTABLE;
                    std::memcpy(record+sizeof(current),&policy,sizeof(policy));
                    pending->surfaces.push_back({id,current});
                }
                item.center = bounds.Center(); item.vertexOffset = quadVertexOffset; item.indexOffset = quadIndexOffset;
                item.casterRadius = glm::length(bounds.maximum-item.center);
                item.indexCount = mesh ? mesh->geometry.indexCount : 6;
                item.instanceCount = range.surfaceCount;
                priorOffset = item.instanceOffset;
                priorRange = &range;
                item.vertexCount = mesh ? mesh->vertices : 4;
                m_DrawItems.push_back(item);
            }
            if (!range.ribbonCount || range.ribbonFirst > data.ribbons.size() ||
                range.ribbonCount > data.ribbons.size()-range.ribbonFirst) continue;
            // 同一输出的小拖尾分批提交。Append 每条独立建带，不会跨粒子连接首尾。
            const bool groupTrails=config.m_Type==VansParticleRendererType::Trail;
            std::vector<VansPolylinePoint> points;
            VansPolylineMesh mesh;
            std::vector<std::uint32_t> sources, ordinals;
            std::vector<VansParticleRenderHistory::RibbonPoint> pointHistory;
            std::vector<glm::vec4> vertices;
            const auto end=range.ribbonFirst+range.ribbonCount;
            for (auto next=range.ribbonFirst; next<end;)
            {
                const auto first=next;
                std::size_t count=data.ribbons[next++].points.size();
                while (groupTrails && next<end && count+data.ribbons[next].points.size()<=1024)
                    count+=data.ribbons[next++].points.size();
                if (count<2) continue;
                if (m_Staging.size()+32 >= MaxUploadBytes || count > (MaxUploadBytes-m_Staging.size()-32)/240)
                { ++m_Diagnostics.droppedDraws; continue; }
                mesh.vertices.clear(); mesh.indices.clear();
                vertices.clear();
                Bounds bounds;
                for (auto index=first;index<next;++index)
                {
                    const auto& strip=data.ribbons[index];
                    if (strip.points.size()<2) continue;
                    points.clear(); sources.clear();
                    points.reserve(strip.points.size());
                    for (const auto& point : strip.points)
                    {
                        points.push_back({point.position,point.width,point.color,point.u});
                        bounds.Add(point.position,point.width);
                    }
                    const auto base=mesh.vertices.size();
                    const auto build=VansPolylineMeshBuilder::Append(points,view.position,view.right,view.up,
                        mesh,motion ? &sources : nullptr);
                    m_Diagnostics.rejectedRibbonPoints+=static_cast<std::uint32_t>(build.rejectedPointCount);
                    m_Diagnostics.splitRibbonRuns+=static_cast<std::uint32_t>(build.splitRunCount);
                    if (!build.viewValid) { ++m_Diagnostics.droppedDraws; continue; }
                    if (!motion || !build.indicesAdded) continue;
                    if (!frame.instance.IsValid() || sources.size()!=build.verticesAdded)
                    { m_HistoryError="Polyline has no valid history identity"; m_DrawItems.clear(); return; }
                    pointHistory.clear(); pointHistory.resize(strip.points.size());
                    ordinals.resize(sources.size());
                    for (std::size_t v=0;v<sources.size();++v)
                    {
                        const auto source=sources[v];
                        auto& value=pointHistory[source];
                        const auto& point=strip.points[source];
                        value.ribbon=strip.ribbonId; value.sourceRoot=strip.hasSourceRoot && source==0u;
                        value.sequence=value.sourceRoot ? 0u : point.sequence; value.color=point.color; value.u=point.u;
                        if (value.count>=value.vertices.size())
                        { m_HistoryError="Ribbon point exceeded its geometry correspondence"; m_DrawItems.clear(); return; }
                        ordinals[v]=value.count;
                        value.vertices[value.count++]=mesh.vertices[base+v].position;
                    }
                    for (std::size_t v=0;v<sources.size();++v)
                    {
                        const auto& point=pointHistory[sources[v]];
                        const auto* old=previous ? previous->FindPoint(point) : nullptr;
                        const bool valid=old && old->count==point.count;
                        std::uint32_t policy=valid ? VANS_TRANSPARENCY_MOTION_VALID : 0u;
                        if (valid && (old->color!=point.color || old->u!=point.u)) policy|=VANS_TRANSPARENCY_MOTION_UNSTABLE;
                        vertices.emplace_back(valid ? old->vertices[ordinals[v]] : mesh.vertices[base+v].position,float(policy));
                    }
                    for (const auto& point : pointHistory) if (point.count) pending->points.push_back(point);
                }
                if (mesh.indices.empty()) continue;
                if (motion)
                {
                    beginHistory();
                    item.motionOffsetWords=static_cast<std::uint32_t>(
                        AppendBytes(history,vertices.data(),vertices.size()*sizeof(glm::vec4))/4u);
                    item.motionDataAvailable=true;
                }
                item.ribbon=true; item.center=bounds.Center(); item.instanceCount=1;
                item.indexCount=static_cast<std::uint32_t>(mesh.indices.size());
                item.vertexCount=static_cast<std::uint32_t>(mesh.vertices.size());
                item.vertexOffset=AppendBytes(m_Staging,mesh.vertices.data(),mesh.vertices.size()*sizeof(VansPolylineVertex));
                item.indexOffset=AppendBytes(m_Staging,mesh.indices.data(),mesh.indices.size()*sizeof(std::uint32_t));
                m_DrawItems.push_back(item);
            }
        }
    }
    for (auto iterator=m_Materials.begin(); iterator!=m_Materials.end();)
    {
        if (iterator->second->used)
        {
            // A looping sibling can outlive a short burst indefinitely. Do not
            // pin its unused frame arrays for the lifetime of the whole asset.
            for (auto& surface:iterator->second->materials)
            {
                if (surface.bound) surface.idleFrames=0;
                else if (surface.renderer && ++surface.idleFrames>=120)
                {
                    device.EnqueueDeferredDelete([retired=std::shared_ptr<VansParticleSurfaceRenderer>(
                        std::move(surface.renderer))] {});
                    surface.idleFrames=0;
                }
            }
            ++iterator;
            continue;
        }
        device.EnqueueDeferredDelete([retired=std::move(iterator->second)] {});
        iterator = m_Materials.erase(iterator);
    }
    // Cache only when capture is enabled. Enabling at a safe point can query
    // the same immutable bytes lazily, without adding work to disabled frames.
    if (device.GetTransparencyConfig().enabled)
        for (auto& item : m_DrawItems)
            if (item.ribbon) item.ribbonCaptureBounds=QueryCaptureBounds(item,view,0u);
    VkDeviceSize historyOffset=0;
    if(!history.empty())
    {
        historyOffset=(m_Staging.size()+m_HistoryAlignment-1u)&~(m_HistoryAlignment-1u);
        m_Staging.resize(static_cast<std::size_t>(historyOffset));
        m_Staging.insert(m_Staging.end(),history.begin(),history.end());
    }
    // 本槽已等到 fence。空一轮保留以复用，连续空闲只回收本槽，不阻塞其它在途帧。
    if (m_Staging.empty() && m_FrameSlot < m_Uploads.size() && m_Uploads[m_FrameSlot])
    {
        auto& slot=m_Uploads[m_FrameSlot];
        if (slot->idle)
        {
            if (slot->buffer.GetNativeBuffer()) slot->buffer.DestroyVulkanBuffer(m_Device);
            slot.reset();
        }
        else slot->idle=true;
    }
    if (!m_Staging.empty())
    {
        if (m_Uploads.size() <= m_FrameSlot) m_Uploads.resize(m_FrameSlot+1);
        if (!m_Uploads[m_FrameSlot]) m_Uploads[m_FrameSlot] = std::make_unique<FrameUpload>();
        auto& upload = *m_Uploads[m_FrameSlot];
        upload.idle=false;
        if (upload.capacity < m_Staging.size())
        {
            // Prepare 的调用点已经等待本槽 fence。其他在途槽完全不变。
            if (upload.buffer.GetNativeBuffer()) upload.buffer.DestroyVulkanBuffer(m_Device);
            upload.capacity = 65536;
            if(motion) upload.capacity=(m_Staging.size()+65535u)&~std::uint64_t(65535u);
            else while (upload.capacity < m_Staging.size()) upload.capacity *= 2;
            if (!upload.buffer.CreatVulkanBuffer(m_Device,upload.capacity,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) || !upload.buffer.PersistentMap())
            {
                upload.buffer.DestroyVulkanBuffer(m_Device); upload.capacity = 0; m_DrawItems.clear();
                m_Diagnostics.droppedDraws++;
                std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); m_PublishedDiagnostics = m_Diagnostics;
                if(motion) m_HistoryError="Particle motion upload allocation failed";
                VANS_LOG_ERROR("[Particle] Frame upload allocation failed"); return;
            }
        }
        upload.buffer.UpdateMapped(m_Staging.data(),0,m_Staging.size());
        if(motion && !history.empty())
        {
            upload.motionReservation=std::max(upload.motionReservation,std::uint64_t(history.size())+m_HistoryAlignment-1u+65535u);
            for(auto& entry:m_Materials) if(entry.second->used)
                for(auto& surface:entry.second->materials) if(surface.bound && !surface.gpuHistory && !surface.renderer->BindCaptureHistory(upload.buffer.GetNativeBuffer(),historyOffset,history.size(),m_FrameSlot))
                { m_HistoryError="Particle motion descriptor binding failed";m_DrawItems.clear();return; }
        }
    }
    if(motion) m_History.SealFrame();
    m_Diagnostics.uploadBytes += m_Staging.size()+m_Diagnostics.birthUploadBytes; m_Diagnostics.drawCount = static_cast<std::uint32_t>(m_DrawItems.size());
    for (const auto& upload : m_Uploads) if (upload) m_Diagnostics.allocatedBytes += upload->capacity;
    m_Diagnostics.probes=UsesProbeLighting();
    m_Diagnostics.prepareMilliseconds = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); m_PublishedDiagnostics = m_Diagnostics;
}
}
