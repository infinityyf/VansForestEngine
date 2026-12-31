#include "VansTransparencyCaptureResources.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VansRenderRuntimeConfig.h"
#include "../../PostProcessCore/VansPostProcessProfile.h"
#include "../VansShaderManager.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>


namespace VansGraphics
{
    struct VansTransparencyCaptureResources::State
    {
        VkDevice device = VK_NULL_HANDLE;
        VansTransparencyCaptureRequest request;
        VansTransparencyCaptureLayout layout;
        VansComputeShader* prepareMeasuredWindow = nullptr;
        VansComputeShader* sort = nullptr;
        // Graphics 队列内的临时数据只保存一份；逐槽状态回读保持独立。
        std::array<VansVKBuffer, BufferCount> workspace;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> frameStatusReadbacks;
        struct FrameStatusRecording
        {
            std::uint64_t frameNumber = 0;
            std::uint32_t snapshotCount = 0;
            bool finalized = false;
        };
        std::array<FrameStatusRecording,VansCommandRecordingConfig::MaximumFramesInFlight> frameStatusRecording{};

        ~State()
        {
            // Native lease 与原 buffer 生命周期一致；旧帧保留的引用退役后才释放 VMA allocation。
            for (auto& buffer : workspace) buffer.DestroyVulkanBuffer(device);
            for (auto& buffer : frameStatusReadbacks) buffer.DestroyVulkanBuffer(device);
        }
    };

    struct VansTransparencyCaptureResources::MeasurementState
    {
        VkDevice device=VK_NULL_HANDLE;
        std::uint32_t width=0u,height=0u;
        VansTransparencyMeasurementLayout layout;
        VansVKBuffer metadata,readback;
        VansTransparencyCaptureParamsGPU parameters{};
        std::array<std::uint32_t,4> identity{};
        bool begun=false,recorded=false;
        ~MeasurementState(){metadata.DestroyVulkanBuffer(device);readback.DestroyVulkanBuffer(device);}
    };

    VansTransparencyCaptureResources::VansTransparencyCaptureResources() = default;
    VansTransparencyCaptureResources::~VansTransparencyCaptureResources() = default;

    bool VansTransparencyCaptureResources::ConfigureAtIdle(VansVKDevice& device,
        const VansTransparencyCaptureRequest& request, std::string& error)
    {
        error.clear();
        if (m_State && m_State->device != device.GetLogicDevice())
        {
            error = "Transparency capture resources belong to a different logical device";
            return false;
        }
        if (!device.IsInitialized() || !VansCommandRecordingConfig::ValidFramesInFlight(request.frameSlotCount))
        {
            error = "Transparency capture requires an initialized device and a supported frame-slot count";
            return false;
        }
        const auto limits = device.GetDeviceProperties().limits;
        if (request.width > limits.maxImageDimension2D || request.height > limits.maxImageDimension2D)
        {
            error = "Transparency capture extent exceeds the physical-device image limit";
            return false;
        }
        const auto layout = VansBuildTransparencyCaptureLayout(request.width, request.height,
            request.activeTileCapacity, request.protectedRecordCapacity, request.frameSlotCount,
            limits.maxStorageBufferRange, request.captureBudgetBytes, error, request.depthPeeling, request.queries, request.residentQueries);
        if (!layout) return false;
        if(layout->rainParametersOffsetWords && (layout->rainParametersOffsetWords*4u)%limits.minStorageBufferOffsetAlignment)
        { error="Rain parameter storage view does not meet the physical-device offset alignment";return false; }
        if (m_State && m_State->device == device.GetLogicDevice())
        {
            const auto& previous = m_State->request;
            if (previous.width == request.width && previous.height == request.height &&
                previous.activeTileCapacity == request.activeTileCapacity &&
                previous.protectedRecordCapacity == request.protectedRecordCapacity &&
                previous.frameSlotCount == request.frameSlotCount && previous.depthPeeling == request.depthPeeling &&
                previous.queries == request.queries && previous.residentQueries == request.residentQueries &&
                m_State->layout.metadataBytes==layout->metadataBytes &&
                m_State->layout.keyBytes==layout->keyBytes && m_State->layout.recordBytes==layout->recordBytes)
            {
                m_State->request = request;
                m_State->layout = *layout;
                return true;
            }
        }
        auto candidate = std::make_unique<State>();
        candidate->device = device.GetLogicDevice();
        candidate->request = request;
        candidate->layout = *layout;
        const std::array<std::uint64_t, BufferCount> sizes{layout->metadataBytes, layout->keyBytes, layout->recordBytes};
        for (std::size_t role = 0; role < sizes.size(); ++role)
        {
            if (sizes[role] && !candidate->workspace[role].CreatVulkanBuffer(candidate->device,
                sizes[role], VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT))
            {
                error = "Transparency capture buffer allocation failed; previous resources remain active";
                return false;
            }
            candidate->workspace[role].SetAllocationDiagnosticName(("Transparency/Workspace/" + std::to_string(role)).c_str());
        }
        auto& shaders = VansShaderManager::Get();
        candidate->prepareMeasuredWindow = shaders.FindComputeShader("TransparencyPrepareMeasuredWindow");
        candidate->sort = shaders.FindComputeShader("TransparencySort");
        // Publish the complete GPU workspace only after all allocations succeed.
        m_State = std::move(candidate);
        return true;
    }

    void VansTransparencyCaptureResources::ShutdownAtIdle() { m_State.reset();m_Measurement.reset(); }
    std::optional<VansTransparencyCaptureRequest> VansTransparencyCaptureResources::GetRequest() const
    { return m_State ? std::optional<VansTransparencyCaptureRequest>(m_State->request) : std::nullopt; }
    void VansTransparencyCaptureResources::ReleaseMeasurementAtIdle(){m_Measurement.reset();}

    bool VansTransparencyCaptureResources::ConfigureMeasurementAtIdle(VansVKDevice& device,std::uint32_t width,
        std::uint32_t height,std::uint64_t budgetBytes,std::string& error)
    {
        const auto layout=VansBuildTransparencyMeasurementLayout(width,height,device.GetDeviceProperties().limits.maxStorageBufferRange,budgetBytes,error);
        if(!layout)return false;
        if(m_Measurement && m_Measurement->device==device.GetLogicDevice() && m_Measurement->width==width && m_Measurement->height==height)return true;
        auto candidate=std::make_unique<MeasurementState>();candidate->device=device.GetLogicDevice();
        candidate->width=width;candidate->height=height;candidate->layout=*layout;
        if(!candidate->metadata.CreatVulkanBuffer(candidate->device,layout->metadataBytes,VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT))
        {error="Cannot allocate GPU transparency measurement metadata";return false;}
        m_Measurement=std::move(candidate);return true;
    }
    const VansTransparencyMeasurementLayout* VansTransparencyCaptureResources::GetMeasurementLayout() const
    {return m_Measurement ? &m_Measurement->layout : nullptr;}
    std::optional<VansTransparencyCaptureParamsGPU> VansTransparencyCaptureResources::GetMeasurementParameters() const
    {return m_Measurement && m_Measurement->begun ? std::optional<VansTransparencyCaptureParamsGPU>(m_Measurement->parameters) : std::nullopt;}
    const VansVKBuffer* VansTransparencyCaptureResources::GetMeasurementBuffer() const
    {return m_Measurement ? &m_Measurement->metadata : nullptr;}
    bool VansTransparencyCaptureResources::RecordMeasurementBegin(std::uint32_t frameSlot,std::uint64_t frameNumber,std::uint32_t primitiveCount,VansVKCommandBuffer& command)
    {
        if(!m_Measurement || !frameNumber || !command.GetVKCommandBuffer() || frameSlot>=VansCommandRecordingConfig::MaximumFramesInFlight)return false;
        auto& state=*m_Measurement;const auto& layout=state.layout;
        state.begun=true;state.recorded=false;
        state.parameters={state.width,state.height,layout.tileColumns,layout.tileCount,0u,
            0u,0u,layout.statisticsOffset,
            VANS_TRANSPARENCY_METADATA_HEADER_WORDS,VANS_TRANSPARENCY_MODE_MEASURE_RECORDS,0u,layout.countOffset,
            0u,0u,1u,layout.queryTileOffset,0u,0u,0u,0u,0u,0u,0u,0u};
        const auto* keys = GetBuffer(frameSlot, VansTransparencyCaptureBuffer::Keys);
        const auto depthPairs = keys ? m_State->request.queries.measurementKeyCount : 0u;
        state.parameters.frontKeyCapacity = depthPairs;
        state.identity={static_cast<std::uint32_t>(frameNumber),static_cast<std::uint32_t>(frameNumber>>32u),frameSlot,primitiveCount};
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        if (depthPairs)
        {
            barrier.buffer = keys->GetNativeBuffer();
            barrier.size = VkDeviceSize(depthPairs) * sizeof(VansTransparencyDepthKey);
            command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{}, {barrier});
            vkCmdFillBuffer(command.GetVKCommandBuffer(),barrier.buffer,0u,barrier.size,VANS_TRANSPARENCY_EMPTY_KEY);
        }
        barrier.buffer=state.metadata.GetNativeBuffer();barrier.size=layout.metadataBytes;
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{}, {barrier});
        vkCmdFillBuffer(command.GetVKCommandBuffer(),barrier.buffer,0u,layout.metadataBytes,0u);
        VkMemoryBarrier initialized{VK_STRUCTURE_TYPE_MEMORY_BARRIER};initialized.srcAccessMask=initialized.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{initialized});
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(),barrier.buffer,0u,sizeof(state.parameters),&state.parameters);
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(),barrier.buffer,std::uint64_t(layout.identityOffset)*4u,sizeof(state.identity),state.identity.data());
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            {}, {barrier});
        if (depthPairs)
        {
            barrier.buffer = keys->GetNativeBuffer();
            barrier.size = VkDeviceSize(depthPairs) * sizeof(VansTransparencyDepthKey);
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{}, {barrier});
        }
        const auto* captureMetadata = GetBuffer(frameSlot, VansTransparencyCaptureBuffer::Metadata);
        return !captureMetadata || RecordParameterValues(frameSlot, state.parameters, command);
    }

    bool VansTransparencyCaptureResources::RecordMeasurementReadback(VansVKCommandBuffer& command)
    {
        if(!m_Measurement || !m_Measurement->begun || m_Measurement->recorded || !command.GetVKCommandBuffer())return false;
        auto& state=*m_Measurement;const auto& layout=state.layout;
        if (!state.readback.IsMapped() &&
            (!state.readback.CreatVulkanBuffer(state.device, layout.readbackBytes, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ||
                !state.readback.PersistentMap()))
        {
            state.readback.DestroyVulkanBuffer(state.device);
            return false;
        }
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
        constexpr std::uint64_t header=sizeof(VansTransparencyCaptureParamsGPU),identity=4u*sizeof(std::uint32_t),stats=VANS_TRANSPARENCY_METADATA_STATS_WORDS*4u;
        const std::array<VkBufferCopy,5> ranges{{{0u,0u,header},{std::uint64_t(layout.identityOffset)*4u,header,identity},
            {std::uint64_t(layout.statisticsOffset)*4u,header+identity,stats},
            {std::uint64_t(state.parameters.activeTileListOffset)*4u,header+identity+stats,std::uint64_t(layout.tileCount)*4u},
            {std::uint64_t(layout.countOffset)*4u,header+identity+stats+std::uint64_t(layout.tileCount)*4u,(std::uint64_t(layout.pixelCapacity)+layout.tileCount)*4u}}};
        vkCmdCopyBuffer(command.GetVKCommandBuffer(),state.metadata.GetNativeBuffer(),state.readback.GetNativeBuffer(),
            static_cast<std::uint32_t>(ranges.size()),ranges.data());
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=state.readback.GetNativeBuffer();host.size=layout.readbackBytes;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{}, {host});state.recorded=true;return true;
    }

    bool VansTransparencyCaptureResources::ReadMeasurement(std::uint32_t frameSlot,std::uint64_t frameNumber,
        VansTransparencyCaptureMeasurement& measurement,std::string& error)
    {
        error.clear();
        if(!m_Measurement || !m_Measurement->recorded || !frameNumber)
        {error="Transparency measurement has no completed recording";return false;}
        auto& state=*m_Measurement;const auto& layout=state.layout;
        state.readback.InvalidateMappedRange(0u,layout.readbackBytes);
        const auto* bytes=static_cast<const unsigned char*>(state.readback.GetMappedPtr());
        VansTransparencyCaptureParamsGPU tag{};std::memcpy(&tag,bytes,sizeof(tag));
        std::array<std::uint32_t,4> identity{};std::memcpy(identity.data(),bytes+sizeof(tag),sizeof(identity));
        if(std::memcmp(&tag,&state.parameters,sizeof(tag)) || identity!=state.identity || identity[0]!=static_cast<std::uint32_t>(frameNumber) ||
            identity[1]!=static_cast<std::uint32_t>(frameNumber>>32u) || identity[2]!=frameSlot)
        {error="Transparency measurement GPU frame/slot/input tag is stale";return false;}
        std::array<std::uint32_t,VANS_TRANSPARENCY_METADATA_STATS_WORDS> stats{};
        std::memcpy(stats.data(),bytes+sizeof(tag)+sizeof(identity),sizeof(stats));
        if(stats[VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS] || stats[VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS])
        {error="Transparency measurement GPU count/key/allocation error";return false;}
        const auto* activity=bytes+sizeof(tag)+sizeof(identity)+sizeof(stats);
        const auto* counts=activity+std::uint64_t(layout.tileCount)*4u;VansTransparencyCaptureMeasurement candidate;
        candidate.width=state.width;candidate.height=state.height;candidate.frameSlot=frameSlot;candidate.frameNumber=frameNumber;
        candidate.primitiveCount=identity[3];
        candidate.queryTileCounts.resize(layout.tileCount);
        std::memcpy(candidate.queryTileCounts.data(),counts+std::uint64_t(layout.pixelCapacity)*4u,std::uint64_t(layout.tileCount)*4u);
        constexpr std::uint32_t tile=VANS_TRANSPARENCY_TILE_SIZE;
        for(std::uint32_t page=0u;page<layout.tileCount;++page)
        {
            std::uint32_t flag=0u;std::memcpy(&flag,activity+std::uint64_t(page)*4u,4u);
            if(flag>0x3f800001u || (!flag && candidate.queryTileCounts[page]))
            {error="Transparency measurement activity/Query tile metadata is invalid";return false;}
            if(!flag)continue;
            candidate.activeTiles.push_back(page);
            const auto start=candidate.pixelCounts.size();candidate.pixelCounts.resize(start+tile*tile);
            std::memcpy(candidate.pixelCounts.data()+start,counts+std::uint64_t(page)*tile*tile*4u,tile*tile*4u);
        }
        measurement=std::move(candidate);return true;
    }
    const VansTransparencyCaptureLayout* VansTransparencyCaptureResources::GetLayout() const
    {
        return m_State ? &m_State->layout : nullptr;
    }
    namespace
    {
        void UploadMetadataWords(VansVKCommandBuffer& command,VkBuffer buffer,std::uint64_t offset,
            const std::vector<std::uint32_t>& values)
        {
            for(std::size_t begin=0u;begin<values.size()*4u;)
            {
                const auto bytes=std::min<std::size_t>(65536u,values.size()*4u-begin);
                vkCmdUpdateBuffer(command.GetVKCommandBuffer(),buffer,offset+begin,bytes,
                    reinterpret_cast<const unsigned char*>(values.data())+begin);
                begin+=bytes;
            }
        }
        void PublishMetadataWrites(VansVKCommandBuffer& command)
        {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{barrier});
        }
    }
    bool VansTransparencyCaptureResources::RecordWindowPages(std::uint32_t frameSlot,const VansTransparencyWindowPages& window,
        VansVKCommandBuffer& command,std::string& error)
    {
        error.clear();const auto frame=GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        if(!m_State || !frame || frameSlot>=m_State->request.frameSlotCount || !command.GetVKCommandBuffer() ||
            window.pages.size()!=m_State->layout.tileCount || window.activeTiles.size()>frame->activeTileCapacity)
        {error="Measured window pages do not fit their admitted Capture layout";return false;}
        for(std::size_t page=0u;page<window.activeTiles.size();++page)
            if(window.activeTiles[page]>=window.pages.size() || window.pages[window.activeTiles[page]]!=page)
            {error="Measured tile/page identity changed before upload";return false;}
        for(std::size_t tile=0u;tile<window.pages.size();++tile)
            if(window.pages[tile]!=VANS_TRANSPARENCY_EMPTY_KEY &&
                (window.pages[tile]>=window.activeTiles.size() || window.activeTiles[window.pages[tile]]!=tile))
            {error="Measured page table contains an unpublished tile";return false;}
        const auto buffer=m_State->workspace[static_cast<std::size_t>(VansTransparencyCaptureBuffer::Metadata)].GetNativeBuffer();
        // 前一个窗口的读者先完成；只替换页身份，不清除原始 Capture 或媒体结果。
        VkMemoryBarrier initialize{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        initialize.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;initialize.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{initialize});
        UploadMetadataWords(command,buffer,VANS_TRANSPARENCY_METADATA_HEADER_WORDS*4u,window.pages);
        UploadMetadataWords(command,buffer,std::uint64_t(frame->activeTileListOffset)*4u,window.activeTiles);
        const auto pages=static_cast<std::uint32_t>(window.activeTiles.size());
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(),buffer,
            std::uint64_t(frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_ACTIVE_PAGES)*4u,4u,&pages);
        PublishMetadataWrites(command);
        return true;
    }
    std::optional<VansTransparencyMeasuredWindowParamsGPU> VansTransparencyCaptureResources::GetMeasuredWindowParameters(
        const VansTransparencyCaptureWindow& region, std::uint32_t maxGroupsX, std::uint32_t maxGroupsY,
        bool checkFullWindowBudget, bool packMeasuredRecords) const
    {
        const auto frame = GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        const auto measurement = GetMeasurementParameters();
        if (!frame || !measurement || frame->width != measurement->width || frame->height != measurement->height ||
            !region.width || !region.height || region.x >= frame->width || region.y >= frame->height ||
            region.width > frame->width - region.x || region.height > frame->height - region.y || !maxGroupsX || !maxGroupsY)
            return std::nullopt;
        if (packMeasuredRecords)
        {
            constexpr auto tile = VANS_TRANSPARENCY_TILE_SIZE;
            if (!checkFullWindowBudget || m_State->request.depthPeeling ||
                (frame->suffixEntryCount && !m_State->request.residentQueries) ||
                region.x % tile || region.y % tile ||
                (region.width % tile && region.x + region.width != frame->width) ||
                (region.height % tile && region.y + region.height != frame->height) ||
                m_State->layout.rainParametersOffsetWords >= VANS_TRANSPARENCY_PACKED_RESOLVE_BIT)
                return std::nullopt;
        }
        return VansTransparencyMeasuredWindowParamsGPU{
            region.x, region.y, region.width, region.height,
            frame->tileColumns, frame->tileCount, frame->activeTileCapacity, frame->activeTileListOffset,
            measurement->activeTileListOffset, measurement->protectedCountOffset,
            frame->protectedCountOffset, frame->metadataStatsOffset,
            m_Measurement->layout.indirectOffset, maxGroupsX, maxGroupsY, VANS_TRANSPARENCY_WINDOW_PREPARE,
            checkFullWindowBudget ? m_Measurement->layout.admissionOffset : 0u,
            measurement->queryPayloadOffsetWords, measurement->metadataStatsOffset, frame->protectedRecordCapacity,
            frame->queryPayloadCapacity, m_Measurement->identity[3], frame->width, frame->height,
            packMeasuredRecords ? frame->frontKeyCapacity + frame->protectedRecordCapacity : 0u,
            packMeasuredRecords ? static_cast<std::uint32_t>(m_State->layout.rainParametersOffsetWords) : 0u,
            frame->mediaPrefixOffsetWords != 0u ? 1u : 0u, frame->suffixEntryCount != 0u ? 1u : 0u};
    }

    void VansTransparencyCaptureResources::RecordStorageDependency(VansVKCommandBuffer& command)
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier}, {}, {});
    }

    void VansTransparencyCaptureResources::RecordMeasuredWindowSetup(VansVKCommandBuffer& command,
        VansTransparencyMeasuredWindowParamsGPU window, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const
    {
        auto* shader = m_State->prepareMeasuredWindow;
        if (!shader) throw std::runtime_error("Missing transparency compute program: TransparencyPrepareMeasuredWindow");

        constexpr auto tileSize = VANS_TRANSPARENCY_TILE_SIZE;
        const auto columns = (window.x + window.width - 1u) / tileSize - window.x / tileSize + 1u;
        const auto rows = (window.y + window.height - 1u) / tileSize - window.y / tileSize + 1u;
        const auto dispatch = [&](std::uint32_t operation, std::uint32_t groups)
        {
            window.operation = operation;
            const auto x = std::min(groups, window.maxGroupsX);
            const auto y = (groups + x - 1u) / x;
            if (y > window.maxGroupsY) throw std::runtime_error("Transparency dispatch exceeds device limits");
            command.EnsureComputeShader(*shader, {globalLayout});
            command.DispatchCompute(*shader, x, y, 1u, {globalSet}, &window, sizeof(window));
            RecordStorageDependency(command);
        };
        if (window.operation == VANS_TRANSPARENCY_WINDOW_PREPARE)
        {
            dispatch(VANS_TRANSPARENCY_WINDOW_BUDGET_TILES, columns * rows);
            dispatch(VANS_TRANSPARENCY_WINDOW_CHOOSE_TILES, 1u);
            dispatch(VANS_TRANSPARENCY_WINDOW_PREPARE, columns * rows);
            return;
        }

        VkMemoryBarrier indirectAccess{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        indirectAccess.srcAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        indirectAccess.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {indirectAccess});
        dispatch(VANS_TRANSPARENCY_WINDOW_DISPATCH, window.packedResidentQueries ? columns * rows : 1u);
        indirectAccess.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        indirectAccess.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, {indirectAccess});
    }

    void VansTransparencyCaptureResources::RecordMeasuredWindowSort(VansVKCommandBuffer& command,
        const VansTransparencyMeasuredWindowParamsGPU& window, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const
    {
        auto* shader = m_State->sort;
        if (!shader) throw std::runtime_error("Missing transparency sort program");
        auto frame = *GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        frame.rank = VANS_TRANSPARENCY_PACKED_RESOLVE_BIT;
        const auto indirectOffset = VkDeviceSize(window.indirectOffset) * sizeof(std::uint32_t);
        command.EnsureComputeShader(*shader, {globalLayout});
        command.DispatchComputeIndirect(*shader, m_Measurement->metadata.GetNativeBuffer(), indirectOffset,
            {globalSet}, &frame, sizeof(frame));
        RecordStorageDependency(command);
    }

    std::uint32_t VansTransparencyCaptureResources::GetFrameSlotCount() const
    {
        return m_State ? m_State->request.frameSlotCount : 0;
    }
    const VansVKBuffer* VansTransparencyCaptureResources::GetBuffer(
        std::uint32_t frameSlot, VansTransparencyCaptureBuffer role) const
    {
        const auto index = static_cast<std::size_t>(role);
        if (!m_State || frameSlot >= m_State->request.frameSlotCount || index >= BufferCount) return nullptr;
        const auto& buffer = m_State->workspace[index];
        return buffer.GetNativeBuffer() ? &buffer : nullptr;
    }
    std::optional<VansTransparencyCaptureResources::FrameLeases>
        VansTransparencyCaptureResources::RetainFrameSlot(std::uint32_t frameSlot)
    {
        if (!m_State || frameSlot >= m_State->request.frameSlotCount) return std::nullopt;
        FrameLeases result;
        for (std::size_t role = 0; role < BufferCount; ++role)
            if (m_State->workspace[role].GetNativeBuffer())
                result[role] = m_State->workspace[role].RetainNativeResources();
        if (m_State->frameStatusReadbacks[frameSlot].GetNativeBuffer())
            result[BufferCount]=m_State->frameStatusReadbacks[frameSlot].RetainNativeResources();
        return result;
    }
    std::optional<VansTransparencyCaptureParamsGPU> VansTransparencyCaptureResources::GetParameters(
        std::uint32_t mode, std::uint32_t rank, std::uint32_t peelIndex, std::uint32_t peelCount) const
    {
        if (!m_State || !m_State->layout.workspaceBytes || mode > VANS_TRANSPARENCY_MODE_COUNT_RECORDS ||
            rank >= VANS_TRANSPARENCY_FRONT_LAYER_COUNT || !peelCount || peelIndex >= peelCount ||
            (!m_State->request.depthPeeling && (peelIndex != 0u || peelCount != 1u))) return std::nullopt;
        const auto& request = m_State->request;
        const auto& layout = m_State->layout;
        return VansTransparencyCaptureParamsGPU{request.width, request.height,
            (request.width + VANS_TRANSPARENCY_TILE_SIZE - 1u) / VANS_TRANSPARENCY_TILE_SIZE,
            static_cast<std::uint32_t>(layout.tileCount), request.activeTileCapacity,
            static_cast<std::uint32_t>(layout.frontRecordBytes / sizeof(VansTransparencySurfaceRecordGPU)),
            request.protectedRecordCapacity,
            static_cast<std::uint32_t>(VANS_TRANSPARENCY_METADATA_HEADER_WORDS + layout.tileCount + request.activeTileCapacity),
            static_cast<std::uint32_t>(VANS_TRANSPARENCY_METADATA_HEADER_WORDS + layout.tileCount), mode, rank,
            static_cast<std::uint32_t>(layout.protectedCountOffsetWords),
            static_cast<std::uint32_t>(layout.peelCursorOffsetWords), peelIndex, peelCount,
            static_cast<std::uint32_t>(layout.queryPayloadOffsetWords), static_cast<std::uint32_t>(layout.suffixOffsetWords),
            static_cast<std::uint32_t>(layout.suffixEntryCount), static_cast<std::uint32_t>(layout.suffixPageTableOffsetWords),
            static_cast<std::uint32_t>(layout.queryPayloadWordCount/VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS),
            static_cast<std::uint32_t>(layout.mediaPrefixOffsetWords),
            0u,0u,0u};
    }
    std::optional<VansTransparencyScanPlan> VansTransparencyCaptureResources::GetProtectedScanPlan() const
    {
        const auto frame = GetParameters(VANS_TRANSPARENCY_MODE_COUNT_RECORDS);
        if (!frame) return std::nullopt;
        VansTransparencyScanPlan plan;
        const auto pixels = frame->frontKeyCapacity / VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
        auto count = pixels;
        auto input = frame->protectedCountOffset;
        auto output = input + pixels;
        auto scratch = static_cast<std::uint32_t>(m_State->layout.scanScratchOffsetWords);
        while (count)
        {
            const auto groups = (count + VANS_TRANSPARENCY_SCAN_GROUP_SIZE - 1u) / VANS_TRANSPARENCY_SCAN_GROUP_SIZE;
            const auto sums = groups > 1u ? scratch : VANS_TRANSPARENCY_EMPTY_KEY;
            if (plan.passCount >= 4u) return std::nullopt;
            const auto hierarchyLevel=plan.passCount;
            plan.passes[plan.passCount++] = {{count, input, output, sums,
                frame->metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_REQUIRED,
                frame->metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS,
                count == pixels ? frame->protectedCountOffset + 2u*pixels : 0u,
                count == pixels ? VANS_TRANSPARENCY_SCAN_PREPARE_CAPTURE : VANS_TRANSPARENCY_SCAN_LOCAL,
                frame->metadataStatsOffset + VANS_TRANSPARENCY_STAT_ACTIVE_PAGES,
                frame->activeTileCapacity, hierarchyLevel}, groups};
            if (groups == 1u) break;
            input = output = sums; scratch += groups; count = groups;
        }
        const auto levels = plan.passCount;
        for (auto level = levels - 1u; level > 0u; --level)
        {
            auto pass = plan.passes[level - 1u];
            pass.parameters.operation = VANS_TRANSPARENCY_SCAN_ADD_PARENT;
            pass.parameters.parentOffset = pass.parameters.sumsOffset;
            plan.passes[plan.passCount++] = pass;
        }
        return plan;
    }
    bool VansTransparencyCaptureResources::RecordClear(std::uint32_t frameSlot, VansVKCommandBuffer& command, bool packMeasuredRecords)
    {
        if (!m_State || frameSlot >= m_State->request.frameSlotCount) return false;
        if (m_State->layout.workspaceBytes == 0) return true;
        if (!command.GetVKCommandBuffer()) return false;
        std::array<VkBufferMemoryBarrier, BufferCount> barriers{};
        for (std::size_t role = 0; role < BufferCount; ++role)
        {
            const auto& buffer = m_State->workspace[role];
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = (role == static_cast<std::size_t>(VansTransparencyCaptureBuffer::Records) ||
                (packMeasuredRecords && role == static_cast<std::size_t>(VansTransparencyCaptureBuffer::Keys)))
                ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = buffer.GetNativeBuffer(); barrier.size = buffer.GetBufferSize();
            barriers[role] = barrier;
        }
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, nullptr, static_cast<std::uint32_t>(barriers.size()), barriers.data(), 0, nullptr);
        for (std::size_t role = 0; role < BufferCount; ++role)
        {
            const auto& buffer = m_State->workspace[role];
            // 键与当前计数限定有效范围；每条发布记录由唯一片元完整写入。
            // Records 保留旧内容，只同步跨窗口读写，避免每窗口清零完整容量。
            if (role == static_cast<std::size_t>(VansTransparencyCaptureBuffer::Records)) continue;
            if (role == static_cast<std::size_t>(VansTransparencyCaptureBuffer::Metadata))
            {
                constexpr auto headerBytes = VANS_TRANSPARENCY_METADATA_HEADER_WORDS * sizeof(std::uint32_t);
                const auto tableBytes = (m_State->layout.tileCount + m_State->request.activeTileCapacity) * sizeof(std::uint32_t);
                vkCmdFillBuffer(command.GetVKCommandBuffer(), buffer.GetNativeBuffer(), 0, headerBytes, 0u);
                vkCmdFillBuffer(command.GetVKCommandBuffer(), buffer.GetNativeBuffer(), headerBytes, tableBytes, VANS_TRANSPARENCY_EMPTY_KEY);
                const auto clearBytes = packMeasuredRecords ? VANS_TRANSPARENCY_METADATA_STATS_WORDS * sizeof(std::uint32_t) :
                    m_State->layout.captureMetadataBytes - headerBytes - tableBytes;
                vkCmdFillBuffer(command.GetVKCommandBuffer(), buffer.GetNativeBuffer(), headerBytes + tableBytes, clearBytes, 0u);
                if(!m_State->request.queries.rainKernelSources)
                    vkCmdFillBuffer(command.GetVKCommandBuffer(),buffer.GetNativeBuffer(),
                        m_State->layout.rainParametersOffsetWords*4u,VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS*4u,0u);
            }
            else
            {
                if (packMeasuredRecords) continue;
                vkCmdFillBuffer(command.GetVKCommandBuffer(), buffer.GetNativeBuffer(), 0,
                    m_State->layout.frontKeyBytes+m_State->layout.protectedKeyBytes, VANS_TRANSPARENCY_EMPTY_KEY);
            }
            barriers[role].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barriers[role].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        }
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0, 0, nullptr, packMeasuredRecords ? 1u : static_cast<std::uint32_t>(VansTransparencyCaptureBuffer::Records),
            barriers.data(), 0, nullptr);
        return true;
    }

    bool VansTransparencyCaptureResources::RecordClearSuffix(std::uint32_t frameSlot, VansVKCommandBuffer& command,
        const std::vector<std::uint32_t>& pages)
    {
        const auto* buffer = GetBuffer(frameSlot, VansTransparencyCaptureBuffer::Metadata);
        if (!m_State || !m_State->layout.suffixPageTableOffsetWords || !buffer || !command.GetVKCommandBuffer() ||
            pages.size() != m_State->layout.tileCount) return false;
        std::uint64_t pageCount=0u;
        for (const auto page : pages)
            if (page != VANS_TRANSPARENCY_EMPTY_KEY && page != pageCount++) return false;
        if (pageCount > m_State->request.queries.suffixTileCapacity) return false;
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = buffer->GetNativeBuffer();
        barrier.offset = (m_State->layout.suffixPageTableOffsetWords-VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS) * sizeof(std::uint32_t);
        barrier.size = m_State->layout.metadataBytes-barrier.offset;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 1, &barrier, 0, nullptr);
        const std::uint32_t parameters[]{0u,static_cast<std::uint32_t>(m_State->layout.suffixPixelCapacity)};
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(),barrier.buffer,barrier.offset,sizeof(parameters),parameters);
        // vkCmdUpdateBuffer 单次最多 64 KiB；高分辨率页表按同一 Buffer 分段发布。
        const auto mapBytes=pages.size()*sizeof(std::uint32_t);
        for (std::size_t offset=0u;offset<mapBytes;)
        {
            const auto bytes=std::min<std::size_t>(65536u,mapBytes-offset);
            vkCmdUpdateBuffer(command.GetVKCommandBuffer(),barrier.buffer,m_State->layout.suffixPageTableOffsetWords*4u+offset,bytes,
                reinterpret_cast<const unsigned char*>(pages.data())+offset);
            offset+=bytes;
        }
        if (m_State->layout.suffixHeadWordCount)
            vkCmdFillBuffer(command.GetVKCommandBuffer(),barrier.buffer,m_State->layout.suffixHeadOffsetWords*4u,
                m_State->layout.suffixHeadWordCount*4u,VANS_TRANSPARENCY_EMPTY_KEY);
        else
            vkCmdFillBuffer(command.GetVKCommandBuffer(),barrier.buffer,m_State->layout.suffixOffsetWords*4u,
                m_State->layout.suffixEntryCount*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS*4u,VANS_TRANSPARENCY_EMPTY_KEY);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, nullptr, 1, &barrier, 0, nullptr);
        return true;
    }

    bool VansTransparencyCaptureResources::RecordClearSelectionKeys(std::uint32_t frameSlot, VansVKCommandBuffer& command)
    {
        const auto* keys = GetBuffer(frameSlot, VansTransparencyCaptureBuffer::Keys);
        if (!m_State || !m_State->request.depthPeeling || !keys || !command.GetVKCommandBuffer()) return false;
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = keys->GetNativeBuffer(); barrier.size = keys->GetBufferSize();
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 1, &barrier, 0, nullptr);
        vkCmdFillBuffer(command.GetVKCommandBuffer(), keys->GetNativeBuffer(), 0,
            m_State->layout.frontKeyBytes+m_State->layout.protectedKeyBytes,VANS_TRANSPARENCY_EMPTY_KEY);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
        if (m_State->layout.queryPayloadWordCount)
        {
            const auto* metadata=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
            barrier.buffer=metadata->GetNativeBuffer(); barrier.offset=(m_State->layout.queryPayloadOffsetWords-1u)*4u;
            barrier.size=4u; barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                0,0,nullptr,1,&barrier,0,nullptr);
            vkCmdFillBuffer(command.GetVKCommandBuffer(),barrier.buffer,barrier.offset,4u,0u);
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0,0,nullptr,1,&barrier,0,nullptr);
        }
        return true;
    }

    bool VansTransparencyCaptureResources::RecordParameters(std::uint32_t frameSlot,
        std::uint32_t mode, std::uint32_t rank, VansVKCommandBuffer& command,
        std::uint32_t peelIndex, std::uint32_t peelCount)
    {
        const auto parameters = GetParameters(mode, rank, peelIndex, peelCount);
        return parameters && RecordParameterValues(frameSlot,*parameters,command);
    }
    bool VansTransparencyCaptureResources::RecordHairLightingParameters(std::uint32_t frameSlot,
        const VansTransparencyCaptureWindow& region,VansVKCommandBuffer& command,bool preservePackedLayout)
    {
        auto parameters=GetParameters(VANS_TRANSPARENCY_MODE_MARK);
        if (!parameters || !parameters->mediaPrefixOffsetWords || !region.width || !region.height ||
            std::uint64_t(region.x)+region.width>parameters->width || std::uint64_t(region.y)+region.height>parameters->height) return false;
        parameters->mode=VANS_TRANSPARENCY_MODE_HAIR_MEDIA;
        parameters->mediaQueryX=region.x;parameters->mediaQueryY=region.y;parameters->mediaQueryWidth=region.width;
        if (preservePackedLayout)
        {
            // GPU 已发布本帧页、记录与介质地址。只更新发丝阶段的模式和绘制范围。
            return RecordParameterValues(frameSlot, *parameters, command, offsetof(VansTransparencyCaptureParamsGPU, mode), sizeof(parameters->mode)) &&
                RecordParameterValues(frameSlot, *parameters, command, offsetof(VansTransparencyCaptureParamsGPU, mediaQueryX), 3u * sizeof(std::uint32_t));
        }
        return RecordParameterValues(frameSlot,*parameters,command);
    }
    bool VansTransparencyCaptureResources::RecordCompactWindow(std::uint32_t slot,
        const VansTransparencyCaptureWindow& region, std::uint32_t mode, VansVKCommandBuffer& command)
    {
        auto frame = GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        const auto* buffer = GetBuffer(slot,VansTransparencyCaptureBuffer::Records);
        const auto bytes = VkDeviceSize(region.width)*region.height*VANS_TRANSPARENCY_COMPACT_WORDS*4u;
        if (!frame || !buffer || !bytes || bytes>buffer->GetBufferSize()) return false;
        frame->rank = VANS_TRANSPARENCY_EMPTY_KEY;
        frame->mode = mode;
        frame->mediaQueryX = region.x;
        frame->mediaQueryY = region.y;
        frame->mediaQueryWidth = region.width;
        if (mode == VANS_TRANSPARENCY_MODE_MEASURE_RECORDS)
        {
            VkMemoryBarrier clear{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            clear.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
            clear.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{clear});
            vkCmdFillBuffer(command.GetVKCommandBuffer(),buffer->GetNativeBuffer(),0,bytes,0);
            RecordStorageDependency(command);
        }
        return RecordParameterValues(slot,*frame,command);
    }

    bool VansTransparencyCaptureResources::RestorePackedCaptureMode(std::uint32_t frameSlot, VansVKCommandBuffer& command)
    {
        const auto parameters = GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        return parameters && RecordParameterValues(frameSlot, *parameters, command,
            offsetof(VansTransparencyCaptureParamsGPU, mode), sizeof(parameters->mode));
    }
    bool VansTransparencyCaptureResources::RecordBeginMediaQueries(std::uint32_t frameSlot,VansVKCommandBuffer& command)
    {
        const auto* buffer=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
        if (!m_State || !m_State->layout.mediaStatusOffsetWords || !buffer || !command.GetVKCommandBuffer()) return false;
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer=buffer->GetNativeBuffer();barrier.offset=m_State->layout.mediaStatusOffsetWords*4u;barrier.size=4u;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,0,nullptr,1,&barrier,0,nullptr);
        vkCmdFillBuffer(command.GetVKCommandBuffer(),barrier.buffer,barrier.offset,barrier.size,0u);
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,1,&barrier,0,nullptr);
        return true;
    }
    std::optional<VansTransparencyRainHeaderGPU> VansTransparencyCaptureResources::GetRainHeader(
        std::uint32_t firstToken, std::uint32_t subTexelPrecisionBits) const
    {
        if (!m_State || !m_State->layout.rainParametersOffsetWords) return std::nullopt;
        const auto& l=m_State->layout;
        const auto& r=m_State->request;
        return VansTransparencyRainHeaderGPU{r.queries.rainKernelSources ? 1u : 0u,r.width,r.height,
            static_cast<std::uint32_t>(l.rainStreakKeyOffset),static_cast<std::uint32_t>(l.rainHeadOffsetWords),
            static_cast<std::uint32_t>(l.rainNodeOffsetWords),static_cast<std::uint32_t>(l.rainNodeCapacity),
            static_cast<std::uint32_t>(l.rainStateOffsetWords),static_cast<std::uint32_t>(l.rainPrefixOffsetWords),
            VANS_TRANSPARENCY_RAIN_PREFIX_WORDS,static_cast<std::uint32_t>(l.rainNodeOffsetWords),
            static_cast<std::uint32_t>(l.rainInverseNodeCapacity),firstToken,subTexelPrecisionBits,r.queries.rainKernelSources,
            static_cast<std::uint32_t>(l.rainScratchWordCount/3u)};
    }
    
    const VansVKBuffer* VansTransparencyCaptureResources::GetFrameStatusReadback(std::uint32_t frameSlot) const
    {
        if (!m_State || frameSlot >= m_State->request.frameSlotCount)
            return nullptr;
        const auto& buffer=m_State->frameStatusReadbacks[frameSlot];
        return buffer.GetNativeBuffer() && buffer.IsMapped() ? &buffer : nullptr;
    }
    namespace
    {
      void BeginStatusTransfer(VkCommandBuffer cmd,VkBuffer source,VkBuffer destination)
      {
        std::array<VkBufferMemoryBarrier,2> before{};
        for (auto& b:before)
        { b.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; }
        before[0].buffer=source;before[0].size=VK_WHOLE_SIZE;
        before[0].srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        before[0].dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
        before[1].buffer=destination;before[1].size=VK_WHOLE_SIZE;
        before[1].srcAccessMask=VK_ACCESS_HOST_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;before[1].dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,static_cast<std::uint32_t>(before.size()),before.data(),0,nullptr);
      }
    }
    
    
    bool VansTransparencyCaptureResources::RecordBeginFrameStatus(std::uint32_t frameSlot,
        std::uint64_t frameNumber,VansVKCommandBuffer& command)
    {
        const auto* source=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
        const auto frame=GetParameters(VANS_TRANSPARENCY_MODE_DISABLED);
        if(!source || !frame || !frameNumber || !command.GetVKCommandBuffer()) return false;
        auto& destination = m_State->frameStatusReadbacks[frameSlot];
        if (!destination.IsMapped() &&
            (!destination.CreatVulkanBuffer(m_State->device, VansTransparencyFrameStatusReadbackBytes,
                VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ||
                !destination.PersistentMap()))
        {
            destination.DestroyVulkanBuffer(m_State->device);
            return false;
        }
        auto& recording=m_State->frameStatusRecording[frameSlot];
        if(recording.frameNumber==frameNumber) return !recording.finalized;
        const auto cmd=command.GetVKCommandBuffer();
        BeginStatusTransfer(cmd,source->GetNativeBuffer(),destination.GetNativeBuffer());
        const VansTransparencyFrameStatus incomplete{};
        vkCmdUpdateBuffer(cmd,destination.GetNativeBuffer(),0u,sizeof(incomplete),&incomplete);
        for(const auto offset:{std::uint64_t(frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS),
            std::uint64_t(frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS),
            m_State->layout.mediaStatusOffsetWords,
            m_State->request.queries.rainKernelSources ? m_State->layout.rainStateOffsetWords+2u : 0u})
            if(offset) vkCmdFillBuffer(cmd,source->GetNativeBuffer(),offset*4u,4u,0u);
        VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        ready.buffer=source->GetNativeBuffer();ready.size=VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0u,0u,nullptr,1u,&ready,0u,nullptr);
        recording={frameNumber,0u,false};
        return true;
    }

    bool VansTransparencyCaptureResources::RecordFrameStatusSnapshot(std::uint32_t frameSlot,VansVKCommandBuffer& command)
    {
        const auto* destination=GetFrameStatusReadback(frameSlot);
        const auto* source=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
        const auto frame=GetParameters(VANS_TRANSPARENCY_MODE_DISABLED);
        if(!destination || !source || !frame || !command.GetVKCommandBuffer()) return false;
        auto& recording=m_State->frameStatusRecording[frameSlot];
        if(!recording.frameNumber || recording.finalized ||
            recording.snapshotCount>=VansTransparencyMaximumFrameStatusSnapshots) return false;
        const auto cmd=command.GetVKCommandBuffer();
        BeginStatusTransfer(cmd,source->GetNativeBuffer(),destination->GetNativeBuffer());
        const std::array<std::uint64_t,4> offsets{{
            frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS,
            frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS,
            m_State->layout.mediaStatusOffsetWords,
            m_State->request.queries.rainKernelSources ? m_State->layout.rainStateOffsetWords+2u : 0u}};
        const auto base=sizeof(VansTransparencyFrameStatus)+
            std::uint64_t(recording.snapshotCount)*VansTransparencyFrameStatusSnapshotBytes;
        for(std::size_t field=0u;field<offsets.size();++field)
        {
            const auto target=base+field*sizeof(std::uint32_t);
            if(offsets[field])
            {
                const VkBufferCopy copy{offsets[field]*4u,target,sizeof(std::uint32_t)};
                vkCmdCopyBuffer(cmd,source->GetNativeBuffer(),destination->GetNativeBuffer(),1u,&copy);
            }
            else vkCmdFillBuffer(cmd,destination->GetNativeBuffer(),target,sizeof(std::uint32_t),0u);
        }
        ++recording.snapshotCount;
        return true;
    }

    bool VansTransparencyCaptureResources::RecordFrameStatus(std::uint32_t frameSlot,
        std::uint64_t frameNumber,VansVKCommandBuffer& command,bool includeAdmission)
    {
        if(!GetFrameStatusReadback(frameSlot) || !frameNumber ||
            (includeAdmission && !m_Measurement) ||
            m_State->frameStatusRecording[frameSlot].frameNumber!=frameNumber ||
            !RecordFrameStatusSnapshot(frameSlot,command)) return false;
        auto& recording=m_State->frameStatusRecording[frameSlot];
        const auto* destination=GetFrameStatusReadback(frameSlot);
        const auto cmd=command.GetVKCommandBuffer();
        VkBufferMemoryBarrier before{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        before.srcQueueFamilyIndex=before.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        before.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;before.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        before.buffer=destination->GetNativeBuffer();before.size=sizeof(VansTransparencyFrameStatus);
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0u,0u,nullptr,1u,&before,0u,nullptr);
        VansTransparencyFrameStatus header{};
        header.frameNumber=frameNumber;header.snapshotCount=recording.snapshotCount;
        vkCmdUpdateBuffer(cmd,destination->GetNativeBuffer(),0u,sizeof(header),&header);
        if(m_State->layout.suffixHeadWordCount)
        {
            // Publish allocation attempts, including failed requests, in
            // the existing 32-byte CPU readback header's former padding.
            auto countReady=before;
            countReady.offset=offsetof(VansTransparencyFrameStatus,attemptedSuffixNodes);
            countReady.size=sizeof(std::uint32_t);
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                0u,0u,nullptr,1u,&countReady,0u,nullptr);
            const auto* metadata=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
            const VkBufferCopy count{(m_State->layout.suffixPageTableOffsetWords-VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS)*4u,
                countReady.offset,sizeof(std::uint32_t)};
            vkCmdCopyBuffer(cmd,metadata->GetNativeBuffer(),destination->GetNativeBuffer(),1u,&count);
        }
        if (includeAdmission)
        {
            VkMemoryBarrier admissionReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            admissionReady.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            admissionReady.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, {admissionReady});
            const VkBufferCopy admission{VkDeviceSize(m_Measurement->layout.admissionOffset) * sizeof(std::uint32_t),
                offsetof(VansTransparencyFrameStatus, admission), sizeof(VansTransparencyWindowAdmission)};
            vkCmdCopyBuffer(cmd, m_Measurement->metadata.GetNativeBuffer(), destination->GetNativeBuffer(), 1u, &admission);
        }
        VkBufferMemoryBarrier after{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        after.srcQueueFamilyIndex=after.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        after.buffer=destination->GetNativeBuffer();
        after.size=sizeof(header)+std::uint64_t(recording.snapshotCount)*VansTransparencyFrameStatusSnapshotBytes;
        after.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;after.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
            0u,0u,nullptr,1u,&after,0u,nullptr);
        recording.finalized=true;
        return true;
    }

    bool VansTransparencyCaptureResources::ReadFrameStatus(std::uint32_t frameSlot,
        std::uint64_t frameNumber,VansTransparencyFrameStatus& status,std::string& error)
    {
        error.clear();
        if(!GetFrameStatusReadback(frameSlot))
        {error="Transparency frame-status readback is unavailable";return false;}
        const auto& recording=m_State->frameStatusRecording[frameSlot];
        if(!frameNumber || recording.frameNumber!=frameNumber || !recording.finalized)
        {error="Transparency frame-status recording is incomplete or stale";return false;}
        auto& buffer=m_State->frameStatusReadbacks[frameSlot];
        buffer.InvalidateMappedRange(0u, VansTransparencyFrameStatusReadbackBytes);
        VansTransparencyFrameStatus candidate{};
        const auto* bytes=static_cast<const unsigned char*>(buffer.GetMappedPtr());
        std::memcpy(&candidate,bytes,sizeof(candidate));
        if(candidate.frameNumber!=frameNumber || !candidate.snapshotCount ||
            candidate.snapshotCount!=recording.snapshotCount || candidate.snapshotCount>VansTransparencyMaximumFrameStatusSnapshots)
        {error="Transparency frame-status tag or snapshot count is invalid";return false;}
        for(std::uint32_t index=0u;index<candidate.snapshotCount;++index)
        {
            std::array<std::uint32_t,4> values{};
            std::memcpy(values.data(),bytes+sizeof(candidate)+std::uint64_t(index)*VansTransparencyFrameStatusSnapshotBytes,
                VansTransparencyFrameStatusSnapshotBytes);
            candidate.captureErrors|=values[0];candidate.allocationErrors|=values[1];
            candidate.mediaStatus|=values[2];candidate.rainStatus|=values[3];
        }
        status=candidate;
        return true;
    }
    bool VansTransparencyCaptureResources::RecordRainParameters(std::uint32_t frameSlot,
        const VansTransparencyRainHeaderGPU& header, const VansDepthOfFieldParamsGPU& depthOfField,
        VansVKCommandBuffer& command)
    {
        static_assert(sizeof(header)+sizeof(depthOfField)==VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS*4u);
        const auto* buffer=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
        if (!buffer || !command.GetVKCommandBuffer() || !m_State->layout.rainParametersOffsetWords) return false;
        const auto offset=m_State->layout.rainParametersOffsetWords*4u;
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer=buffer->GetNativeBuffer();barrier.offset=offset;barrier.size=VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS*4u;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,0,nullptr,1,&barrier,0,nullptr);
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(),barrier.buffer,offset,sizeof(header),&header);
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(),barrier.buffer,offset+sizeof(header),sizeof(depthOfField),&depthOfField);
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0,0,nullptr,1,&barrier,0,nullptr);
        return true;
    }
    bool VansTransparencyCaptureResources::RecordParameterValues(std::uint32_t frameSlot,
        const VansTransparencyCaptureParamsGPU& parameters,VansVKCommandBuffer& command,std::size_t offset,std::size_t bytes)
    {
        const auto* buffer=GetBuffer(frameSlot,VansTransparencyCaptureBuffer::Metadata);
        if (!buffer || !command.GetVKCommandBuffer() || !bytes || offset % 4u || bytes % 4u ||
            offset > sizeof(parameters) || bytes > sizeof(parameters) - offset) return false;
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = buffer->GetNativeBuffer(); barrier.offset = offset; barrier.size = bytes;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 1, &barrier, 0, nullptr);
        vkCmdUpdateBuffer(command.GetVKCommandBuffer(), buffer->GetNativeBuffer(), offset, bytes,
            reinterpret_cast<const unsigned char*>(&parameters) + offset);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(), VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, nullptr, 1, &barrier, 0, nullptr);
        return true;
    }
}
