#include "VansParticleGpuDispatch.h"
#include "VansParticleRenderSystem.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../../ParticleCore/VansParticleCompute.h"
#include "../../Util/VansProfiler.h"
#include <unordered_map>
#include <cstring>
#include <map>

namespace VansGraphics
{
namespace
{
constexpr uint32_t BlockSize=128;
enum Stage { Batch, Block, Prefix, Merge, Gather, Count };
struct Parameters
{
    float radiusScale=0;
    uint32_t count=0,pageStart=0,pages=0;
    uint32_t code=0,endCode=0,drawStart=0,drawCount=0;
    uint32_t source=0,destination=0,blocks=0,sorted=0;
    uint32_t inputKeys=0,outputKeys=0,span=0,baseCount=0;
    glm::vec4 depth{};
};
static_assert(sizeof(Parameters)==80 && offsetof(Parameters,depth)==64);
static_assert(sizeof(VkDrawIndexedIndirectCommand)==20);
struct Cached
{
    std::weak_ptr<const VansParticleBirthPage> page;
    uint32_t offset=0,fieldEnd=0;
};
struct Location
{
    glm::vec3 center;
    uint32_t base,draw,history,source,sortKeys=0;
};
struct Slot
{
    // Four storage bindings even on devices exposing only the Vulkan minimum.
    VansVKBuffer births,vertices,program,scratch;
    std::array<VkDeviceSize,4> capacity{};
    bool idle=false,fieldsReady=false;
    VkDeviceSize historyBytes=0;
    std::vector<Cached> cache;
    VkDeviceSize Bytes() const {return capacity[0]+capacity[1]+capacity[2]+capacity[3];}
    void Release(VkDevice device)
    {
        for (auto* buf:{&births,&vertices,&program,&scratch})
            if (buf->GetNativeBuffer()) buf->DestroyVulkanBuffer(device);
        capacity={};
        historyBytes=0;
        fieldsReady=false;
        cache.clear();
    }
};
}
struct VansParticleGpuDispatch::State
{
    VkDevice device=VK_NULL_HANDLE;
    VansComputeShader* shaders[Count]{};
    VkDescriptorSetLayout layout=VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets;
    std::array<Slot,VansCommandRecordingConfig::MaximumFramesInFlight> slots;
    uint32_t active=UINT32_MAX;
    std::vector<Parameters> batches,jobs;
    std::vector<glm::vec4> words;
    // Pages are immutable. Keep only the previous transform/program inputs, never previous GPU buffers.
    using PageInputs = std::array<glm::vec4,6>;
    std::unordered_map<std::shared_ptr<const VansParticleBirthPage>, PageInputs> previous, current;
    bool resetHistory=false,recorded=false,multiBlock=false;
    uint32_t fieldSlots=0;
    std::unordered_map<const VansParticleOutputRange*,Location> offsets;
    ~State()
    {
        for (auto& slot:slots) slot.Release(device);
        if (!sets.empty()) VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(sets);
        if (layout) VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);
    }

    bool Allocate(uint32_t index,std::array<VkDeviceSize,4> needed,VkDeviceSize limit)
    {
        if (!layout)
        {
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            for (uint32_t i=0;i<4;++i)
                bindings.push_back({i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
            if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,layout,sets,
                VansCommandRecordingConfig::MaximumFramesInFlight)) return false;
        }
        if (index>=sets.size()) return false;
        const char* names[]={"ParticleBatch","ParticleBlock","ParticlePrefix","ParticleMerge","ParticleGather"};
        const int stages=jobs.empty() ? 1 : multiBlock ? Count : Prefix;
        for (int i=0;i<stages;++i)
        {
            shaders[i]=VansShaderManager::Get().FindComputeShader(names[i]);
            if (!shaders[i] || !shaders[i]->GetComputePipeline(device,{layout})) return false;
        }
        auto& slot=slots[index];
        VansVKBuffer* buffers[]={&slot.births,&slot.vertices,&slot.program,&slot.scratch};
        for (auto size:needed) if (size>limit) return false;
        bool changed=false;
        for (uint32_t i=0;i<4;++i)
        {
            if (slot.capacity[i]>=needed[i]) continue;
            changed=true;
            auto& buffer=*buffers[i];
            if (!i) slot.cache.clear();
            if (i==1) slot.fieldsReady=false;
            if (buffer.GetNativeBuffer()) buffer.DestroyVulkanBuffer(device);
            const bool host=i==0 || i==2;
            const auto size=std::min(limit,(needed[i]+65535)&~VkDeviceSize(65535));
            VkBufferUsageFlags usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            if (i==1) usage|=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            if (i==3) usage|=VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            if (!buffer.CreatVulkanBuffer(device,size,VK_FORMAT_UNDEFINED,usage,host ?
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
                || (host && !buffer.PersistentMap()))
            {
                slot.Release(device);
                return false;
            }
            slot.capacity[i]=size;
        }
        if (changed)
        {
            auto* descriptors=VansVKDescriptorManager::GetInstance();
            descriptors->BeginDescriptorUpdate();
            for (uint32_t i=0;i<4;++i)
                descriptors->WriteBufferDescriptor(sets[index],i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    {{buffers[i]->GetNativeBuffer(),0,slot.capacity[i]}});
            descriptors->CommitDescriptorUpdates();
        }
        return true;
    }
    // Vertex order is logical. Keep physical birth addresses stable when a
    // different page expires. Only a fragmented frame slot needs repacking.
    struct PageUpload
    {
        const VansParticleGpuBatch* batch;
        uint32_t word,count,offset=UINT32_MAX;
        bool resident=false;
        uint32_t fieldEnd=0;
        bool reuseField=false;
        uint32_t Storage() const { return batch->page->StorageRecords(); }
    };
    std::vector<PageUpload> uploads;
    void UploadBirths(Slot& slot,VansParticleRenderDiagnostics& stats)
    {
        bool unchanged=slot.cache.size()==uploads.size();
        if (unchanged) for (size_t i=0;i<uploads.size();++i)
        {
            if (slot.cache[i].page.lock()!=uploads[i].batch->page) { unchanged=false; break; }
            uploads[i].offset=slot.cache[i].offset;
            uploads[i].reuseField=slot.fieldsReady && uploads[i].fieldEnd==slot.cache[i].fieldEnd;
        }
        if (!unchanged)
        {
            std::unordered_map<const VansParticleBirthPage*,Cached> resident;
            for (auto& old:slot.cache)
                if (auto page=old.page.lock()) resident.emplace(page.get(),old);
            std::vector<std::pair<uint32_t,uint32_t>> occupied;
            for (auto& request:uploads)
            {
                auto previous=resident.find(request.batch->page.get());
                request.offset=UINT32_MAX;
                if (previous==resident.end()) continue;
                request.offset=previous->second.offset;
                request.reuseField=slot.fieldsReady && request.fieldEnd==previous->second.fieldEnd;
                request.resident=true;
                occupied.emplace_back(request.offset,request.Storage());
                resident.erase(previous);
            }
            std::sort(occupied.begin(),occupied.end());
            uint32_t cursor=0;
            std::multimap<uint32_t,uint32_t> holes;
            for (auto [offset,count]:occupied)
            {
                if (offset>cursor) holes.emplace(offset-cursor,cursor);
                cursor=offset+count;
            }
            const uint32_t limit=uint32_t(slot.capacity[0]/sizeof(VansParticleBirthRecord));
            if (cursor<limit) holes.emplace(limit-cursor,cursor);
            auto send=[&](PageUpload& request,uint32_t offset)
            {
                request.offset=offset;
                const auto bytes=request.count*sizeof(VansParticleBirthRecord);
                const auto& page=*request.batch->page;
                const auto at=offset*sizeof(VansParticleBirthRecord);
                slot.births.UpdateMapped(page.records.data(),at,bytes);
                const auto extra=page.styles.size()*sizeof(glm::vec4);
                if (extra) slot.births.UpdateMapped(page.styles.data(),at+bytes,extra);
                stats.birthUploadBytes+=bytes+extra;
            };
            bool repack=false;
            for (auto& request:uploads)
            {
                if (request.offset!=UINT32_MAX) continue;
                const auto sizeNeeded=request.Storage();
                auto hole=holes.lower_bound(sizeNeeded);
                if (hole==holes.end()) {repack=true;break;}
                const auto [size,offset]=*hole;
                holes.erase(hole);
                if (size>sizeNeeded) holes.emplace(size-sizeNeeded,offset+sizeNeeded);
                request.offset=offset;
            }
            cursor=0;
            slot.cache.resize(uploads.size());
            for (size_t i=0;i<uploads.size();++i)
            {
                auto& request=uploads[i];
                if (repack || !request.resident)
                    send(request,repack ? cursor : request.offset);
                cursor+=request.Storage();
                slot.cache[i]={request.batch->page,request.offset,request.fieldEnd};
            }
        }
        for (auto& request:uploads)
        {
            // Storage range is capped at 32-bit bytes; the high bit of a
            // record offset is free to mark an optional per-birth style tail.
            const uint32_t address=request.offset | (request.batch->page->styles.empty() ? 0u : 0x80000000u);
            std::memcpy(&words[request.word].w,&address,sizeof(address));
            if (request.fieldEnd && request.reuseField) stats.residentFieldSlots+=request.count;
            if (request.fieldEnd && !request.reuseField)
                words[request.word+4].w=-float(request.fieldEnd);
        }
        slot.fieldsReady=false;
    }

    // Independent emitters with one workgroup can share a dispatch. Only the
    // common view is pushed. Each group reads its own 64-byte parameter record.
    // Their output offsets and indirect commands retain the original draw order.
    void PackSmall(std::vector<Parameters>& passes, uint32_t maxGroups, VkDeviceSize limit)
    {
        if (passes.size()<2) return;
        const size_t count=std::count_if(passes.begin(),passes.end(),[](auto& p){return p.blocks==1;});
        if (count<2 || count>maxGroups || words.size()+4*count>limit/sizeof(glm::vec4)) return;
        Parameters table;
        table.pageStart=uint32_t(words.size());
        table.blocks=uint32_t(count);
        table.depth=passes.front().depth;
        words.resize(words.size()+4*count);
        auto* dst=words.data()+table.pageStart;
        size_t kept=0;
        for (const auto& p:passes)
        {
            if (p.blocks!=1) { passes[kept++]=p; continue; }
            std::memcpy(dst,&p,offsetof(Parameters,depth));
            dst+=4;
        }
        passes.resize(kept);
        passes.push_back(table); // pages==0 denotes a table, never a live emitter.
    }

    // Pages of an emitter share one dispatch and one vertex stream. Only a mix
    // of sorted and unsorted outputs needs two orderings of the same points.
    void Plan(const VansRenderParticleFrameData& frame,const glm::vec4& depth,uint32_t& first,
        uint32_t& vertices,uint32_t& scratch,VansParticleRenderDiagnostics& stats,bool capture)
    {
        const auto& outputs=frame.data->outputs;
        for (size_t begin=0,end=0;begin<outputs.size();begin=end)
        {
            end=begin+1;
            const auto& range=outputs[begin];
            if (range.gpuBatch==UINT32_MAX) continue;
            while (end<outputs.size() && outputs[end].gpuBatch==range.gpuBatch) ++end;
            Parameters p;
            p.depth=depth;
            p.source=vertices;
            p.pageStart=uint32_t(words.size());
            p.pages=range.gpuBatchCount;
            glm::vec3 center(0);
            for (uint32_t i=0;i<p.pages;++i)
            {
                const auto& b=frame.data->gpuBatches[range.gpuBatch+i];
                center+=b.Center()*float(b.alive);
                words.emplace_back(float(p.count),b.age,b.integratedSeconds,b.alpha);
                uploads.push_back({&b,uint32_t(words.size()),uint32_t(b.page->records.size())});
                words.emplace_back(b.displacement,0);
                words.emplace_back(b.velocityChange,b.velocityScale);
                words.push_back(b.colorScale);
                words.push_back(b.colorOffset);
                if (b.program->force)
                {
                    fieldSlots+=uploads.back().count;
                    uploads.back().fieldEnd=fieldSlots;
                }
                words.emplace_back(b.sizeScale,glm::radians(b.angleDegrees),b.sprite,float(uploads.back().fieldEnd));
                p.count+=uint32_t(b.page->records.size());
            }
            if (capture)
            {
                // In Batch, span is the destination of six history words per birth.
                p.span = scratch;
                scratch += p.count * 6u;
                for (uint32_t i=0; i<p.pages; ++i)
                {
                    const auto& page = frame.data->gpuBatches[range.gpuBatch+i].page;
                    auto& inputs = current[page];
                    std::copy_n(words.data()+p.pageStart+6u*i,6u,inputs.begin());
                    auto old = previous.find(page);
                    if (resetHistory || old == previous.end())
                    {
                        words.resize(words.size()+6u);
                        words[words.size()-6u].x = -1.f;
                    }
                    else words.insert(words.end(),old->second.begin(),old->second.end());
                }
            }
            center/=float(range.surfaceCount);
            // Shared stream must cover every output. Motion capture owns stable
            // primitive IDs, so never drop slots there. Tiny jobs stay single-pass.
            if (!capture && p.count>=BlockSize)
            {
                for (size_t i=begin;i<end;++i)
                {
                    const auto flat=frame.asset->firstOutput[range.emitterIndex]+outputs[i].outputIndex;
                    const auto* mesh=frame.asset->textures[flat].mesh.get();
                    p.radiusScale=std::max(p.radiusScale,mesh ? mesh->radius : .707107f);
                }
            }
            p.blocks=(p.count+BlockSize-1)/BlockSize;
            first+=p.count;
            vertices+=p.count;
            const auto& program=*frame.data->gpuBatches[range.gpuBatch].program;
            if (program.force)
            {
                words.push_back(program.force->centerRadius);
                words.push_back(program.force->axisDrag);
                words.push_back(program.force->strength);
            }
            p.code=uint32_t(words.size());
            words.insert(words.end(),program.words.begin(),program.words.end());
            p.endCode=uint32_t(words.size());
            if (p.endCode>p.code) stats.programPoints+=range.surfaceCount;
            for (uint32_t sorted=0;sorted<(capture ? 1u : 2u);++sorted)
            {
                auto job=p;
                job.sorted=sorted;
                job.drawStart=uint32_t(words.size());
                job.drawCount=0;
                const bool compact=sorted || program.perPointAge || p.radiusScale>0;
                job.destination=compact ? vertices : p.source;
                const uint32_t history = capture && compact ? scratch : p.span;
                if (capture && compact) scratch += 6u*p.count;
                for (size_t i=begin;i<end;++i)
                {
                    const auto& out=outputs[i];
                    if (!capture && (out.renderSortMode==VansParticleRenderSortMode::ByDistance)!=bool(sorted)) continue;
                    const auto flat=frame.asset->firstOutput[out.emitterIndex]+out.outputIndex;
                    const auto* mesh=frame.asset->textures[flat].mesh.get();
                    glm::uvec4 draw(mesh ? mesh->geometry.indexCount : 6,mesh ? mesh->geometry.firstIndex : 0,
                        mesh ? uint32_t(mesh->geometry.vertexBase) : 0,scratch);
                    words.emplace_back();
                    std::memcpy(&words.back(),&draw,sizeof(draw));
                    offsets.emplace(&out,Location{center,job.destination,scratch,history,p.source});
                    scratch+=5;
                    ++job.drawCount;
                }
                if (!job.drawCount) continue;
                if (!compact)
                {
                    p.drawStart=job.drawStart;
                    p.drawCount=job.drawCount;
                    continue;
                }
                if (sorted) stats.sortedPoints+=range.surfaceCount;
                vertices+=p.count;
                job.baseCount=scratch;
                multiBlock|=job.blocks>1;
                if (job.blocks>1) scratch+=job.blocks;
                job.inputKeys=scratch;
                if (sorted || job.blocks>1) scratch+=p.count*(sorted ? 2 : 1);
                job.outputKeys=capture ? history : scratch;
                if (sorted && p.blocks>1) scratch+=p.count*2;
                if (sorted)
                {
                    // Every merge pass swaps key buffers. The fixture can inspect this
                    // existing stream without a debug dispatch or extra GPU storage.
                    uint32_t keys=job.inputKeys;
                    for (uint32_t width=BlockSize;width<job.count;width*=2)
                        keys=keys==job.inputKeys ? job.outputKeys : job.inputKeys;
                    for (size_t i=begin;i<end;++i)
                        if (outputs[i].renderSortMode==VansParticleRenderSortMode::ByDistance)
                            offsets.at(&outputs[i]).sortKeys=keys;
                }
                jobs.push_back(job);
            }
            batches.push_back(p);
        }
    }
};

VansParticleGpuDispatch::VansParticleGpuDispatch()=default;
VansParticleGpuDispatch::~VansParticleGpuDispatch()=default;
void VansParticleGpuDispatch::Shutdown() {m_State.reset();}
bool VansParticleGpuDispatch::Prepare(VansVKDevice& device,uint32_t index,bool useCompute,
    const glm::mat4& view,const std::vector<VansRenderParticleFrameData>& frames,VansParticleRenderDiagnostics& stats,bool capture,bool resetHistory)
{
    size_t points=0,live=0,storage=0;
    for (const auto& frame:frames)
        if (frame.asset && frame.data) for (const auto& batch:frame.data->gpuBatches)
        {
            points+=batch.page->records.size();
            storage+=batch.page->StorageRecords();
            live+=batch.alive;
        }
    if (!points && !m_State) return true;
    if (!useCompute) stats.cpuExpandedPoints=uint32_t(live);
    if (!m_State && !useCompute) return false;
    if (!m_State) m_State=std::make_unique<State>();
    auto& state=*m_State;
    state.device=device.GetLogicDevice();
    state.active=UINT32_MAX;
    state.recorded=false;
    state.multiBlock=false;
    state.current.clear();
    state.resetHistory=resetHistory;
    state.batches.clear();
    state.jobs.clear();
    state.uploads.clear();
    state.fieldSlots=0;
    state.words.clear();
    state.offsets.clear();
    if (index>=state.slots.size()) return false;
    auto& slot=state.slots[index];
    if (!points || !useCompute)
    {
        if (slot.idle) slot.Release(state.device);
        slot.idle=true;
        for (const auto& mem:state.slots) stats.allocatedBytes+=mem.Bytes();
        return !points;
    }
    const auto& limits=device.GetDeviceProperties().limits;
    const auto limit=limits.maxStorageBufferRange;
    auto fallback=[&] {
        state.current.clear();
        stats.cpuExpandedPoints=uint32_t(live);
        stats.programPoints=stats.sortedPoints=0;
        return false;
    };
    if (storage>limit/sizeof(VansParticleBirthRecord) || points>size_t(limits.maxComputeWorkGroupCount[0])*BlockSize)
        return fallback();
    // The entire view shares six normalized world-space planes. Expand the
    // screen edges by two pixels for projection jitter and near-edge antialiasing.
    if (!capture && points>=BlockSize)
    {
        const auto& camera=device.GetCurrentRenderViewSnapshot();
        const auto rows=glm::transpose(camera.projection*view);
        const float x=1.f+4.f/float(std::max(1u,camera.viewportWidth));
        const float y=1.f+4.f/float(std::max(1u,camera.viewportHeight));
        for (const glm::vec4& plane:{x*rows[3]+rows[0],x*rows[3]-rows[0],
            y*rows[3]+rows[1],y*rows[3]-rows[1],rows[3]+rows[2],rows[3]-rows[2]})
        {
            const auto length=glm::length(glm::vec3(plane));
            state.words.push_back(length>1.e-8f ? plane/length : glm::vec4(0));
        }
    }
    uint32_t first=0,vertices=0,scratch=capture ? 1u : 0u;
    const glm::vec4 depth{view[0][2],view[1][2],view[2][2],view[3][2]};
    for (const auto& frame:frames)
    {
        if (!frame.asset || !frame.data || frame.data->gpuBatches.empty()) continue;
        for (auto& range:frame.data->outputs)
            if (range.gpuBatch!=UINT32_MAX && (range.emitterIndex>=frame.asset->firstOutput.size() ||
                frame.asset->firstOutput[range.emitterIndex]+range.outputIndex>=frame.asset->textures.size()))
                return fallback();
        state.Plan(frame,depth,first,vertices,scratch,stats,capture);
    }
    const auto simulationCount=state.batches.size();
    const auto compactCount=state.jobs.size();
    state.PackSmall(state.batches,limits.maxComputeWorkGroupCount[0],limit);
    state.PackSmall(state.jobs,limits.maxComputeWorkGroupCount[0],limit);
    if (points!=first || !state.Allocate(index,{storage*sizeof(VansParticleBirthRecord),
        (vertices+state.fieldSlots)*sizeof(VansParticleInstanceData),state.words.size()*sizeof(glm::vec4),scratch*sizeof(uint32_t)},limit))
        return fallback();
    if (capture)
    {
        // Include dead births and the compacted output, even when only a few particles survive.
        const VkDeviceSize history=VkDeviceSize(vertices)*6u*sizeof(uint32_t) +
            state.uploads.size()*sizeof(State::PageInputs) + 2u*65535u;
        slot.historyBytes=std::max(slot.historyBytes,history);
    }
    slot.idle=false;
    state.UploadBirths(slot,stats);
    stats.uploadBytes+=state.words.size()*sizeof(glm::vec4);
    slot.program.UpdateMapped(state.words.data(),0,state.words.size()*sizeof(glm::vec4));
    state.active=index;
    stats.simulationDispatches=uint32_t(state.batches.size());
    stats.compactionDispatches=uint32_t(state.jobs.size());
    stats.savedDispatches=uint32_t(simulationCount+compactCount-state.batches.size()-state.jobs.size());
    stats.gpuBatches=uint32_t(state.uploads.size());
    stats.poolSlots=first;
    stats.fieldSlots=state.fieldSlots;
    stats.gpuPoints=uint32_t(live);
    for (const auto& mem:state.slots) stats.allocatedBytes+=mem.Bytes();
    return true;
}
void VansParticleGpuDispatch::ResolveRecordedFrame(bool accepted)
{
    if (!m_State) return;
    if (accepted) m_State->previous.swap(m_State->current);
    // PrepareRenderingFrame also cancels any unresolved attempt at frame start.
    // Consume the slot once so this empty cancellation cannot revoke a completed write.
    if (m_State->active!=UINT32_MAX)
    {
        m_State->slots[m_State->active].fieldsReady=accepted && m_State->recorded && m_State->fieldSlots>0;
        m_State->active=UINT32_MAX;
    }
    m_State->current.clear();
}
std::uint64_t VansParticleGpuDispatch::MotionResourceBytesPerSlot() const
{
    VkDeviceSize bytes=0;
    if (m_State) for (const auto& slot:m_State->slots) bytes=std::max(bytes,slot.historyBytes);
    return bytes;
}
bool VansParticleGpuDispatch::Locate(const VansParticleOutputRange& range,VansParticleDrawItem& item) const
{
    if (!m_State || m_State->active==UINT32_MAX) return false;
    const auto it=m_State->offsets.find(&range);
    if (it==m_State->offsets.end()) return false;
    const auto& slot=m_State->slots[m_State->active];
    item.center=it->second.center;
    item.instanceBuffer=slot.vertices.GetNativeBuffer();
    item.instanceOffset=VkDeviceSize(it->second.base)*sizeof(VansParticleInstanceData);
    item.casterOffset=VkDeviceSize(it->second.source)*sizeof(VansParticleInstanceData);
    item.sortKeyOffsetWords=it->second.sortKeys;
    item.motionOffsetWords=it->second.history;
    item.motionDataAvailable=it->second.history!=0;
    item.indirectBuffer=slot.scratch.GetNativeBuffer();
    item.indirectOffset=VkDeviceSize(it->second.draw)*sizeof(uint32_t);
    return true;
}
void VansParticleGpuDispatch::Record(VansVKCommandBuffer& command,uint32_t slot)
{
    if (!m_State || m_State->active!=slot || m_State->batches.empty()) return;
    auto& state=*m_State;
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Particle Batch");
    const std::vector<VkDescriptorSet> sets{state.sets[slot]};
    auto dispatch=[&](Stage stage,const Parameters& p) {
        command.DispatchCompute(*state.shaders[stage],stage==Prefix ? 1 : p.blocks,1,1,sets,&p,sizeof(p));
    };
    auto sync=[&](bool draw=false) {
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.size=VK_WHOLE_SIZE;
        auto vertex=barrier;
        barrier.buffer=state.slots[slot].scratch.GetNativeBuffer();
        vertex.buffer=state.slots[slot].vertices.GetNativeBuffer();
        barrier.dstAccessMask=draw ? VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        vertex.dstAccessMask=draw ? VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,draw ?
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            {},{barrier,vertex});
    };
    // State shares the device-local vertex allocation but never overlaps draw
    // records. Order previous uses of the slot before continuing integration.
    if (state.fieldSlots) sync();
    for (auto& batch:state.batches) dispatch(Batch,batch);
    if (!state.jobs.empty())
    {
        sync();
        for (auto& job:state.jobs) dispatch(Block,job);
    }
    if (state.multiBlock)
    {
        sync();
        for (auto& job:state.jobs) if (job.pages && job.blocks>1) dispatch(Prefix,job);
        // Merge independent emitters at the same level before one barrier.
        for (uint32_t width=BlockSize;;width*=2)
        {
            bool more=false;
            for (auto& job:state.jobs) if (job.sorted && width<job.count)
            {
                job.span=width;
                dispatch(Merge,job);
                std::swap(job.inputKeys,job.outputKeys);
                more=true;
            }
            sync();
            if (!more) break;
        }
        for (auto& job:state.jobs) if (job.pages && job.blocks>1) dispatch(Gather,job);
    }
    sync(true);
    state.recorded=true;
}
}
