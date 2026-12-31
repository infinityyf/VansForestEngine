#include "VansClothRenderBinding.h"
#include "VansClothGpuDeformer.h"
#include "../VansDrawSubmission.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansProfiler.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"

#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace VansGraphics
{
VansClothRenderBinding::VansClothRenderBinding(std::shared_ptr<const VansEngine::VansClothPreparedMesh> mesh)
    :m_Mesh(std::move(mesh))
{
}

VansClothRenderBinding::~VansClothRenderBinding()
{
    if (m_Device == VK_NULL_HANDLE) return;
    m_Gpu.reset();
    if (!m_Descriptors.empty()) VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(m_Descriptors);
    for (auto& slot : m_Slots)
    {
        if (slot.staging.IsMapped()) slot.staging.Unmap();
        slot.staging.DestroyVulkanBuffer(m_Device);
        slot.vertices.DestroyVulkanBuffer(m_Device);
        slot.previousWorld.DestroyVulkanBuffer(m_Device);
    }
}

bool VansClothRenderBinding::Initialize(VkDevice device, VkDescriptorSetLayout layout, VkDescriptorSet dummySet, std::string& error)
{
    error.clear();
    if (m_Device != VK_NULL_HANDLE || !device || !layout || !dummySet || !m_Mesh || m_Mesh->restLocalVertices.empty())
    { error = "Cloth render binding requires an uninitialized owner, mesh and valid deformation descriptors"; return false; }
    m_Device = device;
    const auto count = m_Mesh->restLocalVertices.size();
    const VkDeviceSize vertexBytes = count * m_Mesh->packedStride * sizeof(std::uint16_t);
    const VkDeviceSize historyBytes = count * sizeof(glm::vec4);
    for (auto& slot : m_Slots)
    {
        if (!slot.vertices.CreatVulkanBuffer(m_Device, vertexBytes, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
            !slot.previousWorld.CreatVulkanBuffer(m_Device, historyBytes, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
        { error = "Cloth frame-slot geometry allocation failed"; return false; }
    }
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    if (!descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(m_Slots.size(), layout), m_Descriptors,
            VansDescriptorLifetimeRole::ScenePersistent))
    { error = "Cloth frame-slot descriptor allocation failed"; return false; }
    std::vector<VkCopyDescriptorSet> copies;
    for (auto set : m_Descriptors)
        for (std::uint32_t binding = 0; binding < 4; ++binding)
        {
            VkCopyDescriptorSet copy{};
            copy.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
            copy.srcSet = dummySet; copy.srcBinding = binding;
            copy.dstSet = set; copy.dstBinding = binding; copy.descriptorCount = 1;
            copies.push_back(copy);
        }
    vkUpdateDescriptorSets(m_Device, 0, nullptr, std::uint32_t(copies.size()), copies.data());
    descriptors->BeginDescriptorUpdate();
    for (std::size_t slot = 0; slot < m_Slots.size(); ++slot)
        descriptors->WriteBufferDescriptor(m_Descriptors[slot], VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{m_Slots[slot].previousWorld.GetNativeBuffer(), 0, VK_WHOLE_SIZE}});
    descriptors->CommitDescriptorUpdates();
    return true;
}

bool VansClothRenderBinding::BuildFrame(const std::vector<glm::vec3>& particles, const glm::mat4& model,
    float thickness, VansRenderClothFrameData& frame, std::string& error)
{
    // One CPU producer per binding; RenderThread consumes only immutable geometry.
    error.clear();
    if (!m_Mesh || particles.size() != m_Mesh->initialWorldParticles.size())
    { error = "Cloth presentation shape differs from its prepared mesh"; return false; }
    if(m_CachedGeometry && m_CachedGeometry->simulationParticles.empty() && m_CachedGeometry->model==model && m_SourceThickness==thickness && m_CpuSourceParticles==particles)
    {frame.geometry=m_CachedGeometry;frame.bounds=m_CachedGeometry->bounds;return true;}
    VANS_PROFILE_SCOPE("Cloth::NormalsAndPack",Vans::ProfileCategory::RenderPrepare);
    const auto count=m_Mesh->restLocalVertices.size();
    m_Local.resize(count);m_Normals.resize(count);m_Tangents.resize(count);m_Bitangents.resize(count);
    std::shared_ptr<VansRenderClothGeometry> geometry;
    for(const auto& candidate:m_GeometryPool)
        if(candidate.use_count()==1){geometry=candidate;break;}
    if(!geometry)
    {
        geometry=std::make_shared<VansRenderClothGeometry>();
        constexpr auto PoolLimit=2*VansCommandRecordingConfig::MaximumFramesInFlight+2;
        if(m_GeometryPool.size()<PoolLimit)m_GeometryPool.push_back(geometry);
    }
    geometry->simulationParticles.clear();geometry->model=model;geometry->mesh=m_Mesh;
    const auto inverse = glm::inverse(model);
    VansEngine::VansClothSurfacePositions(*m_Mesh,particles,model,m_SurfaceScratch,m_WorldSurface);
    for (std::size_t vertex = 0; vertex < m_Local.size(); ++vertex)
        m_Local[vertex] = glm::vec3(inverse * glm::vec4(m_WorldSurface[vertex],1));
    std::fill(m_Normals.begin(), m_Normals.end(), glm::vec3(0));
    std::fill(m_Tangents.begin(), m_Tangents.end(), glm::vec3(0));
    std::fill(m_Bitangents.begin(), m_Bitangents.end(), glm::vec3(0));
    const auto& triangles = m_Mesh->originalTriangles;
    const auto& uv = m_Mesh->texCoords;
    if(m_TriangleUv.empty())
    {
        m_TriangleUv.reserve(triangles.size()/3);
        m_UvOrientation.assign(count,0);
        for(std::size_t t=0;t<triangles.size();t+=3)
        {
            const auto a=triangles[t],b=triangles[t+1],c=triangles[t+2];
            const glm::vec2 duv1(uv[b*2]-uv[a*2],uv[b*2+1]-uv[a*2+1]);
            const glm::vec2 duv2(uv[c*2]-uv[a*2],uv[c*2+1]-uv[a*2+1]);
            const float determinant=duv1.x*duv2.y-duv1.y*duv2.x;
            AccumulateClothUvOrientation(m_UvOrientation,a,b,c,determinant);
            m_TriangleUv.push_back({{duv2.y,duv1.y,-duv2.x,duv1.x},
                std::abs(determinant)>1.e-8f?1.f/determinant:0.f});
        }
    }
    for (std::size_t t = 0; t < triangles.size(); t += 3)
    {
        const auto a = triangles[t], b = triangles[t+1], c = triangles[t+2];
        const auto e1 = m_Local[b] - m_Local[a], e2 = m_Local[c] - m_Local[a];
        const auto normal = glm::cross(e1, e2);
        const auto& coefficients=m_TriangleUv[t/3];
        const auto uvFrame=coefficients.coefficients;
        const auto tangent=coefficients.inverseDeterminant*(uvFrame.x*e1-uvFrame.y*e2);
        const auto bitangent=coefficients.inverseDeterminant*(uvFrame.z*e1+uvFrame.w*e2);
        for (auto v : {a,b,c}) { m_Normals[v] += normal; m_Tangents[v] += tangent; m_Bitangents[v] += bitangent; }
    }
    const auto stride = m_Mesh->packedStride;
    geometry->simulatedVertices.resize(m_Local.size()*stride);
    geometry->currentWorldPositions.resize(m_Local.size());
    glm::vec3 minimum((std::numeric_limits<float>::max)()), maximum(-(std::numeric_limits<float>::max)());
    const auto normalized = [](glm::vec3 value, glm::vec3 fallback)
    { const float length = glm::length(value); return length > 1.0e-8f ? value/length : fallback; };
    for (std::size_t v = 0; v < m_Local.size(); ++v)
    {
        const auto position = m_Local[v];
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
            glm::any(glm::greaterThan(glm::abs(position), glm::vec3(65504.0f))))
        { error = "Cloth deformed local position exceeds the finite half-float geometry range"; return false; }
        const auto normal = normalized(m_Normals[v], glm::vec3(0,0,1));
        auto* out = geometry->simulatedVertices.data()+v*stride;
        const float values[] = {position.x,position.y,position.z,uv[v*2],uv[v*2+1],normal.x,normal.y,normal.z};
        for (unsigned i=0;i<8;++i) out[i]=glm::packHalf1x16(values[i]);
        if (stride==12)
        {
            const auto orthogonal=m_Tangents[v]-normal*glm::dot(normal,m_Tangents[v]);
            const float tangentLength=glm::length(orthogonal);
            // 正常 UV 切线不消费退化回退，避免额外计算叉积与归一化。
            const auto tangent=tangentLength>1.0e-8f?orthogonal/tangentLength:
                normalized(glm::cross(std::abs(normal.y)<0.9f?glm::vec3(0,1,0):glm::vec3(0,0,1),normal),glm::vec3(1,0,0));
            const float sign=m_UvOrientation[v]==1?1.f:m_UvOrientation[v]==2?-1.f:
                (glm::dot(glm::cross(normal,tangent),m_Bitangents[v])<0?-1.f:1.f);
            out[8]=glm::packHalf1x16(tangent.x);out[9]=glm::packHalf1x16(tangent.y);
            out[10]=glm::packHalf1x16(tangent.z);out[11]=glm::packHalf1x16(sign);
        }
        // 历史严格对应实际上传的半精度顶点，避免量化误差制造静止速度。
        const auto world=model*glm::vec4(glm::unpackHalf1x16(out[0]),glm::unpackHalf1x16(out[1]),glm::unpackHalf1x16(out[2]),1);
        geometry->currentWorldPositions[v]=world;
        minimum=glm::min(minimum,glm::vec3(world));maximum=glm::max(maximum,glm::vec3(world));
    }
    geometry->bounds=MakeRenderBoundsFromLocalAABB(minimum-glm::vec3(thickness),maximum+glm::vec3(thickness),glm::mat4(1));
    m_CpuSourceParticles=particles;m_SourceThickness=thickness;
    m_CachedGeometry=std::move(geometry);frame.geometry=m_CachedGeometry;frame.bounds=m_CachedGeometry->bounds;
    return true;
}

bool VansClothRenderBinding::BuildGpuFrame(const std::vector<glm::vec3>& particles,const glm::mat4& model,
    float thickness,VansRenderClothFrameData& frame,std::string& error)
{
    error.clear();
    if(!m_Mesh || particles.size()!=m_Mesh->initialWorldParticles.size())
    {error="Cloth presentation shape differs from its prepared mesh";return false;}
    if(m_CachedGeometry && !m_CachedGeometry->simulationParticles.empty() && m_CachedGeometry->model==model &&
        m_SourceThickness==thickness &&
        std::equal(particles.begin(),particles.end(),m_CachedGeometry->simulationParticles.begin(),
            m_CachedGeometry->simulationParticles.end(),
            [](const glm::vec3& particle,const glm::vec4& cached){return particle==glm::vec3(cached);}))
    {frame.geometry=m_CachedGeometry;frame.bounds=m_CachedGeometry->bounds;return true;}
    VANS_PROFILE_SCOPE("Cloth::PublishSimulationPose",Vans::ProfileCategory::RenderPrepare);
    std::shared_ptr<VansRenderClothGeometry> geometry;
    for(const auto& candidate:m_GeometryPool)if(candidate.use_count()==1){geometry=candidate;break;}
    if(!geometry)
    {
        geometry=std::make_shared<VansRenderClothGeometry>();
        constexpr auto limit=2*VansCommandRecordingConfig::MaximumFramesInFlight+2;
        if(m_GeometryPool.size()<limit)m_GeometryPool.push_back(geometry);
    }
    const auto inverse=glm::inverse(model);
    glm::vec3 minimum((std::numeric_limits<float>::max)()),maximum(-minimum),localMaximum(0);
    geometry->simulationParticles.resize(particles.size());
    for(std::size_t p=0;p<particles.size();++p)
    {
        const auto world=particles[p],local=glm::vec3(inverse*glm::vec4(world,1));
        for(unsigned axis=0;axis<3;++axis)if(!std::isfinite(world[axis]) || !std::isfinite(local[axis]))
        {error="Cloth GPU pose contains a nonfinite particle";return false;}
        geometry->simulationParticles[p]=glm::vec4(world,1);
        minimum=glm::min(minimum,world);maximum=glm::max(maximum,world);localMaximum=glm::max(localMaximum,glm::abs(local));
    }
    localMaximum+=glm::vec3(m_Mesh->surfaceEnvelope)/m_Mesh->initialScale;
    if(glm::any(glm::greaterThan(localMaximum,glm::vec3(65504.f))))
    {error="Cloth GPU surface envelope exceeds the finite half-float geometry range";return false;}
    glm::vec3 quantization(0);
    const auto localError=localMaximum*(1.f/2048.f)+glm::vec3(1.f/16777216.f);
    for(unsigned axis=0;axis<3;++axis)quantization+=glm::abs(glm::vec3(model[axis]))*localError[axis];
    const auto margin=glm::vec3(m_Mesh->surfaceEnvelope+thickness)+quantization;
    geometry->model=model;geometry->mesh=m_Mesh;geometry->currentWorldPositions.clear();geometry->simulatedVertices.clear();
    geometry->bounds=MakeRenderBoundsFromLocalAABB(minimum-margin,maximum+margin,glm::mat4(1));
    // GPU 不可变 payload 已保存相同粒子；只保留 CPU 模式实际需要的比较缓存。
    m_CpuSourceParticles.clear();m_SourceThickness=thickness;m_CachedGeometry=geometry;
    frame.geometry=geometry;frame.bounds=geometry->bounds;return true;
}

bool VansClothRenderBinding::PrepareSlot(std::uint32_t slot,const VansRenderClothFrameData& frame,std::string& error)
{
    VANS_ASSERT_RENDER_THREAD();error.clear();
    const bool gpu=frame.geometry && !frame.geometry->simulationParticles.empty();
    if(slot>=m_Slots.size() || !frame.geometry || (!gpu &&
        (frame.geometry->simulatedVertices.size()*sizeof(std::uint16_t)!=m_Slots[slot].vertices.GetBufferSize() ||
        frame.geometry->currentWorldPositions.size()*sizeof(glm::vec4)!=m_Slots[slot].previousWorld.GetBufferSize())))
    {error="Cloth immutable frame no longer matches its slot geometry";return false;}
    if(m_Gpu)m_Gpu->RetireSlot(slot);
    auto& target=m_Slots[slot];
    m_PendingGeometry=frame.geometry;
    const bool sameMode=m_PreviousGeometry && m_PreviousGeometry->simulationParticles.empty()==!gpu;
    m_PendingHistoryGeometry=sameMode && m_HistoryResetFrame==frame.historyResetFrame?m_PreviousGeometry:frame.geometry;
    m_UploadVertices=target.geometry!=m_PendingGeometry;
    m_UploadHistory=target.previousGeometry!=m_PendingHistoryGeometry;
    m_PendingGpu=gpu;m_ResetGpuHistory=!sameMode || m_HistoryResetFrame!=frame.historyResetFrame;
    if(gpu)
    {
        if(!m_Gpu)
        {
            m_Gpu=std::make_unique<VansClothGpuDeformer>();std::vector<VkBuffer> vertices,history;
            for(const auto& s:m_Slots){vertices.push_back(s.vertices.GetNativeBuffer());history.push_back(s.previousWorld.GetNativeBuffer());}
            if(!m_Gpu->Initialize(m_Device,*m_Mesh,vertices,history,error)){m_Gpu.reset();return false;}
        }
        if(m_UploadVertices && !m_Gpu->Prepare(slot,*frame.geometry,error))return false;
        m_ResetGpuHistory=m_ResetGpuHistory || !m_Gpu->HasAcceptedFrame();
        m_ActiveSlot=slot;m_HasPending=true;m_PendingHistoryResetFrame=frame.historyResetFrame;return true;
    }
    if(!target.staging.GetNativeBuffer() &&
        (!target.staging.CreatVulkanBuffer(m_Device,target.vertices.GetBufferSize()+target.previousWorld.GetBufferSize(),VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) || !target.staging.PersistentMap()))
    {error="Cloth CPU skinning staging allocation failed";return false;}
    auto* mapped=static_cast<std::uint8_t*>(target.staging.GetMappedPtr());
    if(m_UploadVertices)std::memcpy(mapped,frame.geometry->simulatedVertices.data(),std::size_t(target.vertices.GetBufferSize()));
    if(m_UploadHistory)std::memcpy(mapped+target.vertices.GetBufferSize(),
        m_PendingHistoryGeometry->currentWorldPositions.data(),std::size_t(target.previousWorld.GetBufferSize()));
    m_ActiveSlot=slot;m_HasPending=true;m_PendingHistoryResetFrame=frame.historyResetFrame;
    return true;
}

void VansClothRenderBinding::RecordUploads(VansVKCommandBuffer& command,const std::vector<VansClothRenderBinding*>& bindings)
{
    VANS_ASSERT_RENDER_THREAD();
    std::vector<VansClothGpuDeformer::Dispatch> jobs;
    std::vector<VansClothRenderBinding*> cpu;
    for(auto* binding:bindings)
    {
        if(!binding || binding->m_ActiveSlot>=binding->m_Slots.size() || !binding->m_HasPending ||
            (!binding->m_UploadVertices&&!binding->m_UploadHistory))continue;
        if(binding->m_PendingGpu)
        {
            if(jobs.empty())jobs.reserve(bindings.size());
            jobs.push_back({binding->m_Gpu.get(),binding->m_ActiveSlot,binding->m_UploadVertices,binding->m_UploadHistory,binding->m_ResetGpuHistory});
        }
        else
        {
            if(cpu.empty())cpu.reserve(bindings.size());
            cpu.push_back(binding);
        }
    }
    if(jobs.empty() && cpu.empty())return;
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Cloth Deformation");
    for(auto* binding:cpu)binding->RecordCpuUploads(command);
    VansClothGpuDeformer::RecordBatch(command,jobs);
}

void VansClothRenderBinding::RecordCpuUploads(VansVKCommandBuffer& command)
{
    if(m_ActiveSlot>=m_Slots.size() || !m_HasPending || (!m_UploadVertices && !m_UploadHistory))return;
    auto& slot=m_Slots[m_ActiveSlot];const auto bytes=slot.vertices.GetBufferSize();
    std::vector<VkBufferMemoryBarrier> barriers;
    const auto barrier=[&](VkBuffer buffer,VkAccessFlags access)
    {
        VkBufferMemoryBarrier value{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        value.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;value.dstAccessMask=access;
        value.srcQueueFamilyIndex=value.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        value.size=VK_WHOLE_SIZE;value.buffer=buffer;barriers.push_back(value);
    };
    if(m_UploadVertices)
    {
        command.CopyBuffer(slot.staging.GetNativeBuffer(),slot.vertices.GetNativeBuffer(),0,0,bytes);
        barrier(slot.vertices.GetNativeBuffer(),VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_SHADER_READ_BIT);
    }
    if(m_UploadHistory)
    {
        command.CopyBuffer(slot.staging.GetNativeBuffer(),slot.previousWorld.GetNativeBuffer(),bytes,0,slot.previousWorld.GetBufferSize());
        barrier(slot.previousWorld.GetNativeBuffer(),VK_ACCESS_SHADER_READ_BIT);
    }
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,{},barriers);
}

bool VansClothRenderBinding::ApplyGeometry(VansDrawPacket& packet) const
{
    if(m_ActiveSlot>=m_Slots.size() || packet.descriptorSets.size()<4)return false;
    packet.geometry.vertexBuffer=m_Slots[m_ActiveSlot].vertices.GetNativeBuffer();
    packet.geometry.vertexOffset=0;packet.descriptorSets[3]=m_Descriptors[m_ActiveSlot];
    return true;
}

void VansClothRenderBinding::ResolveRecordedFrame(bool accepted)
{
    if(!m_HasPending)return;
    if(accepted)
    {
        auto& slot=m_Slots[m_ActiveSlot];slot.geometry=m_PendingGeometry;slot.previousGeometry=m_PendingHistoryGeometry;
        m_PreviousGeometry=m_PendingGeometry;m_HistoryResetFrame=m_PendingHistoryResetFrame;
    }
    else
    {
        // A failed submit may have executed an earlier upload. Never infer
        // physical slot contents from a rejected frame's logical history.
        m_Slots[m_ActiveSlot].geometry.reset();m_Slots[m_ActiveSlot].previousGeometry.reset();
    }
    if(m_PendingGpu)m_Gpu->ResolveFrame(accepted,m_ActiveSlot);
    m_PendingGeometry.reset();m_PendingHistoryGeometry.reset();
    m_HasPending=m_UploadVertices=m_UploadHistory=false;
}

void VansClothRenderBinding::AppendUploadResources(VansFrameSubmitNode& node) const
{
    if(m_ActiveSlot>=m_Slots.size() || !m_HasPending || (!m_UploadVertices && !m_UploadHistory))return;
    const auto& slot=m_Slots[m_ActiveSlot];
    const auto write=[&](const char* name,const VansVKBuffer& buffer,VkPipelineStageFlags stage,VkAccessFlags access)
    {
        node.resources.push_back({std::string(name)+":"+std::to_string(reinterpret_cast<std::uintptr_t>(buffer.GetNativeBuffer())),
            stage,access,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,false,VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer())});
    };
    if(m_PendingGpu)
    {
        m_Gpu->AppendFrameResources(node,m_ActiveSlot,m_UploadVertices,m_UploadHistory,m_ResetGpuHistory);
        if(m_UploadVertices)write("ClothVertices",slot.vertices,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT);
        const bool seed=m_ResetGpuHistory && m_UploadVertices;
        if(seed || m_UploadHistory)write("ClothPreviousWorld",slot.previousWorld,
            seed?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:VK_PIPELINE_STAGE_TRANSFER_BIT,
            seed?VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_TRANSFER_WRITE_BIT);
    }
    else
    {
        if(m_UploadVertices)write("ClothVertices",slot.vertices,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
        if(m_UploadHistory)write("ClothPreviousWorld",slot.previousWorld,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
    }
}

void VansClothRenderBinding::AppendDrawResources(VansFrameSubmitNode& node) const
{
    if(m_ActiveSlot>=m_Slots.size())return;
    const auto& slot=m_Slots[m_ActiveSlot];
    const auto read=[&](const char* name,const VansVKBuffer& buffer,VkPipelineStageFlags stage,VkAccessFlags access)
    {
        node.resources.push_back({std::string(name)+":"+std::to_string(reinterpret_cast<std::uintptr_t>(buffer.GetNativeBuffer())),
            stage,access,VK_IMAGE_LAYOUT_UNDEFINED,false,false,true,false,VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer())});
    };
    read("ClothVertices",slot.vertices,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
    read("ClothPreviousWorld",slot.previousWorld,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
}
}
