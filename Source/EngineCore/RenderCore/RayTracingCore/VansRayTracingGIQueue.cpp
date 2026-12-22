#include "VansRayTracing.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansFramePassSelection.h"
#include "../VansShaderManager.h"
#include "../VansRenderFrame.h"
#include "../GICore/VansGIFrameCost.h"
#include "../GICore/VansGIProbeGeometryCache.h"
#include "../VansRenderRuntimeConfig.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <cstring>
#include "../VansRenderDiagnostics.h"
#include <iterator>
#include <stdexcept>
#include <utility>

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
        const bool fixedWorld=m_State->settings.mode==VansGIMode::FixedWorldDDGI;
        for(auto& region:m_State->m_GIRegions)
        {
            const uint64_t count=fixedWorld ? region.probeStateBuffer.GetBufferSize()/48u : region.physicalProbeCount;
            logical+=count;make(region.queueControl,count*sizeof(GIProbeQueueControl));
        }
        if(logical>UINT32_MAX/16u)throw std::runtime_error("GI queue logical address space overflow");
        make(m_State->m_QueueInput,sizeof(GIProbeQueueFrame)+((fixedWorld?logical*3:logical)+(logical+3)/4+kGIMaximumRegionCount)*sizeof(glm::uvec4));
        make(m_State->m_QueueStorage,GIProbeQueueStorageBytes(uint32_t(logical)));
        make(m_State->m_QueueStats,sizeof(GIProbeQueueStats));
        make(m_State->m_QueueLightingFeedback,2u*sizeof(uint32_t));
        if(fixedWorld)
        {
            // Four packed32-way levels follow the actual physical pool, not the
            // logical request capacity. The existing geometry descriptor limit
            // bounds the root to one word (at most670976 slots with400-ray cache).
            const uint64_t leaves=(logical+31u)/32u,branches=(leaves+31u)/32u;
            const uint64_t upper=(branches+31u)/32u,roots=(upper+31u)/32u;
            if(roots>1u)throw std::logic_error("GI allocation hierarchy exceeds its bounded pool domain");
            make(m_State->m_QueueAvailability,(leaves+branches+upper+roots)*sizeof(uint32_t));
            make(m_State->m_DemandNodeLevels,uint64_t(m_State->m_ProbeLayout.Nodes().size())*sizeof(uint32_t));
        }
        m_State->m_QueueReadbacks.resize(VansCommandRecordingConfig::MaximumFramesInFlight);
        for(auto& readback:m_State->m_QueueReadbacks)
            if(!readback.buffer.CreatVulkanBuffer(device.GetLogicDevice(),sizeof(GIProbeQueueStats),VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT) || !readback.buffer.PersistentMap())
                throw std::runtime_error("Failed to allocate delayed GI queue statistics");
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for(uint32_t binding=0;binding<9;++binding)
            bindings.push_back({binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                binding==4?GI_PROBE_LAYOUT_BUFFER_COUNT:
                binding==1||binding==2||binding==5||binding==6||binding==8?kGIMaximumRegionCount:1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({18u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        if(fixedWorld)for(uint32_t binding:{9u,10u,11u,14u})
            bindings.push_back({binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        if (fixedWorld)
        {
            for(uint32_t binding:{12u,13u,17u,19u})
                bindings.push_back({binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
            bindings.push_back({15u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
            bindings.push_back({16u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        }
        if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,m_State->m_QueueLayout,m_State->m_QueueSets,VansCommandRecordingConfig::MaximumFramesInFlight))
            throw std::runtime_error("Failed to create GI queue descriptors");
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        const auto bind=[&](uint32_t binding,const VansVKBuffer& buffer)
        {for (VkDescriptorSet set : m_State->m_QueueSets)
            descriptors->WriteBufferDescriptor(set,binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{buffer.GetNativeBuffer(),0,buffer.GetBufferSize()}});};
        bind(0,m_State->m_QueueInput);bind(3,m_State->m_QueueStorage);bind(7,m_State->m_QueueStats);
        for(VkDescriptorSet set:m_State->m_QueueSets)
            descriptors->WriteBufferDescriptor(set,4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,ProbeLayoutDescriptors(m_State->m_ProbeLayoutBuffer));
        bind(18u,m_State->m_QueueLightingFeedback);
        if(fixedWorld)
        {
            bind(13,m_State->m_QueueAvailability);
            bind(19,m_State->m_DemandNodeLevels);
        }
        for(uint32_t binding:{1u,2u,5u,6u,8u})
        {
            std::vector<VkDescriptorBufferInfo> buffers;
            for(uint32_t i=0;i<kGIMaximumRegionCount;++i)
            {
                const auto& region=m_State->m_GIRegions[std::min<size_t>(i,m_State->m_GIRegions.size()-1)];
                const auto& buffer=binding==1?region.queueControl:binding==2?region.workBuffer:binding==5?region.probeStateBuffer:binding==6?region.geometryIdentities:region.feedbackBuffer;
                buffers.push_back({buffer.GetNativeBuffer(),0,buffer.GetBufferSize()});
            }
            for (VkDescriptorSet set : m_State->m_QueueSets)
                descriptors->WriteBufferDescriptor(set,binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,buffers);
        }
        descriptors->CommitDescriptorUpdates();
        m_State->m_QueueRetireShader=VansShaderManager::Get().FindComputeShader("GIProbeQueueRetire");
        if(!m_State->m_QueueRetireShader)
            throw std::runtime_error("Missing managed GI queue retirement shader");
        if(fixedWorld)
        {
            m_State->m_WorldDemandShader=VansShaderManager::Get().FindComputeShader("GIWorldProbeDemand");
            if (device.GetShaderTarget().features.ssgi)
            {
                m_State->m_UniformProbeSurfaceShader=VansShaderManager::Get().FindComputeShader("SSGIUniformProbeSurface");
                m_State->m_WorldDemandCollectShader=VansShaderManager::Get().FindComputeShader("GIWorldProbeDemandCollect");
                m_State->m_WorldDemandIndirectShader=VansShaderManager::Get().FindComputeShader("GIWorldProbeDemandIndirect");
                m_State->m_WorldDemandSparseShader=VansShaderManager::Get().FindComputeShader("GIWorldProbeDemandSparse");
            }
            const char* splitSetting=VansGraphics::RenderDiagnosticOption("FORESTENGINE_GI_PARALLEL_RESIDENCY_AVAILABILITY");
            const bool splitAvailability=splitSetting && std::strcmp(splitSetting,"1")==0;
            m_State->m_WorldAllocateShader=VansShaderManager::Get().FindComputeShader(
                splitAvailability?"GIWorldProbeAllocatePrepared":"GIWorldProbeAllocate");
            if(splitAvailability)
            {
                m_State->m_WorldAllocatePrepareShader=VansShaderManager::Get().FindComputeShader("GIWorldProbeAllocatePrepare");
                if(!m_State->m_WorldAllocatePrepareShader)
                    throw std::runtime_error("Missing fixed-world GI allocation availability shader");
            }
            if (!m_State->m_WorldDemandShader || !m_State->m_WorldAllocateShader ||
                (device.GetShaderTarget().features.ssgi && (!m_State->m_UniformProbeSurfaceShader ||
                 !m_State->m_WorldDemandCollectShader || !m_State->m_WorldDemandIndirectShader || !m_State->m_WorldDemandSparseShader)))
                throw std::runtime_error("Missing fixed-world GI demand/allocation shaders");
        }
        const std::array<const char*,5> names{"GIProbeQueueInit","GIProbeQueueClassify","GIProbeQueuePrefix","GIProbeQueueScatter","GIProbeQueueSelect"};
        for(size_t i=0;i<names.size();++i)
        {
            m_State->m_QueueShaders[i]=VansShaderManager::Get().FindComputeShader(names[i]);
            if(!m_State->m_QueueShaders[i])throw std::runtime_error(std::string("Missing managed GI queue shader: ")+names[i]);
        }
    }

    void VansRayTracing::DestroyProbeQueue(VkDevice device)
    {
        InvalidateRecordedGIQueueInput();
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_State->m_QueueSets);descriptors->ReleaseDescriptorSetLayout(m_State->m_QueueLayout);
        for(auto* buffer:{&m_State->m_QueueInput,&m_State->m_QueueStorage,&m_State->m_QueueStats,&m_State->m_QueueLightingFeedback,
            &m_State->m_QueueAvailability,&m_State->m_DemandNodeLevels})buffer->DestroyVulkanBuffer(device);
        for(auto& slot:m_State->m_QueueReadbacks)slot.buffer.DestroyVulkanBuffer(device);
        m_State->m_QueueReadbacks.clear();m_State->m_QueueShaders.fill(nullptr);m_State->m_QueueRetireShader=nullptr;
        m_State->m_AcceptedProbeLightingSlot=0u;
        m_State->m_WorldDemandShader=m_State->m_UniformProbeSurfaceShader=m_State->m_WorldAllocateShader=nullptr;
        m_State->m_WorldDemandCollectShader=m_State->m_WorldDemandIndirectShader=m_State->m_WorldDemandSparseShader=nullptr;
        m_State->m_WorldAllocatePrepareShader=nullptr;
    }

    void VansRayTracing::PrepareProbeQueueInput(VkFence completionFence)
    {
        InvalidateRecordedGIQueueInput();
        m_State->m_QueueSlot=m_State->queueDevice->GetFrameResourceSlot();
        auto& readback=m_State->m_QueueReadbacks.at(m_State->m_QueueSlot);
        if(readback.fence!=VK_NULL_HANDLE)
            throw std::logic_error("GI statistics slot reused before its frame-context retirement");
        if(!AdvanceGIProbeQueueSerial(m_State->m_QueueSerial))
            throw std::logic_error("GI queue serial exhausted; resource epoch must be replaced at the settings safe point");
        auto& frame=m_State->m_QueueFrame;
        frame.frame={m_State->m_QueueSerial,m_State->m_QueueGlobalLighting,uint32_t(m_State->m_GIRegions.size()),0};
        // 几何复用只省去重新求交，光照仍然逐方向重算；同一作者预算必须约束两阶段。
        // 固定 scratch 容量保持不变，降低每帧工作量不会改变资源布局或发布语义。
        const auto& settings=m_State->settings;
        const auto rays=settings.placement.maxRaysPerFrame;
        frame.limits={settings.placement.maxProbeUpdatesPerFrame,rays,rays,std::min(rays,GI_PROBE_LIGHTING_TEXELS_PER_FRAME)};
        frame.worldLimits={frame.limits.w,frame.limits.w,settings.world.maxTraceSteps,settings.world.maxTraceSteps};
        frame.events.w=m_State->m_PendingQueryRegionResets;
        frame.events.z=GI_PROBE_LIGHTING_TEXELS_PER_FRAME;
        GIProbePlacements placements;
        placements.reserve(frame.frame.z);
        uint32_t active=0;for(const auto& region:m_State->m_GIRegions)active+=uint32_t(region.placedProbes.size());
        const uint32_t effectiveJobs=std::max(1u,std::min(frame.limits.x,GI_PROBE_LIGHTING_TEXELS_PER_FRAME/GI_PROBE_REFRESH_RAYS));
        const uint32_t refresh=std::max(1u,uint32_t((uint64_t(active)*100u+effectiveJobs*16u-1u)/(effectiveJobs*16u)));
        const bool gpuManaged=m_State->m_AtlasResidency.IsGpuManaged();
        static const bool firstSupport=[]()
        {
            const char* value=VansGraphics::RenderDiagnosticOption("FORESTENGINE_GI_FIRST_SUPPORT");
            return !value || std::strcmp(value,"1")==0;
        }();
        for(size_t index=0;index<frame.frame.z;++index)
        {
            const auto& region=m_State->m_GIRegions[index];auto& info=frame.regions[index];
            placements.push_back(region.placedProbes);
            const auto dimensions=region.resolved.gridDimensions;
            info.work={0,0,region.workCapacity,region.directionStride};
            const uint32_t candidateCount=gpuManaged?
                uint32_t(region.probeStateBuffer.GetBufferSize()/48u):region.physicalProbeCount;
            info.shape={candidateCount,(m_State->hasHardwareGeometry?GIQueueHardware:0u)|
                (m_State->world&&region.resolved.worldOnly?GIQueueWorld:0u)|(IsAdaptiveGIRegion(region.resolved)?GIQueueSparse:0u)|
                (settings.mode==VansGIMode::FixedWorldDDGI?GIQueueFixedWorld:0u)|
                (firstSupport && gpuManaged?GIQueueFirstSupport:0u)|
                (m_State->m_PendingWorldResidencyRefresh && region.resolved.worldOnly?GIQueueWorldResidencyRefresh:0u),0,refresh};
            info.minimum=glm::vec4(glm::vec3(region.constants.regionParams)-glm::vec3(dimensions)*glm::vec3(region.constants.gridParams)*.5f,0);
            info.spacing=glm::vec4(glm::vec3(region.constants.gridParams),0.f);
            info.dimensions=glm::uvec4(dimensions,0);
        }
        std::string error;
        if(!PackGIProbeQueueFrame(frame,placements,gpuManaged?std::vector<GIProbeQueueEvent>{}:m_State->m_QueueEvents,
            m_State->m_QueueInputData,error))throw std::runtime_error(error);
        if(m_State->m_QueueInputData.size()>m_State->m_QueueInput.GetBufferSize())throw std::runtime_error("GI queue input capacity exceeded");
        auto& recorded=m_State->m_RecordedQueueRequests;
        recorded.events.swap(m_State->m_QueueEvents);
        recorded.regionResets=std::exchange(m_State->m_PendingQueryRegionResets,0u);
        recorded.sourceMask=std::exchange(m_State->m_PendingQueueCpuEventSourceMask,0u);
        recorded.worldResidencyRefresh=std::exchange(m_State->m_PendingWorldResidencyRefresh,false);
        readback.fence=completionFence;readback.serial=frame.frame.x;
    }

    void VansRayTracing::RecordProbeQueue(VansVKCommandBuffer& command)
    {
        VANS_CPU_SCOPE(GIProfileScope(GICostStage::QueueRecord));
        InvalidateRecordedGIQueueInput();
        const auto& data=m_State->m_QueueInputData;
        if(data.size()<sizeof(GIProbeQueueFrame))throw std::logic_error("GI queue frame was not prepared");
        GIProbeQueueFrame input;std::memcpy(&input,data.data(),sizeof(input));
        const bool fixedWorld=m_State->m_AtlasResidency.IsGpuManaged();
        const auto& receiver = m_State->queueDevice->GetGIReceiverVisibility();
        const std::vector<VkDescriptorSet> queueSets{m_State->m_QueueSets.at(m_State->m_QueueSlot)};
        VkExtent3D demandExtent{};
        VansVKImage* probeSurface=nullptr;
        VkBuffer demandList=VK_NULL_HANDLE;
        glm::vec4 visibleDemandPush{};bool visibleDemandRecorded=false;
        if(fixedWorld)
        {
            auto* passes=VansRenderPassManager::GetInstance();
            const uint32_t target=m_State->queueDevice->GetCurrentGBufferTargetSlot();
            auto& position=passes->GetGbuffer2(target);
            demandExtent=position.GetImageCreateInfo().extent;
            const auto& ssgi=m_State->queueDevice->GetSSGI();
            const auto& list=ssgi.worldDemandLists.at(m_State->m_QueueSlot);
            const VkDeviceSize listBytes=VansVKSSGI::WorldDemandHeaderBytes+
                uint64_t(demandExtent.width)*demandExtent.height*sizeof(uint32_t);
            if(list.GetBufferSize()>=listBytes && !m_State->settings.probeOnlyDeferredOutput &&
                !Detail::IsIsolatedDeferredDebugOutput(m_State->queueDevice->GetCurrentRenderSceneSnapshot()))
                demandList=list.GetNativeBuffer();
            VansVKImage* weights=nullptr;
            if(demandList)
            {
                probeSurface=ssgi.GetImage(VansVKSSGI::Image::ProbeCacheSurface);
                // Temporal writes this slot after reconstruction has consumed the weights.
                weights=ssgi.GetImage(VansVKSSGI::SurfaceHistoryImage(ssgi.history.WriteIndex()));
                if(!probeSurface || !weights)throw std::logic_error("Fixed-world GI probe surface/history is unavailable");
            }
            auto* descriptors=VansVKDescriptorManager::GetInstance();descriptors->BeginDescriptorUpdate();
            descriptors->WriteImageDescriptor(queueSets[0],9,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{position.GetSampler(),position.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},0);
            auto& normal=passes->GetNormal(target);
            descriptors->WriteImageDescriptor(queueSets[0],10,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{normal.GetSampler(),normal.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},0);
            auto& material=passes->GetGbuffer1(target);
            descriptors->WriteImageDescriptor(queueSets[0],11,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{material.GetSampler(),material.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},0);
            const auto& receiverBias=receiver.bias;
            descriptors->WriteBufferDescriptor(queueSets[0],12,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{receiverBias.GetNativeBuffer(),0,receiverBias.GetBufferSize()}});
            if(demandList)
            {
                auto& depth=passes->GetDepth(target);
                descriptors->WriteImageDescriptor(queueSets[0],14,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{depth.GetSampler(),depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}},0);
                descriptors->WriteBufferDescriptor(queueSets[0],17,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    {{demandList,0,listBytes}});
                descriptors->WriteImageDescriptor(queueSets[0],15,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{VK_NULL_HANDLE,probeSurface->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}},0);
                descriptors->WriteImageDescriptor(queueSets[0],16,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{VK_NULL_HANDLE,weights->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}},0);
            }
            descriptors->CommitDescriptorUpdates();
        }
        {
            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::QueueUpload),
                m_State->queueDevice->IsAsyncComputeEnabled()?Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics);
            // The resource ledger orders the prior dispatch before this queue-owned scratch reset.
            // Reuse the input upload's transfer-to-compute barrier; no additional pass.
            if(fixedWorld)command.FillBuffer(m_State->m_DemandNodeLevels.GetNativeBuffer(),0,
                m_State->m_DemandNodeLevels.GetBufferSize(),0u);
            // vkCmdUpdateBuffer 单次不超过64KiB；输入包含22528个槽位时必须分块。
            for(size_t offset=0;offset<data.size();offset+=65536u)
                command.UpdateBuffer(m_State->m_QueueInput.GetNativeBuffer(),offset,
                    std::min(size_t(65536),data.size()-offset),data.data()+offset);
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        }
        const uint32_t groups=(input.frame.w+127u)/128u;
        if(groups>m_State->m_MaxComputeGroupsX)throw std::runtime_error("GI queue exceeds the device dispatch range");
        const bool firstSupport=(input.regions[0].shape.y & GIQueueFirstSupport)!=0u;
        const uint32_t initGroups=std::max(firstSupport?groups:1u,(input.events.y+127u)/128u);
        const std::array<uint32_t,5> dispatches{initGroups,groups,1u,groups,1u};
        const auto lane=m_State->queueDevice->IsAsyncComputeEnabled()?
            Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics;
        constexpr std::array<GICostStage,5> queueStages{GICostStage::QueueInit,GICostStage::QueueClassify,
            GICostStage::QueuePrefix,GICostStage::QueueScatter,GICostStage::QueueSelect};
        for(size_t phase=0;phase<m_State->m_QueueShaders.size();++phase)
        {
            {
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(queueStages[phase]),lane);
                auto& shader=*m_State->m_QueueShaders[phase];command.EnsureComputeShader(shader,{m_State->m_QueueLayout});
                command.DispatchCompute(shader,dispatches[phase],1,1,queueSets);
            }
            VkMemoryBarrier complete{VK_STRUCTURE_TYPE_MEMORY_BARRIER};complete.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            complete.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,{complete});
            if(phase==0 && fixedWorld)
            {
                VkMemoryBarrier residentReady=complete;
                residentReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                {
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::ProbeDemand),lane);
                    const float farPlane=m_State->queueDevice->GetCurrentRenderViewSnapshot().farClip;
                    const glm::vec4 parameters(farPlane,receiver.enabled?1.f:0.f,demandList?1.f:0.f,0.f);
                    const uint32_t groupsX=(demandExtent.width+7u)/8u,groupsY=(demandExtent.height+7u)/8u;
                    if(demandList)
                    {
                        command.FillBuffer(demandList,0,sizeof(uint32_t),0u);
                        VkMemoryBarrier reset=residentReady;
                        reset.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
                        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{reset});

                        {
                            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::DemandSurface),lane);
                            auto& prepare=*m_State->m_UniformProbeSurfaceShader;
                            command.EnsureComputeShader(prepare,{m_State->m_QueueLayout});
                            command.DispatchCompute(prepare,(probeSurface->GetImageDimension().width+7u)/8u,
                                (probeSurface->GetImageDimension().height+7u)/8u,1,queueSets,&farPlane,sizeof(farPlane));
                        }
                        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{residentReady});

                        {
                            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::DemandCollect),lane);
                            auto& collect=*m_State->m_WorldDemandCollectShader;
                            command.EnsureComputeShader(collect,{m_State->m_QueueLayout});
                            command.DispatchCompute(collect,groupsX,groupsY,1,queueSets,&parameters,sizeof(parameters));
                        }
                        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{residentReady});

                        {
                            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::DemandIndirect),lane);
                            auto& indirect=*m_State->m_WorldDemandIndirectShader;
                            command.EnsureComputeShader(indirect,{m_State->m_QueueLayout});
                            command.DispatchCompute(indirect,1,1,1,queueSets,&parameters,sizeof(parameters));
                        }
                        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,{complete});

                        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::DemandResolve),lane);
                        auto& sparse=*m_State->m_WorldDemandSparseShader;
                        command.EnsureComputeShader(sparse,{m_State->m_QueueLayout});
                        command.DispatchComputeIndirect(sparse,demandList,VansVKSSGI::WorldDemandIndirectOffset,
                            queueSets,&parameters,sizeof(parameters));
                    }
                    else
                    {
                        auto& demand=*m_State->m_WorldDemandShader;
                        command.EnsureComputeShader(demand,{m_State->m_QueueLayout});
                        command.DispatchCompute(demand,groupsX,groupsY,1,queueSets,&parameters,sizeof(parameters));
                    }
                    visibleDemandPush=parameters;visibleDemandRecorded=true;
                }
                command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{residentReady});
                // 工作目录是唯一请求 owner。消费上一批后只清计数，不抹掉本帧照明的独立去重表。
                VkMemoryBarrier consumed{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                consumed.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                consumed.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{consumed});
                const VkDeviceSize dependencyHeader=VkDeviceSize(m_State->m_DependencyDataOffset)*sizeof(glm::uvec4);
                command.FillBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(),dependencyHeader,4u,0u);
                command.FillBuffer(m_State->m_ProbeLayoutBuffer.GetNativeBuffer(),dependencyHeader+12u,4u,0u);
                consumed.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;consumed.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{consumed});
                auto& allocate=*m_State->m_WorldAllocateShader;
                command.EnsureComputeShader(allocate,{m_State->m_QueueLayout});
                {
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),GIProfileScope(GICostStage::ProbeResidency),
                        m_State->queueDevice->IsAsyncComputeEnabled()?Vans::VansGpuQueueLane::Compute:Vans::VansGpuQueueLane::Graphics);
                    if(auto* prepare=m_State->m_WorldAllocatePrepareShader)
                    {
                        // Region 0 owns the single fixed-world physical pool.
                        const uint32_t slotCount=input.regions[0].shape.x;
                        if(slotCount>0u)
                        {
                            const uint32_t branches=(slotCount+1023u)/1024u;
                            command.EnsureComputeShader(*prepare,{m_State->m_QueueLayout});
                            command.DispatchCompute(*prepare,branches,1,1,queueSets);
                            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{residentReady});
                        }
                    }
                    command.DispatchCompute(allocate,1,1,1,queueSets);
                }
                command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{residentReady});
                m_State->m_ResidencyChanged=true;
            }
        }
        // 只在本次全部队列命令录制结束后登记；真正提交/完成仍由既有 owner 决定。
        VansGIQueueInputWork recorded;
        recorded.gpuManagedResidency=fixedWorld;
        recorded.visibleDemandRecorded=visibleDemandRecorded;recorded.visibleDemandPush=visibleDemandPush;
        recorded.renderFrameSerial=m_State->queueDevice->GetFrameRecordingSerial();
        recorded.localLightDiff=m_State->m_RecordedGIFrameWork.queueInput.localLightDiff;
        if(recorded.localLightDiff.preparationRenderFrameSerial!=recorded.renderFrameSerial)
            recorded.localLightDiff.available=false;
        recorded.available=input.frame.x!=0u && recorded.renderFrameSerial!=0u && input.frame.z<=kGIMaximumRegionCount;
        recorded.frameSlot=m_State->m_QueueSlot;recorded.queueInputSerial32=input.frame.x;
        recorded.retainedGlobalLightingStamp=input.frame.y;
        recorded.retainedGlobalLightingSourceAvailable=input.frame.y==m_State->m_QueueGlobalLighting;
        recorded.retainedGlobalLightingSourceMask=recorded.retainedGlobalLightingSourceAvailable?
            m_State->m_QueueGlobalLightingSourceMask:0u;
        recorded.cpuEventSourceMask=m_State->m_RecordedQueueRequests.sourceMask;
        recorded.geometryResetMask=input.events.w;recorded.inputEventCount=input.events.y;
        recorded.maxProbeUpdates=input.limits.x;recorded.maxLightingDirections=input.limits.w;
        recorded.scratchRayCapacity=input.events.z;recorded.activeCandidates=input.frame.w;
        recorded.regionCount=input.frame.z;
        for(uint32_t region=0;region<std::min(input.frame.z,kGIMaximumRegionCount);++region)
        {
            // 全部直接取实际已上传 input；不复制 refresh 策略公式或作者设置。
            recorded.regions[region].physicalSlotCount=fixedWorld?input.regions[region].shape.x:0u;
            recorded.regions[region].activeCandidateCount=input.regions[region].work.x;
            recorded.regions[region].geometryRefreshInterval=input.regions[region].shape.w;
        }
        m_State->m_RecordedGIFrameWork.queueInput=recorded;
        m_State->m_QueueRecordedInputAvailable=recorded.available;
        // 只消费实际完成录制的 CPU 动作；retained global stamp 保留不等于新事件。
    }

    void VansRayTracing::RecordProbeQueueRetirement(VansVKCommandBuffer& command)
    {
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
        auto& shader=*m_State->m_QueueRetireShader;command.EnsureComputeShader(shader,{m_State->m_QueueLayout});
        uint32_t capacity=0;for(const auto& region:m_State->m_GIRegions)capacity=std::max(capacity,region.workCapacity);
        const uint32_t writeSlot=m_State->m_AcceptedProbeLightingSlot == 1u ? 1u : 0u;
        command.DispatchCompute(shader,std::max(1u,(capacity+127u)/128u),uint32_t(m_State->m_GIRegions.size()),1,
            {m_State->m_QueueSets.at(m_State->m_QueueSlot)},
            &writeSlot,sizeof(writeSlot));
        ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
        auto& slot=m_State->m_QueueReadbacks.at(m_State->m_QueueSlot);
        command.CopyBuffer(m_State->m_QueueStats.GetNativeBuffer(),slot.buffer.GetNativeBuffer(),0,0,sizeof(GIProbeQueueStats));
        ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{ready});
        m_State->m_RecordedGIFrameWork.feedbackReadbackBytes=sizeof(GIProbeQueueStats);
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
            if(!changed.empty())m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuPlacementChange;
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
        if(!dirty.empty())m_State->m_PendingQueueCpuEventSourceMask|=GIQueueCpuPlacementGeometryDirty;
        for(uint32_t probe:dirty)m_State->m_QueueEvents.push_back({uint32_t(region),probe,GIQueueDirtyGeometry,0});
        return true;
    }
}
