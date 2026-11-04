#include "VansRayTracing.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VansShaderManager.h"
#include "../VansRenderFrame.h"
#include "../GICore/VansGIFrameCost.h"
#include "../GICore/VansGIProbeGeometryCache.h"
#include "../VansRenderRuntimeConfig.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <cstring>
#include <iterator>
#include <stdexcept>

namespace VansGraphics
{
    void VansRayTracing::InitializeProbeQueue(VansVKDevice& device,VansVKCommandBuffer& command)
    {
        m_State->queueDevice=&device;
        const VkBufferUsageFlags storage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        const auto make=[&](VansVKBuffer& buffer,uint64_t bytes)
        {
            if(bytes>device.GetDeviceProperties().limits.maxStorageBufferRange ||
                !buffer.CreatVulkanBuffer(device.GetLogicDevice(),std::max<uint64_t>(bytes,16),VK_FORMAT_UNDEFINED,storage,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                throw std::runtime_error("GI queue buffer allocation exceeded its device range");
            command.FillBuffer(buffer.GetNativeBuffer(),0,buffer.GetBufferSize(),0u);
        };
        uint64_t logical=0;
        for(auto& region:m_State->m_GIRegions)
        {logical+=region.physicalProbeCount;make(region.queueControl,uint64_t(region.physicalProbeCount)*sizeof(GIProbeQueueControl));}
        if(logical>UINT32_MAX/16u)throw std::runtime_error("GI queue logical address space overflow");
        make(m_State->m_QueueInput,sizeof(GIProbeQueueFrame)+(logical+(logical+3)/4+kGIMaximumRegionCount)*sizeof(glm::uvec4));
        make(m_State->m_QueueStorage,GIProbeQueueStorageBytes(uint32_t(logical)));
        make(m_State->m_QueueStats,sizeof(GIProbeQueueStats));
        m_State->m_QueueReadbacks.resize(VansCommandRecordingConfig::MaximumFramesInFlight);
        for(auto& readback:m_State->m_QueueReadbacks)
            if(!readback.buffer.CreatVulkanBuffer(device.GetLogicDevice(),sizeof(GIProbeQueueStats),VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT) || !readback.buffer.PersistentMap())
                throw std::runtime_error("Failed to allocate delayed GI queue statistics");
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for(uint32_t binding=0;binding<9;++binding)
            bindings.push_back({binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                binding==1||binding==2||binding==5||binding==6||binding==8?kGIMaximumRegionCount:1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_State->m_QueueLayout,m_State->m_QueueSets,1))
            throw std::runtime_error("Failed to create GI queue descriptors");
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        const auto bind=[&](uint32_t binding,const VansVKBuffer& buffer)
        {descriptors->WriteBufferDescriptor(m_State->m_QueueSets[0],binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{buffer.GetNativeBuffer(),0,buffer.GetBufferSize()}});};
        bind(0,m_State->m_QueueInput);bind(3,m_State->m_QueueStorage);bind(4,m_State->m_ProbeLayoutBuffer);bind(7,m_State->m_QueueStats);
        for(uint32_t binding:{1u,2u,5u,6u,8u})
        {
            std::vector<VkDescriptorBufferInfo> buffers;
            for(uint32_t i=0;i<kGIMaximumRegionCount;++i)
            {
                const auto& region=m_State->m_GIRegions[std::min<size_t>(i,m_State->m_GIRegions.size()-1)];
                const auto& buffer=binding==1?region.queueControl:binding==2?region.workBuffer:binding==5?region.probeStateBuffer:binding==6?region.geometryIdentities:region.feedbackBuffer;
                buffers.push_back({buffer.GetNativeBuffer(),0,buffer.GetBufferSize()});
            }
            descriptors->WriteBufferDescriptor(m_State->m_QueueSets[0],binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,buffers);
        }
        descriptors->CommitDescriptorUpdates();
        m_State->m_QueueRetireShader=VansShaderManager::Get().FindComputeShader("GIProbeQueueRetire");
        if(!m_State->m_QueueRetireShader)throw std::runtime_error("Missing managed GI queue retirement shader");
        const std::array<const char*,5> names{"GIProbeQueueInit","GIProbeQueueClassify","GIProbeQueuePrefix","GIProbeQueueScatter","GIProbeQueueSelect"};
        for(size_t i=0;i<names.size();++i)
        {
            m_State->m_QueueShaders[i]=VansShaderManager::Get().FindComputeShader(names[i]);
            if(!m_State->m_QueueShaders[i])throw std::runtime_error(std::string("Missing managed GI queue shader: ")+names[i]);
        }
    }

    void VansRayTracing::DestroyProbeQueue(VkDevice device)
    {
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_State->m_QueueSets);descriptors->ReleaseDescriptorSetLayout(m_State->m_QueueLayout);
        for(auto* buffer:{&m_State->m_QueueInput,&m_State->m_QueueStorage,&m_State->m_QueueStats})buffer->DestroyVulkanBuffer(device);
        for(auto& slot:m_State->m_QueueReadbacks)slot.buffer.DestroyVulkanBuffer(device);
        m_State->m_QueueReadbacks.clear();m_State->m_QueueShaders.fill(nullptr);m_State->m_QueueRetireShader=nullptr;
    }

    void VansRayTracing::PrepareProbeQueueInput(VkFence completionFence)
    {
        auto& device=*m_State->queueDevice;
        m_State->m_QueueSlot=device.GetFrameResourceSlot();
        auto& readback=m_State->m_QueueReadbacks.at(m_State->m_QueueSlot);
        if(readback.pending)throw std::logic_error("GI statistics slot reused before its frame-context retirement");
        ++m_State->m_QueueSerial;
        if(m_State->m_QueueSerial==0)
        {
            m_State->m_QueueSerial=1;m_State->m_QueueGlobalLighting=1;
            for(uint32_t region=0;region<m_State->m_GIRegions.size();++region)
                for(uint32_t probe:m_State->m_GIRegions[region].placedProbes)
                    m_State->m_QueueEvents.push_back({region,probe,GIQueueResetPlacement,0});
        }
        auto& frame=m_State->m_QueueFrame;
        frame.frame={m_State->m_QueueSerial,m_State->m_QueueGlobalLighting,uint32_t(m_State->m_GIRegions.size()),0};
        // 几何复用只省去重新求交，光照仍然逐方向重算；同一作者预算必须约束两阶段。
        // 固定 scratch 容量保持不变，降低每帧工作量不会改变资源布局或发布语义。
        const uint32_t lightingRays=std::min(m_State->settings.placement.maxRaysPerFrame,GI_PROBE_LIGHTING_TEXELS_PER_FRAME);
        frame.limits={m_State->settings.placement.maxProbeUpdatesPerFrame,m_State->settings.placement.maxRaysPerFrame,
            m_State->settings.placement.maxRaysPerFrame,lightingRays};
        frame.worldLimits={lightingRays,lightingRays,
            m_State->settings.world.maxTraceSteps,m_State->settings.world.maxTraceSteps};
        frame.events.w=m_State->m_PendingQueryRegionResets;
        frame.events.z=GI_PROBE_LIGHTING_TEXELS_PER_FRAME;
        std::vector<std::vector<uint32_t>> placements;
        uint32_t active=0;for(const auto& region:m_State->m_GIRegions)active+=uint32_t(region.placedProbes.size());
        const uint32_t effectiveJobs=std::max(1u,std::min(frame.limits.x,GI_PROBE_LIGHTING_TEXELS_PER_FRAME/GI_PROBE_REFRESH_RAYS));
        const uint32_t refresh=std::max(1u,uint32_t((uint64_t(active)*100u+effectiveJobs*16u-1u)/(effectiveJobs*16u)));
        for(size_t index=0;index<m_State->m_GIRegions.size();++index)
        {
            const auto& region=m_State->m_GIRegions[index];auto& info=frame.regions[index];
            placements.push_back(region.placedProbes);
            const auto dimensions=region.resolved.gridDimensions;
            info.work={0,0,region.workCapacity,region.directionStride};
            info.shape={region.physicalProbeCount,(m_State->hasHardwareGeometry?GIQueueHardware:0u)|
                (m_State->world&&region.resolved.worldOnly?GIQueueWorld:0u)|(IsAdaptiveGIRegion(region.resolved)?GIQueueSparse:0u),0,refresh};
            info.minimum=glm::vec4(glm::vec3(region.constants.regionParams)-glm::vec3(dimensions)*glm::vec3(region.constants.gridParams)*.5f,0);
            info.spacing=glm::vec4(glm::vec3(region.constants.gridParams),0.f);
            info.dimensions=glm::uvec4(dimensions,0);
        }
        std::string error;
        if(!PackGIProbeQueueFrame(frame,placements,m_State->m_QueueEvents,m_State->m_QueueInputData,error))throw std::runtime_error(error);
        if(m_State->m_QueueInputData.size()>m_State->m_QueueInput.GetBufferSize())throw std::runtime_error("GI queue input capacity exceeded");
        readback.fence=completionFence;readback.serial=frame.frame.x;
    }

    void VansRayTracing::RecordProbeQueue(VansVKCommandBuffer& command)
    {
        const auto& data=m_State->m_QueueInputData;
        if(data.size()<sizeof(GIProbeQueueFrame))throw std::logic_error("GI queue frame was not prepared");
        GIProbeQueueFrame input;std::memcpy(&input,data.data(),sizeof(input));
        // vkCmdUpdateBuffer 单次不超过64KiB；输入包含22528个槽位时必须分块。
        for(size_t offset=0;offset<data.size();offset+=65536u)
            command.UpdateBuffer(m_State->m_QueueInput.GetNativeBuffer(),offset,
                std::min(size_t(65536),data.size()-offset),data.data()+offset);
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        const uint32_t groups=(input.frame.w+127u)/128u;
        if(groups>m_State->m_MaxComputeGroupsX)throw std::runtime_error("GI queue exceeds the device dispatch range");
        const std::array<uint32_t,5> dispatches{std::max(1u,(input.events.y+127u)/128u),groups,1u,groups,1u};
        for(size_t phase=0;phase<m_State->m_QueueShaders.size();++phase)
        {
            auto& shader=*m_State->m_QueueShaders[phase];command.EnsureComputeShader(shader,{m_State->m_QueueLayout});
            command.DispatchCompute(shader,dispatches[phase],1,1,m_State->m_QueueSets);
            VkMemoryBarrier complete{VK_STRUCTURE_TYPE_MEMORY_BARRIER};complete.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            complete.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,{complete});
        }
        // 输入在完成fence确认后退役，录制完成不代表命令已经执行。
    }

    void VansRayTracing::RecordProbeQueueRetirement(VansVKCommandBuffer& command)
    {
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        auto& shader=*m_State->m_QueueRetireShader;command.EnsureComputeShader(shader,{m_State->m_QueueLayout});
        uint32_t capacity=0;for(const auto& region:m_State->m_GIRegions)capacity=std::max(capacity,region.workCapacity);
        command.DispatchCompute(shader,(capacity+127u)/128u,uint32_t(m_State->m_GIRegions.size()),1,m_State->m_QueueSets);
        ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
        auto& slot=m_State->m_QueueReadbacks.at(m_State->m_QueueSlot);
        command.CopyBuffer(m_State->m_QueueStats.GetNativeBuffer(),slot.buffer.GetNativeBuffer(),0,0,sizeof(GIProbeQueueStats));
        ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{ready});
        slot.pending=true;m_State->m_RecordedGIFrameWork.feedbackReadbackBytes=sizeof(GIProbeQueueStats);
    }

    bool VansRayTracing::ApplyProbePlacements(std::vector<GIProbePlacementUpdate> updates,std::string& error)
    {
        error.clear();
        for(const auto& update:updates)
        {
            if(update.region>=m_State->m_GIRegions.size()) {error="GI placement region is invalid";return false;}
            const auto& region=m_State->m_GIRegions[update.region];
            if(!std::is_sorted(update.indices.begin(),update.indices.end()) ||
                std::adjacent_find(update.indices.begin(),update.indices.end())!=update.indices.end() ||
                (!update.indices.empty()&&update.indices.back()>=region.physicalProbeCount) ||
                std::any_of(update.recycled.begin(),update.recycled.end(),[&](uint32_t id){return id>=region.physicalProbeCount;}))
            {error="GI placement IDs are invalid";return false;}
        }
        for(auto& update:updates)
        {
            auto& region=m_State->m_GIRegions[update.region];std::vector<uint32_t> changed;
            std::set_symmetric_difference(region.placedProbes.begin(),region.placedProbes.end(),update.indices.begin(),update.indices.end(),std::back_inserter(changed));
            changed.insert(changed.end(),update.recycled.begin(),update.recycled.end());
            for(uint32_t probe:changed)m_State->m_QueueEvents.push_back({uint32_t(update.region),probe,GIQueueResetPlacement,0});
            region.placedProbes=std::move(update.indices);
        }
        return true;
    }

    bool VansRayTracing::ApplyPlacedProbes(size_t region,std::vector<uint32_t> probes,const std::vector<uint32_t>& dirty,
        std::string& error,const std::vector<uint32_t>& recycled)
    {
        GIProbePlacementUpdate update;update.region=region;update.indices=std::move(probes);update.recycled=recycled;
        if(region>=m_State->m_GIRegions.size() || std::any_of(dirty.begin(),dirty.end(),[&](uint32_t id){return id>=m_State->m_GIRegions[region].physicalProbeCount;}))
        {error="GI geometry input IDs are invalid";return false;}
        if(!ApplyProbePlacements({std::move(update)},error))return false;
        for(uint32_t probe:dirty)m_State->m_QueueEvents.push_back({uint32_t(region),probe,GIQueueDirtyGeometry,0});
        return true;
    }
}
