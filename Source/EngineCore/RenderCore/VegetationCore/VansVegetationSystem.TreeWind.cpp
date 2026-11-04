#include "VansVegetationSystem.h"
#include "../VulkanCore/VansMesh.h"
#include "../VansShaderManager.h"
#include "../../AssetCore/VansVegetationWindData.h"
#include "../../PcgCore/VansPcgRuntimePolicy.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <glm/gtc/type_ptr.hpp>
#include <cstring>
#include <limits>
#include <map>
#include <set>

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

// A radius-R neighbourhood intersects at most the 3x3 cells of a grid of width R.
// Count every possible centre cell (including empty cells adjacent to occupied ones).
// This is a conservative capacity bound for every camera position, not a LOD selector.
uint32_t WindNeighbourhoodCapacity(const std::vector<TreeInstanceGPU>& instances,float radius)
{
    using Key=std::pair<int64_t,int64_t>;
    std::map<Key,uint32_t> counts;
    std::set<Key> centres;
    const auto coordinate=[&](float value) {
        const double cell=std::floor(double(value)/radius);
        if(!std::isfinite(cell) || std::abs(cell)>Vans::MaximumExactPcgCellCoordinate)
            throw std::invalid_argument("Tree wind neighbourhood coordinate exceeds exact capacity");
        return int64_t(cell);
    };
    for(const auto& instance:instances)
    {
        Key key{coordinate(instance.modelMatrix[3].x),coordinate(instance.modelMatrix[3].z)};
        ++counts[key];
        for(int x=-1;x<=1;++x)for(int z=-1;z<=1;++z)
            centres.emplace(key.first+x,key.second+z);
    }
    uint32_t maximum=1;
    for(const auto& key:centres)
    {
        uint32_t sum=0;
        for(int x=-1;x<=1;++x)for(int z=-1;z<=1;++z)
        {
            const auto found=counts.find({key.first+x,key.second+z});
            if(found!=counts.end())sum+=found->second;
        }
        maximum=std::max(maximum,sum);
    }
    return maximum;
}
}

void VansVegetationSystem::InitializeTreeWind()
{
    m_TreeWindViewPosition.reset();m_TreeWindViewRadius=0;m_TreeWindEntries.clear();
    for (auto& frame:m_TreeWindFrames) {frame.prepared=false;frame.count=0;}

    const Vans::VansVegetationWindData* source=nullptr;
    for(const auto& part:m_TreeParts)
        if(part.lod==0 && part.mesh && !part.mesh->GetVegetationWindData().Empty())
        {source=&part.mesh->GetVegetationWindData();break;}
    const TreeWindPoseGPU identity;
    if(!source)
    {
        UploadWindBuffer(m_Device,m_TreeWindPoseBuffer,&identity,sizeof(identity));
        const glm::uvec4 owner(0);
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
    m_TreeWindCapacity=WindNeighbourhoodCapacity(m_TreeInstancesCPU,radius);
    const uint64_t elements=uint64_t(m_TreeWindCapacity)*m_TreeWindBoneCount;
    if(elements>uint64_t(std::numeric_limits<int>::max())/sizeof(TreeWindPoseGPU))
        throw std::runtime_error("LOD0 tree wind capacity exceeded");
    std::vector<TreeWindStateGPU> states(static_cast<size_t>(elements));
    std::vector<TreeWindPoseGPU> poses(static_cast<size_t>(elements));
    std::vector<glm::uvec4> owners(m_TreeWindCapacity,glm::uvec4(0));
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
        for(size_t i=0;i<m_TreeWindSlots.size();++i)
            if(m_TreeWindSlots[i]!=NoWindSlot && !candidate(i))
            {m_TreeWindFreeSlots.push_back(m_TreeWindSlots[i]);m_TreeWindSlots[i]=NoWindSlot;}
        m_TreeWindEntries.clear();m_TreeWindEntries.reserve(m_TreeWindCapacity);
        for(uint32_t i=0;i<m_TreeWindSlots.size();++i) if(candidate(i))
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
    pc.directionSpeed=m_TreeWindCurrent.directionSpeed;
    pc.phase=m_TreeWindCurrent.phase;pc.phaseDelta=m_TreeWindCurrent.phaseDelta;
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
    m_TreeStaticWindVertexBuffer.reset();m_TreeWindSlots.clear();m_TreeWindFreeSlots.clear();
    m_TreeWindViewPosition.reset();m_TreeWindViewRadius=0;std::vector<glm::uvec2>().swap(m_TreeWindEntries);
    m_TreeWindCapacity=0;m_TreeWindFrameSerial=0;
    m_TreeWindBoneCount=0;m_TreeWindCurrent={};m_TreeWindPrevious={};m_TreeWindShader=nullptr;
}
}
