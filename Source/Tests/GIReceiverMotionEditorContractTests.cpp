#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/RenderCore/VansSceneCloth.h"
#include "../EngineCore/RenderCore/GeometryCore/VansSceneGeometrySnapshot.h"
#include "../EngineCore/RenderCore/RayTracingCore/VansRayTracingGeometry.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPass.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/EditorCore/VansEditorCameraController.h"
#include "../EngineCore/VansTimer.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <map>

namespace
{
using namespace VansGraphics;
using VansTests::Check;
using Json = nlohmann::json;
struct Window final : INativeWindowProvider
{
    GLFWwindow* handle = nullptr;
    void* GetNativeWindowHandle() const override { return handle; }
    ~Window() { if (handle) glfwDestroyWindow(handle); glfwTerminate(); }
};
struct GPUProfilerLifetime
{
    VansVKDevice& device;
    explicit GPUProfilerLifetime(VansVKDevice& value):device(value)
    { Check(!Vans::VansGpuProfiler::Get().IsInitialized(),"GI motion fixture must own its profiler pools"); }
    ~GPUProfilerLifetime()
    {
        if(!Vans::VansGpuProfiler::Get().IsInitialized())return;
        device.WaitForDevice();
        Vans::VansGpuProfiler::Get().Destroy();
        std::cout << "[GIEditorMotion] GPU profiler pools retired before device destruction" << std::endl;
    }
};
class EditorOverlay final : public IVansRenderFrameOverlay
{
    bool Record(VansGraphicsDevice& device) override
    { device.BeginUIRenderPass(); device.EndUIRenderPass(); return true; }
};
struct FixedPreviewFrameSource final : IVansRenderFrameSource
{
    VansScene* scene=nullptr;
    std::optional<double> fixedDelta;
    std::optional<VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(
        const VansRenderFramePreparationContext& context) override
    {
        auto input=context;
        // 固定模拟步长与诊断回读的墙钟耗时分离，不改变生产场景时钟。
        if(fixedDelta){input.timing.deltaSeconds=0;input.timing.renderDeltaSeconds=*fixedDelta;}
        return scene->PrepareMainThreadRenderFrame(input);
    }
};
class RebuildWithoutHardwareRayGeometry final : public IVansRenderThreadTransaction
{
public:
    explicit RebuildWithoutHardwareRayGeometry(VansScene& scene) : m_Scene(scene) {}

    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        const auto& nodes = m_Scene.GetOpaqueRenderNodes();
        VansRayTracingGeometryEdits edits;
        edits.removedNodes.insert(nodes.begin(), nodes.end());
        device.RebuildRayTracingGeometry(edits);
        const auto& slots = m_Scene.GetRayTracingGeometry().slots;
        return std::none_of(slots.begin(), slots.end(), [](const auto& slot) { return slot.top != VK_NULL_HANDLE; }) &&
            device.GetRayTracingContext().IsReady() && device.GetRayTracingContext().GetGIWorld() != nullptr;
    }

private:
    VansScene& m_Scene;
};
struct Readback
{
    VkDevice device;
    VansVKBuffer buffer;
    ~Readback() { buffer.DestroyVulkanBuffer(device); }
};
void WriteBytes(const std::filesystem::path& path, const void* data, size_t bytes)
{
    std::ofstream output(path, std::ios::binary);
    output.write(static_cast<const char*>(data), bytes);
    Check(bool(output), "GI motion evidence write failed: " + path.string());
}
class CaptureFrame final : public IVansRenderThreadTransaction
{
    VansScene& scene;
    std::filesystem::path output;
    Json& metadata;
    bool captureProbeAtlases;
    bool captureWorldShadows;
    std::vector<std::string> imageNames;
    std::optional<glm::uvec4> captureRegion;
    std::vector<uint8_t> Buffer(VansVKDevice& device, const char* name, const VansVKBuffer& source, VkDeviceSize bytes)
    {
        if(!imageNames.empty())return {}; // 选择性图像读回不复制无消费者的整套世界缓冲。
        Readback readback{device.GetLogicDevice()};
        Check(readback.buffer.CreatVulkanBuffer(device.GetLogicDevice(), bytes, VK_FORMAT_R32_UINT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
            readback.buffer.PersistentMap(), "GI buffer readback allocation failed");
        auto& command = device.GetImmediateGraphicsCommandBuffer();
        Check(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "GI buffer capture begin failed");
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {barrier});
        VkBufferCopy copy{0, 0, bytes};
        Check(bytes <= source.GetBufferSize(), "GI capture exceeds buffer");
        vkCmdCopyBuffer(command.GetVKCommandBuffer(), source.GetNativeBuffer(), readback.buffer.GetNativeBuffer(), 1, &copy);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {barrier});
        Check(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
            {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence) && command.ResetCommandBuffer(false),
            "GI buffer capture submission failed");
        readback.buffer.InvalidateMappedRange(0, bytes);
        if(name)WriteBytes(output / (std::string(name) + ".bin"), readback.buffer.GetMappedPtr(), size_t(bytes));
        const auto* begin=static_cast<const uint8_t*>(readback.buffer.GetMappedPtr());
        return std::vector<uint8_t>(begin,begin+bytes);
    }
    void Image(VansVKDevice& device, const char* name, VansVKImage& image)
    {
        if(!imageNames.empty() && std::find(imageNames.begin(),imageNames.end(),name)==imageNames.end())return;
        const auto info = image.GetImageCreateInfo();
        VkOffset3D origin{};
        VkExtent3D extent=info.extent;
        if(captureRegion)
        {
            const auto r=*captureRegion;
            const uint32_t width=device.GetRenderWidth(),height=device.GetRenderHeight();
            Check(width && height && uint64_t(r.x)+r.z<=width && uint64_t(r.y)+r.w<=height,
                "GI capture region exceeds the internal render extent");
            // 使用源图像实际尺寸映射，覆盖半分辨率 Raw、稀疏 cache 和多层 guide。
            origin.x=int32_t(uint64_t(r.x)*info.extent.width/width);
            origin.y=int32_t(uint64_t(r.y)*info.extent.height/height);
            const uint32_t endX=uint32_t(((uint64_t(r.x)+r.z)*info.extent.width+width-1)/width);
            const uint32_t endY=uint32_t(((uint64_t(r.y)+r.w)*info.extent.height+height-1)/height);
            extent.width=endX-uint32_t(origin.x);extent.height=endY-uint32_t(origin.y);
        }
        const bool depth=info.format==VK_FORMAT_D32_SFLOAT;
        const bool integer=info.format==VK_FORMAT_R32_UINT;
        const bool scalar=info.format==VK_FORMAT_R32_SFLOAT || info.format==VK_FORMAT_R16_SFLOAT;
        const unsigned components=integer || depth || scalar?1u:
            info.format==VK_FORMAT_R16G16_SFLOAT || info.format==VK_FORMAT_R32G32_SFLOAT?2u:4u;
        const bool half=info.format==VK_FORMAT_R16G16B16A16_SFLOAT || info.format==VK_FORMAT_R16G16_SFLOAT || info.format==VK_FORMAT_R16_SFLOAT;
        Check(integer || depth || scalar || half || info.format == VK_FORMAT_R32G32B32A32_SFLOAT || info.format == VK_FORMAT_R32G32_SFLOAT,
            "Unsupported GI capture image format");
        const size_t pixels = size_t(extent.width) * extent.height * info.arrayLayers;
        const size_t bytes = pixels * components * (half ? 2u : 4u);
        Readback readback{device.GetLogicDevice()};
        Check(readback.buffer.CreatVulkanBuffer(device.GetLogicDevice(), bytes, VK_FORMAT_R32_UINT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
            readback.buffer.PersistentMap(), "GI capture allocation failed");
        auto& command = device.GetImmediateGraphicsCommandBuffer();
        Check(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "GI capture begin failed");
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        const auto originalLayout = image.GetImageLayout();
        barrier.oldLayout = originalLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.GetImage();
        barrier.subresourceRange = {VkImageAspectFlags(depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, info.arrayLayers};
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {barrier});
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VkImageAspectFlags(depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT), 0, 0, info.arrayLayers};
        copy.imageOffset=origin;copy.imageExtent=extent;
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(), image.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            readback.buffer.GetNativeBuffer(), 1, &copy);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; barrier.newLayout = originalLayout;
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {host}, {}, {barrier});
        Check(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
            {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence) && command.ResetCommandBuffer(false),
            "GI capture submission failed");
        readback.buffer.InvalidateMappedRange(0, bytes);
        WriteBytes(output / (std::string(name) + ".bin"), readback.buffer.GetMappedPtr(), bytes);
        metadata["images"][name] = {{"width", extent.width}, {"height", extent.height}, {"layers",info.arrayLayers},
            {"dtype", integer?"uint32":half ? "float16" : "float32"}, {"components", components}, {"bytes", bytes},
            {"nativeImage", uint64_t(image.GetImage())}};
        if(captureRegion)metadata["images"][name]["sourceRegion"]={{"width",info.extent.width},
            {"height",info.extent.height},{"x",origin.x},{"y",origin.y}};
        if (std::string(name) == "display")
        {
            std::ofstream ppm(output / "display.ppm", std::ios::binary);
            ppm << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
            const auto* values = static_cast<const uint16_t*>(readback.buffer.GetMappedPtr());
            for (size_t p = 0; p < pixels; ++p) for (unsigned c = 0; c < 3; ++c)
            {
                const float value = glm::unpackHalf1x16(values[p*4+c]);
                Check(std::isfinite(value), "Nonfinite final display value");
                // FinalDisplay is linear float; presentation to the sRGB swapchain
                // encodes it. Apply the same transfer for the standalone preview.
                const float linear = glm::clamp(value, 0.f, 1.f);
                const float srgb = linear <= .0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.f/2.4f) - .055f;
                ppm.put(char(std::lround(srgb * 255.f)));
            }
            Check(bool(ppm), "GI display evidence write failed");
        }
    }
public:
    CaptureFrame(VansScene& scene, std::filesystem::path output, Json& metadata, bool captureProbeAtlases,
        bool captureWorldShadows,const Json& selection)
        : scene(scene), output(std::move(output)), metadata(metadata), captureProbeAtlases(captureProbeAtlases),captureWorldShadows(captureWorldShadows)
    {
        if(selection.contains("captureImages"))
        {
            imageNames=selection.at("captureImages").get<std::vector<std::string>>();
            Check(!imageNames.empty() && !captureProbeAtlases && !captureWorldShadows,
                "Selective screen capture requires image names and excludes world/atlas capture");
            metadata["selectiveImages"]=imageNames;
        }
        if(selection.contains("captureRegion"))
        {
            const auto& r=selection.at("captureRegion");
            Check(r.is_array() && r.size()==4 && !imageNames.empty(),"GI capture region requires selective images and x/y/width/height");
            captureRegion=glm::uvec4(r[0].get<uint32_t>(),r[1].get<uint32_t>(),r[2].get<uint32_t>(),r[3].get<uint32_t>());
            Check(captureRegion->z && captureRegion->w,"GI capture region must be nonempty");
            metadata["captureRegion"]=r;
        }
    }
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        Check(device.WaitForIdle(), "GI capture device wait failed");
        std::filesystem::create_directories(output);
        if (captureWorldShadows)
        {
            auto* passes=VansRenderPassManager::GetInstance();
            auto& parameters=passes->GetWorldShadowSampleBuffer(device.GetFrameResourceSlot());
            Check(parameters.PersistentMap(),"World shadow sample parameters not readable");
            WriteBytes(output/"worldParameters.bin",parameters.GetMappedPtr(),sizeof(VansWorldShadowData));
            const auto& data=*static_cast<const VansWorldShadowData*>(parameters.GetMappedPtr());
            metadata["worldShadow"]={{"valid",data.state.x},{"layer",data.state.y},{"resolution",data.state.z},
                {"worldTexel",data.sampling.x},{"depthScale",data.sampling.y}};
            unsigned checkedBounds=0;
            for(const auto& input:device.GetCurrentRenderSceneSnapshot().mainCameraCull.Inputs())
                if(const auto detail=device.ResolveCurrentMainCameraCullData(input);detail.bounds && detail.bounds->IsValid())
                {
                    const auto* caster=device.FindCurrentShadowCaster(input.proxy);
                    if(caster && caster->hasBounds)
                    {
                        Check(!RenderBoundsChanged(*detail.bounds,caster->bounds,1.e-6f),"Main and shadow consumers disagree on current frame bounds");
                        ++checkedBounds;
                    }
                }
            metadata["coherentMainAndShadowBounds"]=checkedBounds;
            Image(device,"worldDepth",passes->GetWorldShadowImage());
            Image(device,"position",passes->GetGbuffer2(device.GetCurrentGBufferTargetSlot()));
            Image(device,"normal",passes->GetNormal(device.GetCurrentGBufferTargetSlot()));
            Image(device,"material",passes->GetGbuffer1(device.GetCurrentGBufferTargetSlot()));
            Image(device,"shadow",*device.GetScreenSpaceShadowResult());
            Image(device,"display",device.GetFinalDisplayImage());
            std::ofstream(output/"capture.json") << metadata.dump(2) << '\n';
            return true;
        }
        const auto& receiver = device.GetGIReceiverVisibility();
        const auto& published = receiver.PublishedBuffer();
        Buffer(device, "receiver", published, published.GetBufferSize());
        Buffer(device, "receiverCounters", receiver.work, 16);
        Buffer(device, "receiverBias", receiver.bias, receiver.bias.GetBufferSize());
        const auto* probeStates = device.GetRayTracingContext().GetGIRegionProbeStateBuffer(0);
        if (probeStates)
        {
            Buffer(device, "probeState", *probeStates, probeStates->GetBufferSize());
            metadata["probeStateStride"] = 48;
        }
        if (captureProbeAtlases)
        {
            auto& rayTracing = device.GetRayTracingContext();
            const auto* region = rayTracing.GetGIRegionResolved(0);
            auto* irradiance = rayTracing.GetGIRegionIrradianceAtlas(0);
            auto* visibility = rayTracing.GetGIRegionVisibilityAtlas(0);
            Check(region && irradiance && visibility, "Missing indoor DDGI region for atlas capture");
            Image(device, "probeIrradiance", irradiance->GetImage());
            Image(device, "probeVisibility", visibility->GetImage());
            Image(device, "probeRadiance", rayTracing.GetGIRegionRadianceAtlas(0)->GetImage());
            const auto& layout = rayTracing.GetGIProbeLayoutBuffer();
            Buffer(device, "probeLayout", layout, layout.GetBufferSize());
            // 在真实完整帧后比较工作态与消费态，覆盖未更新 probe、滚动回收和相机切换。
            const auto publishedLayout=Buffer(device,nullptr,layout,layout.GetBufferSize());
            const auto& workingLayout=rayTracing.GetGIWorkingProbeLayoutBuffer();
            Check(publishedLayout==Buffer(device,nullptr,workingLayout,workingLayout.GetBufferSize()),"Incremental GI layout publication differs from working layout");
            const auto memory=device.GetGIMemorySnapshot();
            metadata["giAllocationBytes"]=memory.probes.ActiveAllocationBytes();
            metadata["probeFrameScratchAllocationBytes"]=memory.probes.frameScratch.AllocationBytes();
            const auto work=device.GetGIFrameWork().probes;
            metadata["probeWork"]={{"available",work.available},{"renderFrame",work.renderFrameNumber},{"regions",Json::array()}};
            for(uint32_t index=0;index<work.regionCount;++index)
            {
                const auto& item=work.regions[index];
                metadata["probeWork"]["regions"].push_back({{"index",index},{"updates",item.probeUpdates},
                    {"prewarm",item.prewarmUpdates},{"primaryRays",item.primaryRays},{"hardwareRays",item.hardwareRays},
                    {"worldRays",item.worldRays},{"rejectedFeedback",item.rejectedFeedback}});
            }
            metadata["giRegions"]=Json::array();
            for(uint32_t index=0;index<rayTracing.GetGIRegionCount();++index)
            {
                const auto* published=rayTracing.GetGIRegionProbeStateBuffer(index);
                const auto* working=rayTracing.GetGIRegionWorkingProbeStateBuffer(index);
                const auto name="probeStateRegion"+std::to_string(index);
                const auto states=Buffer(device,name.c_str(),*published,published->GetBufferSize());
                Check(states==Buffer(device,nullptr,*working,working->GetBufferSize()),"Incremental GI state publication differs from working state");
                auto* atlas=rayTracing.GetGIRegionIrradianceAtlas(index);
                const auto atlasName="probeIrradianceRegion"+std::to_string(index);
                Image(device,atlasName.c_str(),atlas->GetImage());
                auto* visibilityAtlas=rayTracing.GetGIRegionVisibilityAtlas(index);
                const auto visibilityName="probeVisibilityRegion"+std::to_string(index);
                Image(device,visibilityName.c_str(),visibilityAtlas->GetImage());
                const auto radianceName="probeRadianceRegion"+std::to_string(index);
                Image(device,radianceName.c_str(),rayTracing.GetGIRegionRadianceAtlas(index)->GetImage());
                const auto* resolved=rayTracing.GetGIRegionResolved(index);
                metadata["giRegions"].push_back({{"index",index},{"count",rayTracing.GetGIRegionPhysicalProbeCount(index)},
                    {"allocationBytes",memory.probes.regions[index].storage.AllocationBytes()},
                    {"minimum",{resolved->volumeMin.x,resolved->volumeMin.y,resolved->volumeMin.z}},
                    {"counts",{resolved->gridDimensions.x,resolved->gridDimensions.y,resolved->gridDimensions.z}},
                    {"spacing",resolved->probeSpacing},{"rays",resolved->raysPerProbe}});
            }
            metadata["incrementalPublicationMatchesWorkingState"]=true;
            metadata["giRegion"] = {
                {"counts", {region->gridDimensions.x, region->gridDimensions.y, region->gridDimensions.z}},
                {"minimum", {region->volumeMin.x, region->volumeMin.y, region->volumeMin.z}},
                {"size", {region->volumeSize.x, region->volumeSize.y, region->volumeSize.z}},
                {"normalBias", region->normalBias}};
        }
        metadata["receiverFrame"] = receiver.state.frame;
        metadata["receiverRayBudget"] = VansGIReceiverVisibility::RayBudget;
        metadata["receiverFairRays"] = VansGIReceiverVisibility::FairRays;
        const auto publication=device.GetRayTracingContext().GetWorldQueryPublication();
        metadata["geometryRevision"] = scene.GetRayTracingGeometryRevision();
        metadata["worldPublication"] = {{"generation",publication.generation},{"sequence",publication.sequence}};
        auto& ssgi = device.GetSSGI();
        const auto current = ssgi.history.WriteIndex() ^ 1u;
        const auto capture = [&](const char* name, VansVKSSGI::Image target)
        {
            auto* texture = ssgi.GetImage(target);
            Check(texture != nullptr, std::string("Missing capture texture: ") + VansVKSSGI::ImageName(target));
            Image(device, name, *texture);
        };
        capture("temporal", current == 0 ? VansVKSSGI::Image::TemporalA : VansVKSSGI::Image::TemporalB);
        capture("previousTemporal", current == 0 ? VansVKSSGI::Image::TemporalB : VansVKSSGI::Image::TemporalA);
        capture("surface", current == 0 ? VansVKSSGI::Image::SurfaceHistoryA : VansVKSSGI::Image::SurfaceHistoryB);
        capture("previousSurface", current == 0 ? VansVKSSGI::Image::SurfaceHistoryB : VansVKSSGI::Image::SurfaceHistoryA);
        capture("raw", VansVKSSGI::Image::Result);
        auto* lighting=ssgi.PublishedLightingImage();
        Check(lighting!=nullptr,"Missing accepted SSGI output");
        Image(device,"filtered",*lighting);
        capture(ssgi.partitioned?"guideLuminance":ssgi.directional?"cacheRadiance":"cacheBaseline",ssgi.ProbeHistoryImage(current));
        capture("cacheSurface", VansVKSSGI::Image::ProbeCacheSurface);
        if(!ssgi.directional)
        {
            capture("clipmapDirections",VansVKSSGI::ClipmapDirectionImage(current));
            capture("previousClipmapDirections",VansVKSSGI::ClipmapDirectionImage(current^1u));
            capture("clipmapFilteredDirections",VansVKSSGI::Image::ClipmapFilteredDirections);
        }
        if(ssgi.partitioned)
        {
            capture("partitionRadiance",VansVKSSGI::Image::PartitionRadiance);
            capture("partitionLeaves",VansVKSSGI::Image::PartitionLeaves);
        }
        auto* passes = VansRenderPassManager::GetInstance();
        const auto target = device.GetCurrentGBufferTargetSlot();
        Image(device, "motion", passes->GetMotionVector(target));
        Image(device, "position", passes->GetGbuffer2(target));
        Image(device, "normal", passes->GetNormal(target));
        Image(device, "material", passes->GetGbuffer1(target));
        Image(device, "display", device.GetFinalDisplayImage());
        auto& camera = device.GetCameraDataBuffer(device.GetFrameResourceSlot());
        Check(camera.PersistentMap(), "Camera publication not readable");
        WriteBytes(output / "camera.bin", camera.GetMappedPtr(), sizeof(VansCameraDataGPU));
        auto& parameters = ssgi.temporalParams.at(device.GetFrameResourceSlot());
        Check(parameters.PersistentMap(), "SSGI parameters not readable");
        parameters.InvalidateMappedRange(0,sizeof(VansSSGIHistoryParameters));
        WriteBytes(output / "historyParameters.bin", parameters.GetMappedPtr(), sizeof(VansSSGIHistoryParameters));
        metadata["temporalIndex"] = current;
        for(const auto& name:imageNames)Check(metadata.at("images").contains(name),"Unknown selective GI capture image: "+name);
        std::ofstream(output / "capture.json") << metadata.dump(2) << '\n';
        return true;
    }
};
glm::vec3 Vector(const Json& value)
{ Check(value.is_array() && value.size() == 3, "Expected a three-component camera vector"); return {value[0], value[1], value[2]}; }

const char* ProbeCacheDispatchName(VansSSGIProbeCacheDispatch dispatch)
{
    switch (dispatch)
    {
    case VansSSGIProbeCacheDispatch::Compute: return "compute";
    case VansSSGIProbeCacheDispatch::NearTrace: return "near-trace";
    case VansSSGIProbeCacheDispatch::ComputeFallback: return "compute-fallback";
    default: return "none";
    }
}
}

// Explicit scene/config arguments keep this integration fixture independent of
// project authoring. Camera / optional Weather stimuli change runtime state only; no scene/config saves.
bool TestGIReceiverMotionEditorContract(const std::string& projectRoot, const std::string& configPath)
{
    try
    {
        VANS_INIT_MAIN_THREAD(); VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        Json config; std::ifstream(configPath) >> config;
        const auto output = std::filesystem::absolute(config.at("output").get<std::string>());
        Check(!std::filesystem::exists(output), "Use a fresh GI motion evidence directory");
        std::filesystem::create_directories(output);
        if (config.contains("engineRoot"))
        {
            std::string error;
            Check(Vans::VansProjectManager::Get().ConfigureEngineRoot(config.at("engineRoot"), error), error);
        }
        const unsigned width = config.at("width"), height = config.at("height");
        Check(width >= 64 && height >= 64 && width <= 4096 && height <= 4096, "Invalid GI fixture extent");
        const bool validateProbeCacheDispatch = config.contains("expectedProbeCacheDispatch");
        Window window; Check(glfwInit() == GLFW_TRUE, "GLFW init failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(width, height, "Forest GI Editor motion acceptance", nullptr, nullptr);
        Check(window.handle != nullptr, "GI Editor window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{width, height}, &window,
            validateProbeCacheDispatch ? VansPresentationMode::Offscreen : VansPresentationMode::Window);
        Check(device->IsInitialized(), "GI Editor device creation failed");
        GPUProfilerLifetime profilerLifetime(*device);
        Json result = {{"config", config}, {"presentedFrames", 0}, {"captures", Json::array()}, {"timings", Json::array()}};
        {
            FixedPreviewFrameSource frameSource;
            if(config.contains("fixedPreviewDeltaSeconds"))
            {
                const double delta=config.at("fixedPreviewDeltaSeconds");
                Check(std::isfinite(delta) && delta>0 && delta<=.1,"Invalid fixed preview simulation delta");
                frameSource.fixedDelta=delta;
            }
            auto owner = std::make_unique<VansTests::ScenePreviewFixture>(
                *device, frameSource.fixedDelta ? &frameSource : nullptr);
            auto& fixture = *owner;
            frameSource.scene = &fixture.scene;
            fixture.Load(projectRoot, config.value("scene", std::string{}), config.value("projectRendering", true),
                config.value("play",false)?Vans::EditorAPI::RuntimeSceneLoadMode::Runtime:Vans::EditorAPI::RuntimeSceneLoadMode::Editor,
                config.value("giOverride", Json(nullptr)), validateProbeCacheDispatch && device->SupportsRayQuery());
            if(config.value("requireDirectionalWork",false))
                Check(device->GetSSGI().directional,
                    "Scene initialization did not select directional SSGI resources");
            if(config.value("clothPreview",false))
            {
                std::size_t count=0;std::string error;
                for(auto* node:fixture.scene.GetOpaqueRenderNodes())if(node && node->m_ClothRenderBinding)
                {Check(fixture.api.SetClothPreview(node->m_EntityGuid,true,true,error),error);++count;}
                Check(count==config.at("expectedClothInstances").get<std::size_t>(),"Preview Cloth instance count differs");
                result["clothInstances"]=count;
            }
            if(config.contains("previewExposureCompensation"))
            {
                auto post=fixture.api.GetPostProcessSettings();Check(post.available,"Preview post-process settings unavailable");
                std::get<bool>(Vans::EditorAPI::FindPostProcessField(post,"exposure.enableAutoExposure")->value)=false;std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value)=config.at("previewExposureCompensation").get<float>();
                fixture.api.ApplyPostProcessSettings(post);
                Check(std::abs(std::get<float>(Vans::EditorAPI::FindPostProcessField(fixture.api.GetPostProcessSettings(),"exposure.exposureCompensation")->value)-std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value))<1.e-6f,"Preview exposure was not applied");
                result["diagnosticExposureCompensation"]=std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value);
            }
            if(config.contains("probeOnlyDeferredOutput"))
            {
                // 复用既有只看 probe 的诊断输出，同时捕获原始/过滤 SSGI；不保存场景或改变其算法。
                auto gi=fixture.api.GetGISettings();
                gi.probeOnlyDeferredOutput=config.at("probeOnlyDeferredOutput").get<bool>();
                gi.probeOnlyDeferredExposure=config.value("probeOnlyDeferredExposure",1.0f);
                Check(fixture.api.ApplyGISettings(gi),"GI probe-only diagnostic settings failed");
            }
            if(config.value("fullAngularWorldFallbackReference",false)||config.value("fullAngularScreenReference",false))
            {
                auto gi=fixture.api.GetGISettings();gi.fullAngularWorldFallbackReference=config.value("fullAngularWorldFallbackReference",false);
                gi.fullAngularScreenReference=config.value("fullAngularScreenReference",false);
                Check(fixture.api.ApplyGISettings(gi),"GI full-angular reference diagnostic failed");
            }
            if (config.value("omitHardwareRayGeometry", false))
            {
                Check(fixture.api.GetGISettings().screenProbeHardwareTraceDistance > 0,
                    "SSGI fallback requires a positive near-trace distance");
                Check(fixture.renderer.ExecuteRenderThreadTransaction(
                    std::make_unique<RebuildWithoutHardwareRayGeometry>(fixture.scene)),
                    "Could not retire hardware GI geometry while keeping the fixed-world provider active");
            }
            if (validateProbeCacheDispatch)
            {
                const auto& slots = fixture.scene.GetRayTracingGeometry().slots;
                result["probeCacheInputs"] = {
                    {"screenProbeHardwareTraceDistance", fixture.api.GetGISettings().screenProbeHardwareTraceDistance},
                    {"hardwareRayGeometry", std::any_of(slots.begin(), slots.end(),
                        [](const auto& slot) { return slot.top != VK_NULL_HANDLE; })},
                    {"worldProvider", device->GetRayTracingContext().GetGIWorld() != nullptr},
                    {"rayQuerySupported", device->SupportsRayQuery()},
                    {"maxBoundDescriptorSets", device->GetDeviceProperties().limits.maxBoundDescriptorSets}};
            }
            fixture.renderer.InitializeGpuProfiler();
            const auto settings = fixture.api.GetUpscalerSettings();
            result["rendering"] = {{"backend", unsigned(settings.effectiveBackend)}, {"quality", unsigned(settings.effectiveQuality)},
                {"renderWidth", settings.renderWidth}, {"renderHeight", settings.renderHeight},
                {"outputWidth", settings.outputWidth}, {"outputHeight", settings.outputHeight}, {"fallback", settings.fallbackMessage},
                {"configuredFramesInFlight",device->GetConfiguredFramesInFlight()}};
            fixture.camera.DetachTransformPreservingPose();
            auto base = fixture.camera.CaptureView();
            if (config.contains("position")) base.pose.position = Vector(config["position"]);
            if (config.contains("rotation")) base.pose.rotationDegrees = Vector(config["rotation"]);
            if(config.contains("fieldOfViewDegrees"))base.lens.fieldOfView=config.at("fieldOfViewDegrees").get<float>();
            if(config.contains("nearClip"))base.lens.nearClip=config.at("nearClip").get<float>();
            if(config.contains("farClip"))base.lens.farClip=config.at("farClip").get<float>();
            result["basePosition"] = {base.pose.position.x, base.pose.position.y, base.pose.position.z};
            result["baseRotation"] = {base.pose.rotationDegrees.x, base.pose.rotationDegrees.y, base.pose.rotationDegrees.z};
            result["baseLens"]={{"fieldOfViewDegrees",base.lens.fieldOfView},{"nearClip",base.lens.nearClip},{"farClip",base.lens.farClip}};
            if(config.value("inspectRouteGeometry",false))
            {
                // 离线检查原生快照中的静态遮挡；只提供路线候选，不冒充角色碰撞或导航验收。
                device->WaitForDevice();VansSceneGeometrySnapshot geometry;std::string error;
                Check(VansSceneGeometrySnapshot::Capture(fixture.scene,*device,geometry,error),error);
                Json inspection={{"scope","Static opaque scene geometry only; not character collision or navigation acceptance"},
                    {"eyeHeightMeters",1.6},{"bodyHalfWidthMeters",.25},{"gridStepMeters",1.0},
                    {"triangles",geometry.opaque.GetTriangles().size()},{"rays",Json::array()},
                    {"ground",Json::array()},{"clearSweptEdges",Json::array()}};
                std::map<std::pair<int,int>,glm::vec3> clearGround;
                const auto vector=[](const glm::vec3& value){return Json::array({value.x,value.y,value.z});};
                for(uint32_t angle=0;angle<72;++angle)
                {
                    const float phase=glm::radians(float(angle)*5.f);const glm::vec3 direction(std::cos(phase),0,std::sin(phase));
                    VansGeometryHit hit;const bool blocked=geometry.opaque.Raycast(base.pose.position,direction,60,hit);
                    inspection["rays"].push_back({{"angleDegrees",angle*5},{"blocked",blocked},
                        {"distance",blocked?hit.distance:60.f},{"hit",vector(hit.position)}});
                }
                for(int z=-24;z<=24;++z)for(int x=-24;x<=24;++x)
                {
                    const glm::vec3 start=base.pose.position+glm::vec3(float(x),0,float(z));VansGeometryHit hit;
                    if(!geometry.opaque.Raycast(start,glm::vec3(0,-1,0),12,hit) || hit.backface || hit.normal.y<.7f)continue;
                    const bool clear=!geometry.opaque.IntersectsBox(hit.position+glm::vec3(-.25f,.10f,-.25f),
                        hit.position+glm::vec3(.25f,1.9f,.25f));
                    inspection["ground"].push_back({{"grid",Json::array({x,z})},{"position",vector(hit.position)},
                        {"normal",vector(hit.normal)},{"bodyClear",clear}});
                    if(clear)clearGround[{x,z}]=hit.position;
                }
                for(const auto& from:clearGround)for(const std::pair<int,int> step: {std::pair<int,int>{1,0},{0,1}})
                {
                    const std::pair<int,int> target{from.first.first+step.first,from.first.second+step.second};
                    const auto to=clearGround.find(target);if(to==clearGround.end())continue;
                    if(std::abs(from.second.y-to->second.y)>.25f)continue;
                    const glm::vec3 middle=(from.second+to->second)*.5f;VansGeometryHit floor;
                    if(!geometry.opaque.Raycast(middle+glm::vec3(0,1.6f,0),glm::vec3(0,-1,0),2.0f,floor) ||
                        floor.backface || floor.normal.y<.7f || std::abs(floor.position.y-middle.y)>.10f)continue;
                    // 轴向相邻单元的整个 body box 扫掠包围盒必须无静态三角形交叉。
                    if(geometry.opaque.IntersectsBox(glm::min(from.second,to->second)+glm::vec3(-.25f,.10f,-.25f),
                        glm::max(from.second,to->second)+glm::vec3(.25f,1.9f,.25f)))continue;
                    inspection["clearSweptEdges"].push_back(Json::array({Json::array({from.first.first,from.first.second}),
                        Json::array({target.first,target.second})}));
                }
                result["routeGeometry"]=std::move(inspection);
            }
            const unsigned warmup = config.at("warmupFrames");
            const auto& keys = config.at("keys");
            Check(!keys.empty() && keys.front().at("frame").get<unsigned>() == 0, "Camera keys must start at frame zero");
            for (size_t i=1;i<keys.size();++i) Check(keys[i].at("frame").get<unsigned>() > keys[i-1].at("frame").get<unsigned>(), "Camera key frames must increase");
            const unsigned frames = keys.back().at("frame").get<unsigned>() + warmup + 1;
            const std::vector<unsigned> captures = config.at("captureFrames").get<std::vector<unsigned>>();
            const auto fullCaptures=config.value("fullCaptureFrames",std::vector<unsigned>{});
            const bool serializeFrames=config.value("serializeFrames",true);
            VansEditorCameraController navigation;
            auto& profiler = Vans::VansProfiler::Get(); profiler.SetCaptureEnabled(true);
            VansTimer::Reset(); VansTimer::SetTimePaused(true);
            uint64_t lastProfile = UINT64_MAX;
            for (unsigned frame=0; frame<frames; ++frame)
            {
                VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
                if(config.contains("transformKeys"))for(const auto& key:config.at("transformKeys"))
                    if(key.at("frame").get<unsigned>()==frame)
                    {
                        const auto entity=key.at("entityGuid").get<std::string>();
                        Vans::VansLocalTransform transform;
                        Check(fixture.scene.TryGetEntityWorldTransformByGuid(entity,transform),"Preview transform stimulus target missing");
                        if(key.contains("rotationDegrees"))transform.rotation=glm::quat(glm::radians(Vector(key.at("rotationDegrees"))));
                        if(key.contains("position"))transform.position=Vector(key.at("position"));
                        if(key.contains("positionDelta"))transform.position+=Vector(key.at("positionDelta"));
                        Check(fixture.scene.SetEntityWorldTransformByGuid(entity,transform),"Preview transform stimulus failed");
                    }
                if(config.contains("windKeys"))for(const auto& key:config.at("windKeys"))
                    if(key.at("frame").get<unsigned>()==frame)
                    {
                        auto wind=fixture.api.GetWindWeatherSettings();
                        wind.speedMetersPerSecond=key.at("speedMetersPerSecond").get<float>();
                        if(key.contains("directionX"))wind.directionX=key.at("directionX").get<float>();
                        if(key.contains("directionZ"))wind.directionZ=key.at("directionZ").get<float>();
                        Check(fixture.api.ApplyWindWeatherSettings(wind).accepted,"Wind preview stimulus rejected");
                        result["windEvents"].push_back(key);
                    }
                auto view=base;const unsigned motionFrame=frame>warmup?frame-warmup:0;
                if(config.contains("navigation"))
                {
                    if(frame==0)fixture.camera.ApplyView(base);
                    const auto& stimulus=config.at("navigation");
                    VansEditorCameraInputState input;
                    input.editMode=true;input.viewportHovered=true;
                    const unsigned begin=stimulus.at("beginFrame"),end=stimulus.at("endFrame");
                    input.rightMouseClicked=frame==begin;
                    input.rightMouseDown=frame>=begin && frame<end;
                    input.forwardAxis=input.rightMouseDown?stimulus.value("forwardAxis",1.f):0.f;
                    input.deltaTime=stimulus.at("deltaTime");
                    navigation.Update(&fixture.camera,input);
                    view=fixture.camera.CaptureView();
                }
                else
                {
                    size_t next=1; while(next<keys.size() && keys[next].at("frame").get<unsigned>()<motionFrame) ++next;
                    if(next>=keys.size()) next=keys.size()-1;
                    const auto& a=keys[next?next-1:0]; const auto& b=keys[next];
                    const float start=a.at("frame"), end=b.at("frame");
                    const float t=end>start?glm::clamp((float(motionFrame)-start)/(end-start),0.f,1.f):0.f;
                    view.pose.position += glm::mix(Vector(a.at("offset")),Vector(b.at("offset")),t);
                    view.pose.rotationDegrees += glm::mix(Vector(a.at("rotation")),Vector(b.at("rotation")),t);
                    fixture.camera.ApplyView(view);
                }
                VansTimer::Update(); profiler.BeginFrame();
                const auto frameStart=std::chrono::steady_clock::now();
                VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
                Check(fixture.renderer.BeginFrame(fixture.camera), "GI Editor frame prepare failed");
                if(config.value("clothPreview",false))
                {
                    const auto& cloth=fixture.renderer.GetOpenFrameForDiagnostics()->Scene().cloth;
                    Check(cloth.size()==config.at("expectedClothInstances").get<std::size_t>(),"Preview frame lost Cloth instances");
                    for(const auto& instance:cloth)
                    {
                        const auto status=fixture.api.GetClothStatus(instance.entityGuid);
                        Check(status.diagnostic.empty(),"Preview Cloth diagnostic: "+status.diagnostic);
                        Check(status.maximumStretchRatio && *status.maximumStretchRatio<1.25f,"Preview Cloth stretch sample unavailable or overstretched");
                        VansClothSurfaceSnapshot surface;
                        std::string surfaceError;
                        Check(fixture.scene.CaptureClothSurface(instance.entityGuid,surface,surfaceError),surfaceError);
                        double mean=0;for(const auto& p:surface.worldPositions)mean+=p.z;
                        mean/=surface.worldPositions.size();
                        result["clothSamples"].push_back({{"frame",frame},{"entity",instance.entityGuid},
                            {"steps",status.steps},{"substeps",status.substeps},{"stretch",*status.maximumStretchRatio},{"meanZ",mean}});
                    }
                }
                const auto submitted = validateProbeCacheDispatch
                    ? fixture.renderer.SubmitFrame()
                    : fixture.renderer.SubmitFrame(std::make_unique<EditorOverlay>());
                Check(bool(submitted), "GI Editor frame submission failed");
                const bool captureFrame=std::find(captures.begin(),captures.end(),frame)!=captures.end();
                // 连续帧沿正常 Editor 的在途提交路径运行，只在显式回读边界排空。
                if(serializeFrames || captureFrame || frame+1==frames)
                {
                    Check(fixture.renderer.WaitForIdle(), "GI Editor frame retirement failed");
                    const auto outcome=fixture.renderer.GetFrameOutcome(submitted.frameId);
                    const auto expectedStatus = validateProbeCacheDispatch
                        ? VansRenderFrameStatus::SubmittedWithoutPresent : VansRenderFrameStatus::PresentQueued;
                    Check(outcome && outcome->status == expectedStatus, "GI frame did not reach its expected submission state");
                }
                result[serializeFrames?"serializedFrameMs":"submissionFrameMs"].push_back(std::chrono::duration<double,std::milli>(
                    std::chrono::steady_clock::now()-frameStart).count());
                profiler.EndFrame();
                const auto& timeline=profiler.GetLatestGpuTimeline();
                if(timeline.gpuStatus == Vans::VansProfileGpuStatus::Complete && timeline.frameIndex!=lastProfile)
                {
                    Json row={{"frame",timeline.frameIndex},{"gpuUs",timeline.gpuDurationUs},{"cpuUs",timeline.mainWorkUs},{"comparable",timeline.gpuTimelineComparable},{"scopes",Json::object()},{"cpuScopes",Json::object()}};
                    for(unsigned i=0;i<timeline.eventCount;++i)
                    {
                        const auto& event=timeline.events[i];
                        if(event.flags & Vans::ProfileEventFlagGpu)
                            row["scopes"][event.name]=row["scopes"].value(event.name,0.0)+(event.endUs-event.startUs);
                        else row["cpuScopes"][event.name]=row["cpuScopes"].value(event.name,0.0)+(event.endUs-event.startUs);
                    }
                    result["timings"].push_back(row);lastProfile=timeline.frameIndex;
                }
                if(captureFrame)
                {
                    Json metadata={{"frame",frame},{"motionFrame",motionFrame},{"position",{view.pose.position.x,view.pose.position.y,view.pose.position.z}},
                        {"rotation",{view.pose.rotationDegrees.x,view.pose.rotationDegrees.y,view.pose.rotationDegrees.z}}};
                    const auto& windFrame=device->GetCurrentRenderSceneSnapshot();
                    metadata["wind"]={{"speedMetersPerSecond",windFrame.wind.speedMetersPerSecond},{"timeSeconds",windFrame.wind.timeSeconds},
                        {"responseSpeed",windFrame.treeWind.directionSpeed.w},
                        {"phase",{windFrame.treeWind.phase.x,windFrame.treeWind.phase.y,windFrame.treeWind.phase.z,windFrame.treeWind.phase.w}}};
                    if(config.value("captureDisplayOnly",false))
                        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                            output/(std::to_string(frame)+".ppm"))),"Display capture transaction failed");
                    else Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureFrame>(fixture.scene,
                        output/std::to_string(frame),metadata,config.value("captureProbeAtlases",false),config.value("captureWorldShadows",false),
                        std::find(fullCaptures.begin(),fullCaptures.end(),frame)!=fullCaptures.end()?Json::object():config)), "GI capture transaction failed");
                    result["captures"].push_back(metadata);
                }
                result["presentedFrames"]=frame+1;
                if(frame%60==0 || frame+1==frames)
                {
                    result["rendering"]["effectiveFramesInFlight"]=device->GetEffectiveFramesInFlight();
                    if(config.contains("expectedRendering"))
                        for(const auto& expected:config.at("expectedRendering").items())
                            Check(result.at("rendering").at(expected.key())==expected.value(),
                                std::string("Actual rendering differs from fixture: ")+expected.key());
                    const auto memory=device->GetGIMemorySnapshot();
                    result["giMemory"].push_back({{"frame",frame},{"activeAllocationBytes",memory.ActiveAllocationBytes()},
                        {"probeAllocationBytes",memory.probes.ActiveAllocationBytes()},{"sharedAllocationBytes",memory.probes.shared.AllocationBytes()},
                        {"worldAllocationBytes",memory.probes.world.AllocationBytes()},{"frameScratchAllocationBytes",memory.probes.frameScratch.AllocationBytes()},
                        {"ssgiAllocationBytes",memory.ssgi.AllocationBytes()},{"receiverAllocationBytes",memory.receiver.AllocationBytes()},
                        {"skyAllocationBytes",memory.ambientSky.AllocationBytes()},{"retiredAllocationBytes",memory.retiredAllocationBytes}});
                    const auto completedWork=device->GetGIFrameWork();
                    const auto& probes=completedWork.probes;
                    if(probes.available)
                    {
                        Json row={{"renderFrame",probes.renderFrameNumber},{"regions",Json::array()}};
                        for(uint32_t i=0;i<probes.regionCount;++i)
                        {
                            const auto& p=probes.regions[i];
                            row["regions"].push_back({{"fixedWorld",p.fixedWorld},{"logical",p.logicalProbes},
                                {"capacity",p.physicalProbes},{"requested",p.requestedProbes},{"resident",p.residentProbes},
                                {"eligible",p.eligibleProbes},{"publishedEligible",p.publishedEligible},
                                {"missingResidency",p.missingResidency},{"newResidency",p.newResidency},
                                {"attempted",p.probeUpdates},{"completed",p.completedProbes},{"failed",p.failedProbes},
                                {"reusedGeometry",p.reusedGeometry},{"lightingDirections",p.lightingDirections},
                                {"offscreenPublications",p.offscreenPublications},{"maximumEligibleAge",p.maximumEligibleAge},
                                {"probeSupportPolicyVersion",p.support.x},{"supportEnvelopeViolations",p.support.y},
                                {"unrequestedPublications",p.support.z},{"primaryOutsideStrictEligibleCount",p.support.w},
                                {"pressure",{p.residencyPressure.x,p.residencyPressure.y,p.residencyPressure.z,p.residencyPressure.w}},
                                {"transportRequests",{p.transportRequests.x,p.transportRequests.y,p.transportRequests.z,p.transportRequests.w}},
                                {"queryFailures",{p.queryFailures.x,p.queryFailures.y,p.queryFailures.z,p.queryFailures.w}}});
                            if(config.value("requireDirectionalWork",false))
                                Check(p.fixedWorld && p.completedProbes+p.failedProbes==p.probeUpdates &&
                                    p.residentProbes<=p.physicalProbes && p.publishedEligible<=p.eligibleProbes &&
                                    p.eligibleProbes<=p.residentProbes && p.support.x==2u && p.support.y==0u && p.support.z==0u,
                                    "Inconsistent fixed-world residency/update work or support-policy violation");
                        }
                        result["probeWork"].push_back(std::move(row));
                    }
                    const auto& work=completedWork.consumers;
                    const auto& s=work.ssgi;
                    const auto& c=s.clipmap;
                    result["clipmapWork"].push_back({{"renderFrame",work.renderFrameNumber},{"available",c.available},
                        {"rays",c.tracedRays},{"refreshedAnchors",c.refreshedAnchors},{"retainedAnchors",c.retainedAnchors},
                        {"backgroundAnchors",c.backgroundAnchors},{"screenHits",c.reliableScreenHits},{"screenMisses",c.screenMisses},
                        {"historyRejects",c.historyRejects},{"knownHistoryDirections",c.knownHistoryDirections},
                        {"knownOutputDirections",c.knownOutputDirections},{"rejectedDirectionBins",c.rejectedDirectionBins},
                        {"maxSourceRadiance",c.maxSourceRadiance},{"maxWeightedBinContribution",c.maxWeightedScreenContribution}});
                    if(frame+1==frames && config.value("requireClipmapWork",false))
                        Check(work.available && c.available && c.refreshedAnchors>0u &&
                            c.tracedRays==c.refreshedAnchors*SSGI_CLIPMAP_RAY_COUNT &&
                            c.knownOutputDirections<=(c.refreshedAnchors+c.retainedAnchors)*SSGI_CLIPMAP_DIRECTION_COUNT &&
                            std::isfinite(c.maxSourceRadiance) && std::isfinite(c.maxWeightedScreenContribution),
                            "Clipmap sampling work is unavailable, stale or inconsistent with actual rays");
                    const auto* cacheDispatch = ProbeCacheDispatchName(s.cacheDispatch);
                    result["directionalWork"].push_back({{"renderFrame",work.renderFrameNumber},{"available",s.directionalAvailable},
                        {"probeCacheDispatch",cacheDispatch},{"cacheTexels",s.cacheTexels},
                        {"directions",s.directionCount},{"rays",s.tracedRays},{"screenHits",s.screenHits},{"worldFallbacks",s.worldFallbacks},
                        {"unknownDirections",s.unknownDirections},{"anchors",s.validAnchors},{"colorRejects",s.colorHistoryRejects},
                        {"sourceRejects",s.sourceHistoryRejects},{"surfaceRejects",s.surfaceHistoryRejects},
                        {"validPixels",s.validPixels},{"unknownPixels",s.unknownPixels},{"fallbackPixels",s.fallbackPixels},{"skyDirections",s.skyDirections}});
                    result["directionalWork"].back()["irradianceFallbackPixels"]=s.irradianceFallbackPixels;
                    if(frame+1==frames && config.value("requireDirectionalWork",false))
                        Check(s.directionalAvailable && s.directionCount==(config.value("fullAngularScreenReference",false)?64u:31u) && s.validAnchors>0u && s.tracedRays==s.directionCount*s.validAnchors &&
                            s.screenHits+s.worldFallbacks==s.tracedRays && s.validPixels>0u,"Missing or inconsistent executed directional GI work");
                    if (frame+1==frames && validateProbeCacheDispatch)
                    {
                        const auto expected = config.at("expectedProbeCacheDispatch").get<std::string>();
                        Check(work.available && s.cacheTexels>0 && s.directionalAvailable && s.validAnchors>0 &&
                            expected == cacheDispatch,
                            "SSGI production probe cache expected " + expected + ", observed " + cacheDispatch);
                    }
                    std::cout << "[GIEditorMotion] frame=" << frame << '/' << frames << " position=" << view.pose.position.x << ',' << view.pose.position.y << ',' << view.pose.position.z << " yaw=" << view.pose.rotationDegrees.y << std::endl;
                    std::ofstream(output/"run.json") << result.dump(2) << '\n';
                }
            }
            profiler.SetCaptureEnabled(false);
        }
        std::cout << "GI_EDITOR_MOTION_CAPTURE_PASS frames=" << result["presentedFrames"] << " captures=" << result["captures"].size() << std::endl;
        return true;
    }
    catch(const std::exception& error)
    { std::cerr << "GI_EDITOR_MOTION_CAPTURE_FAIL: " << error.what() << std::endl; return false; }
}
