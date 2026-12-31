#include "VansClothGpuDeformer.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include <algorithm>
#include <cstring>
#include <glm/gtc/packing.hpp>

namespace VansGraphics
{
namespace
{
glm::vec4 Bits(glm::uvec4 value) { glm::vec4 result; std::memcpy(&result,&value,sizeof(value));return result; }
struct PoseHeader { glm::mat4 model, inverseModel; };
// 每批次阶段保留 Nsight 标记；Scene 只记录一个整批 Cloth GPU 计时。
struct ClothGpuStageMarker
{
    VkCommandBuffer command;
    ClothGpuStageMarker(VkCommandBuffer command,const char* name):command(command)
    {
        VkDebugUtilsLabelEXT label{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};label.pLabelName=name;
        label.color[0]=.2f;label.color[1]=.65f;label.color[2]=.4f;label.color[3]=1.f;
        VansVKDevice::CmdBeginDebugLabel(command,label);
    }
    ~ClothGpuStageMarker(){VansVKDevice::CmdEndDebugLabel(command);}
};

std::uint32_t AppendAdjacency(std::vector<glm::vec4>& data, const std::vector<std::uint32_t>& triangles,
    std::uint32_t count, const VansEngine::VansClothPreparedMesh* surface, std::uint32_t& incidenceOffset)
{
    const auto rangeOffset=std::uint32_t(data.size());data.resize(data.size()+count);
    std::vector<std::vector<std::uint32_t>> incident(count);
    for(std::uint32_t t=0;t<triangles.size();++t)incident[triangles[t]].push_back(t/3);
    std::vector<std::uint32_t> ids;
    for(std::uint32_t v=0;v<count;++v)
    {
        data[rangeOffset+v]=Bits({std::uint32_t(ids.size()),std::uint32_t(incident[v].size()),
            surface?surface->surfaceFrameNeighbors[v]:0u,surface?surface->surfaceFrameTriangles[v]/3:0u});
        ids.insert(ids.end(),incident[v].begin(),incident[v].end());
    }
    incidenceOffset=std::uint32_t(data.size());
    for(std::size_t i=0;i<ids.size();i+=4)
    {
        glm::uvec4 word(0);for(unsigned k=0;k<4 && i+k<ids.size();++k)word[k]=ids[i+k];
        data.push_back(Bits(word));
    }
    return rangeOffset;
}
}

VansClothGpuDeformer::~VansClothGpuDeformer()
{
    if(!m_Device)return;
    auto* manager=VansVKDescriptorManager::GetInstance();
    manager->DestroyDescriptorSet(m_Sets);manager->ReleaseDescriptorSetLayout(m_Layout);
    for(auto& slot:m_Slots)
    {
        if(slot.pose.IsMapped())slot.pose.Unmap();
        for(auto* buffer:{&slot.pose,&slot.rotations,&slot.localPositions})buffer->DestroyVulkanBuffer(m_Device);
    }
    for(auto& buffer:m_World)buffer.DestroyVulkanBuffer(m_Device);
    m_StaticUpload.DestroyVulkanBuffer(m_Device);
    m_Static.DestroyVulkanBuffer(m_Device);
}

bool VansClothGpuDeformer::Initialize(VkDevice device,const VansEngine::VansClothPreparedMesh& mesh,
    const std::vector<VkBuffer>& vertices,const std::vector<VkBuffer>& history,std::string& error)
{
    VANS_ASSERT_RENDER_THREAD();error.clear();
    if(m_Device || vertices.size()!=m_Slots.size() || history.size()!=m_Slots.size())
    {error="Cloth GPU cache requires one uninitialized owner and retired frame slots";return false;}
    m_Device=device;m_Particles=std::uint32_t(mesh.cookParticles.size());
    m_VerticesCount=std::uint32_t(mesh.restLocalVertices.size());m_SurfaceSkinning=mesh.hasSurfaceSkinning;
    m_Vertices=vertices;m_History=history;
    auto& shaders=VansShaderManager::Get();
    m_Frames=shaders.FindComputeShader("ClothSurfaceFrames");m_Skin=shaders.FindComputeShader("ClothSkinCache");
    m_Pack=shaders.FindComputeShader("ClothPackVertices");
    if(!m_Frames || !m_Skin || !m_Pack){error="Cloth GPU cache shaders are not loaded";return false;}
    // Static table, addressed in vec4 words. Header ABI is shared by ClothGpuMesh.glsl.
    std::vector<glm::vec4> data(5,glm::vec4(0));
    const auto proxyTriangles=std::uint32_t(data.size());
    for(std::size_t t=0;t<mesh.particleTriangles.size();t+=3)
        data.push_back(Bits({mesh.particleTriangles[t],mesh.particleTriangles[t+1],mesh.particleTriangles[t+2],0u}));
    std::uint32_t proxyIds=0,proxyRanges=0;
    if(m_SurfaceSkinning)proxyRanges=AppendAdjacency(data,mesh.particleTriangles,m_Particles,&mesh,proxyIds);
    const auto restFrames=std::uint32_t(data.size());
    for(const auto& frame:mesh.restSurfaceFrames)for(unsigned axis=0;axis<3;++axis)data.emplace_back(frame[axis],0);
    const auto renderTriangles=std::uint32_t(data.size());
    std::vector<std::uint8_t> orientation(m_VerticesCount);
    for(std::size_t t=0;t<mesh.originalTriangles.size();t+=3)
    {
        const auto a=mesh.originalTriangles[t],b=mesh.originalTriangles[t+1],c=mesh.originalTriangles[t+2];
        const glm::vec2 uv1(mesh.texCoords[b*2]-mesh.texCoords[a*2],mesh.texCoords[b*2+1]-mesh.texCoords[a*2+1]);
        const glm::vec2 uv2(mesh.texCoords[c*2]-mesh.texCoords[a*2],mesh.texCoords[c*2+1]-mesh.texCoords[a*2+1]);
        const float determinant=uv1.x*uv2.y-uv1.y*uv2.x;
        AccumulateClothUvOrientation(orientation,a,b,c,determinant);
        data.push_back(Bits({a,b,c,0u}));data.emplace_back(uv2.y,uv1.y,-uv2.x,uv1.x);
        data.emplace_back(std::abs(determinant)>1.e-8f?1.f/determinant:0.f,0,0,0);
    }
    std::uint32_t renderIds=0;
    const auto renderRanges=AppendAdjacency(data,mesh.originalTriangles,m_VerticesCount,nullptr,renderIds);
    const auto bindings=std::uint32_t(data.size());
    for(const auto& e:mesh.surfaceEmbeddings)
    {data.push_back(Bits({e.particles[0],e.particles[1],e.particles[2],0u}));data.emplace_back(e.weights,0);data.emplace_back(e.restOffset,0);}
    const auto uv=std::uint32_t(data.size());
    for(std::size_t v=0;v<mesh.restLocalVertices.size();++v)
    {
        // UVs are static. Preserve the existing importer/GLM half rounding once,
        // rather than relying on hardware-specific tie rounding every frame.
        auto value=Bits({0u,0u,glm::packHalf2x16(glm::vec2(mesh.texCoords[v*2],mesh.texCoords[v*2+1])),orientation[v]});
        value.x=mesh.texCoords[v*2];value.y=mesh.texCoords[v*2+1];data.push_back(value);
    }
    data[0]=Bits({m_Particles,m_VerticesCount,mesh.packedStride,m_SurfaceSkinning?1u:0u});
    data[1]=Bits({proxyTriangles,proxyRanges,proxyIds,restFrames});
    data[2]=Bits({renderTriangles,renderRanges,renderIds,bindings});
    data[3]=Bits({uv,0u,0u,0u});data[4]=glm::vec4(mesh.initialScale,0);
    const auto staticBytes=data.size()*sizeof(glm::vec4);
    if(!m_Static.CreatVulkanBuffer(m_Device,staticBytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT) ||
        !m_StaticUpload.CreatVulkanBuffer(m_Device,staticBytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
        !m_StaticUpload.SetBufferData(data.data(),0,staticBytes))
    {error="Cloth GPU topology upload failed";return false;}
    for(auto& slot:m_Slots)
    {
        if(!slot.pose.CreatVulkanBuffer(m_Device,sizeof(PoseHeader)+m_Particles*sizeof(glm::vec4),VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) || !slot.pose.PersistentMap() ||
            !slot.rotations.CreatVulkanBuffer(m_Device,std::max(16u,m_Particles*48u),VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !slot.localPositions.CreatVulkanBuffer(m_Device,m_VerticesCount*sizeof(glm::vec4),VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
        {error="Cloth GPU pose/cache allocation failed";return false;}
    }
    for(auto& buffer:m_World)if(!buffer.CreatVulkanBuffer(m_Device,m_VerticesCount*sizeof(glm::vec4),VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
    {error="Cloth GPU accepted-history allocation failed";return false;}
    auto* manager=VansVKDescriptorManager::GetInstance();
    std::vector<VkDescriptorSetLayoutBinding> bindingsLayout;
    for(unsigned i=0;i<7;++i)bindingsLayout.push_back({i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    if(!manager->CreateDesciptorSetLayout(bindingsLayout,m_Layout) ||
        !manager->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(m_Slots.size(),m_Layout),m_Sets,VansDescriptorLifetimeRole::ScenePersistent))
    {error="Cloth GPU cache descriptor allocation failed";return false;}
    manager->BeginDescriptorUpdate();
    for(std::size_t i=0;i<m_Slots.size();++i)
    {
        auto& slot=m_Slots[i];slot.world=std::uint32_t(i);
        const VkBuffer buffers[]={m_Static.GetNativeBuffer(),slot.pose.GetNativeBuffer(),slot.rotations.GetNativeBuffer(),
            slot.localPositions.GetNativeBuffer(),vertices[i],m_World[slot.world].GetNativeBuffer(),history[i]};
        for(unsigned b=0;b<7;++b)manager->WriteBufferDescriptor(m_Sets[i],b,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{buffers[b],0,VK_WHOLE_SIZE}});
    }
    manager->CommitDescriptorUpdates();
    for(auto* shader:{m_Frames,m_Skin,m_Pack})if(!shader->GetComputePipeline(m_Device,{m_Layout}))
    {error="Cloth GPU cache pipeline creation failed";return false;}
    return true;
}

void VansClothGpuDeformer::RetireSlot(std::uint32_t slot)
{
    VANS_ASSERT_RENDER_THREAD();
    // This runs even for an unchanged/paused pose, after its frame slot retired.
    if(m_TopologyReady && slot==m_TopologyUploadSlot && m_StaticUpload.GetNativeBuffer())
        m_StaticUpload.DestroyVulkanBuffer(m_Device);
}

bool VansClothGpuDeformer::Prepare(std::uint32_t slot,const VansRenderClothGeometry& geometry,std::string& error)
{
    VANS_ASSERT_RENDER_THREAD();error.clear();
    if(slot>=m_Slots.size() || geometry.simulationParticles.size()!=m_Particles)
    {error="Cloth GPU pose no longer matches its topology";return false;}
    PoseHeader header{geometry.model,glm::inverse(geometry.model)};
    auto& target=m_Slots[slot];
    if(target.world==m_AcceptedWorld)
    {
        bool found=false;
        for(std::uint32_t candidate=0;candidate<m_World.size();++candidate)
        {
            if(candidate==m_AcceptedWorld)continue;
            bool used=false;
            for(std::uint32_t other=0;other<m_Slots.size();++other)if(other!=slot && m_Slots[other].world==candidate)used=true;
            if(!used){target.world=candidate;found=true;break;}
        }
        if(!found){error="Cloth GPU cache cannot overwrite an accepted or in-flight result";return false;}
        auto* manager=VansVKDescriptorManager::GetInstance();manager->BeginDescriptorUpdate();
        manager->WriteBufferDescriptor(m_Sets[slot],5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{m_World[target.world].GetNativeBuffer(),0,VK_WHOLE_SIZE}});
        manager->CommitDescriptorUpdates();
    }
    auto& pose=m_Slots[slot].pose;
    pose.UpdateMapped(&header,0,sizeof(header));
    pose.UpdateMapped(geometry.simulationParticles.data(),sizeof(header),m_Particles*sizeof(glm::vec4));
    return true;
}

void VansClothGpuDeformer::RecordBatch(VansVKCommandBuffer& command,const std::vector<Dispatch>& jobs)
{
    VANS_ASSERT_RENDER_THREAD();
    if(jobs.empty())return;
    bool generate=false,frames=false,history=false;
    for(const auto& job:jobs)
    {
        generate=generate||job.generate;
        frames=frames||(job.generate&&job.deformer->m_SurfaceSkinning);
        history=history||(job.copyHistory && (!job.resetHistory || !job.generate));
    }
    const auto barrier=[&](VkPipelineStageFlags source,VkPipelineStageFlags destination,
        VkAccessFlags written,VkAccessFlags access)
    {
        VkMemoryBarrier value{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        value.srcAccessMask=written;value.dstAccessMask=access;
        command.PipelineBarrier(source,destination,{value});
    };
    // 各实例缓冲彼此独立；同阶段无实例间屏障，让小网格的 dispatch 可以重叠占满 GPU。
    // 仅阶段边界建立整批读写依赖，保持原来的姿态、打包与已接受历史语义。
    if(history)
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
    {
        ClothGpuStageMarker marker(command.GetVKCommandBuffer(),"Cloth History And Topology");
        for(const auto& job:jobs)
        {
            auto& owner=*job.deformer;auto& target=owner.m_Slots[job.slot];
            if(!owner.m_TopologyReady)
            {
                command.CopyBuffer(owner.m_StaticUpload.GetNativeBuffer(),owner.m_Static.GetNativeBuffer(),0,0,owner.m_Static.GetBufferSize());
                owner.m_TopologyCopyRecorded=true;owner.m_TopologyUploadSlot=job.slot;
            }
            if(job.copyHistory && (!job.resetHistory || !job.generate))
                command.CopyBuffer(owner.m_World[job.resetHistory?target.world:owner.m_AcceptedWorld].GetNativeBuffer(),
                    owner.m_History[job.slot],0,0,owner.m_World[target.world].GetBufferSize());
        }
    }
    if(generate)
    {
        barrier(VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        if(frames)
        {
            {
                ClothGpuStageMarker marker(command.GetVKCommandBuffer(),"Cloth Surface Frames");
                for(const auto& job:jobs)if(job.generate&&job.deformer->m_SurfaceSkinning)
                {
                    auto& owner=*job.deformer;
                    command.EnsureComputeShader(*owner.m_Frames,{owner.m_Layout});
                    command.DispatchCompute(*owner.m_Frames,(owner.m_Particles+63)/64,1,1,{owner.m_Sets[job.slot]});
                }
            }
            barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        }
        {
            ClothGpuStageMarker marker(command.GetVKCommandBuffer(),"Cloth Skin Cache");
            for(const auto& job:jobs)if(job.generate)
            {
                auto& owner=*job.deformer;
                command.EnsureComputeShader(*owner.m_Skin,{owner.m_Layout});
                command.DispatchCompute(*owner.m_Skin,(owner.m_VerticesCount+63)/64,1,1,{owner.m_Sets[job.slot]});
            }
        }
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        {
            ClothGpuStageMarker marker(command.GetVKCommandBuffer(),"Cloth Normals And Pack");
            for(const auto& job:jobs)if(job.generate)
            {
                auto& owner=*job.deformer;const glm::uvec4 constants(job.resetHistory?1u:0u,0,0,0);
                command.EnsureComputeShader(*owner.m_Pack,{owner.m_Layout});
                command.DispatchCompute(*owner.m_Pack,(owner.m_VerticesCount+63)/64,1,1,{owner.m_Sets[job.slot]},&constants,sizeof(constants));
            }
        }
    }
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_SHADER_READ_BIT);
}

void VansClothGpuDeformer::AppendFrameResources(VansFrameSubmitNode& node,std::uint32_t slot,bool generate,bool copyHistory,bool resetHistory) const
{
    const auto append=[&](const char* name,const VansVKBuffer& buffer,VkPipelineStageFlags stages,VkAccessFlags access,bool write)
    {
        node.resources.push_back({std::string(name)+":"+std::to_string(reinterpret_cast<std::uintptr_t>(buffer.GetNativeBuffer())),stages,access,
            VK_IMAGE_LAYOUT_UNDEFINED,false,write,true,false,VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer())});
    };
    const auto& target=m_Slots[slot];
    if(generate)
    {
        append("ClothTopology",m_Static,
            static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|(!m_TopologyReady?VK_PIPELINE_STAGE_TRANSFER_BIT:0)),
            static_cast<VkAccessFlags>(VK_ACCESS_SHADER_READ_BIT|(!m_TopologyReady?VK_ACCESS_TRANSFER_WRITE_BIT:0)),!m_TopologyReady);
        append("ClothPose",target.pose,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,false);
        append("ClothFrames",target.rotations,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,true);
        append("ClothLocalPositions",target.localPositions,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,true);
        append("ClothCurrentWorld",m_World[target.world],VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,true);
    }
    if(copyHistory && (!resetHistory || !generate))
        append("ClothHistorySource",m_World[resetHistory?target.world:m_AcceptedWorld],VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false);
}

void VansClothGpuDeformer::ResolveFrame(bool accepted,std::uint32_t slot)
{
    if(accepted){m_AcceptedWorld=m_Slots[slot].world;if(m_TopologyCopyRecorded)m_TopologyReady=true;}
    m_TopologyCopyRecorded=false;
}
}
