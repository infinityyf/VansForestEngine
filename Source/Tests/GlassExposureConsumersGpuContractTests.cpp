#define VK_NO_PROTOTYPES
#include "EditorScenePreviewFixture.h"
#include "MeshGeometryGpuContractTests.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/VansTimer.h"

#include <array>
#include <cstring>
#include <string_view>
#include <functional>

namespace
{
using namespace VansGraphics;
using VansTests::Check;
using Json = nlohmann::json;
constexpr double RenderDelta = 1.0 / 60.0;
constexpr unsigned Width = 1280;
constexpr unsigned Height = 720;
constexpr VansExtent2D FsrInitialExtent{960, 540};
constexpr std::string_view GlassEntity = "f6bb9edd-c1e1-56f0-8079-d7442b568b46";

struct FixedSceneTime final : IVansRenderFrameSource
{
    VansScene* scene = nullptr;
    std::optional<VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(
        const VansRenderFramePreparationContext& context) override
    {
        auto fixed = context;
        fixed.timing = {};
        fixed.timing.renderDeltaSeconds = RenderDelta;
        return scene->PrepareMainThreadRenderFrame(fixed);
    }
};

struct Capture
{
    const char* name;
    VansDisplayCapture display;
    uint64_t profileFrame = 0;
    uint64_t serial = 0;
    std::size_t publishedWindowNodes = 0;
    float ev = 0;
    float multiplier = 0;
};

class ExposureReadback final : public IVansRenderThreadTransaction
{
public:
    explicit ExposureReadback(Capture& output) : m_Output(output) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        const auto images = device.GetExposureImages();
        Check(images.currentEV && images.multiplier, "Exposure owner images are unavailable");
        auto& native = device.GetLogicDevice();
        struct Readback
        {
            VkDevice native;
            VansVKBuffer buffer;
            ~Readback() { buffer.DestroyVulkanBuffer(native); }
        } readback{native};
        Check(readback.buffer.CreatVulkanBuffer(native, 8, VK_FORMAT_R32_UINT, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
            readback.buffer.PersistentMap(), "Allocate exposure readback");
        auto& cmd = device.GetImmediateGraphicsCommandBuffer();
        Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Begin exposure readback");
        const auto record = [&](VansVKImage& image, VkDeviceSize offset, VkFormat format)
        {
            const auto info = image.GetImageCreateInfo();
            Check(info.extent.width == 1 && info.extent.height == 1 && info.format == format &&
                (info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT), "Unexpected exposure image format or access");
            const auto layout = image.GetImageLayout();
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.oldLayout = layout;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image.GetImage();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {barrier});
            const VkBufferImageCopy copy{offset, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {1, 1, 1}};
            vkCmdCopyImageToBuffer(cmd.GetVKCommandBuffer(), image.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                readback.buffer.GetNativeBuffer(), 1, &copy);
            std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
            std::swap(barrier.oldLayout, barrier.newLayout);
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {}, {}, {barrier});
        };
        record(*images.currentEV, 0, VK_FORMAT_R16_SFLOAT);
        record(*images.multiplier, 4, VK_FORMAT_R32_SFLOAT);
        const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {host});
        Check(cmd.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
            native, {cmd.GetVKCommandBuffer()}, {}, {}, cmd.m_CommandBufferFinishSubmitFence) &&
            cmd.ResetCommandBuffer(false), "Submit exposure readback");
        readback.buffer.InvalidateMappedRange(0, 8);
        const auto* bytes = static_cast<const uint8_t*>(readback.buffer.GetMappedPtr());
        uint16_t half = 0;
        std::memcpy(&half, bytes, sizeof(half));
        m_Output.ev = glm::unpackHalf1x16(half);
        std::memcpy(&m_Output.multiplier, bytes + 4, sizeof(float));
        m_Output.serial = device.GetFrameRecordingSerial();
        return true;
    }
private:
    Capture& m_Output;
};

class FsrTemporalReadback final : public IVansRenderThreadTransaction
{
public:
    FsrTemporalReadback(const std::filesystem::path& output, Json& report, VkExtent2D extent)
        : m_Output(output), m_Report(report), m_Extent(extent) {}

    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        const auto slots = device.GetCurrentFrameResourceSelection();
        const auto& frame = device.GetCurrentFrameContext();
        const auto status = device.GetUpscalerDiagnostics();
        Check(status.effective.backend == VansUpscalerBackend::FSR && status.contextReady &&
            status.lastDispatchSucceeded && !status.failedDispatchCount && frame.fsrReactiveMaskWritten,
            "The GPU frame did not submit a successful FSR dispatch and automatic mask");
        Check(slots.frameSlot < 2 && slots.gbufferTargetSlot < 2, "Unexpected slot for the completed FSR frame");
        const auto& temporalSurface = device.GetTemporalSurface();
        const auto surface = temporalSurface.Images(slots.frameSlot).All();
        const auto alternate = temporalSurface.Images(1u - slots.frameSlot).All();
        const std::array<VansVKImage*, 6> images{surface[0], surface[1], surface[2], surface[3], &device.GetFSRReactiveMaskImage(),
            &device.GetFSRTransparencyAndCompositionImage()};
        const std::array<VkFormat, 6> formats{VK_FORMAT_R32_SFLOAT, VK_FORMAT_R16G16_SFLOAT,
            VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_UNORM};
        const std::array<unsigned, 6> bytesPerPixel{4, 4, 2, 2, 1, 1};
        const std::size_t pixels = std::size_t(m_Extent.width) * m_Extent.height;
        std::array<VkDeviceSize, 6> offsets{};
        VkDeviceSize bytes = 0;
        for (std::size_t i = 0; i < images.size(); ++i)
        {
            bytes = (bytes + 3u) & ~VkDeviceSize(3u);
            offsets[i] = bytes;
            bytes += pixels * bytesPerPixel[i];
        }
        auto& native = device.GetLogicDevice();
        struct Staging
        {
            VkDevice native;
            VansVKBuffer buffer;
            ~Staging() { buffer.DestroyVulkanBuffer(native); }
        } staging{native};
        Check(staging.buffer.CreatVulkanBuffer(native, bytes, VK_FORMAT_R32_UINT, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && staging.buffer.PersistentMap(),
            "Allocate temporal output readback");
        auto& cmd = device.GetImmediateGraphicsCommandBuffer();
        Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Begin temporal output readback");
        for (std::size_t i = 0; i < images.size(); ++i)
        {
            Check(images[i] && (i >= alternate.size() || alternate[i]), "An expected temporal output has no image");
            auto& image = *images[i];
            const auto info = image.GetImageCreateInfo();
            const auto layout = image.GetImageLayout();
            Check(info.extent.width == m_Extent.width && info.extent.height == m_Extent.height &&
                info.format == formats[i] && (info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                layout != VK_IMAGE_LAYOUT_UNDEFINED && (i >= alternate.size() ||
                image.GetImage() != alternate[i]->GetImage()), "Unexpected temporal image format, extent, slot or layout");
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.oldLayout = layout;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image.GetImage();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {barrier});
            const VkBufferImageCopy copy{offsets[i], 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {},
                {m_Extent.width, m_Extent.height, 1}};
            vkCmdCopyImageToBuffer(cmd.GetVKCommandBuffer(), image.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                staging.buffer.GetNativeBuffer(), 1, &copy);
            std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
            std::swap(barrier.oldLayout, barrier.newLayout);
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {}, {}, {barrier});
        }
        const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {host});
        Check(cmd.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
            native, {cmd.GetVKCommandBuffer()}, {}, {}, cmd.m_CommandBufferFinishSubmitFence) &&
            cmd.ResetCommandBuffer(false), "Submit temporal output readback");
        staging.buffer.InvalidateMappedRange(0, bytes);
        const auto* data = static_cast<const uint8_t*>(staging.buffer.GetMappedPtr());
        const auto half = [&](std::size_t image, std::size_t index) {
            uint16_t value;
            std::memcpy(&value, data + offsets[image] + index * sizeof(value), sizeof(value));
            return glm::unpackHalf1x16(value);
        };
        const auto unorm = [](float value) { return int(std::lround(value * 255.f)); };
        std::size_t coveragePixels = 0, partialCoveragePixels = 0, reactivePixels = 0, motionPixels = 0;
        std::size_t validDepthPixels = 0, invalidPixels = 0, formulaErrors = 0;
        std::uint64_t reactiveSum = 0, compositionSum = 0;
        for (std::size_t i = 0; i < pixels; ++i)
        {
            float depth;
            std::memcpy(&depth, data + offsets[0] + i * sizeof(depth), sizeof(depth));
            const float x = half(1, 2 * i), y = half(1, 2 * i + 1);
            const float coverage = half(2, i), surfaceReactive = half(3, i);
            if (!(depth >= 0 && depth <= 1 && std::isfinite(x) && std::isfinite(y) &&
                coverage >= 0 && coverage <= 1 && surfaceReactive >= 0 && surfaceReactive <= 1))
            {
                ++invalidPixels;
                continue;
            }
            const int reactive = data[offsets[4] + i], composition = data[offsets[5] + i];
            validDepthPixels += depth > 0 && depth < 1;
            motionPixels += x != 0 || y != 0;
            coveragePixels += coverage > 0;
            partialCoveragePixels += coverage > 0 && coverage < 1;
            reactivePixels += surfaceReactive > 0;
            reactiveSum += reactive;
            compositionSum += composition;
            formulaErrors += std::abs(composition - (std::max)(reactive, unorm(coverage))) > 1 ||
                reactive + 1 < unorm(surfaceReactive);
        }
        m_Report = {{"renderSerial", device.GetFrameRecordingSerial()}, {"frameSlot", slots.frameSlot},
            {"gbufferSlot", slots.gbufferTargetSlot}, {"renderExtent", {m_Extent.width, m_Extent.height}},
            {"outputExtent", {status.outputExtent.width, status.outputExtent.height}}, {"coveragePixels", coveragePixels},
            {"partialCoveragePixels", partialCoveragePixels}, {"surfaceReactivePixels", reactivePixels},
            {"interiorDepthPixels", validDepthPixels}, {"nonzeroMotionPixels", motionPixels},
            {"reactiveSum", reactiveSum}, {"compositionSum", compositionSum}, {"invalidPixels", invalidPixels},
            {"formulaErrors", formulaErrors}, {"successfulDispatches", status.successfulDispatchCount},
            {"automaticMaskDispatches", status.auxiliaryDispatchCount}, {"lastDispatchReset", status.lastDispatchReset},
            {"resetReasons", static_cast<std::uint32_t>(status.lastConsumedResetReasons)}, {"rawFile", m_Output.filename().string()},
            {"rawOffsets", offsets}};
        std::ofstream raw(m_Output, std::ios::binary);
        Check(bool(raw.write(reinterpret_cast<const char*>(data), bytes)), "Write raw FSR paired capture");
        return true;
    }
private:
    std::filesystem::path m_Output;
    Json& m_Report;
    VkExtent2D m_Extent;
};

struct DirectTransmissionFrame
{
    std::uint64_t serial = 0;
    unsigned slot = 0;
    unsigned visibleNodes = 0;
    VkDescriptorSet set = VK_NULL_HANDLE;
};

class ObserveDirectTransmission final : public IVansRenderFrameOverlay
{
public:
    ObserveDirectTransmission(const std::vector<VansRenderNode*>& nodes,
        const std::vector<VansRenderProxyHandle>& proxies, DirectTransmissionFrame& frame)
        : m_Nodes(nodes), m_Proxies(proxies), m_Frame(frame) {}

    bool Record(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        Check(!device.GetCurrentRenderSceneSnapshot().features.usesUnifiedTransparency,
            "The submitted glass frame selected unified transparency");
        m_Frame.serial = device.GetFrameRecordingSerial();
        m_Frame.slot = device.GetFrameResourceSlot();
        const auto binding = device.GetTransmissionGlassBinding(m_Frame.slot);
        Check(bool(binding), "No transmission descriptor binding for the active frame slot");
        m_Frame.set = binding.set;
        for (std::size_t i = 0; i < m_Nodes.size(); ++i)
        {
            if (!device.IsCurrentRenderProxyEnabled(m_Proxies[i]) || !device.ShouldDrawMainCameraProxy(m_Proxies[i]))
                continue;
            std::vector<VkDescriptorSetLayout> layouts;
            std::vector<VkDescriptorSet> sets;
            Check(m_Nodes[i]->CopyProjectDrawBindings(layouts, sets) && layouts.size() > 1 && sets.size() > 1 &&
                layouts[1] == binding.layout && sets[1] == binding.set,
                "Visible villa glass did not use the transmission binding for the active frame slot");
            ++m_Frame.visibleNodes;
        }
        Check(m_Frame.visibleNodes != 0, "The authored transmission window was culled in the direct frame");
        return true;
    }

private:
    const std::vector<VansRenderNode*>& m_Nodes;
    const std::vector<VansRenderProxyHandle>& m_Proxies;
    DirectTransmissionFrame& m_Frame;
};

void Draw(VansTests::ScenePreviewFixture& fixture, const std::vector<VansRenderNode*>& glass,
    std::vector<VansRenderProxyHandle>& windowProxies, Capture& capture, bool windowEnabled, bool automatic,
    DirectTransmissionFrame* direct = nullptr)
{
    auto& profiler = Vans::VansProfiler::Get();
    profiler.BeginFrame();
    struct EndFrame { ~EndFrame() { Vans::VansProfiler::Get().EndFrame(); } } endFrame;
    capture.profileFrame = profiler.GetActiveFrameIndex();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Check(fixture.renderer.BeginFrame(fixture.camera), "Prepare fixed scene frame");
    const auto* packet = fixture.renderer.GetOpenFrameForDiagnostics();
    Check(packet && packet->Timing().elapsedSeconds == 0 && packet->Scene().postProcess.enableAutoExposure == automatic &&
        std::abs(packet->Scene().postProcess.exposure.m_DeltaTime - float(RenderDelta)) < 1.e-6f,
        "Fixed time and exposure settings did not reach the frame packet");
    if (windowProxies.empty())
    {
        const auto& transforms = packet->Scene().transforms;
        for (const auto* node : glass)
        {
            Check(node->m_TransfromIndex >= 0, "The authored window has no render transform slot");
            const auto matchesSlot = [node](const auto& transform) {
                return transform.transformSlot == std::uint32_t(node->m_TransfromIndex);
            };
            const auto found = std::find_if(transforms.begin(), transforms.end(), matchesSlot);
            Check(found != transforms.end() && found->proxy.IsValid() &&
                std::find_if(std::next(found), transforms.end(), matchesSlot) == transforms.end(),
                "The authored window transform slot has no unique published render proxy");
            windowProxies.push_back(found->proxy);
        }
    }
    const auto& visibility = packet->Scene().mainCameraCull.Inputs();
    capture.publishedWindowNodes = 0;
    for (const auto proxy : windowProxies)
    {
        const auto occurrences = std::count_if(visibility.begin(), visibility.end(), [&](const auto& input) {
            return input.proxy == proxy && input.cullClass == VansMainCameraCullClass::Transparent;
        });
        Check(occurrences == (windowEnabled ? 1 : 0), "Authored window proxy publication did not match the requested state");
        capture.publishedWindowNodes += occurrences;
    }
    std::unique_ptr<IVansRenderFrameOverlay> overlay;
    if (direct)
        overlay = std::make_unique<ObserveDirectTransmission>(glass, windowProxies, *direct);
    const auto ticket = fixture.renderer.SubmitFrame(std::move(overlay));
    Check(bool(ticket) && fixture.renderer.WaitForIdle(), "Submit and retire the fixed scene frame");
    const auto outcome = fixture.renderer.GetFrameOutcome(ticket.frameId);
    Check(outcome && outcome->status == VansRenderFrameStatus::SubmittedWithoutPresent, "Offscreen GPU frame did not complete");
}

void VerifyDirectTransmission(VansTests::ScenePreviewFixture& fixture,
    const std::vector<VansRenderNode*>& glass, bool automaticExposure)
{
    for (const auto* node : glass)
        Check(node->m_Material->m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION &&
            node->m_Material->GetPassShader(VansPass::FORWARD_TRANSPARENT),
            "The authored window has no native forward transmission program");

    struct Observation
    {
        DirectTransmissionFrame frame;
        std::uint64_t profileFrame = 0;
    };
    std::array<Observation, 2> observations{};
    std::vector<VansRenderProxyHandle> proxies;
    unsigned observedSlots = 0;
    Capture capture{};
    for (unsigned attempt = 0; attempt < 4 && observedSlots < observations.size(); ++attempt)
    {
        DirectTransmissionFrame frame{};
        Draw(fixture, glass, proxies, capture, true, automaticExposure, &frame);
        Check(frame.serial && frame.slot < observations.size(), "No valid retired direct-transmission frame slot");
        auto& observation = observations[frame.slot];
        if (!observation.frame.serial)
        {
            observation = {frame, capture.profileFrame};
            ++observedSlots;
        }
    }
    Check(observedSlots == observations.size() && observations[0].frame.set != observations[1].frame.set,
        "Direct transmission did not use distinct descriptor sets on both active frame slots");

    Draw(fixture, glass, proxies, capture, true, automaticExposure);
    auto& profiler = Vans::VansProfiler::Get();
    profiler.BeginFrame();
    profiler.EndFrame();
    auto timing = std::make_unique<Vans::ProfileFrame>();
    for (const auto& observation : observations)
    {
        profiler.BuildFrameSnapshot(observation.profileFrame, *timing);
        const auto end = timing->events.begin() + timing->eventCount;
        Check(timing->gpuStatus == Vans::VansProfileGpuStatus::Complete &&
            std::any_of(timing->events.begin(), end, [](const auto& event) {
                return (event.flags & Vans::ProfileEventFlagGpu) && std::string_view(event.name) == "Transparent PostProcess Pass";
            }), "The retired frame has no direct transparent GPU pass");
        std::cout << "DIRECT_TRANSMISSION_SLOT slot=" << observation.frame.slot << " serial=" << observation.frame.serial
            << " visibleWindowNodes=" << observation.frame.visibleNodes << " transmissionBinding=1" << std::endl;
    }
    std::cout << "DIRECT_TRANSMISSION_GPU_PASS backend=Off quality=NativeAA unifiedTransparency=0 extent="
        << Width << 'x' << Height << " frameSlots=2" << std::endl;
}

Json ReversiblePixels(const Capture& a, const Capture& change, const Capture& restored)
{
    const auto width = a.display.width, height = a.display.height;
    unsigned count = 0;
    unsigned center = 0;
    std::array<unsigned, 4> bounds{width, height, 0, 0};
    for (std::size_t i = 0; i < a.display.rgb.size(); i += 3)
    {
        const auto diff = [&](const Capture& x, const Capture& y) {
            unsigned maximum = 0;
            for (unsigned c = 0; c < 3; ++c)
                maximum = (std::max)(maximum, unsigned(std::abs(int(x.display.rgb[i + c]) - y.display.rgb[i + c])));
            return maximum;
        };
        if (diff(a, restored) > 4 || diff(a, change) <= 4 || diff(restored, change) <= 4) continue;
        ++count;
        const auto x = static_cast<unsigned>((i / 3) % width);
        const auto y = static_cast<unsigned>((i / 3) / width);
        if (x >= width / 4 && x < width * 3 / 4 && y >= height / 4 && y < height * 3 / 4)
            ++center;
        bounds = {(std::min)(bounds[0], x), (std::min)(bounds[1], y), (std::max)(bounds[2], x), (std::max)(bounds[3], y)};
    }
    return {{"count", count}, {"centerCount", center}, {"boundsXYXY", bounds}};
}

void RunFsr(VansTests::ScenePreviewFixture& fixture, const std::vector<VansRenderNode*>& glass,
    const std::filesystem::path& output, const VansUpscalerConfig& config, VansRenderSettingsResult settings)
{
    std::filesystem::create_directories(output);
    std::vector<VansRenderProxyHandle> windowProxies;
    auto& profiler = Vans::VansProfiler::Get();
    Json stages = Json::array();
    std::array<Capture, 6> captures{{{"glass_on"}, {"glass_off"}, {"glass_restored"},
        {"auto_on"}, {"auto_restored"}, {"resized"}}};
    const auto original = fixture.api.GetPostProcessSettings();
    const auto record = [&](Capture& capture, bool windowEnabled, bool automatic, bool firstAfterResize = false)
    {
        if (!firstAfterResize)
            for (int i = 0; i < 6; ++i) Draw(fixture, glass, windowProxies, capture, windowEnabled, automatic);
        Json samples = Json::array();
        unsigned frameSlots = 0, gbufferSlots = 0;
        for (int i = 0; i < 2; ++i)
        {
            Draw(fixture, glass, windowProxies, capture, windowEnabled, automatic);
            const auto raw = output / (std::string(capture.name) + "_" + std::to_string(i) + ".raw");
            Json sample;
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<FsrTemporalReadback>(raw, sample,
                VkExtent2D{settings.renderExtent.width, settings.renderExtent.height})), "Read retired FSR temporal outputs");
            sample["windowNodes"] = capture.publishedWindowNodes;
            sample["profileFrame"] = capture.profileFrame;
            frameSlots |= 1u << sample["frameSlot"].get<unsigned>();
            gbufferSlots |= 1u << sample["gbufferSlot"].get<unsigned>();
            samples.push_back(std::move(sample));
        }
        Check(frameSlots == 3 && gbufferSlots == 3, "The FSR samples did not cover both frame and G-buffer slots");
        Check(samples[1]["successfulDispatches"].get<std::uint64_t>() ==
                samples[0]["successfulDispatches"].get<std::uint64_t>() + 1 &&
            samples[1]["automaticMaskDispatches"].get<std::uint64_t>() ==
                samples[0]["automaticMaskDispatches"].get<std::uint64_t>() + 1,
            "Consecutive retired frames did not each run FSR and native mask generation");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
            output / (std::string(capture.name) + ".ppm"), &capture.display)), "Read post-FSR display");
        Check(capture.display.width == settings.outputExtent.width && capture.display.height == settings.outputExtent.height,
            "The post-FSR display extent does not match the applied settings");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ExposureReadback>(capture)),
            "Read the FSR exposure input");
        stages.push_back({{"name", capture.name}, {"samples", std::move(samples)},
            {"ev", capture.ev}, {"multiplier", capture.multiplier}});
        std::cout << "[FsrTemporal] " << capture.name << " serial=" << capture.serial
            << " render=" << settings.renderExtent.width << "x" << settings.renderExtent.height
            << " output=" << settings.outputExtent.width << "x" << settings.outputExtent.height
            << " EV=" << capture.ev << " multiplier=" << capture.multiplier << std::endl;
    };
    record(captures[0], true, false);
    for (auto* node : glass) node->SetEnabled(false);
    record(captures[1], false, false);
    for (auto* node : glass) node->SetEnabled(true);
    record(captures[2], true, false);
    auto exposure = original;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(exposure,"exposure.enableAutoExposure")->value) = true;
    std::get<float>(Vans::EditorAPI::FindPostProcessField(exposure,"exposure.minOffsetStops")->value) = std::get<float>(Vans::EditorAPI::FindPostProcessField(exposure,"exposure.maxOffsetStops")->value) = -1.f;
    std::get<float>(Vans::EditorAPI::FindPostProcessField(exposure,"exposure.adaptationSpeedDown")->value) = 20.f;
    fixture.api.ApplyPostProcessSettings(exposure);
    record(captures[3], true, true);
    exposure = original;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(exposure,"exposure.enableAutoExposure")->value) = false;
    fixture.api.ApplyPostProcessSettings(exposure);
    record(captures[4], true, false);
    const auto previousExtent = settings.renderExtent;
    settings = ApplyRenderSettings(fixture.device, &fixture.renderer, VansUpscalerSettingsChange{config, {Width, Height}});
    Check(settings.accepted && settings.effective.backend == VansUpscalerBackend::FSR &&
        settings.effective.quality == VansUpscaleQualityMode::Quality && settings.renderExtent != previousExtent &&
        settings.outputExtent == VansExtent2D{Width, Height}, "Resize did not keep FSR Quality at a new extent");
    record(captures[5], true, false, true);
    for (auto& stage : stages)
        for (auto& sample : stage["samples"])
        {
            Vans::ProfileFrame timings;
            profiler.BuildFrameSnapshot(sample["profileFrame"].get<std::uint64_t>(), timings);
            bool temporalScope = false;
            for (unsigned i = 0; i < timings.eventCount; ++i)
                temporalScope |= (timings.events[i].flags & Vans::ProfileEventFlagGpu) &&
                    std::string_view(timings.events[i].name) == "Temporal Upscale";
            sample["temporalGpuScope"] = temporalScope;
        }
    const auto glassPixels = ReversiblePixels(captures[0], captures[1], captures[2]);
    const auto exposurePixels = ReversiblePixels(captures[2], captures[3], captures[4]);
    const Json evidence = {{"backend", "FSR"}, {"quality", "Quality"}, {"rawImageOrder",
        {"r32f-depth", "rg16f-motion", "r16f-coverage", "r16f-surface-reactive", "r8-final-reactive", "r8-final-composition"}},
        {"camera", {496, 66.8f, 381.2f, 8.257f, -90, 0}}, {"renderDeltaSeconds", RenderDelta},
        {"authoredWindow", GlassEntity}, {"glassDisplay", glassPixels}, {"exposureDisplay", exposurePixels}, {"stages", stages}};
    std::ofstream(output / "fsr-captures.json") << evidence.dump(2) << '\n';
    for (const auto& stage : stages)
        for (const auto& sample : stage["samples"])
            Check(sample["coveragePixels"].get<unsigned>() > 0 && sample["surfaceReactivePixels"].get<unsigned>() > 0 &&
                sample["interiorDepthPixels"].get<unsigned>() > 0 && sample["invalidPixels"].get<unsigned>() == 0 &&
                sample["formulaErrors"].get<unsigned>() == 0, "Invalid transparent surface or FSR composition output");
    Check(stages.back()["samples"][0]["lastDispatchReset"].get<bool>(), "FSR did not reset history on the first resized frame");
    Check(glassPixels["centerCount"].get<unsigned>() >= 64, "The window did not affect the post-FSR center image");
    Check(captures[2].ev == 0 && captures[4].ev == 0 && std::abs(captures[3].ev - float(std::exp(-20 * RenderDelta) - 1)) < 0.002f &&
        exposurePixels["count"].get<unsigned>() >= 64, "The post-FSR display did not follow the controlled EV");
    for (const auto& capture : captures)
        Check(std::abs(capture.multiplier - std::exp2(capture.ev + std::get<float>(Vans::EditorAPI::FindPostProcessField(original,"exposure.exposureCompensation")->value))) < 0.002f,
            "The FSR exposure multiplier does not match the GPU EV");
    fixture.api.ApplyPostProcessSettings(original);
    std::cout << "FSR_TEMPORAL_MASK_GPU_PASS" << std::endl;
}

void RunPostProcessEffects(VansTests::ScenePreviewFixture& fixture,const std::filesystem::path& output)
{
    using Settings=Vans::EditorAPI::PostProcessSettingsSnapshot;
    std::filesystem::create_directories(output);
    const auto set=[](Settings& settings,const char* id,auto value)
    {
        auto* field=Vans::EditorAPI::FindPostProcessField(settings,id);
        Check(field!=nullptr,std::string("Missing post-process field: ")+id);field->value=value;
    };
    const auto original=fixture.api.GetPostProcessSettings();
    auto base=original;
    set(base,"general.enabled",true);set(base,"exposure.enableAutoExposure",false);
    for(const char* id:{"bloom.enable","dof.enable","motionBlur.enable","chromaticAberration.enable","vignette.enable","filmGrain.enable",
        "localExposure.enable","tonalGrading.enable","lensFlare.enable"})set(base,id,false);
    set(base,"colorGrading.enable",true);set(base,"colorGrading.contrast",1.0f);set(base,"colorGrading.saturation",1.0f);
    set(base,"colorGrading.hueShift",0.0f);set(base,"colorGrading.temperatureKelvin",6500.0f);set(base,"colorGrading.tint",0.0f);
    for(const char* id:{"colorGrading.gainR","colorGrading.gainG","colorGrading.gainB"})set(base,id,1.0f);
    set(base,"toneMapping.type",int32_t(1));
    fixture.renderer.InitializeGpuProfiler();
    auto& profiler=Vans::VansProfiler::Get();profiler.SetCaptureEnabled(true);profiler.SetPaused(false);
    std::vector<VansRenderProxyHandle> unused;
    const std::vector<VansRenderNode*> noGlass;
    Capture drain{"drain"};
    bool automatic=false;
    const auto draw=[&](Capture& frame){Draw(fixture,noGlass,unused,frame,true,automatic);};
    fixture.api.ApplyPostProcessSettings(base);
    for(int i=0;i<12;++i)draw(drain);
    const auto capture=[&](Capture& frame,const std::filesystem::path& path)
    {
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(path,&frame.display)),
            "Capture native post-process output");
    };
    const auto view=fixture.camera.CaptureView();
    const auto record=[&](const Settings& settings,Capture& frame,const std::filesystem::path& path,bool moving)
    {
        automatic=std::get<bool>(Vans::EditorAPI::FindPostProcessField(settings,"exposure.enableAutoExposure")->value);
        fixture.api.ApplyPostProcessSettings(settings);
        fixture.camera.ApplyView(view);
        // Performance upscaling has a 32-phase jitter cycle. Compare the same
        // phase after two full cycles rather than comparing different histories.
        for(int i=0;i<64;++i)draw(frame);
        if(moving)
        {
            auto target=view;target.pose.rotationDegrees.y+=3.0f;fixture.camera.ApplyView(target);draw(frame);
        }
        capture(frame,path);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ExposureReadback>(frame)),"Read native exposure state");
    };
    struct Case { const char* name;std::function<void(Settings&)> apply;bool moving=false;bool neutral=false; };
    const Case cases[]{
        {"neutral_local_exposure",[&](Settings& p){set(p,"localExposure.enable",true);set(p,"localExposure.highlightContrast",1.0f);set(p,"localExposure.shadowContrast",1.0f);set(p,"localExposure.detailStrength",1.0f);},false,true},
        {"neutral_tonal_grade",[&](Settings& p){set(p,"tonalGrading.enable",true);},false,true},
        {"zero_lens_flare",[&](Settings& p){set(p,"lensFlare.enable",true);set(p,"lensFlare.intensity",0.0f);},false,true},
        {"master_bypass",[&](Settings& p){set(p,"general.enabled",false);}},
        {"exposure",[&](Settings& p){set(p,"exposure.exposureCompensation",1.0f);}},
        {"auto_exposure",[&](Settings& p){set(p,"exposure.enableAutoExposure",true);set(p,"exposure.minOffsetStops",-3.0f);set(p,"exposure.maxOffsetStops",3.0f);set(p,"exposure.adaptationSpeedUp",20.0f);set(p,"exposure.adaptationSpeedDown",20.0f);}},
        {"color_grade",[&](Settings& p){set(p,"colorGrading.temperatureKelvin",3500.0f);set(p,"colorGrading.tint",0.15f);set(p,"colorGrading.gainR",1.2f);}},
        {"scene_linear_grade",[&](Settings& p){set(p,"colorGrading.domain",int32_t(1));set(p,"colorGrading.gammaR",1.2f);set(p,"colorGrading.offsetB",0.02f);}},
        {"tonal_grade",[&](Settings& p){set(p,"tonalGrading.enable",true);set(p,"shadows.gammaR",1.3f);set(p,"midtones.gainG",1.25f);set(p,"highlights.saturation",0.3f);}},
        {"film_curve",[&](Settings& p){set(p,"filmic.slope",0.7f);set(p,"filmic.toe",0.7f);set(p,"filmic.shoulder",0.5f);}},
        {"local_exposure_manual",[&](Settings& p){set(p,"localExposure.enable",true);set(p,"localExposure.highlightContrast",0.4f);set(p,"localExposure.shadowContrast",0.4f);set(p,"localExposure.limitStops",2.0f);}},
        {"local_exposure_auto",[&](Settings& p){set(p,"localExposure.enable",true);set(p,"localExposure.highlightContrast",0.4f);set(p,"localExposure.shadowContrast",0.4f);set(p,"exposure.enableAutoExposure",true);set(p,"exposure.minOffsetStops",-1.0f);set(p,"exposure.maxOffsetStops",1.0f);}},
        {"lens_flare_without_bloom",[&](Settings& p){set(p,"lensFlare.enable",true);set(p,"lensFlare.intensity",0.8f);set(p,"lensFlare.threshold",0.0f);set(p,"bloom.threshold",0.0f);}},
        {"bloom",[&](Settings& p){set(p,"bloom.enable",true);set(p,"bloom.threshold",0.0f);set(p,"bloom.intensity",0.8f);}},
        {"bloom_shape",[&](Settings& p){set(p,"bloom.enable",true);set(p,"bloom.threshold",0.2f);set(p,"bloom.intensity",0.8f);set(p,"bloom.shapeMode",int32_t(2));}},
        {"bloom_psf",[&](Settings& p){set(p,"bloom.enable",true);set(p,"bloom.threshold",0.0f);set(p,"bloom.intensity",0.8f);set(p,"bloom.shapeMode",int32_t(3));set(p,"bloom.psfRadius",128.0f);}},
        {"depth_of_field",[&](Settings& p){set(p,"dof.enable",true);set(p,"dof.focusDistance",1.0f);set(p,"dof.focalLengthMm",85.0f);set(p,"dof.fStop",1.4f);}},
        {"camera_lens_dof",[&](Settings& p){set(p,"dof.enable",true);set(p,"dof.useCameraLens",true);set(p,"dof.focusDistance",0.25f);set(p,"dof.fStop",1.2f);set(p,"dof.apertureRoundness",0.0f);set(p,"dof.anamorphism",2.0f);}},
        {"chromatic_aberration",[&](Settings& p){set(p,"chromaticAberration.enable",true);set(p,"chromaticAberration.edgePixels",3.0f);}},
        {"vignette",[&](Settings& p){set(p,"vignette.enable",true);set(p,"vignette.intensity",0.7f);set(p,"vignette.smoothness",0.8f);}},
        {"film_grain",[&](Settings& p){set(p,"filmGrain.enable",true);set(p,"filmGrain.intensity",0.02f);}},
        {"motion_blur",[&](Settings& p){set(p,"motionBlur.enable",true);set(p,"motionBlur.shutterAngleDegrees",180.0f);},true}
    };
    Json results=Json::array();
    for(const auto& test:cases)
    {
        Capture before{"before"},changed{test.name},restored{"restored"};
        auto setting=base;test.apply(setting);
        const auto scratch=output/"scratch.ppm";
        record(base,before,std::string_view(test.name)=="master_bypass"?output/"baseline.ppm":scratch,test.moving);
        record(setting,changed,output/(std::string(test.name)+".ppm"),test.moving);
        record(base,restored,scratch,test.moving);
        for(int i=0;i<3;++i)draw(drain);
        const auto difference=ReversiblePixels(before,changed,restored);
        auto timing=std::make_unique<Vans::ProfileFrame>();
        profiler.BuildFrameSnapshot(changed.profileFrame,*timing);
        Json gpu=Json::object();
        for(unsigned i=0;i<timing->eventCount;++i)
        {
            const auto& event=timing->events[i];if(!(event.flags&Vans::ProfileEventFlagGpu))continue;
            const std::string_view name=event.name;
            if(name=="Exposure" || name=="Bloom" || name=="Bloom Shape" || name=="Depth Of Field" || name=="Display PostProcess")
                gpu[std::string(name)]=(event.endUs-event.startUs)/1000.0;
        }
        results.push_back({{"effect",test.name},{"exposureStops",changed.ev},{"exposureMultiplier",changed.multiplier},{"reversiblePixels",difference},{"gpuComplete",timing->gpuStatus==Vans::VansProfileGpuStatus::Complete},{"gpuMs",gpu}});
        std::ofstream(output/"effects.json")<<Json{{"extent",{changed.display.width,changed.display.height}},{"cases",results}}.dump(2)<<'\n';
        Check(std::isfinite(changed.ev) && std::isfinite(changed.multiplier) && changed.multiplier>0,"Exposure state must be finite");
        if(std::string_view(test.name)=="auto_exposure")Check(changed.ev>=-3.01f && changed.ev<=3.01f && std::abs(changed.ev)>0.01f,"Automatic metering did not produce a bounded gain");
        if(test.neutral)Check(difference["count"].get<unsigned>()==0,std::string("Neutral settings changed native output: ")+test.name);
        else Check(difference["count"].get<unsigned>()>=32,std::string("No reversible native output for ")+test.name);
        if(std::string_view(test.name)=="bloom_shape")Check(gpu.contains("Bloom Shape"),"Shaped Bloom did not execute its native GPU pass");
        if(std::string_view(test.name)=="bloom")Check(!gpu.contains("Bloom Shape"),"Standard Bloom executed an identity Shape pass");
    }
    fixture.api.ApplyPostProcessSettings(original);fixture.camera.ApplyView(view);
    std::cout<<"POST_PROCESS_EFFECTS_GPU_PASS cases="<<results.size()<<std::endl;
}

void Run(VansVKDevice& device, const char* project, const std::filesystem::path& output, std::string_view mode)
{
    const bool fsr = mode == "--fsr-temporal";
    const bool direct = mode == "--direct-transmission";
    const bool post4k = mode == "--post-process-4k";
    const bool native4k = mode == "--post-process-native-4k";
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto& profiler = Vans::VansProfiler::Get();
    struct RestoreState
    {
        bool time = VansTimer::IsTimePaused();
        bool capture = Vans::VansProfiler::Get().IsCaptureEnabled();
        bool pause = Vans::VansProfiler::Get().IsPaused();
        ~RestoreState()
        {
            VansTimer::SetTimePaused(time);
            Vans::VansProfiler::Get().SetCaptureEnabled(capture);
            Vans::VansProfiler::Get().SetPaused(pause);
        }
    } restore;
    struct ProfilerLifetime
    {
        VansVKDevice& device;
        ~ProfilerLifetime()
        {
            Vans::VansProfiler::Get().SetCaptureEnabled(false);
            device.WaitForDevice();
            Vans::VansGpuProfiler::Get().Destroy();
        }
    } gpuProfiler{device};
    VansTimer::SetTimePaused(true);
    VansTimer::Reset();
    FixedSceneTime source;
    auto owner = std::make_unique<VansTests::ScenePreviewFixture>(device, &source);
    auto& fixture = *owner;
    source.scene = &fixture.scene;
    fixture.Load(project, {}, true);
    auto config = fixture.project.GetProjectSettings().GetRenderRuntimeConfig();
    config.upscaler.backend = post4k ? VansUpscalerBackend::DLSS : fsr ? VansUpscalerBackend::FSR : VansUpscalerBackend::Off;
    config.upscaler.quality = post4k ? VansUpscaleQualityMode::Performance : fsr ? VansUpscaleQualityMode::Quality : VansUpscaleQualityMode::NativeAA;
    config.upscaler.fsrDebugView = false;
    config.output = (post4k || native4k) ? VansRenderOutputConfig{3840,2160} : fsr ? VansRenderOutputConfig{FsrInitialExtent.width, FsrInitialExtent.height} :
        VansRenderOutputConfig{Width, Height};
    if (direct)
        config.transparency.enabled = false;
    const auto settings = ApplyRenderSettings(device, &fixture.renderer, config);
    Check(settings.accepted && settings.effective.backend == config.upscaler.backend &&
        settings.effective.quality == config.upscaler.quality &&
        device.GetConfiguredFramesInFlight() == 2 && device.GetTransparencyConfig().enabled == !direct,
        "Expected the requested upscaler, two frame slots and transparency topology");
    if (fsr)
        Check(settings.outputExtent == FsrInitialExtent && settings.renderExtent.width < FsrInitialExtent.width &&
            settings.renderExtent.height < FsrInitialExtent.height, "Expected real FSR Quality at the initial output extent");
    else if(post4k)
        Check(settings.outputExtent==VansExtent2D{3840,2160} && settings.renderExtent==VansExtent2D{1920,1080},"Expected real DLSS Performance at 4K");
    else if(native4k)
        Check(settings.outputExtent==VansExtent2D{3840,2160} && settings.renderExtent==settings.outputExtent,"Expected native 4K");
    else
        Check(settings.renderExtent == VansExtent2D{Width, Height}, "Expected equal render and display extents for NativeAA");
    fixture.camera.DetachTransformPreservingPose();
    auto view = fixture.camera.CaptureView();
    // First pose of the checked-in DemoHall2WindowCloseMotionRoute fixture.
    view.pose.position = {496, 66.8f, 381.2f};
    view.pose.rotationDegrees = {8.257f, -90, 0};
    view.lens.fieldOfView = 60;
    fixture.camera.ApplyView(view);
    if(mode=="--post-process-effects" || post4k || native4k)
    {
        RunPostProcessEffects(fixture,output);
        return;
    }
    std::vector<VansRenderNode*> glass;
    for (auto* node : fixture.scene.GetTransparentRenderNodes())
    {
        if (!node || (node->m_EntityGuid != GlassEntity && node->m_ParentEntityGuid != GlassEntity))
            continue;
        const auto* shader = node->IsEnabled() && node->m_Material ?
            node->m_Material->GetPassShader(VansPass::TRANSPARENCY_CAPTURE) : nullptr;
        if (shader && (shader->m_AssetName == "TransmissionGlassCapture" ||
            shader->m_AssetName == "AssetsvilleGlassTwoSidedCapture"))
            glass.push_back(node);
    }
    Check(!glass.empty(), "The authored villa window has no enabled native capture program");
    const auto original = fixture.api.GetPostProcessSettings();
    Check(original.available, "Exposure settings are unavailable");
    auto profile = original;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.enableAutoExposure")->value) = false;
    if (!direct)
        fixture.api.ApplyPostProcessSettings(profile);
    fixture.renderer.InitializeGpuProfiler();
    profiler.SetCaptureEnabled(true);
    profiler.SetPaused(false);
    if (direct)
    {
        VerifyDirectTransmission(fixture, glass, std::get<bool>(Vans::EditorAPI::FindPostProcessField(original,"exposure.enableAutoExposure")->value));
        return;
    }
    if (fsr)
    {
        RunFsr(fixture, glass, output, config.upscaler, settings);
        fixture.api.ApplyPostProcessSettings(original);
        return;
    }
    std::vector<VansRenderProxyHandle> windowProxies;
    std::array<Capture, 5> frames{{{"glass_on"}, {"glass_off"}, {"glass_restored"}, {"auto_on"}, {"auto_restored"}}};
    const auto record = [&](Capture& frame, bool windowEnabled, bool automatic)
    {
        for (int i = 0; i < 8; ++i) Draw(fixture, glass, windowProxies, frame, windowEnabled, automatic);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
            output / (std::string(frame.name) + ".ppm"), &frame.display)), "Read final native display");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ExposureReadback>(frame)),
            "Read actual exposure state");
        Check(frame.display.width == Width && frame.display.height == Height, "Output extent changed during pairing");
        std::cout << "[GlassExposure] " << frame.name << " serial=" << frame.serial << " EV=" << frame.ev
            << " multiplier=" << frame.multiplier << " windowNodes=" << frame.publishedWindowNodes << std::endl;
    };
    record(frames[0], true, false);
    for (auto* node : glass) node->SetEnabled(false);
    record(frames[1], false, false);
    for (auto* node : glass) node->SetEnabled(true);
    record(frames[2], true, false);
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.enableAutoExposure")->value) = true;
    std::get<float>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.minOffsetStops")->value) = std::get<float>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.maxOffsetStops")->value) = -1.f;
    std::get<float>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.adaptationSpeedDown")->value) = 20.f;
    fixture.api.ApplyPostProcessSettings(profile);
    record(frames[3], true, true);
    profile = original;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.enableAutoExposure")->value) = false;
    fixture.api.ApplyPostProcessSettings(profile);
    record(frames[4], true, false);
    Capture drain{"profile_drain"};
    for (int i = 0; i < 3; ++i) Draw(fixture, glass, windowProxies, drain, true, false);

    Json stages = Json::array();
    for (const auto& frame : frames)
    {
        Vans::ProfileFrame timings;
        profiler.BuildFrameSnapshot(frame.profileFrame, timings);
        auto glassDraws = Json::array();
        unsigned exposure = 0;
        for (unsigned i = 0; i < timings.eventCount; ++i)
        {
            const auto& event = timings.events[i];
            if (!(event.flags & Vans::ProfileEventFlagGpu)) continue;
            const std::string_view name = event.name;
            if (name.rfind("RawCapture.Run", 0) == 0 && name.substr(name.size() - 6) == ".Glass")
                glassDraws.push_back(std::string(name));
            if (name == "Exposure") ++exposure;
        }
        stages.push_back({{"name", frame.name}, {"serial", frame.serial}, {"profileFrame", frame.profileFrame},
            {"publishedWindowNodes", frame.publishedWindowNodes},
            {"gpuComplete", timings.gpuStatus == Vans::VansProfileGpuStatus::Complete}, {"glassGpuScopes", glassDraws},
            {"exposureGpuScopes", exposure}, {"ev", frame.ev}, {"multiplier", frame.multiplier}});
    }
    const auto glassPixels = ReversiblePixels(frames[0], frames[1], frames[2]);
    const auto exposurePixels = ReversiblePixels(frames[2], frames[3], frames[4]);
    Json proxyIds = Json::array();
    for (const auto proxy : windowProxies) proxyIds.push_back({proxy.index, proxy.generation});
    const Json report = {{"camera", {496, 66.8f, 381.2f, 8.257f, -90, 0}}, {"renderDeltaSeconds", RenderDelta},
        {"extent", {Width, Height}}, {"framesInFlight", 2}, {"authoredWindow", GlassEntity},
        {"enabledWindowNodes", glass.size()}, {"windowProxyIndexAndGeneration", proxyIds},
        {"exposureCompensation", std::get<float>(Vans::EditorAPI::FindPostProcessField(original,"exposure.exposureCompensation")->value)}, {"stages", stages},
        {"glassDisplay", glassPixels}, {"exposureDisplay", exposurePixels}};
    std::ofstream(output / "captures.json") << report.dump(2) << '\n';
    Check(glassPixels["centerCount"].get<unsigned>() >= 64, "Reversible glass display evidence is missing");
    const float expectedEV = float(std::exp(-20.0 * RenderDelta) - 1.0);
    Check(frames[2].ev == 0 && frames[4].ev == 0 && std::abs(frames[3].ev - expectedEV) < 0.002f,
        "Exposure GPU state did not follow the auto branch");
    for (const auto& frame : frames)
        Check(std::abs(frame.multiplier - std::exp2(frame.ev + std::get<float>(Vans::EditorAPI::FindPostProcessField(original,"exposure.exposureCompensation")->value))) < 0.002f,
            "Exposure multiplier does not match the actual GPU EV");
    Check(exposurePixels["count"].get<unsigned>() >= 64, "Final display did not consume the auto-exposure change");
    fixture.api.ApplyPostProcessSettings(original);
    std::cout << "GLASS_EXPOSURE_CONSUMERS_GPU_PASS" << std::endl;
}
}

bool RunGlassExposureConsumersGpuContractTests(const char* project, const char* evidence, std::string_view mode)
{
    const auto output = std::filesystem::absolute(evidence);
    if (std::filesystem::exists(output)) return false;
    return TestMeshGeometryGpuContract(true, [&](VansGraphics::VansVKDevice& device) { Run(device, project, output, mode); },
        64, VansGraphics::VansPresentationMode::Offscreen);
}
