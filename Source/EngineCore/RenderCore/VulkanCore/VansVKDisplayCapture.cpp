#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../VansRenderDiagnostics.h"
#include "../../Util/VansProfiler.h"
#include "VansVKDevice.h"
#include "../PathTracingCore/VansPathTracer.h"
#include "../../../../EngineAssets/Shaders/PathTracing/PathTracingDI.h"
#include "VansRenderPass.h"
#include "VansVKSSGI.h"
#include "VansShader.h"
#include "../VansScene.h"
#include "../VansMaterial.h"
#include <glm/gtc/packing.hpp>
#include <glm/packing.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace VansGraphics
{
VkResult VansVKReadbackRetirement::Retire(VkDevice device, VansVKCommandBuffer& command, VkResult completion)
{
    if (!Pending()) return completion;
    if (completion == VK_SUCCESS)
    {
        const auto reset = vkResetFences(device, 1, &command.m_CommandBufferFinishSubmitFence);
        if (reset != VK_SUCCESS) return reset;
        if (!command.ResetCommandBuffer(false)) return VK_ERROR_UNKNOWN;
    }
    else if (completion != VK_ERROR_DEVICE_LOST)
        return completion;

    m_Source = {};
    m_Destination.reset();
    return completion;
}

VkResult VansVKReadbackRetirement::SubmitAndWait(VkDevice device, VkQueue queue, VansVKCommandBuffer& command,
    VansVKResourceLifetime::Lease source, VansVKResourceLifetime::Lease destination)
{
    VkResult status = VK_SUCCESS;
    const VkFence fence = command.m_CommandBufferFinishSubmitFence;
    const bool submitted = VansVKCommandBuffer::SubmitCommands(queue, device,
        {command.GetVKCommandBuffer()}, {}, {}, fence, false, &status);
    if (!submitted && status != VK_ERROR_DEVICE_LOST)
        return status == VK_SUCCESS ? VK_ERROR_INITIALIZATION_FAILED : status;

    // No allocation between submission and installing the leases. Loss during
    // submission is also held until the device-level drain.
    m_Source = std::move(source);
    m_Destination = std::move(destination);
    if (submitted)
    {
        VANS_PROFILE_WAIT("Vulkan::WaitFence.Submission");
        status = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    }
    return status == VK_SUCCESS ? Retire(device, command, status) : status;
}

std::vector<uint8_t> VansVKDevice::CompleteDiagnosticReadback(VansVKCommandBuffer& command,
    VansVKResourceLifetime::Lease source, VansVKBuffer& buffer, VkDeviceSize bytes)
{
    if (&command != &GetImmediateGraphicsCommandBuffer())
        throw std::runtime_error("Diagnostic readback used an unexpected command");
    std::vector<uint8_t> output;
    const auto result = m_ReadbackRetirement.Complete(GetLogicDevice(), GetGraphicsQueue(),
        command, std::move(source), buffer, bytes, output);
    if (result != VK_SUCCESS)
    {
        if (result == VK_ERROR_DEVICE_LOST && !m_DeviceLost)
        {
            m_DeviceLost = true;
            ReportDeviceFault("diagnosticReadback");
        }
        throw std::runtime_error("Diagnostic readback failed, VkResult=" + std::to_string(int(result)));
    }
    return output;
}

namespace
{
void RecordDiagnosticImageCopy(VansVKCommandBuffer& command,VkImage image,const VkImageCreateInfo& info,
    VkImageLayout layout,VkBuffer destination,VkDeviceSize offset,uint32_t mip)
{
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout=layout;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=image;barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,mip,1,0,info.arrayLayers};
    command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},{},{barrier});
    VkBufferImageCopy copy{};copy.bufferOffset=offset;copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,mip,0,info.arrayLayers};
    copy.imageExtent={(std::max)(1u,info.extent.width>>mip),(std::max)(1u,info.extent.height>>mip),
        (std::max)(1u,info.extent.depth>>mip)};
    vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(),image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        destination,1,&copy);
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;barrier.newLayout=layout;
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,{host},{},{barrier});
}

struct DiagnosticReadback
{
    VansVKDevice& device;VansVKBuffer buffer;VkDeviceSize bytes;
    DiagnosticReadback(VansVKDevice& device,VkDeviceSize bytes):device(device),bytes(bytes)
    {
        if(!bytes || !buffer.CreatVulkanBuffer(device.GetLogicDevice(),bytes,VK_FORMAT_R16_UINT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            throw std::runtime_error("Diagnostic readback allocation failed");
        if(!buffer.PersistentMap())
        {
            buffer.DestroyVulkanBuffer(device.GetLogicDevice());
            throw std::runtime_error("Diagnostic readback mapping failed");
        }
    }
    ~DiagnosticReadback(){buffer.DestroyVulkanBuffer(device.GetLogicDevice());}
    VansVKResourceLifetime::Lease source{};
    std::vector<uint8_t> Complete(VansVKCommandBuffer& command)
    {
        return device.CompleteDiagnosticReadback(command,std::move(source),buffer,bytes);
    }
};
std::vector<uint8_t> ReadDiagnosticImage(VansVKDevice& device,VansVKImage& image,VkDeviceSize bytes,uint32_t mip=0)
{
    const auto info=image.GetImageCreateInfo();
    if(!(info.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || mip>=info.mipLevels)
        throw std::runtime_error("Diagnostic source image or mip cannot be read");
    DiagnosticReadback readback(device,bytes);auto& command=device.GetImmediateGraphicsCommandBuffer();
    if(!command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))throw std::runtime_error("Diagnostic command begin failed");
    readback.source=image.RetainNativeResources();
    RecordDiagnosticImageCopy(command,image.GetImage(),info,image.GetImageLayout(),
        readback.buffer.GetNativeBuffer(),0,mip);
    return readback.Complete(command);
}
std::vector<uint8_t> ReadDiagnosticBufferRange(VansVKDevice& device,const VansVKBuffer& source,
    VkDeviceSize offset,VkDeviceSize bytes)
{
    if(!source.GetNativeBuffer() || !bytes || offset%4u || bytes%4u ||
        offset>source.GetBufferSize() || bytes>source.GetBufferSize()-offset)
        throw std::runtime_error("Diagnostic buffer range is invalid");
    DiagnosticReadback readback(device,bytes);auto& command=device.GetImmediateGraphicsCommandBuffer();
    if(!command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))throw std::runtime_error("Diagnostic buffer command begin failed");
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{barrier});
    readback.source=source.RetainNativeResources();
    command.CopyBuffer(source.GetNativeBuffer(),readback.buffer.GetNativeBuffer(),offset,0,bytes);
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{barrier});
    return readback.Complete(command);
}
std::vector<uint8_t> ReadDiagnosticBuffer(VansVKDevice& device,const VansVKBuffer& source)
{
    return ReadDiagnosticBufferRange(device,source,0u,source.GetBufferSize());
}
}
bool VansVKDevice::CapturePathTracing(const std::string& directory, std::string& error)
{
    if (!kRenderDiagnostics || !m_PathTracer)
    { error = "Path tracing diagnostic resources are unavailable"; return false; }
    if (!WaitForIdle()) { error = "Path tracing readback could not retire GPU work"; return false; }
    try
    {
        const auto views = m_PathTracer->GetDiagnosticViews();
        const auto samples = m_PathTracer->Statistics();
        const auto extent = views.normalDepth.GetImageDimension();
        const auto bytes = VkDeviceSize(extent.width) * extent.height * sizeof(glm::vec4);
        const auto output = std::filesystem::u8path(directory);
        std::filesystem::create_directories(output);
        const auto write = [&](const char* name, const std::vector<uint8_t>& data) {
            std::ofstream file(output / name, std::ios::binary);
            file.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
            if (!file) throw std::runtime_error("Path tracing diagnostic output failed");
        };
        write("accumulation.rgba32f", ReadDiagnosticBuffer(*this, views.accumulation));
        write("normal_depth.rgba32f", ReadDiagnosticImage(*this, views.normalDepth, bytes));
        write("albedo_roughness.rgba32f", ReadDiagnosticImage(*this, views.albedoRoughness, bytes));
        if (views.motion) write("motion.rg16f", ReadDiagnosticImage(*this, *views.motion, bytes / 4));
        if (views.direct && views.indirect)
        {
            write("surface_direct.rgba16f", ReadDiagnosticImage(*this, *views.direct, bytes / 2));
            write("surface_indirect.rgba16f", ReadDiagnosticImage(*this, *views.indirect, bytes / 2));
        }
        if (views.cameraFog) write("camera_fog.rgba16f", ReadDiagnosticImage(*this, *views.cameraFog, bytes / 2));
        // One byte per pixel, preserving the actual reservoir M of the last path.
        // Read in blocks so a 4K capture never stages a second full DI history.
        const auto historyMap = [&](const VansVKBuffer* buffer, const char* name, size_t stride, size_t field) {
            if (!buffer) return nlohmann::json(nullptr);
            std::ofstream image(output / name, std::ios::binary);
            image << "P5\n" << extent.width << ' ' << extent.height << '\n'
                  << 1u + m_PathTracingConfig.realtime.maxHistoryFrames << '\n';
            const size_t pixels = size_t(extent.width) * extent.height;
            for (size_t first = 0; first < pixels; )
            {
                const size_t count = std::min<size_t>(pixels - first, 256 * 1024);
                auto data = ReadDiagnosticBufferRange(*this, *buffer, first * stride, count * stride);
                for (size_t i = 0; i < count; ++i) data[i] = data[i * stride + field];
                image.write(reinterpret_cast<const char*>(data.data()), count);
                first += count;
            }
            if (!image) throw std::runtime_error("Path tracing reservoir map output failed");
            return nlohmann::json(name);
        };
        std::ofstream metadata(output / "capture.json");
        metadata << nlohmann::json{{"width", extent.width}, {"height", extent.height},
            {"directM", historyMap(views.directHistory, "di_m.pgm", sizeof(PTDIPixel), offsetof(PTDIPixel, tag) + 3)},
            {"indirectM", historyMap(views.indirectHistory, "replay_m.pgm", 12, 8)},
            {"format", "RGBA32F_LE"}, {"colorSpace", "scene-linear"},
            {"accumulation", {{"rgb", "radiance sum"}, {"a", "actual path count"}}},
            {"normalDepth", {{"rgb", "world shading normal"}, {"a", "primary ray distance"}}},
            {"motion", views.motion ? nlohmann::json("motion.rg16f, previous UV minus current UV") : nlohmann::json(nullptr)},
            {"surfaceLighting", views.direct ? nlohmann::json("surface_direct/indirect.rgba16f, before denoising, opaque first hit, per-pixel average") : nlohmann::json(nullptr)},
            {"cameraFog", views.cameraFog ? nlohmann::json("camera_fog.rgba16f, filtered RGB, history count A") : nlohmann::json(nullptr)},
            {"acceptedSamples", samples.accumulatedSamples}, {"lastFrameSpp", samples.lastFrameSpp},
            {"seed", m_PathTracingConfig.seed}, {"maxBounces", m_PathTracingConfig.maxBounces},
            {"rrStartBounce", m_PathTracingConfig.rrStartBounce}, {"denoising", false},
            {"mode",RenderModeName(m_PathTracingConfig.mode)},
            {"displayDenoiser",m_PathTracingConfig.RequestsRR() ? "DLSSRR" : views.split[0] ? "NRDRelax" : "Off"}}.dump(2) << '\n';
        if (!metadata) throw std::runtime_error("Path tracing capture metadata output failed");
        error.clear(); return true;
    }
    catch (const std::exception& failure) { error = failure.what(); return false; }
}

bool VansVKDevice::CaptureFinalDisplay(VansDisplayCapture& capture,std::string& error)
{
    if (!kRenderDiagnostics) return false;
    capture={};error.clear();
    try
    {
        // 仅由显式诊断事务调用；读回发生在性能采样之后，不进入普通渲染帧。
        if(!WaitForIdle())throw std::runtime_error("Display capture could not retire submitted frames.");
        auto& image=GetFinalDisplayImage();const auto info=image.GetImageCreateInfo();
        if(info.format!=VK_FORMAT_R16G16B16A16_SFLOAT)
            throw std::runtime_error("Display capture requires the final RGBA16F display target.");
        const auto bytes=VkDeviceSize(info.extent.width)*info.extent.height*8;
        const auto data=ReadDiagnosticImage(*this,image,bytes);
        capture.width=info.extent.width;capture.height=info.extent.height;
        capture.rgb.resize(size_t(capture.width)*capture.height*3);
        const auto* pixels=reinterpret_cast<const uint16_t*>(data.data());
        // Diagnostic frame sequences convert millions of half values per image.
        // Cache the exact sRGB transform once, only when a readback is requested.
        static const auto srgb=[] {
            std::array<uint8_t,0x3c01> table{}; // positive binary16 from 0 through 1
            for (uint16_t bits=0;bits<table.size();++bits)
            {
                const float value=glm::unpackHalf1x16(bits);
                const float encoded=value<=0.0031308f?12.92f*value:1.055f*std::pow(value,1.f/2.4f)-0.055f;
                table[bits]=uint8_t(std::lround(glm::clamp(encoded,0.f,1.f)*255.f));
            }
            return table;
        }();
        for(size_t pixel=0;pixel<capture.rgb.size()/3;++pixel)for(size_t channel=0;channel<3;++channel)
        {
            const uint16_t bits=pixels[pixel*4+channel];
            if((bits&0x7c00u)==0x7c00u)throw std::runtime_error("Final display contains nonfinite pixels.");
            capture.rgb[pixel*3+channel]=(bits&0x8000u)?0:srgb[(std::min)(size_t(bits),srgb.size()-1)];
        }
        return true;
    }
    catch(const std::exception& exception){capture={};error=exception.what();return false;}
}

bool VansVKDevice::CaptureSkyLighting(const std::string& directory, std::string& error)
{
    if (!kRenderDiagnostics) return false;
    error.clear();
    try
    {
        if (!m_Scene) throw std::runtime_error("Sky lighting capture requires a loaded scene");
        auto& sky = m_Scene->GetSkyLighting();
        if (!sky.Radiance() || !sky.SpecularRadiance() || !sky.DiffuseIrradiance() || !WaitForIdle())
            throw std::runtime_error("Sky lighting resources are unavailable for diagnostic readback");

        const auto output = std::filesystem::u8path(directory);
        std::filesystem::create_directories(output);
        const auto& info = sky.GetCaptureInfo();
        nlohmann::json report{
            {"source", "Published SkyLightingCore GPU resources"},
            {"renderFrame", GetFrameRecordingSerial()}, {"enabled", info.enabled},
            {"groundRadianceLimit", info.groundRadianceLimit},
            {"planetCenterRelativeToCaptureMeters", info.planetCenterRelativeToCaptureMeters},
            {"planetBottomRadiusMeters", info.planetBottomRadiusMeters},
            {"faceOrder", {"+X", "-X", "+Y", "-Y", "+Z", "-Z"}},
            {"images", nlohmann::json::object()}
        };
        const auto write = [&](const std::string& name, const std::vector<uint8_t>& bytes)
        {
            std::ofstream file(output / (name + ".bin"), std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            file.close();
            if (!file) throw std::runtime_error("Sky lighting capture could not write " + name);
        };
        const auto cube = [&](const std::string& name, VansVKImage& image)
        {
            const auto description = image.GetImageCreateInfo();
            if (description.format != VK_FORMAT_R16G16B16A16_SFLOAT || description.arrayLayers != 6 ||
                description.extent.width != description.extent.height || description.extent.depth != 1)
                throw std::runtime_error("Unexpected sky lighting cube format for " + name);
            auto& mips = report["images"][name] = nlohmann::json::array();
            for (uint32_t mip = 0; mip < description.mipLevels; ++mip)
            {
                const auto side = (std::max)(1u, description.extent.width >> mip);
                const auto bytes = VkDeviceSize(side) * side * description.arrayLayers * 8u;
                const auto file = name + "_" + std::to_string(mip);
                write(file, ReadDiagnosticImage(*this, image, bytes, mip));
                mips.push_back({{"file", file + ".bin"}, {"side", side}, {"bytes", bytes}});
            }
        };
        cube("radiance", sky.Radiance()->GetImage());
        cube("specular", sky.SpecularRadiance()->GetImage());
        cube("diffuse", sky.DiffuseIrradiance()->GetImage());
        write("sh", ReadDiagnosticBuffer(*this, sky.SH()));
        std::ofstream metadata(output / "capture.json");
        metadata << report.dump(2) << '\n';
        metadata.close();
        if (!metadata) throw std::runtime_error("Sky lighting capture could not write metadata");
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

bool VansVKDevice::CaptureGIViews(const std::string& directory,std::string& error)
{
    if (!kRenderDiagnostics) return false;
    error.clear();
    try
    {
        if(!WaitForIdle())throw std::runtime_error("GI capture could not retire submitted frames");
        if(!m_Scene)throw std::runtime_error("GI capture requires a loaded scene");
        const auto output=std::filesystem::u8path(directory);std::filesystem::create_directories(output);
        nlohmann::json metadata{{"scope","Native Editor GI views; diagnostic GPU waits, not FPS acceptance"},
            {"renderFrame",GetFrameRecordingSerial()},{"images",nlohmann::json::object()},
            {"buffers",nlohmann::json::object()},{"regions",nlohmann::json::array()}};
        const auto completedWork=GetGIFrameWork();
        const auto completedProbes=completedWork.probes;
        auto& ssgi=m_SSGI;
        const auto& receiver=m_GIReceiverVisibility;
        const auto retiredConsumerFrame=completedWork.consumers.renderFrameNumber;
        const auto retiredConsumerSlot=completedWork.consumers.ssgi.reconstructionFrameSlot;
        const auto finalComparison=ssgi.GetReconstructionComparisonTotals();
        const auto& accepted=m_AcceptedGICaptureIdentity;
        auto* passes=VansRenderPassManager::GetInstance();
        if(!passes)throw std::runtime_error("GI capture requires GBuffer resources");
        const auto& bias=receiver.bias;
        const bool retiredMatches=accepted.valid && completedWork.consumers.available &&
            retiredConsumerFrame==accepted.renderFrameSerial && retiredConsumerSlot==accepted.frameSlot;
        const bool sceneMatches=accepted.valid && accepted.sceneEpoch!=0u &&
            accepted.sceneEpoch==m_Scene->GetRenderSceneEpoch() && accepted.sceneEpoch==m_CurrentRenderSceneSnapshot.sceneEpoch;
        const bool descriptorsMatch=accepted.valid && accepted.featureDescriptorGeneration==m_FeatureDescriptorGeneration;
        const bool recordedMatches=accepted.valid && accepted.reconstructionFrame==accepted.renderFrameSerial &&
            accepted.reconstructionSlot==accepted.frameSlot && ssgi.reconstructionRecordedFrame==accepted.reconstructionFrame &&
            ssgi.reconstructionRecordedSlot==accepted.reconstructionSlot;
        const bool resourcesMatch=accepted.valid && finalComparison.resourceCommitGeneration==accepted.ssgiResourceCommitGeneration;
        const bool historyMatches=accepted.valid && ssgi.history.HasHistory() && accepted.historyReadIndex<2u &&
            (ssgi.history.WriteIndex()^1u)==accepted.historyReadIndex;
        const bool gbufferSlotValid=accepted.valid && accepted.gbufferTargetSlot<passes->GetGBufferFrameTargetCount() &&
            accepted.gbufferTargetGeneration==passes->GetGBufferFrameTargetGeneration();
        const bool acceptedSelection=accepted.valid && sceneMatches && descriptorsMatch && recordedMatches &&
            resourcesMatch && historyMatches && gbufferSlotValid;
        const bool biasResourceMatches=accepted.valid && accepted.biasBuffer!=VK_NULL_HANDLE &&
            accepted.biasBuffer==bias.GetNativeBuffer() && accepted.biasBytes==bias.GetBufferSize();
        const bool biasRecordedMatches=accepted.valid && accepted.biasRecorded &&
            accepted.biasRecordingSerial==accepted.renderFrameSerial;
        const bool sameSubmittedFrame=acceptedSelection && biasResourceMatches && biasRecordedMatches;
        const auto captureGBufferSlot=acceptedSelection?accepted.gbufferTargetSlot:GetCurrentGBufferTargetSlot();
        const auto captureHistoryIndex=acceptedSelection?accepted.historyReadIndex:(ssgi.history.WriteIndex()^1u);
        // Retired work statistics can lag the latest accepted resource writer.
        // Their serial remains an observation, not a hard pairing requirement.
        const auto sourceFrame=acceptedSelection?accepted.renderFrameSerial:retiredConsumerFrame;
        const auto sourceSlot=acceptedSelection?accepted.frameSlot:retiredConsumerSlot;
        // 既有数值工具严格消费 frame/slot 二元身份；来源证明单列，不改变协议核心。
        const nlohmann::json sourceIdentity{{"frame",sourceFrame},{"slot",sourceSlot}};
        metadata["sourceProvenance"]={{"source",sourceIdentity},
            {"scope",acceptedSelection?"AcceptedResourceWriterAfterIdle":"RetiredObservationOnly"},
            {"acceptedResourceSelectionProven",acceptedSelection}};

        // 两类输入都来自同一录制值类型，但 Accepted 与 retired GPU stats 各有自己的身份。
        const auto queueInputMetadata=[](const VansGIQueueInputWork& input,bool identityProven,const char* scope)
        {
            const bool available=identityProven && input.available && input.queueInputSerial32!=0u;
            nlohmann::json value{{"available",available},{"source","CPUInput"},{"scope",scope},
                {"serialDomain","GIProbeQueueInputSerial32"},
                {"eventScope","cpuEventSourceMask records CPU actions since previous successful command recording; it is not proof of GPU effect"},
                {"retainedStampScope","retainedGlobalLightingStamp and its source mask describe the last write, not an event on every input"},
                {"refreshSource","Actual packed GIProbeQueueRegion.shape.w; queue-serial interval, not wall time"}};
            if(!available)return value;
            value["renderFrameSerial"]=input.renderFrameSerial;value["frameSlot"]=input.frameSlot;
            value["queueInputSerial32"]=input.queueInputSerial32;
            value["gpuManagedResidency"]=input.gpuManagedResidency;
            value["visibleDemandPush"]={{"available",input.visibleDemandRecorded},{"recorded",input.visibleDemandRecorded},
                {"receiverView",{input.visibleDemandPush.x,input.visibleDemandPush.y,input.visibleDemandPush.z,input.visibleDemandPush.w}},
                {"scope","Actual 16-byte receiverView copied at the world demand dispatch; CPU recording alone does not prove execution"}};
            value["retainedGlobalLightingStamp"]=input.retainedGlobalLightingStamp;
            value["retainedGlobalLightingSourceAvailable"]=input.retainedGlobalLightingSourceAvailable;
            value["retainedGlobalLightingSourceMask"]=input.retainedGlobalLightingSourceMask;
            value["cpuEventSourceMask"]=input.cpuEventSourceMask;
            value["geometryResetMask"]=input.geometryResetMask;value["inputEventCount"]=input.inputEventCount;
            value["maxProbeUpdates"]=input.maxProbeUpdates;value["maxLightingDirections"]=input.maxLightingDirections;
            value["scratchRayCapacity"]=input.scratchRayCapacity;value["activeCandidates"]=input.activeCandidates;
            value["regionCount"]=input.regionCount;value["regions"]=nlohmann::json::array();
            for(uint32_t index=0;index<std::min(input.regionCount,kGIMaximumRegionCount);++index)
            {
                const auto& region=input.regions[index];
                value["regions"].push_back({{"index",index},{"physicalSlotBasisAvailable",input.gpuManagedResidency},
                    {"physicalSlotCount",region.physicalSlotCount},{"activeCandidateCount",region.activeCandidateCount},
                    {"geometryRefreshInterval",region.geometryRefreshInterval}});
            }
            return value;
        };
        const bool acceptedQueueInputProven=acceptedSelection && accepted.queueRecorded &&
            accepted.queueInput.available && accepted.queueInput.renderFrameSerial==accepted.renderFrameSerial &&
            accepted.queueInput.frameSlot==accepted.frameSlot &&
            accepted.queueInput.queueInputSerial32==accepted.expectedQueueSerial32;
        const bool retiredQueueInputProven=completedProbes.available && completedProbes.queueInput.available &&
            completedProbes.queueInput.renderFrameSerial==completedProbes.renderFrameNumber;
        const nlohmann::json acceptedIdentity{{"available",accepted.valid},
            {"renderFrameSerial",accepted.renderFrameSerial},{"frameSlot",accepted.frameSlot},
            {"gbufferTargetSlot",accepted.gbufferTargetSlot},{"gbufferTargetGeneration",accepted.gbufferTargetGeneration},
            {"historyReadIndex",accepted.historyReadIndex},
            {"sceneEpoch",accepted.sceneEpoch},{"featureDescriptorGeneration",accepted.featureDescriptorGeneration},
            {"ssgiResourceCommitGeneration",accepted.ssgiResourceCommitGeneration},
            {"queueRecorded",accepted.queueRecorded},{"expectedQueueSerial32",accepted.expectedQueueSerial32},
            {"queueCPUInput",queueInputMetadata(accepted.queueInput,acceptedQueueInputProven,
                "Recorded CPU input frozen by final Accepted; not retiredGpuStats or packet identity")},
            {"reconstructionNearPlane",accepted.reconstructionClipPlanes.x},{"reconstructionFarPlane",accepted.reconstructionClipPlanes.y},
            {"scope","Frozen by existing final Accepted resolution; not a packetFrameId"}};
        metadata["renderFrameScope"]="Live render-thread context; use captureIdentity for resource provenance";
        metadata["captureIdentity"]={
            {"readPoint","RenderThreadTransactionAfterWaitForIdleAndAllFrameSlotRetirement"},
            {"sameSubmittedFrameProven",sameSubmittedFrame},{"acceptedResourceSelectionProven",acceptedSelection},
            {"provenScope","Bias/GBuffer/SSGI raw plus committed history selection; other persistent pools and statistics have independent provenance"},
            {"liveFrameContext",{{"recordingSerial",GetFrameRecordingSerial()},
                {"frameResourceSlot",GetFrameResourceSlot()},{"gbufferTargetSlot",GetCurrentGBufferTargetSlot()},
                {"scope","Live context; not substituted for captured producer identity"}}},
            {"latestAcceptedFrame",acceptedIdentity},
            {"retiredConsumer",{{"available",completedWork.consumers.available},
                {"renderFrame",retiredConsumerFrame},{"reconstructionFrameSlot",retiredConsumerSlot},
                {"wasFinalSubmitAccepted",completedWork.consumers.available},
                {"scope","Existing accepted frame work after its submission fence retired"}}},
            {"retiredProbes",{{"available",completedProbes.available},
                {"renderFrame",completedProbes.renderFrameNumber},{"epochAvailable",false},
                {"queueCPUInput",queueInputMetadata(completedProbes.queueInput,retiredQueueInputProven,
                    "Recorded CPU input attached to this independent retiredGpuStats batch")},
                {"scope","Independent latest retired probe batch; may differ from consumer"}}},
            {"lastRecordedSSGI",{{"frame",ssgi.reconstructionRecordedFrame},
                {"frameSlot",ssgi.reconstructionRecordedSlot},
                {"scope","Recorded owner observation; accepted pairing requires guards below"}}},
            {"liveEpochs",{{"sceneRenderEpoch",m_Scene->GetRenderSceneEpoch()},
                {"sceneSnapshotEpoch",m_CurrentRenderSceneSnapshot.sceneEpoch},
                {"featureDescriptorGeneration",m_FeatureDescriptorGeneration},
                {"ssgiResourceCommitGeneration",finalComparison.resourceCommitGeneration}}},
            {"proof",{{"retiredConsumerMatches",retiredMatches},{"sceneEpochMatches",sceneMatches},
                {"featureDescriptorGenerationMatches",descriptorsMatch},{"ssgiRecordedMatches",recordedMatches},
                {"ssgiResourceCommitMatches",resourcesMatch},{"historySelectionMatches",historyMatches},
                {"gbufferSlotValid",gbufferSlotValid},{"biasPhysicalResourceMatches",biasResourceMatches},
                {"biasRecordedFrameMatches",biasRecordedMatches}}},
            {"selectedResources",{{"gbufferTargetSlot",captureGBufferSlot},{"historyReadIndex",captureHistoryIndex},
                {"selection",acceptedSelection?"AcceptedResourceWriterAfterIdle":"UnavailableFallbackToLiveDiagnostic"}}},
            {"biasPendingRecording",{{"available",m_GIReceiverBiasFrameRecorded},
                {"recordingSerial",m_GIReceiverBiasRecordingSerial},{"measurementAttempted",m_GIReceiverBiasMeasured},
                {"scope","Pending CPU recording only; not captured contents' submitted identity"}}},
            {"limitations",{"No GPU frame stamp is added; positive provenance uses frozen submit owner and resource/retirement guards",
                "Scene and feature descriptor epochs plus physical Bias handle/bytes identify the resource owner; no separate allocation generation exists",
                "A cancelled/partial/reset or unmatched resource is unavailable for same-input auditing, even after WaitForIdle"}}};
        metadata["splitReconstruction"]={{"enabled",ssgi.splitReconstruction},{"validationEnabled",ssgi.splitValidationEnabled},
            {"groups",{ssgi.splitReconstructGroups.x,ssgi.splitReconstructGroups.y}},{"maskBytes",ssgi.splitReconstructMaskBytes},
            {"frameSerial",sourceFrame},{"frameSlot",sourceSlot},{"source",sourceIdentity},
            {"nearPlane",acceptedSelection?accepted.reconstructionClipPlanes.x:completedWork.consumers.ssgi.reconstructionClipPlanes.x},
            {"farPlane",acceptedSelection?accepted.reconstructionClipPlanes.y:completedWork.consumers.ssgi.reconstructionClipPlanes.y},
            {"programIdentityAvailable",acceptedSelection},
            {"program",acceptedSelection?ssgi.shader->m_AssetName:""},
            {"irradianceWorldFallback",ssgi.irradianceWorldFallback},
            {"referenceProgram",acceptedSelection && ssgi.splitValidationEnabled?
                ssgi.referenceReconstructShader->m_AssetName:""},
            {"rawInitializedWithNonfiniteSentinel",ssgi.splitValidationEnabled},
            {"resourceCommitGeneration",finalComparison.resourceCommitGeneration}};
        if(ssgi.splitValidationEnabled)
            metadata["splitReconstruction"]["FinalOwnerTotals"]={{"scope","since-current-SSGI-resource-commit"},
                {"resourceCommitGeneration",finalComparison.resourceCommitGeneration},{"retiredFrames",finalComparison.retiredFrames},
                {"frames",finalComparison.frames},{"firstFrameSerial",finalComparison.firstFrameSerial},{"lastFrameSerial",finalComparison.lastFrameSerial},
                {"pixelChecks",finalComparison.pixelChecks},{"statMismatch",finalComparison.statMismatch},
                {"identityMismatchFrames",finalComparison.identityMismatchFrames},{"incompleteFrames",finalComparison.incompleteFrames},
                {"maximumRGBAbsoluteError",finalComparison.maximumRGBAbsoluteError},{"maximumRGBHalfUlp",finalComparison.maximumRGBHalfUlp},
                {"maximumPositiveConfidenceHalfUlp",finalComparison.maximumPositiveConfidenceHalfUlp},{"final",true}};
        if(ssgi.splitReconstruction)
        {
            if(!acceptedSelection || sourceSlot>=ssgi.splitFallbackMasks.size() ||
                sourceFrame!=ssgi.reconstructionRecordedFrame || sourceSlot!=ssgi.reconstructionRecordedSlot)
                throw std::runtime_error("Split SSGI capture has no matching accepted raw resource identity");
            const auto readStats=[&](VansVKBuffer& buffer)
            {
                std::array<uint32_t,VansVKSSGI::DirectionalStatisticsWordCount> values{};
                if(buffer.GetBufferSize()!=sizeof(values) || !buffer.GetMappedPtr())
                    throw std::runtime_error("Split SSGI capture statistics unavailable");
                if (buffer.InvalidateMappedRange(0,sizeof(values))!=VK_SUCCESS)
                    throw std::runtime_error("Capture statistics invalidation failed");
                std::memcpy(values.data(),buffer.GetMappedPtr(),sizeof(values));
                if((uint64_t(values[0])|(uint64_t(values[1])<<32u))!=sourceFrame || values[2]!=31u || !values[12])
                    throw std::runtime_error("Split SSGI capture statistics serial/completion mismatch");
                return values;
            };
            metadata["splitReconstruction"]["primaryStatistics"]=readStats(ssgi.directionalStats[sourceSlot]);
            if(ssgi.splitValidationEnabled)
            {
                metadata["splitReconstruction"]["referenceStatistics"]=readStats(ssgi.splitReferenceStats[sourceSlot]);
                auto& buffer=ssgi.splitComparisonStats[sourceSlot];
                std::array<uint32_t,VansVKSSGI::ComparisonWordCount> comparison{};
                if(buffer.GetBufferSize()!=sizeof(comparison) || !buffer.GetMappedPtr())
                    throw std::runtime_error("Split SSGI capture comparison buffer unavailable");
                if (buffer.InvalidateMappedRange(0,sizeof(comparison))!=VK_SUCCESS)
                    throw std::runtime_error("Capture statistics invalidation failed");
                std::memcpy(comparison.data(),buffer.GetMappedPtr(),sizeof(comparison));
                if((uint64_t(comparison[0])|(uint64_t(comparison[1])<<32u))!=sourceFrame)
                    throw std::runtime_error("Split SSGI capture comparison serial mismatch");
                metadata["splitReconstruction"]["comparisonStatistics"]=comparison;
            }
        }
        metadata["probeSupport"]={{"scope","Latest retired GI probe batch; diagnostic capture after submitted work is drained"},
            {"source","retiredGpuStats"},
            {"schedulingDemandScope","Visible includes current requested transport support, not only the strict camera frustum; cold/upgrade are visible Classify candidates; relight is visible for fixed-world and all pending for non-fixed-world; counted before due/retry; completed latency is Retire maximum for completed visible nonzero firstDemand in GI queue serials, not milliseconds or continuous eligible wait"},
            {"available",completedProbes.available},{"renderFrame",completedProbes.renderFrameNumber},
            {"probeSupportViewGuardNDC",{completedProbes.supportViewGuard.x,completedProbes.supportViewGuard.y,
                completedProbes.supportViewGuard.z,completedProbes.supportViewGuard.w}},
            {"regions",nlohmann::json::array()}};
        for(uint32_t index=0;index<completedProbes.regionCount;++index)
        {
            const auto& region=completedProbes.regions[index];
            metadata["probeSupport"]["regions"].push_back({{"index",index},
                {"probeSupportPolicyVersion",region.support.x},{"supportEnvelopeViolations",region.support.y},
                {"unrequestedPublications",region.support.z},{"primaryOutsideStrictEligibleCount",region.support.w},
                {"offscreenPublications",region.offscreenPublications},
                {"newResidency",region.newResidency},
                {"coldCandidateDemandCount",region.schedulingDemand.x},
                {"upgradeCandidateDemandCount",region.schedulingDemand.y},
                {"relightCandidateDemandCount",region.schedulingDemand.z},
                {"maximumCompletedDemandLatency",region.schedulingDemand.w}});
        }
        const auto write=[&](const std::string& name,const std::vector<uint8_t>& bytes)
        {
            std::ofstream file(output/(name+".bin"),std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));file.flush();
            if(!file)throw std::runtime_error("GI capture could not write "+name);
        };
        const auto image=[&](const std::string& name,VansVKImage& source)
        {
            const auto info=source.GetImageCreateInfo();uint32_t components=4u,componentBytes=2u;std::string dtype="float16";
            switch(info.format)
            {
            case VK_FORMAT_R16G16B16A16_SFLOAT:break;
            case VK_FORMAT_R32G32B32A32_SFLOAT:componentBytes=4u;dtype="float32";break;
            case VK_FORMAT_R32G32_SFLOAT:components=2u;componentBytes=4u;dtype="float32";break;
            case VK_FORMAT_R32_SFLOAT:components=1u;componentBytes=4u;dtype="float32";break;
            case VK_FORMAT_R16G16_SFLOAT:components=2u;break;
            case VK_FORMAT_R16_SFLOAT:components=1u;break;
            case VK_FORMAT_R32_UINT:components=1u;componentBytes=4u;dtype="uint32";break;
            default:throw std::runtime_error("Unsupported GI capture format for "+name);
            }
            const auto bytes=VkDeviceSize(info.extent.width)*info.extent.height*info.arrayLayers*components*componentBytes;
            auto data=ReadDiagnosticImage(*this,source,bytes);
            if(name=="ssrDeferred")
                for(size_t offset=0;offset<data.size();offset+=sizeof(glm::vec4))
                {
                    glm::vec4 h;
                    std::memcpy(&h,data.data()+offset,sizeof(h));
                    const glm::vec3 c(h);
                    const float l=glm::dot(c,glm::vec3(0.2126f,0.7152f,0.0722f));
                    h=glm::vec4(h.a>1e-4f ? c/std::max(1.0f-l,1e-4f)/h.a : glm::vec3(0),h.a);
                    std::memcpy(data.data()+offset,&h,sizeof(h));
                }
            write(name,data);
            metadata["images"][name]={{"width",info.extent.width},{"height",info.extent.height},{"layers",info.arrayLayers},
                {"components",components},{"dtype",dtype},{"bytes",bytes}};
        };
        if (m_StartupResources.features.ssgi)
        {
            const auto texture=[&](const char* name, VansVKSSGI::Image target)
            {
                auto* value=ssgi.GetImage(target);
                if(!value)throw std::runtime_error(std::string("GI capture texture is unavailable: ")+VansVKSSGI::ImageName(target));
                image(name,*value);
            };
            // 成功提交后 owner 已翻转下一写入目标；异或得到最后完成帧。
            const auto current=captureHistoryIndex;metadata["ssgiHistoryReadIndex"]=current;
            texture("raw",VansVKSSGI::Image::Result);
            auto* lighting=ssgi.PublishedLightingImage();
            if(!lighting)throw std::runtime_error("GI capture has no accepted SSGI output");
            image("filtered",*lighting);
            metadata["images"]["raw"]["source"]=sourceIdentity;
            if(acceptedQueueInputProven && accepted.queueInput.visibleDemandRecorded && accepted.queueInput.visibleDemandPush.z>0.5f)
            {
                const auto& list=ssgi.worldDemandLists.at(sourceSlot);
                const auto headerBytes=VansVKSSGI::WorldDemandHeaderBytes;
                if(list.GetBufferSize()<headerBytes)
                    throw std::runtime_error("Compact world demand capture has no matching list resource");
                const auto bytes=ReadDiagnosticBufferRange(*this,list,0u,headerBytes);
                std::array<uint32_t,4> header{};
                std::memcpy(header.data(),bytes.data(),sizeof(header));
                const VkDeviceSize pixelsBytes=VkDeviceSize(header[0])*sizeof(uint32_t);
                if(pixelsBytes>list.GetBufferSize()-headerBytes)
                    throw std::runtime_error("Compact world demand capture exceeds the list resource");
                if(pixelsBytes)
                    write("worldDemandPixels",ReadDiagnosticBufferRange(*this,list,headerBytes,pixelsBytes));
                metadata["buffers"]["worldDemandPixels"]={{"bytes",pixelsBytes},{"stride",sizeof(uint32_t)},
                    {"count",header[0]},{"indirectGroups",{header[1],header[2],header[3]}},{"frameSlot",sourceSlot},
                    {"source",sourceIdentity}};
            }
            if(ssgi.splitReconstruction)
            {
                write("splitFallbackMask",ReadDiagnosticBuffer(*this,ssgi.splitFallbackMasks[sourceSlot]));
                metadata["buffers"]["splitFallbackMask"]={{"bytes",ssgi.splitReconstructMaskBytes},{"stride",16},
                    {"groups",{ssgi.splitReconstructGroups.x,ssgi.splitReconstructGroups.y}},{"frameSlot",sourceSlot},{"source",sourceIdentity}};
            }
            if(ssgi.splitValidationEnabled)
            {
                texture("splitReferenceRaw",VansVKSSGI::Image::SplitReferenceRaw);
                metadata["images"]["splitReferenceRaw"]["source"]=sourceIdentity;
            }
            texture("temporal",current?VansVKSSGI::Image::TemporalB:VansVKSSGI::Image::TemporalA);
            texture(ssgi.partitioned?"guideLuminance":ssgi.directional?"cacheRadiance":"cacheBaseline",ssgi.ProbeHistoryImage(current));
            texture("cacheSurface",VansVKSSGI::Image::ProbeCacheSurface);
            if(!ssgi.directional)
            {
                texture("clipmapDirections",VansVKSSGI::ClipmapDirectionImage(current));
                texture("clipmapFilteredDirections",VansVKSSGI::ClipmapDirectionImage(current^1u));
            }
            if(ssgi.partitioned)
            {texture("partitionRadiance",VansVKSSGI::Image::PartitionRadiance);texture("partitionLeaves",VansVKSSGI::Image::PartitionLeaves);}
        }
        auto* gtao = m_GTAO.GetImages().result;
        if (!gtao)
            throw std::runtime_error("GI capture texture is unavailable: Runtime.GTAO.Result");
        image("gtao", *gtao);
        auto* exposureEV = m_Exposure.Images().currentEV;
        if (!exposureEV)
            throw std::runtime_error("GI capture exposure EV is unavailable");
        image("exposureEV", *exposureEV);
        const auto slot=captureGBufferSlot;
        image("position",passes->GetGbuffer2(slot));image("normal",passes->GetNormal(slot));image("material",passes->GetGbuffer1(slot));
        image("albedo",passes->GetGbuffer0(slot));
        for(const char* name:{"position","normal","material","albedo"})
            metadata["images"][name]["captureIdentity"]={{"producerIdentityAvailable",acceptedSelection},
                {"gbufferTargetSlot",slot},{"source",acceptedIdentity},
                {"scope",acceptedSelection?"Accepted GBuffer selection after submitted work drained":"Live diagnostic fallback; producer unavailable"}};
        if (m_StartupResources.features.ssgi) image("diffuseExitant",passes->GetDiffuseExitantRadianceHistory());
        if(acceptedSelection && sourceSlot<passes->GetRawOpaqueSceneColorTargetCount())
            image("rawOpaqueHDR",passes->GetRawOpaqueSceneColor(sourceSlot));
        const auto optionalSSRImage = [&](const char* name, VansVKSSR::Target target)
        {
            if (auto* value = m_SSR.Image(target))
                image(name, *value);
        };
        optionalSSRImage("ssrTraceRadiance", VansVKSSR::Target::Radiance);
        optionalSSRImage("ssrTraceDistance", VansVKSSR::Target::HitDistance);
        if(auto* history=GetSSRHistory()) image("ssrDeferred",*history);
        image("finalDisplayLinear",GetFinalDisplayImage());
        metadata["finalDisplayPNGEncoding"]="sRGB transfer from linear LDR, matching Editor swapchain";
        {
            const auto bytes=ReadDiagnosticBuffer(*this,rayTracingContext.GetGIProbeTopologyBuffer());
            write("probeTopology",bytes);
            metadata["buffers"]["probeTopology"]={{"bytes",bytes.size()},{"stride",16},
                {"scope","Single immutable topology; samplingLayout offsets address this buffer for spatial records"}};
        }
        const auto& layout=rayTracingContext.GetGIProbeLayoutBuffer();
        uint32_t samplingQueueSerial32=0u;
        uint64_t samplingDirectoryWord=0u;
        bool samplingQueueStampAvailable=false;
        {
            const auto bytes=ReadDiagnosticBuffer(*this,layout);
            write("samplingLayout",bytes);
            metadata["buffers"]["samplingLayout"]={{"bytes",bytes.size()},{"stride",16},
                {"primaryStampTailIsCurrent",false},
                {"primaryStampTailScope","Normal publication excludes dependency and primary-stamp tail; use workingPrimaryStamps only"}};
            metadata["queueStampIdentity"]={{"available",false},{"domain","GIProbeQueueInputSerial32"},
                {"source","Captured samplingLayout requestHeader.z written by GIProbeQueueInit from queueInput.value.frame.x"},
                {"scope","GPU queue initialization serial; separate from backend renderFrameSerial and not a dispatch-completion proof"}};
            const auto word=[&](uint64_t index,std::array<uint32_t,4>& value)
            {
                if(bytes.size()%16u!=0u || index>=bytes.size()/16u)return false;
                std::memcpy(value.data(),bytes.data()+size_t(index)*16u,16u);return true;
            };
            std::array<uint32_t,4> root{},pool{},header{};
            if(word(4u,root) && root[1]==0x46574447u && root[0]!=0u &&
                word(uint64_t(root[0])+1u,pool) && word(uint64_t(root[0])+uint64_t(pool[2]),header))
            {
                samplingQueueSerial32=header[2];samplingDirectoryWord=root[0];samplingQueueStampAvailable=header[2]!=0u;
                metadata["queueStampIdentity"].update({{"available",header[2]!=0u},{"serial",header[2]},
                    {"requestHeaderWord",uint64_t(root[0])+uint64_t(pool[2])},
                    {"acceptedResourceSelectionAvailable",acceptedSelection},
                    {"backendAcceptedRenderFrameSerial",accepted.renderFrameSerial}});
                metadata["buffers"]["samplingLayout"]["queueStampSerial32"]=header[2];
            }
            else metadata["queueStampIdentity"]["reason"]="Non-fixed-world layout or invalid directory/request-header bounds";
        }
        // 工作布局尾部不随普通 sampling publication 发布，必须读取真实 working 资源。
        // 只读根/目录/请求头与 primary 片段，不增加第二次完整布局读回。
        auto& workingPrimary=metadata["buffers"]["workingPrimaryStamps"];
        workingPrimary={{"available",false},{"diagnosticBytesAvailable",false},{"domain","GIProbeQueueInputSerial32"},
            {"sameAcceptedInputFrameProven",false},{"producerIdentity",{{"available",false}}}};
        const auto captureWorkingPrimary=[&]()
        {
            const auto unavailable=[&](const char* reason){workingPrimary["reason"]=reason;};
            if(rayTracingContext.GetAppliedSettings().mode!=VansGIMode::FixedWorldDDGI ||
                m_CurrentRenderSceneSnapshot.gi.settings.mode!=VansGIMode::FixedWorldDDGI)
            {unavailable("Working primary stamps are fixed-world only");return;}
            if(!sameSubmittedFrame){unavailable("Accepted Bias/GBuffer/raw resource identity is unavailable");return;}
            if(!accepted.queueRecorded || !accepted.expectedQueueSerial32)
            {unavailable("Accepted frame did not record a matching GI queue input");return;}
            if(!samplingQueueStampAvailable)
            {unavailable("Captured sampling queue stamp identity is unavailable");return;}
            const auto& working=rayTracingContext.GetGIWorkingProbeLayoutBuffer();
            const uint64_t capacity=working.GetBufferSize();
            const auto readable=[&](uint64_t offset,uint64_t bytes)
            {return working.GetNativeBuffer()!=VK_NULL_HANDLE && bytes && offset%16u==0u && bytes%16u==0u && offset<=capacity && bytes<=capacity-offset;};
            if(!readable(0u,80u)){unavailable("Working layout root is unavailable or out of bounds");return;}
            const auto rootBytes=ReadDiagnosticBufferRange(*this,working,0u,80u);
            std::array<uint32_t,4> root{};std::memcpy(root.data(),rootBytes.data()+64u,16u);
            const uint64_t directory=root[0],directoryOffset=directory*16u;
            if(root[1]!=0x46574447u || !directory || directory!=samplingDirectoryWord || !readable(directoryOffset,64u))
            {unavailable("Working fixed-world directory does not match captured sampling layout");return;}
            const auto directoryBytes=ReadDiagnosticBufferRange(*this,working,directoryOffset,64u);
            std::array<std::array<uint32_t,4>,4> words{};std::memcpy(words.data(),directoryBytes.data(),64u);
            const uint64_t logicalCount=words[0][2],primaryWord=directory+uint64_t(words[3][0]);
            const uint64_t primaryWords=(logicalCount+3u)/4u,primaryOffset=primaryWord*16u,primaryBytes=primaryWords*16u;
            const uint64_t requestHeaderWord=directory+uint64_t(words[1][2]),requestOffset=requestHeaderWord*16u;
            if(words[0][3]!=0x4657534cu || !logicalCount || words[3][0]<4u || words[1][2]<4u ||
                !readable(primaryOffset,primaryBytes) || !readable(requestOffset,16u) || requestOffset+16u>primaryOffset)
            {unavailable("Working primary/request header range is invalid");return;}
            const auto requestBytes=ReadDiagnosticBufferRange(*this,working,requestOffset,16u);
            std::array<uint32_t,4> request{};std::memcpy(request.data(),requestBytes.data(),16u);
            const bool queueMatches=request[2]!=0u && request[2]==samplingQueueSerial32 &&
                request[2]==accepted.expectedQueueSerial32;
            workingPrimary.update({{"workingQueueSerial32",request[2]},{"samplingQueueSerial32",samplingQueueSerial32},
                {"workingSamplingAcceptedQueueSerialMatches",queueMatches},{"expectedQueueSerial32",accepted.expectedQueueSerial32},
                {"logicalProbeCount",logicalCount},
                {"workingResourceBytes",capacity},{"primaryWord",primaryWord},{"primaryByteOffset",primaryOffset},
                {"requestHeaderWord",requestHeaderWord},{"acceptedResourceSelectionAvailable",acceptedSelection},
                {"acceptedBackendRenderFrameSerial",accepted.renderFrameSerial}});
            if(!queueMatches){unavailable("Working/sampling GPU queue serials do not match the Accepted queue input");return;}
            const auto primary=ReadDiagnosticBufferRange(*this,working,primaryOffset,primaryBytes);
            write("workingLayoutRoot",rootBytes);write("workingResidencyHeader",directoryBytes);
            write("workingRequestHeader",requestBytes);write("workingPrimaryStamps",primary);
            metadata["buffers"]["workingLayoutRoot"]={{"bytes",rootBytes.size()},{"stride",16},{"workingByteOffset",0}};
            metadata["buffers"]["workingResidencyHeader"]={{"bytes",directoryBytes.size()},{"stride",16},{"workingByteOffset",directoryOffset}};
            metadata["buffers"]["workingRequestHeader"]={{"bytes",requestBytes.size()},{"stride",16},{"workingByteOffset",requestOffset},
                {"queueSerial32",request[2]}};
            const uint64_t firstSupportOffset=(directory+uint64_t(words[3][1]))*16u;
            const uint64_t firstSupportBytes=(1u+(logicalCount+127u)/128u)*16u;
            if(firstSupportOffset>=primaryOffset+primaryBytes && readable(firstSupportOffset,firstSupportBytes))
            {
                const auto hints=ReadDiagnosticBufferRange(*this,working,firstSupportOffset,firstSupportBytes);
                std::array<uint32_t,4> header{};std::memcpy(header.data(),hints.data(),16u);
                if(header[2]==request[2])
                {
                    write("workingFirstSupport",hints);
                    metadata["buffers"]["workingFirstSupport"]={{"bytes",hints.size()},{"stride",16},
                        {"workingByteOffset",firstSupportOffset},{"queueSerial32",header[2]},
                        {"marked",header[0]},{"admittedInPriorityPass",header[1]}};
                }
            }
            workingPrimary.update({{"available",true},{"diagnosticBytesAvailable",true},{"bytes",primaryBytes},{"stride",4},
                {"sameAcceptedInputFrameProven",true},{"producerIdentity",{{"available",true},
                    {"backendRenderFrameSerial",accepted.renderFrameSerial},{"frameSlot",accepted.frameSlot},
                    {"sceneEpoch",accepted.sceneEpoch},{"featureDescriptorGeneration",accepted.featureDescriptorGeneration},
                    {"queueInputSerial32",accepted.expectedQueueSerial32},
                    {"scope","Actual recorded queue input frozen only at Accepted; both GPU headers match after WaitForIdle"}}},
                {"packedWordStride",16},{"source","Actual working primaryStamp[logicalProbeId] uint32 values"},
                {"test","stamp == workingQueueSerial32 identifies that GPU queue input serial's primary demands"},
                {"readPoint","Same diagnostic transaction after successful accepted-resource selection and WaitForIdle"},
                {"scope","Exact Accepted queue-input stamp data; queue initialization identity is not a Demand completion or pixel-coverage proof"}});
        };
        captureWorkingPrimary();
        // Reuse the existing diagnostic readback and binary-buffer protocol.
        // No persistent resource, shader dispatch or normal-frame readback is added.
        if(bias.GetNativeBuffer()!=VK_NULL_HANDLE && bias.GetBufferSize()>=16u)
        {
            const auto bytes=ReadDiagnosticBuffer(*this,bias);
            if((bytes.size()-16u)%32u!=0u)
                throw std::runtime_error("GI capture receiver bias buffer has an invalid record stride");
            std::array<uint32_t,4> header{};std::memcpy(header.data(),bytes.data(),sizeof(header));
            const uint64_t capacity=(bytes.size()-16u)/32u;
            const uint64_t declaredRecords=uint64_t(header[1])*uint64_t(header[2]);
            if(declaredRecords>capacity)
                throw std::runtime_error("GI capture receiver bias header exceeds its physical record capacity");
            write("receiverBias",bytes);
            metadata["buffers"]["receiverBias"]={{"available",true},{"bytes",bytes.size()},
                {"headerBytes",16},{"recordStride",32},{"recordCapacity",capacity},
                {"header",{{"enabled",header[0]},{"width",header[1]},{"height",header[2]},{"reserved",header[3]}}},
                {"recordLayout",{{"surfaceOffset",0},{"surfaceType","vec4 float32; xyz world position, w packed surface identity"},
                    {"limitsOffset",16},{"limitsType","vec4 float32; x DDGI bias, y screen bias, z reserved, w region+1"}}},
                {"contentsScope","Live GPU resource after existing diagnostic WaitForIdle"},
                {"producerIdentity",{{"available",sameSubmittedFrame},
                    {"renderFrameSerial",accepted.biasRecordingSerial},{"frameSlot",accepted.frameSlot},
                    {"gbufferTargetSlot",accepted.gbufferTargetSlot},{"sceneEpoch",accepted.sceneEpoch},
                    {"featureDescriptorGeneration",accepted.featureDescriptorGeneration},
                    {"measurementInvocationsRecorded",accepted.biasMeasured},{"physicalHandleAndBytesMatch",biasResourceMatches},
                    {"allocationGenerationAvailable",false},
                    {"scope",sameSubmittedFrame?"Frozen Accepted producer; matched physical resource after submitted work drained":
                        "Unavailable: accepted/retired/physical resource proof did not close"}}},
                {"sameSubmittedFrameAsGBufferProven",sameSubmittedFrame},
                {"sameSubmittedFrameAsRetiredConsumerProven",sameSubmittedFrame && retiredMatches}};
        }
        else
            metadata["buffers"]["receiverBias"]={{"available",false},
                {"reason","Receiver bias resource is unavailable"}};

        const auto& visibility = receiver.PublishedBuffer();
        if (retiredMatches && completedWork.consumers.receiver.preparedAnchors != 0u &&
            visibility.GetNativeBuffer() != VK_NULL_HANDLE && visibility.GetBufferSize() >= 16u)
        {
            const auto bytes = ReadDiagnosticBuffer(*this, visibility);
            std::array<uint32_t, 4> header{};
            std::memcpy(header.data(), bytes.data(), sizeof(header));
            constexpr size_t stride = sizeof(VansGIReceiverVisibility::Record);
            const uint64_t declaredRecords = uint64_t(header[1]) * header[2];
            const uint32_t alternateRecords = std::min(header[3], VansGIReceiverVisibility::AlternateRecords);
            if ((bytes.size() - sizeof(header)) % stride != 0u ||
                declaredRecords + alternateRecords > (bytes.size() - sizeof(header)) / stride)
                throw std::runtime_error("GI capture receiver visibility has an invalid record range");
            write("receiverVisibility", bytes);
            metadata["buffers"]["receiverVisibility"] = {
                {"available", true}, {"source", sourceIdentity}, {"bytes", bytes.size()},
                {"headerBytes", sizeof(header)}, {"recordStride", stride},
                {"header", {{"enabled", header[0]}, {"width", header[1]}, {"height", header[2]},
                    {"alternateRecords", alternateRecords}, {"alternateRequests", header[3]}}},
                {"scope", "Current receiver records read after retiring the matching accepted consumer frame"}};
            const auto& receiverWork = receiver.work;
            if (receiverWork.GetNativeBuffer() != VK_NULL_HANDLE && receiverWork.GetBufferSize() >= 16u)
            {
                const auto workBytes = ReadDiagnosticBufferRange(*this, receiverWork, 0u, 16u);
                std::array<uint32_t, 4> counts{};
                std::memcpy(counts.data(), workBytes.data(), sizeof(counts));
                metadata["buffers"]["receiverVisibility"]["workHeader"] = counts;
                if (receiverWork.GetBufferSize() >= VansGIReceiverVisibility::WorkBytes + sizeof(glm::uvec4))
                {
                    const auto alternateBytes = ReadDiagnosticBufferRange(*this, receiverWork,
                        VansGIReceiverVisibility::WorkBytes, sizeof(glm::uvec4));
                    std::memcpy(counts.data(), alternateBytes.data(), sizeof(counts));
                    metadata["buffers"]["receiverVisibility"]["alternateWork"] = {
                        {"checkedFairSlots", counts[0]}, {"requestedRays", counts[1]}, {"filledFairSlots", counts[2]}};
                }
            }
        }

        for(uint32_t region=0;region<rayTracingContext.GetGIRegionCount();++region)
        {
            const auto suffix=std::to_string(region);const auto* resolved=rayTracingContext.GetGIRegionResolved(region);
            image("worldIrradiance_"+suffix,rayTracingContext.GetGIRegionIrradianceAtlas(region)->GetImage());
            image("worldRadiance_"+suffix,rayTracingContext.GetGIRegionRadianceAtlas(region)->GetImage());
            image("worldVisibility_"+suffix,rayTracingContext.GetGIRegionVisibilityAtlas(region)->GetImage());
            const auto* states=rayTracingContext.GetGIRegionProbeStateBuffer(region);
            if(!states)throw std::runtime_error("GI capture probe state is unavailable");
            write("probeState_"+suffix,ReadDiagnosticBuffer(*this,*states));
            metadata["buffers"]["probeState_"+suffix]={{"bytes",states->GetBufferSize()},{"stride",48}};
            metadata["regions"].push_back({{"index",region},{"probeStateSlots",states->GetBufferSize()/48u},
                {"minimum",{resolved->volumeMin.x,resolved->volumeMin.y,resolved->volumeMin.z}},
                {"size",{resolved->volumeSize.x,resolved->volumeSize.y,resolved->volumeSize.z}},{"normalBias",resolved->normalBias}});
        }
        std::ofstream file(output/"capture.json");file<<metadata.dump(2)<<'\n';file.flush();
        if(!file)throw std::runtime_error("GI capture metadata could not be saved");
        return true;
    }
    catch(const std::exception& exception){error=exception.what();return false;}
}
}
