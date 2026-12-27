#include <chrono>
#include <cmath>
#include "VansParticleRenderSystem.h"
#include "VansParticleSurfaceMotion.h"
#include "../VansScene.h"
#include "../VansRenderFrame.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <numeric>
#include "../TransparencyCore/VansTransparencyGPU.h"

namespace VansGraphics
{
namespace
{
constexpr std::size_t MaxUploadBytes = 16u*1024u*1024u;
VkDeviceSize AppendBytes(std::vector<std::uint8_t>& staging, const void* bytes, std::size_t count)
{
    const std::size_t offset = (staging.size()+15u)&~std::size_t(15u);
    staging.resize(offset+count);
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
    m_DrawItems.clear(); m_Materials.clear(); m_Staging.clear();
    m_History.Clear();m_MotionEnabled=false;m_HistoryError.clear();
    for (auto& upload : m_Uploads) if (upload && upload->buffer.GetNativeBuffer()) upload->buffer.DestroyVulkanBuffer(m_Device);
    m_Uploads.clear(); m_Device = VK_NULL_HANDLE;
	m_GBufferTargetGeneration = 0;
    m_Diagnostics = {};
    std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); m_PublishedDiagnostics = {};
}
VkBuffer VansParticleRenderSystem::UploadBuffer() const
{ return m_FrameSlot < m_Uploads.size() && m_Uploads[m_FrameSlot] ? m_Uploads[m_FrameSlot]->buffer.GetNativeBuffer() : VK_NULL_HANDLE; }
std::uint64_t VansParticleRenderSystem::MotionResourceBytesPerSlot() const
{
    std::uint64_t bytes=m_DrawItems.empty() ? 0u : 16u;
    for(const auto& item:m_DrawItems)
    {
        bytes=(bytes+15u)&~std::uint64_t(15u);
        bytes+=item.ribbon ? std::uint64_t(item.vertexCount)*16u : std::uint64_t(item.instanceCount)*52u;
    }
    if(bytes) bytes+=m_HistoryAlignment-1u+65535u;
    for(const auto& upload:m_Uploads) if(upload) bytes=std::max(bytes,upload->motionReservation);
    return bytes;
}
VansRenderOBB VansParticleRenderSystem::QueryCaptureBounds(const VansParticleDrawItem& item, const VansRenderViewSnapshot& view,
    std::uint32_t instanceIndex) const
{
    if (!item.material || instanceIndex>=item.instanceCount) return {};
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
void VansParticleRenderSystem::Prepare(VansVKDevice& device, VansScene& scene,
    const VansRenderViewSnapshot& view, const VansRenderSceneFrameSnapshot& snapshot)
{
    const auto started = std::chrono::steady_clock::now();
    const VansFrameResourceSelection frameResources = device.GetCurrentFrameResourceSelection();
    m_Device = device.GetLogicDevice(); m_FrameSlot = frameResources.frameSlot;
    m_DrawItems.clear(); m_Staging.clear(); m_Diagnostics = {};m_HistoryError.clear();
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
    m_HistoryAlignment=std::max<std::uint64_t>(16u,device.GetDeviceProperties().limits.minStorageBufferOffsetAlignment);
    if(motion) m_History.BeginFrame(view.position,view.historyReset!=VansRenderViewHistoryReset::None);else m_History.Clear();
    std::vector<std::uint8_t> history;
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
    for (auto& entry : m_Materials) entry.second->used = false;
    // 同一上传区包含静态四边形、Billboard 实例和 Ribbon 网格，按真正的帧槽隔离。
    const float quad[] = {-0.5f,-0.5f,0,1, 0.5f,-0.5f,1,1, 0.5f,0.5f,1,0, -0.5f,0.5f,0,0};
    const std::uint32_t quadIndices[] = {0,1,2,2,3,0};
    VkDeviceSize quadVertexOffset = 0, quadIndexOffset = 0;
    bool hasQuad = false;
    for (const auto& frame : snapshot.particles)
    {
        if (!frame.asset || !frame.asset->definition) continue;
        const auto& definition = *frame.asset->definition;
        const auto& data = frame.data;
        auto found = m_Materials.find(frame.asset.get());
        if (found == m_Materials.end())
        {
            auto entry = std::make_shared<MaterialEntry>(); entry->asset = frame.asset;
            entry->materials.resize(definition.m_Emitters.size());
            for (std::size_t i=0; i<definition.m_Emitters.size(); ++i)
            {
                if (!definition.m_Emitters[i] || i >= frame.asset->textures.size()) continue;
                const auto& config = definition.m_Emitters[i]->m_RendererConfig;
                if (config.m_Type == VansParticleRendererType::None) continue;
                auto material = std::make_unique<VansParticleSurfaceRenderer>();
                if (material->Initialize(scene.GetGlobalDescriptorSetLayout(), scene.GetGlobalDescriptorSet(),
                    config, frame.asset->textures[i]))
                    entry->materials[i] = std::move(material);
            }
            found = m_Materials.emplace(frame.asset.get(),std::move(entry)).first;
        }
        auto& entry = *found->second; entry.used = true;
		for (auto& material : entry.materials)
			if (material && !material->SelectFrameDescriptorSets(
				scene.GetGlobalDescriptorSet(), m_FrameSlot,
				frameResources.gbufferTargetSlot))
				VANS_LOG_ERROR("[Particle] Failed to bind frame-local surface material");
        for (const auto& range : data.emitters)
        {
            if (range.emitterIndex >= entry.materials.size() || !entry.materials[range.emitterIndex]) continue;
            const auto& config = definition.m_Emitters[range.emitterIndex]->m_RendererConfig;
            VansParticleDrawItem item; item.material = entry.materials[range.emitterIndex].get();
            const auto* previous=motion ? m_History.Previous(frame.instance,range.emitterIndex,frame.asset) : nullptr;
            auto* pending=motion ? &m_History.Stage(frame.instance,range.emitterIndex,frame.asset) : nullptr;

            if (range.surfaceCount && range.surfaceFirst <= data.instances.size() && range.surfaceCount <= data.instances.size()-range.surfaceFirst)
            {
                const std::size_t bytes = sizeof(VansParticleInstanceData)*range.surfaceCount;
                if (m_Staging.size()+bytes+128 > MaxUploadBytes) { ++m_Diagnostics.droppedDraws; continue; }
                if (!hasQuad)
                {
                    quadVertexOffset = AppendBytes(m_Staging,quad,sizeof(quad));
                    quadIndexOffset = AppendBytes(m_Staging,quadIndices,sizeof(quadIndices)); hasQuad = true;
                }
                std::vector<VansParticleInstanceData> instances;
                std::vector<std::uint32_t> order;
                if (range.renderSortMode == VansParticleRenderSortMode::ByDistance)
                {
                    order.resize(range.surfaceCount);
                    std::iota(order.begin(),order.end(),range.surfaceFirst);
                    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b) {
                        return (view.view*glm::vec4(data.instances[a].m_WorldPosition,1)).z < (view.view*glm::vec4(data.instances[b].m_WorldPosition,1)).z;
                    });
                    instances.reserve(order.size());
                    for (auto index : order) instances.push_back(data.instances[index]);
                }
                else instances.assign(data.instances.begin()+range.surfaceFirst,data.instances.begin()+range.surfaceFirst+range.surfaceCount);
                if(motion)
                {
                    if(!frame.instance.IsValid() || data.surfaceIdentities.size()!=data.instances.size())
                    { m_HistoryError="Particle surface snapshot has no stable identity";m_DrawItems.clear();return; }
                    if(order.empty()) { order.resize(range.surfaceCount);std::iota(order.begin(),order.end(),range.surfaceFirst); }
                    std::vector<std::uint32_t> words(std::size_t(range.surfaceCount)*13u);
                    for(std::size_t j=0;j<instances.size();++j)
                    {
                        const auto id=data.surfaceIdentities[order[j]];const auto& current=instances[j];
                        const auto* old=previous ? previous->FindSurface(id) : nullptr;
                        std::memcpy(words.data()+j*13u,old ? old : &current,sizeof(current));
                        std::uint32_t policy=old ? VANS_TRANSPARENCY_MOTION_VALID : 0u;
                        if(old && VansParticleSurfaceInputsChanged(config,*old,current)) policy|=VANS_TRANSPARENCY_MOTION_UNSTABLE;
                        words[j*13u+12u]=policy;pending->surfaces.push_back({id,current});
                    }
                    beginHistory();item.motionOffsetWords=static_cast<std::uint32_t>(AppendBytes(history,words.data(),words.size()*4u)/4u);item.motionDataAvailable=true;
                }
                Bounds bounds;
                for (const auto& instance : instances) bounds.Add(instance.m_WorldPosition,instance.m_Size*0.5f);
                item.center = bounds.Center(); item.vertexOffset = quadVertexOffset; item.indexOffset = quadIndexOffset;
                item.instanceOffset = AppendBytes(m_Staging,instances.data(),bytes);
                item.indexCount = 6; item.instanceCount = range.surfaceCount;
                item.vertexCount = 4;
                m_DrawItems.push_back(item);
            }
            if (range.ribbonFirst > data.ribbons.size() || range.ribbonCount > data.ribbons.size()-range.ribbonFirst) continue;
            for (std::uint32_t i=range.ribbonFirst; i<range.ribbonFirst+range.ribbonCount; ++i)
            {
                const auto& strip = data.ribbons[i];
                if (strip.points.size() < 2) continue;
                // 每点最多两对顶点与十二个索引，构网前检查上界，预算超限整条拒绝。
                if (m_Staging.size()+32 >= MaxUploadBytes || strip.points.size() > (MaxUploadBytes-m_Staging.size()-32)/240)
                { ++m_Diagnostics.droppedDraws; continue; }
                std::vector<VansPolylinePoint> points; points.reserve(strip.points.size());
                Bounds bounds;
                for (const auto& point : strip.points)
                { points.push_back({point.position,point.width,point.color,point.u}); bounds.Add(point.position,point.width); }
                VansPolylineMesh mesh;
                std::vector<std::uint32_t> sourcePoints;
                const VansPolylineBuildResult build =
                    VansPolylineMeshBuilder::Append(points,view.position,view.right,view.up,mesh,motion ? &sourcePoints : nullptr);
                m_Diagnostics.rejectedRibbonPoints += static_cast<std::uint32_t>(build.rejectedPointCount);
                m_Diagnostics.splitRibbonRuns += static_cast<std::uint32_t>(build.splitRunCount);
                if (!build.viewValid) { ++m_Diagnostics.droppedDraws; continue; }
                if (build.indicesAdded == 0) continue;
                if(motion)
                {
                    if(!frame.instance.IsValid()) { m_HistoryError="Ribbon snapshot has no runtime identity";m_DrawItems.clear();return; }
                    std::vector<VansParticleRenderHistory::RibbonPoint> pointHistory(strip.points.size());
                    std::vector<std::uint32_t> ordinals(mesh.vertices.size());
                    for(std::size_t v=0;v<sourcePoints.size();++v)
                    {
                        const auto source=sourcePoints[v];auto& value=pointHistory[source];const auto& point=strip.points[source];
                        value.ribbon=strip.ribbonId;value.sourceRoot=strip.hasSourceRoot && source==0u;
                        value.sequence=value.sourceRoot ? 0u : point.sequence;value.color=point.color;value.u=point.u;
                        if(value.count>=value.vertices.size()) { m_HistoryError="Ribbon point exceeded its geometry correspondence";m_DrawItems.clear();return; }
                        ordinals[v]=value.count;value.vertices[value.count++]=mesh.vertices[v].position;
                    }
                    std::vector<glm::vec4> vertices(mesh.vertices.size());
                    for(std::size_t v=0;v<vertices.size();++v)
                    {
                        const auto& point=pointHistory[sourcePoints[v]];const auto* old=previous ? previous->FindPoint(point) : nullptr;
                        const bool valid=old && old->count==point.count;
                        std::uint32_t policy=valid ? VANS_TRANSPARENCY_MOTION_VALID : 0u;
                        if(valid && (old->color!=point.color || old->u!=point.u)) policy|=VANS_TRANSPARENCY_MOTION_UNSTABLE;
                        vertices[v]=glm::vec4(valid ? old->vertices[ordinals[v]] : mesh.vertices[v].position,float(policy));
                    }
                    for(const auto& point:pointHistory) if(point.count) pending->points.push_back(point);
                    beginHistory();item.motionOffsetWords=static_cast<std::uint32_t>(AppendBytes(history,vertices.data(),vertices.size()*sizeof(glm::vec4))/4u);item.motionDataAvailable=true;
                }
                item.ribbon = true; item.center = bounds.Center(); item.instanceCount = 1;
                item.indexCount = static_cast<std::uint32_t>(build.indicesAdded);
                item.vertexCount = static_cast<std::uint32_t>(build.verticesAdded);
                item.vertexOffset = AppendBytes(m_Staging,mesh.vertices.data(),build.verticesAdded*sizeof(VansPolylineVertex));
                item.indexOffset = AppendBytes(m_Staging,mesh.indices.data(),build.indicesAdded*sizeof(std::uint32_t));
                m_DrawItems.push_back(item);
            }
        }
    }
    for (auto iterator=m_Materials.begin(); iterator!=m_Materials.end();)
    {
        if (iterator->second->used) { ++iterator; continue; }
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
    if(motion && m_DrawItems.empty() && !m_Uploads.empty())
    {
        if(!device.WaitForDevice()) { m_HistoryError="Cannot retire unused particle motion upload";return; }
        for(auto& upload:m_Uploads) if(upload && upload->buffer.GetNativeBuffer()) upload->buffer.DestroyVulkanBuffer(m_Device);
        m_Uploads.clear();
    }
    if (!m_Staging.empty())
    {
        if (m_Uploads.size() <= m_FrameSlot) m_Uploads.resize(m_FrameSlot+1);
        if (!m_Uploads[m_FrameSlot]) m_Uploads[m_FrameSlot] = std::make_unique<FrameUpload>();
        auto& upload = *m_Uploads[m_FrameSlot];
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
                for(auto& material:entry.second->materials) if(material && !material->BindCaptureHistory(upload.buffer.GetNativeBuffer(),historyOffset,history.size(),m_FrameSlot))
                { m_HistoryError="Particle motion descriptor binding failed";m_DrawItems.clear();return; }
        }
    }
    if(motion) m_History.SealFrame();
    m_Diagnostics.uploadBytes = m_Staging.size(); m_Diagnostics.drawCount = static_cast<std::uint32_t>(m_DrawItems.size());
    for (const auto& upload : m_Uploads) if (upload) m_Diagnostics.allocatedBytes += upload->capacity;
    m_Diagnostics.prepareMilliseconds = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); m_PublishedDiagnostics = m_Diagnostics;
}
}
