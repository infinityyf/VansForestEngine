#include "VansVegetationSystem.h"
#include "../VulkanCore/VansMesh.h"
#include "../VansShaderManager.h"
#include "../../AssetCore/VansVegetationWindData.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cstring>
#include <limits>

namespace VansGraphics
{
namespace
{
struct TreeWindStateGPU {glm::vec4 angle{0.f},velocity{0.f};glm::mat4 model{1.f};};
struct TreeWindPoseGPU {glm::mat4 current{1.f},previous{1.f};};
static_assert(sizeof(TreeWindStateGPU)==96 && sizeof(TreeWindPoseGPU)==128);
constexpr uint32_t NoWindSlot=std::numeric_limits<uint32_t>::max();
float WindReservationRadius(float distance,float hysteresis)
{
    const float radius=distance*(1.f+hysteresis);
    // CPU 双精度筛选保守包住 GPU 浮点距离的边界；它只预留槽，不决定风 LOD。
    return radius+std::max(.001f,radius*8.f*std::numeric_limits<float>::epsilon());
}

void UploadWindBuffer(VkDevice device,VansVKBuffer& buffer,const void* data,size_t bytes)
{
    if(bytes==0 || bytes>size_t(std::numeric_limits<int>::max()))
        throw std::runtime_error("Vegetation wind buffer exceeds upload capacity");
    if(!buffer.CreatVulkanBuffer(device,bytes,VK_FORMAT_R32_SFLOAT,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
        !buffer.SetBufferData(data,0,int(bytes))) throw std::runtime_error("Vegetation wind buffer upload failed");
}


}

void VansVegetationSystem::InitializeTreeWind()
{
    m_TreeWindViewPosition.reset();m_TreeWindViewRadius=0;m_TreeWindEntries.clear();m_TreeWindNeighborhood.Clear();
    for (auto& frame:m_TreeWindFrames) {frame.prepared=false;frame.count=0;}

    const Vans::VansVegetationWindData* source=nullptr;
    for(const auto& part:m_TreeParts)
        if(part.lod==0 && part.mesh && !part.mesh->GetVegetationWindData().Empty())
        {source=&part.mesh->GetVegetationWindData();break;}
    const TreeWindPoseGPU identity;
    if(!source)
    {
        UploadWindBuffer(m_Device,m_TreeWindPoseBuffer,&identity,sizeof(identity));
        const TreeWindOwnerGPU owner{};
        UploadWindBuffer(m_Device,m_TreeWindOwnerBuffer,&owner,sizeof(owner));
        for(auto& frame:m_TreeWindFrames)
        {
            UploadWindBuffer(m_Device,frame.slotMap,&NoWindSlot,sizeof(NoWindSlot));
            frame.prepared=true;
        }
        return;
    }
    // Static LOD1 / billboard parts deliberately do not carry the source rig.
    for(const auto& part:m_TreeParts) if(part.lod==0)
    {
        const auto& wind=part.mesh->GetVegetationWindData();
        if(wind.bones.size()!=source->bones.size() || wind.vertices.size()!=part.mesh->GetMeshVertexCount() ||
            std::memcmp(wind.bones.data(),source->bones.data(),source->bones.size()*sizeof(source->bones[0]))!=0)
            throw std::runtime_error("LOD0 tree parts must share the baked wind hierarchy and complete vertex data");
    }
    m_TreeWindBoneCount=uint32_t(source->bones.size());
    const auto& lod=m_TreeLodSettings.value();
    const float radius=WindReservationRadius(lod.midDistance,lod.hysteresis);
    std::vector<glm::vec3> roots;roots.reserve(m_TreeInstancesCPU.size());
    for(const auto& instance:m_TreeInstancesCPU)roots.emplace_back(instance.modelMatrix[3]);
    m_TreeWindCapacity=m_TreeWindNeighborhood.Build(roots,radius);
    const uint64_t elements=uint64_t(m_TreeWindCapacity)*m_TreeWindBoneCount;
    if(elements>uint64_t(std::numeric_limits<int>::max())/sizeof(TreeWindPoseGPU))
        throw std::runtime_error("LOD0 tree wind capacity exceeded");
    std::vector<TreeWindStateGPU> states(static_cast<size_t>(elements));
    std::vector<TreeWindPoseGPU> poses(static_cast<size_t>(elements));
    std::vector<TreeWindOwnerGPU> owners(m_TreeWindCapacity);
    m_TreeWindSlots.assign(m_TreeInstancesCPU.size(),NoWindSlot);
    m_TreeWindFreeSlots.clear();
    for(uint32_t slot=0;slot<m_TreeWindCapacity;++slot)m_TreeWindFreeSlots.push_back(slot);
    for(size_t i=0;i<states.size();++i)
        states[i].model=glm::inverse(glm::make_mat4(source->bones[i%m_TreeWindBoneCount].inverseBind.data()));
    UploadWindBuffer(m_Device,m_TreeWindBoneBuffer,source->bones.data(),source->bones.size()*sizeof(source->bones[0]));
    UploadWindBuffer(m_Device,m_TreeWindStateBuffer,states.data(),states.size()*sizeof(states[0]));
    UploadWindBuffer(m_Device,m_TreeWindPoseBuffer,poses.data(),poses.size()*sizeof(poses[0]));
    UploadWindBuffer(m_Device,m_TreeWindOwnerBuffer,owners.data(),owners.size()*sizeof(owners[0]));
    std::vector<glm::uvec2> entries(m_TreeWindCapacity,glm::uvec2(0));
    for(auto& frame:m_TreeWindFrames)
    {
        UploadWindBuffer(m_Device,frame.slotMap,m_TreeWindSlots.data(),m_TreeWindSlots.size()*sizeof(uint32_t));
        UploadWindBuffer(m_Device,frame.entries,entries.data(),entries.size()*sizeof(entries[0]));
    }
    m_TreeWindShader=VansShaderManager::Get().FindComputeShader("TreeWind");
    if(!m_TreeWindShader)throw std::runtime_error("TreeWind compute shader is unavailable");
    VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeWind(
        m_TreeWindLayout,m_TreeWindSets,VansCommandRecordingConfig::MaximumFramesInFlight);
    if(m_TreeWindSets.size()!=m_TreeWindFrames.size())
        throw std::runtime_error("LOD0 wind descriptor allocation failed");
    auto* descriptors=VansVKDescriptorManager::GetInstance();descriptors->BeginDescriptorUpdate();
    for(uint32_t slot=0;slot<m_TreeWindFrames.size();++slot)
    {
        const std::array<VansVKBuffer*,7> buffers{&m_TreeInstanceBuffer,&m_TreeWindBoneBuffer,
            &m_TreeWindStateBuffer,&m_TreeWindPoseBuffer,&m_TreeWindFrames[slot].entries,
            &m_TreeLodStateBuffer,&m_TreeWindOwnerBuffer};
        for(uint32_t i=0;i<buffers.size();++i)
            descriptors->WriteBufferDescriptor(m_TreeWindSets[slot],i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{buffers[i]->GetNativeBuffer(),0,buffers[i]->GetBufferSize()}});
    }
    descriptors->CommitDescriptorUpdates();
    VANS_LOG("[TreeWind] LOD0 pool: bones="<<m_TreeWindBoneCount<<" instances="<<m_TreeInstancesCPU.size()
        <<" capacity="<<m_TreeWindCapacity<<" statePoseBytes="<<elements*(sizeof(TreeWindStateGPU)+sizeof(TreeWindPoseGPU)));
}

void VansVegetationSystem::PrepareTreeWindView(const glm::vec3& cameraPosition,uint32_t frameSlot)
{
    if(!m_TreeWindBoneCount)return;
    VANS_PROFILE_SCOPE("Vegetation::TreeWindView",Vans::ProfileCategory::RenderPrepare);
    if(!std::isfinite(cameraPosition.x)||!std::isfinite(cameraPosition.y)||!std::isfinite(cameraPosition.z))
        throw std::invalid_argument("Tree wind view position must be finite");
    auto& frame=m_TreeWindFrames.at(frameSlot);
    const auto& lod=m_TreeLodSettings.value();
    const double radius=WindReservationRadius(lod.midDistance,lod.hysteresis);
    const bool sameView=m_TreeWindViewPosition && glm::all(glm::equal(*m_TreeWindViewPosition,cameraPosition)) &&
        m_TreeWindViewRadius==radius;
    if (!sameView)
    {
        const double radiusSquared=radius*radius;
        const auto candidate=[&](size_t i) {
            const glm::dvec3 delta=glm::dvec3(m_TreeInstancesCPU[i].modelMatrix[3])-glm::dvec3(cameraPosition);
            return glm::dot(delta,delta)<=radiusSquared;
        };
        // Reservations are shared across slots. Any view change invalidates BOTH uploads,
        // including A->B->A; a slot's previous camera cannot identify this mapping.
        // 所有可能分配内存的 CPU 准备先完成，失败时原槽映射和成员仍可重试。
        std::vector<uint32_t> nearby;
        m_TreeWindNeighborhood.Query(cameraPosition,float(radius),nearby);
        nearby.erase(std::remove_if(nearby.begin(),nearby.end(),
            [&](uint32_t i){return !candidate(i);}),nearby.end());
        if(nearby.size()>m_TreeWindCapacity)
            throw std::runtime_error("Tree wind neighbourhood capacity invariant failed");
        m_TreeWindEntries.reserve(m_TreeWindCapacity);
        // 仅先前预留的实例可能离开；按原实例顺序回收，保留槽身份。
        for(const auto& entry:m_TreeWindEntries)
            if(m_TreeWindSlots[entry.x]!=NoWindSlot && !candidate(entry.x))
            {m_TreeWindFreeSlots.push_back(m_TreeWindSlots[entry.x]);m_TreeWindSlots[entry.x]=NoWindSlot;}
        m_TreeWindEntries.clear();
        for(const uint32_t i:nearby)
        {
            if(m_TreeWindSlots[i]==NoWindSlot)
            {
                if(m_TreeWindFreeSlots.empty())throw std::runtime_error("Tree wind neighbourhood capacity invariant failed");
                m_TreeWindSlots[i]=m_TreeWindFreeSlots.back();m_TreeWindFreeSlots.pop_back();
            }
            m_TreeWindEntries.emplace_back(i,m_TreeWindSlots[i]);
        }
        m_TreeWindViewPosition=cameraPosition;m_TreeWindViewRadius=radius;
        for (auto& target:m_TreeWindFrames) target.prepared=false;
    }
    // Simulation advances every frame even when residency and the two upload slots are unchanged.
    ++m_TreeWindFrameSerial;if(!m_TreeWindFrameSerial)++m_TreeWindFrameSerial;
    if (!frame.prepared &&
        (!frame.slotMap.SetBufferData(m_TreeWindSlots.data(),0,int(m_TreeWindSlots.size()*sizeof(uint32_t))) ||
        (!m_TreeWindEntries.empty()&&!frame.entries.SetBufferData(m_TreeWindEntries.data(),0,int(m_TreeWindEntries.size()*sizeof(m_TreeWindEntries[0]))))))
        throw std::runtime_error("LOD0 wind view upload failed");
    frame.count=uint32_t(m_TreeWindEntries.size());frame.serial=m_TreeWindFrameSerial;frame.prepared=true;
}

void VansVegetationSystem::InitializeTreeWindVertices(TreeDrawConfigGPU& config)
{
    if(config.visibilityGroupIndex==0)
        config.windVertexBuffer=config.mesh->CaptureVegetationWindVertexBuffer(m_Device);
    else
    {
        // All static parts share one legal descriptor placeholder, never an N-vertex rig.
        if(!m_TreeStaticWindVertexBuffer)
        {
            auto device=m_Device;
            auto buffer=std::shared_ptr<VansVKBuffer>(new VansVKBuffer,[device](VansVKBuffer* p) mutable {
                p->DestroyVulkanBuffer(device);delete p;
            });
            const Vans::VansVegetationWindVertex empty;
            UploadWindBuffer(m_Device,*buffer,&empty,sizeof(empty));
            m_TreeStaticWindVertexBuffer=std::move(buffer);
        }
        config.windVertexBuffer=m_TreeStaticWindVertexBuffer;
    }
}

void VansVegetationSystem::UpdateTreeWind(VansVKCommandBuffer& command,float deltaTime,bool sameQueue,uint32_t frameSlot)
{
    if(m_TreeWindBoneCount==0)return;
    const auto& frame=m_TreeWindFrames.at(frameSlot);
    if(!frame.prepared)throw std::runtime_error("TreeWind requires the current prepared view");
    if(!frame.count)return;
    VANS_PROFILE_SCOPE("Vegetation::TreeWindRecord",Vans::ProfileCategory::CommandRecord);
    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"Vegetation Tree Wind",
        sameQueue?Vans::VansGpuQueueLane::Graphics:Vans::VansGpuQueueLane::Compute);
    TreeWindPushConstants pc;
    pc.directionSpeed=m_WindCurrent.directionSpeed;
    pc.gust=m_WindCurrent.gust;
    pc.phase=m_WindCurrent.phase;pc.phaseDelta=m_WindCurrent.phaseDelta;
    pc.deltaTime=deltaTime;pc.boneCount=m_TreeWindBoneCount;
    pc.instanceCount=frame.count;
    pc.frameSerial=frame.serial;
    pc.cooperative=TreeWindUseCooperative(pc.boneCount,pc.instanceCount)?1u:0u;
    command.EnsureComputeShader(*m_TreeWindShader,{m_TreeWindLayout});
    command.DispatchCompute(*m_TreeWindShader,TreeWindDispatchGroups(pc.instanceCount,pc.cooperative!=0),1,1,
        {m_TreeWindSets.at(frameSlot)},&pc,sizeof(pc));
    if(sameQueue)
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,{barrier});
    }
}

void VansVegetationSystem::CleanupTreeWind(VkDevice device)
{
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    descriptors->DestroyDescriptorSet(m_TreeWindSets);m_TreeWindSets.clear();
    descriptors->ReleaseDescriptorSetLayout(m_TreeWindLayout);m_TreeWindLayout=VK_NULL_HANDLE;
    for(auto* buffer:{&m_TreeWindBoneBuffer,&m_TreeWindStateBuffer,&m_TreeWindPoseBuffer,&m_TreeWindOwnerBuffer})
        buffer->DestroyVulkanBuffer(device);
    for(auto& frame:m_TreeWindFrames)
    {frame.entries.DestroyVulkanBuffer(device);frame.slotMap.DestroyVulkanBuffer(device);frame.count=0;frame.prepared=false;}
    m_TreeStaticWindVertexBuffer.reset();m_TreeWindSlots.clear();m_TreeWindFreeSlots.clear();m_TreeWindNeighborhood.Clear();
    m_TreeWindViewPosition.reset();m_TreeWindViewRadius=0;std::vector<glm::uvec2>().swap(m_TreeWindEntries);
    m_TreeWindCapacity=0;m_TreeWindFrameSerial=0;
    m_TreeWindBoneCount=0;m_WindCurrent={};m_PreviousWindPhase={};m_TreeWindShader=nullptr;
}
}
