#define VK_NO_PROTOTYPES
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/EditorCore/VansEditorConfiguration.h"
#include "../EngineCore/EditorCore/VansEditorTheme.h"
#include "../EngineCore/EditorCore/VansEditorWindow.h"
#include "../EngineCore/EditorCore/Windows/VansTerrainWindow.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EditorBackend/Vulkan/VansGUIVulkanBackEnd.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPass.h"
#include "../EngineCore/RenderCore/Decal/VansTerrainRvtPairSelection.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/VansTimer.h"
#include "imgui.h"
#include "imgui_internal.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_set>

namespace
{
using namespace VansGraphics;
using VansTests::Check;
using Json = nlohmann::json;

struct TerrainPreviewWindow final : INativeWindowProvider
{
    GLFWwindow* handle = nullptr;
    void* GetNativeWindowHandle() const override { return handle; }
    ~TerrainPreviewWindow()
    {
        if (handle) glfwDestroyWindow(handle);
        glfwTerminate();
    }
};

struct OnlineRvtFrame
{
    uint64_t profileFrame = 0;
    uint64_t serial = 0;
    uint64_t feedbackSerial = 0;
    uint32_t slot = 0;
    uint32_t pcgRequests = 0;
    uint32_t pcgPages = 0;
    bool feedbackUsable = false;
};

struct RvtGpuCapture
{
    explicit RvtGpuCapture(VansVKDevice& backend) : device(backend) {}
    ~RvtGpuCapture()
    {
        auto& profiler = Vans::VansProfiler::Get();
        profiler.SetCaptureEnabled(false);
        device.WaitForDevice();
        Vans::VansGpuProfiler::Get().Destroy();
        profiler.SetCaptureEnabled(previousCapture);
        profiler.SetPaused(previousPause);
    }

    VansVKDevice& device;
    bool previousCapture = Vans::VansProfiler::Get().IsCaptureEnabled();
    bool previousPause = Vans::VansProfiler::Get().IsPaused();
};

class CaptureTerrainAttachments final : public IVansRenderThreadTransaction
{
public:
    explicit CaptureTerrainAttachments(std::filesystem::path capturePath)
        : m_Path(std::move(capturePath)) {}

    bool Execute(VansGraphicsDevice& backend) override
    {
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        Check(device && device->WaitForIdle(), "Terrain attachment capture could not retire frames");
        auto* passes = VansRenderPassManager::GetInstance();
        const auto slot = device->GetFrameResourceSlot();
        const auto gbufferSlot = device->GetCurrentGBufferTargetSlot();
        struct Target
        {
            const char* name;
            VansVKImage* image;
            VkFormat format;
            unsigned bytesPerChannel;
            const char* type;
        };
        const std::array<Target, 4> targets{{
            {"DecalColor", &passes->GetDecalColor(slot), VK_FORMAT_R8G8B8A8_UNORM, 1, "uint8_unorm"},
            {"DecalNormal", &passes->GetDecalNormal(slot), VK_FORMAT_R16G16B16A16_SFLOAT, 2, "float16"},
            {"DecalRoughness", &passes->GetDecalRoughness(slot), VK_FORMAT_R8G8B8A8_UNORM, 1, "uint8_unorm"},
            {"GBuffer2", &passes->GetGbuffer2(gbufferSlot), VK_FORMAT_R32G32B32A32_SFLOAT, 4, "float32"}
        }};
        struct Readbacks
        {
            VkDevice device;
            std::array<VansVKBuffer, 4> buffers;
            ~Readbacks()
            {
                for (auto& buffer : buffers)
                    buffer.DestroyVulkanBuffer(device);
            }
        } readbacks{device->GetLogicDevice()};
        std::array<VkDeviceSize, 4> bytes{};
        std::vector<VkImageMemoryBarrier> transitions(targets.size());
        Json metadata{
            {"frameSerial", device->GetFrameRecordingSerial()},
            {"frameSlot", slot}, {"gbufferSlot", gbufferSlot},
            {"channels", 4}, {"byteOrder", "little"},
            {"rowOrder", "image texel Y increasing"}, {"attachments", Json::array()}
        };
        const auto prefix = m_Path.parent_path() / m_Path.stem();
        std::filesystem::create_directories(prefix.parent_path());
        auto& command = device->GetImmediateGraphicsCommandBuffer();
        for (size_t index = 0; index < targets.size(); ++index)
        {
            const auto& target = targets[index];
            const auto& info = target.image->GetImageCreateInfo();
            Check(info.format == target.format && info.extent.width && info.extent.height &&
                (info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0 &&
                target.image->GetImageLayout() != VK_IMAGE_LAYOUT_UNDEFINED,
                std::string("Terrain attachment cannot be captured: ") + target.name);
            bytes[index] = VkDeviceSize(info.extent.width) * info.extent.height * 4 * target.bytesPerChannel;
            auto& buffer = readbacks.buffers[index];
            Check(buffer.CreatVulkanBuffer(device->GetLogicDevice(), bytes[index], VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
                buffer.PersistentMap(), "Terrain attachment readback allocation failed");
            auto& barrier = transitions[index];
            barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.oldLayout = target.image->GetImageLayout();
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = target.image->GetImage();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            metadata["attachments"].push_back({
                {"name", target.name}, {"file", prefix.filename().string() + "_" + target.name + ".bin"},
                {"width", info.extent.width}, {"height", info.extent.height},
                {"vkFormat", static_cast<unsigned>(info.format)}, {"type", target.type},
                {"bytesPerChannel", target.bytesPerChannel}, {"bytes", bytes[index]}
            });
        }
        Check(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
            "Terrain attachment capture command begin failed");
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            {}, {}, transitions);
        for (size_t index = 0; index < targets.size(); ++index)
        {
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = targets[index].image->GetImageCreateInfo().extent;
            vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(), targets[index].image->GetImage(),
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readbacks.buffers[index].GetNativeBuffer(), 1, &copy);
            auto& barrier = transitions[index];
            barrier.newLayout = barrier.oldLayout;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, {host}, {}, transitions);
        Check(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(
            device->GetGraphicsQueue(), device->GetLogicDevice(), {command.GetVKCommandBuffer()}, {}, {},
            command.m_CommandBufferFinishSubmitFence) && command.ResetCommandBuffer(false),
            "Terrain attachment capture submission failed");
        for (size_t index = 0; index < targets.size(); ++index)
        {
            auto& buffer = readbacks.buffers[index];
            buffer.InvalidateMappedRange(0, bytes[index]);
            std::ofstream output(prefix.string() + "_" + targets[index].name + ".bin", std::ios::binary);
            output.write(static_cast<const char*>(buffer.GetMappedPtr()), static_cast<std::streamsize>(bytes[index]));
            Check(bool(output), "Terrain attachment capture write failed");
        }
        std::ofstream manifest(prefix.string() + "_attachments.json");
        manifest << metadata.dump(2);
        Check(bool(manifest), "Terrain attachment capture manifest write failed");
        return true;
    }

private:
    std::filesystem::path m_Path;
};

glm::vec3 CameraVector(const Json& value)
{
    Check(value.is_array() && value.size() == 3, "Expected a three-component Terrain RVT camera vector");
    return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
}

glm::vec2 ProbeVector(const Json& value)
{
    Check(value.is_array() && value.size() == 2, "Expected two world coordinates for the PCG mip probe");
    return {value[0].get<float>(), value[1].get<float>()};
}

void CheckTerrainRvtPairAdmission()
{
    // True GPU floor events: M0=1000, its M1 parent=480, a sibling
    // M1 region=450, and an unrelated M0=500 samples. The two M1
    // regions share M2. Their raw floor/ceil totals are M1=1480,
    // M2=930; utility must count floor events only, once per pair.
    const std::vector<VansTerrainRvtPairDemand> demand{
        {10, 20, 8000, 1000, 0}, {20, 30, 3840, 480, 1},
        {21, 30, 3600, 450, 1}, {40, 50, 4000, 500, 0}};
    const std::vector<uint32_t> coverage{999, 21};
    const auto selectedKeys = [&](size_t capacity)
    {
        std::unordered_set<uint32_t> result(coverage.begin(), coverage.end());
        for (const auto index : VansSelectTerrainRvtPairs(demand, coverage, capacity))
        {
            result.insert(demand[index].detailKey);
            result.insert(demand[index].parentKey);
        }
        return result;
    };
    const auto usefulSamples = [&](const auto& selected)
    {
        uint64_t samples = 0;
        for (const auto& pair : demand)
            if (selected.count(pair.detailKey) && selected.count(pair.parentKey))
                samples += pair.pixels;
        return samples;
    };
    // Independent exhaustive oracle for this small screen-benefit witness.
    // Static floor-count order spends two slots on500 samples; completing
    // the shared M2 parent serves480+450 samples with one new physical page.
    const std::array<uint32_t, 7> keys{999, 21, 10, 20, 30, 40, 50};
    uint64_t optimum = 0;
    for (unsigned mask = 0; mask < (1u << keys.size()); ++mask)
    {
        std::unordered_set<uint32_t> candidate;
        for (unsigned bit = 0; bit < keys.size(); ++bit)
            if (mask & (1u << bit)) candidate.insert(keys[bit]);
        if (candidate.size() <= 6 && candidate.count(999) && candidate.count(21))
            optimum = std::max(optimum, usefulSamples(candidate));
    }
    const auto constrained = selectedKeys(6);
    Check(constrained.size() <= 6 && constrained.count(30) && usefulSamples(constrained) == optimum && optimum == 1930,
        "Terrain RVT pair admission ignored marginal shared-parent GPU screen benefit");
    Check(usefulSamples(selectedKeys(7)) == 2430,
        "Terrain RVT pair admission lost GPU demand with sufficient physical capacity");
    Check(VansSelectTerrainRvtPairs({{1, 2, 8, 1, 0}}, {}, 1).empty(),
        "Terrain RVT pair admission published an orphan detail page");
    std::cout << "TERRAIN_RVT_PAIR_ADMISSION_CPU mixedMipSharedParentSamples=" << optimum
        << " constrainedSlots=" << constrained.size() << " capacity=6" << std::endl;
}
}

bool TestTerrainRvtEditorContract(const std::string& projectRoot, const std::string& configPath,
    const std::string& outputDirectory)
{
    using Vans::EditorAPI::TerrainRvtPageState;
    try
    {
        CheckTerrainRvtPairAdmission();
        VANS_INIT_MAIN_THREAD();
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        Json config;
        std::ifstream(configPath) >> config;
        const auto outputPath = [&](const char* key)
        {
            const auto value = config.value(key, std::string{});
            if (value.empty())
                return value;
            const std::filesystem::path path(value);
            return (path.is_relative() && !outputDirectory.empty()
                ? std::filesystem::path(outputDirectory) / path : path).string();
        };
        std::string error;
        if (config.contains("engineRoot"))
            Check(Vans::VansProjectManager::Get().ConfigureEngineRoot(config.at("engineRoot"), error), error);
        const unsigned width = config.at("width"), height = config.at("height");
        const auto maxFrames = config.value("maxFrames", 32u);
        const auto staticFrames = config.value("staticFrames", maxFrames);
        const auto staticWarmFrames = config.value("staticWarmFrames", maxFrames);
        Check(staticFrames <= 300, "Terrain RVT static frame count exceeds the diagnostic limit");
        Check(staticWarmFrames <= 300, "Terrain RVT warmup frame count exceeds the diagnostic limit");
        const auto minPcgRoutes = config.value("minPcgRoutes", 1u);
        const auto minSplineSources = config.value("minSplineSources", minPcgRoutes ? 1u : 0u);
        const auto minMappedMipLevels = config.value("minPcgMappedMipLevels", 0u);
        const auto maxProbeMip = config.value("maxNearestPcgMip", 31u);
        const auto requireAdjacentPcgProbeMip = config.value("requireAdjacentPcgProbeMip", false);
        const auto verifyScreenFeedback = config.value("verifyScreenFeedback", false);
        const auto verifyBasePhysicalTiles = config.value("verifyBasePhysicalTiles", false);
        const auto verifyOnlineSlots = config.value("verifyOnlineSlots", false);
        const auto levelCapture = outputPath("levelCapture");
        const auto levelCaptureDisabled = outputPath("levelCaptureDisabled");
        const auto closeCapture = outputPath("closeCapture");
        const auto closeCaptureDisabled = outputPath("closeCaptureDisabled");
        const auto levelCaptureWarmFrames = config.value("levelCaptureWarmFrames", 16u);
        const auto captureDecalAttachments = config.value("captureDecalAttachments", false);
        const bool hasCapture = !levelCapture.empty() || !levelCaptureDisabled.empty() ||
            !closeCapture.empty() || !closeCaptureDisabled.empty();
        Check(!hasCapture || (levelCaptureWarmFrames > 0 && levelCaptureWarmFrames <= 300),
            "Invalid Terrain RVT level capture warm-up count");
        Check((closeCapture.empty() && closeCaptureDisabled.empty()) || config.contains("closeCaptureCamera"),
            "Terrain RVT close capture requires closeCaptureCamera");
        std::optional<glm::vec2> pcgProbeXZ;
        if (config.contains("pcgProbeXZ"))
            pcgProbeXZ = ProbeVector(config.at("pcgProbeXZ"));
        Check(!requireAdjacentPcgProbeMip || pcgProbeXZ, "Adjacent PCG probe mips require pcgProbeXZ");
        Check(width >= 64 && height >= 64 && width <= 4096 && height <= 4096 && maxFrames > 0 && maxFrames <= 300,
            "Invalid Terrain RVT Editor fixture bounds");
        TerrainPreviewWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW init failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(width, height, "Forest Terrain RVT Editor contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Terrain RVT Editor window creation failed");
        auto device = std::make_unique<VansVKDevice>(
            VkExtent2D{width, height}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized() && !device->HasWindowPresentation(),
            "Terrain RVT Editor offscreen device creation failed");
        VansRenderRuntimeConfig onlineSettings;
        std::optional<RvtGpuCapture> onlineGpuCapture;
        if (verifyOnlineSlots)
        {
            Check(minPcgRoutes > 0, "Online RVT slots require a projected PCG route");
            onlineSettings.upscaler.backend = VansUpscalerBackend::Off;
            onlineSettings.upscaler.quality = VansUpscaleQualityMode::NativeAA;
            onlineSettings.output = {width, height};
            onlineSettings.commandRecording.framesInFlight = 1;
            const bool configured = device->ConfigureRenderSettingsForStartup(onlineSettings, error);
            Check(configured, "Could not start the online RVT scenario in NativeAA with one slot: " + error);
            onlineGpuCapture.emplace(*device);
        }
        VansTests::ScenePreviewFixture fixture(*device);
        fixture.Load(projectRoot, config.value("scene", std::string{}),
            !verifyOnlineSlots && config.value("projectRendering", true));
        const auto terrain = fixture.api.GetTerrainEditorSnapshot();
        Check(terrain.available && terrain.editable, "Terrain authoring is not ready in Edit mode: " + terrain.message);
        const auto initialSettings = fixture.api.GetTerrainSettings();
        Check(initialSettings.available, "Terrain working settings are unavailable for " + terrain.sourcePath);
        fixture.camera.DetachTransformPreservingPose();
        auto view = fixture.camera.CaptureView();
        if (config.contains("position")) view.pose.position = CameraVector(config.at("position"));
        if (config.contains("rotation")) view.pose.rotationDegrees = CameraVector(config.at("rotation"));
        fixture.camera.ApplyView(view);
        const auto readCaptureView = [&](const char* key)
        {
            auto result = view;
            if (config.contains(key))
            {
                const auto& camera = config.at(key);
                result.pose.position = CameraVector(camera.at("position"));
                result.pose.rotationDegrees = CameraVector(camera.at("rotation"));
            }
            return result;
        };
        const auto levelView = readCaptureView("levelCaptureCamera");
        const auto closeView = readCaptureView("closeCaptureCamera");

        std::string labels;
        const auto previousContext = ImGui::GetCurrentContext();
        const auto destroyContext = [previousContext](ImGuiContext* context)
        { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previousContext); };
        std::unique_ptr<ImGuiContext, decltype(destroyContext)> context(ImGui::CreateContext(), destroyContext);
        ImGui::SetCurrentContext(context.get());
        VansGraphicsGUIBackEnd gui;
        struct GuiState
        {
            VansTests::ScenePreviewFixture& fixture;
            VansGraphicsGUIBackEnd& gui;
            VansGUIBackEnd* previous = m_GUIBackEnd;
            ~GuiState()
            {
                VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
                fixture.renderer.WaitForIdle();
                fixture.api.ReleaseRuntimePreviewResources();
                fixture.device.DrainDeferredDeletesAfterDeviceIdle();
                gui.DestroyPlatformWindows();
                fixture.renderer.ExecuteRenderThreadTransaction(gui.CreateRenderThreadShutdown());
                gui.ShutdownBackEnd();
                m_GUIBackEnd = previous;
            }
        } guiState{fixture, gui};
        gui.InitBackEnd(*device, window.handle, fixture.renderer);
        m_GUIBackEnd = &gui;

        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1024, 1700};
        io.DisplayFramebufferScale = {width / 1024.0f, height / 1700.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        // End() finishes ImGui logging. Keep its output in this context instead of the OS clipboard.
        auto& platform = ImGui::GetPlatformIO();
        platform.Platform_ClipboardUserData = &labels;
        platform.Platform_SetClipboardTextFn = [](ImGuiContext* source, const char* text)
        {
            *static_cast<std::string*>(source->PlatformIO.Platform_ClipboardUserData) = text;
        };
        VansEditorConfiguration theme;
        const auto engineRoot = std::filesystem::path(fixture.project.GetPathResolver().GetEngineRoot());
        Check(VansEditorConfiguration::Load(engineRoot / "EngineAssets/Editor/EditorConfiguration.json", theme, error), error);
        VansEditorTheme::Apply(theme, 1.0f);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(gui.CreateRenderThreadInitialization()),
            "Terrain RVT Editor GUI renderer initialization failed");

        struct WindowState
        {
            bool& open;
            bool previous = open;
            ~WindowState() { open = previous; }
        } state{*VansEditorWindow::WindowOpenState(VansEditorWindowId::Terrain)};
        state.open = true;
        VansTerrainWindow terrainWindow;
        VansBaseWindowComponent& panel = terrainWindow;
        const auto draw = [&](const char* activate = nullptr) -> const std::string&
        {
            gui.BeginFrame();
            ImGui::NewFrame();
            if (activate)
            {
                auto* target = ImGui::FindWindowByName("Terrain");
                Check(target != nullptr, "Terrain window was not drawn");
                ImGui::FocusWindow(target);
                GImGui->NavWindow = target;
                GImGui->NavId = target->GetID(activate);
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = GImGui->NavId;
                GImGui->NavActivateFlags = ImGuiActivateFlags_None;
                GImGui->NavDisableHighlight = false;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            ImGui::SetNextWindowPos({16, 16}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({800, 1640}, ImGuiCond_Always);
            labels.clear();
            ImGui::LogToClipboard(0);
            panel.ShowWindow(fixture.api);
            ImGui::LogFinish();
            ImGui::Render();
            return labels;
        };
        draw();
        draw();
        auto* panelWindow = ImGui::FindWindowByName("Terrain");
        Check(panelWindow && panelWindow->Active, "Terrain window was not submitted to ImGui");
        const char* foldout = "Runtime Virtual Texture";
        const auto foldoutId = panelWindow->GetID(foldout);
        Check(labels.find(u8"运行虚拟纹理 / RVT") != std::string::npos, "Terrain RVT foldout header was not drawn. UI log: " + labels.substr(0, 400));
        Check(!panelWindow->StateStorage.GetBool(foldoutId) && labels.find(u8"启用 Terrain RVT") == std::string::npos,
            "Terrain RVT foldout must start collapsed");
        draw(foldout);
        Check(panelWindow->StateStorage.GetBool(foldoutId), "Terrain RVT foldout did not open on activation");
        Check(labels.find(u8"启用 Terrain RVT") != std::string::npos && labels.find(u8"每米纹素") != std::string::npos,
            "Terrain RVT foldout must show the actual settings controls");
        if (!initialSettings.rvtEnabled)
            draw("Enable Terrain RVT");
        Check(fixture.api.GetTerrainSettings().rvtEnabled, "Terrain RVT checkbox did not update working settings");

        VansTimer::Reset();
        VansTimer::SetTimePaused(true);
        std::ofstream cacheTrace;
        if (config.contains("cacheTrace"))
        {
            const auto path = std::filesystem::absolute(outputPath("cacheTrace"));
            std::filesystem::create_directories(path.parent_path());
            cacheTrace.open(path);
            Check(bool(cacheTrace), "Terrain RVT cache trace could not be opened");
            cacheTrace << "frame,feedbackFrame,baseRequests,pcgRequests,baseBuilt,baseEvicted,pcgEvicted,pcgMapped,baseDropped,pcgDropped\n";
        }
        std::vector<OnlineRvtFrame>* onlineFrames = nullptr;
        const auto submitFrame = [&](std::unique_ptr<IVansRenderFrameOverlay> overlay = {})
        {
            auto* profiler = onlineFrames ? &Vans::VansProfiler::Get() : nullptr;
            struct EndFrame
            {
                Vans::VansProfiler* profiler;
                ~EndFrame() { if (profiler) profiler->EndFrame(); }
            } endFrame{profiler};
            if (profiler)
                profiler->BeginFrame();
            VansTimer::Update();
            Check(fixture.renderer.BeginFrame(fixture.camera), "Terrain RVT Editor frame preparation failed");
            const auto submitted = fixture.renderer.SubmitFrame(std::move(overlay));
            Check(bool(submitted) && fixture.renderer.WaitForIdle(), "Terrain RVT Editor frame retirement failed");
            const auto outcome = fixture.renderer.GetFrameOutcome(submitted.frameId);
            Check(outcome && outcome->status == VansRenderFrameStatus::SubmittedWithoutPresent,
                "Terrain RVT Editor offscreen frame was not submitted");
            const auto snapshot = fixture.api.GetTerrainRvtDiagnostics();
            if (onlineFrames)
            {
                OnlineRvtFrame observed;
                observed.profileFrame = profiler->GetActiveFrameIndex();
                // WaitForIdle above leaves this frame's backend state stable until the next submission.
                observed.serial = device->GetFrameRecordingSerial();
                observed.slot = device->GetFrameResourceSlot();
                Check(observed.serial != 0, "The retired RVT frame has no backend serial");
                observed.feedbackSerial = snapshot.feedbackFrame;
                observed.pcgRequests = snapshot.feedbackPcgRequests;
                observed.pcgPages = snapshot.decalRoutedPages;
                observed.feedbackUsable = snapshot.effective && snapshot.baseResidentPages &&
                    snapshot.routedSplineDecals >= minSplineSources && snapshot.decalRoutedPages >= minPcgRoutes &&
                    snapshot.feedbackPcgRequests && !snapshot.feedbackBaseDropped && !snapshot.feedbackPcgDropped;
                onlineFrames->push_back(observed);
            }
            if (cacheTrace)
                cacheTrace << snapshot.frameIndex << ',' << snapshot.feedbackFrame << ','
                    << snapshot.feedbackBaseRequests << ',' << snapshot.feedbackPcgRequests << ','
                    << snapshot.built << ',' << snapshot.evicted << ',' << snapshot.decalEvicted << ','
                    << snapshot.decalRoutedPages << ',' << snapshot.feedbackBaseDropped << ','
                    << snapshot.feedbackPcgDropped << '\n';
            return snapshot;
        };
        auto diagnostics = submitFrame();
        const auto splineSources = diagnostics.routedSplineDecals;
        Check(diagnostics.effective && splineSources >= minSplineSources &&
            diagnostics.decalRoutedPages == 0,
            "Terrain RVT must own projected spline sources before any decal page is available");
        const auto mappedMipLevels = [](const auto& frame)
        {
            std::array<bool, 32> levels{};
            for (const auto& page : frame.decalPages)
                if (page.mapped && page.mip < levels.size())
                    levels[page.mip] = true;
            return static_cast<unsigned>(std::count(levels.begin(), levels.end(), true));
        };
        const auto probeMipLevels = [](const auto& frame, glm::vec2 worldXZ)
        {
            std::array<bool, 32> levels{};
            if (frame.worldSize <= 0.0f)
                return levels;
            const glm::vec2 uv = worldXZ / frame.worldSize + glm::vec2(0.5f);
            if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
                return levels;
            for (const auto& page : frame.decalPages)
            {
                if (!page.mapped || page.mip >= levels.size())
                    continue;
                const auto axis = frame.decalBasePagesPerAxis >> page.mip;
                if (axis && std::min(axis - 1u, static_cast<unsigned>(uv.x * axis)) == page.x &&
                    std::min(axis - 1u, static_cast<unsigned>(uv.y * axis)) == page.z)
                    levels[page.mip] = true;
            }
            return levels;
        };
        const auto probeMip = [&](const auto& frame)
        {
            if (!pcgProbeXZ)
                return 32u;
            const auto levels = probeMipLevels(frame, *pcgProbeXZ);
            return static_cast<unsigned>(std::find(levels.begin(), levels.end(), true) - levels.begin());
        };
        const auto adjacentProbeMip = [&](const auto& frame)
        {
            if (!pcgProbeXZ)
                return false;
            const auto levels = probeMipLevels(frame, *pcgProbeXZ);
            const auto first = std::find(levels.begin(), levels.end(), true);
            return first < levels.end() - 1 && *(first + 1);
        };
        const auto readyForInspection = [&](const auto& frame)
        {
            return frame.baseResidentPages && frame.decalRoutedPages >= minPcgRoutes &&
                mappedMipLevels(frame) >= minMappedMipLevels && (!pcgProbeXZ || probeMip(frame) <= maxProbeMip) &&
                (!requireAdjacentPcgProbeMip || adjacentProbeMip(frame));
        };
        for (unsigned frame = 1; frame < maxFrames; ++frame)
        {
            if (readyForInspection(diagnostics))
                break;
            diagnostics = submitFrame();
        }
        const auto dumpProbeDiagnostics = [&](const auto& sample, const char* stage)
        {
            if (!pcgProbeXZ || sample.worldSize <= 0.0f)
                return;
            const auto levels = probeMipLevels(sample, *pcgProbeXZ);
            std::string mappedMask;
            for (const bool mapped : levels)
                mappedMask += mapped ? '1' : '0';
            std::cout << "TERRAIN_RVT_PROBE_DIAGNOSTIC stage=" << stage << " frame=" << sample.frameIndex
                << " feedbackFrame=" << sample.feedbackFrame << " worldXZ="
                << pcgProbeXZ->x << ',' << pcgProbeXZ->y << " baseAxis=" << sample.decalBasePagesPerAxis
                << " mappedMipMaskM0First=" << mappedMask << std::endl;
            const glm::vec2 uv = *pcgProbeXZ / sample.worldSize + glm::vec2(0.5f);
            for (const auto& page : sample.decalPages)
            {
                if (page.mip >= levels.size())
                    continue;
                const auto axis = sample.decalBasePagesPerAxis >> page.mip;
                if (!axis || uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f ||
                    std::min(axis - 1u, static_cast<unsigned>(uv.x * axis)) != page.x ||
                    std::min(axis - 1u, static_cast<unsigned>(uv.y * axis)) != page.z)
                    continue;
                const char* stateName = page.state == TerrainRvtPageState::Ready ? "Ready" :
                    page.state == TerrainRvtPageState::Queued ? "Queued" : "Absent";
                std::cout << "TERRAIN_RVT_PROBE_PAGE mip=" << page.mip << " x=" << page.x << " z=" << page.z
                    << " requested=" << page.requested << " mapped=" << page.mapped << " state=" << stateName
                    << " slot=" << page.physicalSlot << " demandPixels=" << page.demandPixels << std::endl;
            }
        };
        if (!readyForInspection(diagnostics))
            dumpProbeDiagnostics(diagnostics, "initial");
        Check(diagnostics.available && diagnostics.requested && diagnostics.effective && diagnostics.frameIndex &&
            readyForInspection(diagnostics) && diagnostics.routedSplineDecals == splineSources,
            "Terrain RVT Editor fixture did not reach the required residency or mip mapping: Base=" +
                std::to_string(diagnostics.baseResidentPages) + " PCG=" + std::to_string(diagnostics.decalRoutedPages) +
                " mipLevels=" + std::to_string(mappedMipLevels(diagnostics)) + " probeMip=" + std::to_string(probeMip(diagnostics)) +
                " adjacentProbeMip=" + std::to_string(adjacentProbeMip(diagnostics)));
        Check(diagnostics.feedbackFrame > 0 && (!minPcgRoutes || diagnostics.feedbackPcgRequests > 0) &&
            diagnostics.feedbackBaseDropped == 0 && diagnostics.feedbackPcgDropped == 0,
            "Terrain RVT feedback was not consumed or its request table overflowed");
        std::cout << "TERRAIN_RVT_FEEDBACK readbackFrame=" << diagnostics.feedbackFrame
            << " baseRequests=" << diagnostics.feedbackBaseRequests
            << " pcgRequests=" << diagnostics.feedbackPcgRequests
            << " dropped=" << diagnostics.feedbackBaseDropped + diagnostics.feedbackPcgDropped << std::endl;

        const auto drewPreview = [](const Vans::EditorAPI::RenderTexturePreview& image)
        {
            for (const auto* list : ImGui::GetDrawData()->CmdLists)
                for (const auto& command : list->CmdBuffer)
                    if (command.ElemCount != 0 && command.GetTexID() == image.texture)
                        return true;
            return false;
        };
        const auto drawPreview = [&](const char* key, const char* activate = nullptr)
        {
            Vans::EditorAPI::RenderTexturePreview image;
            for (unsigned frame = 0; frame < maxFrames; ++frame)
            {
                draw(activate);
                activate = nullptr;
                const auto registered = fixture.api.QueryRegisteredRenderTexturePreviews();
                const auto preview = std::find_if(registered.begin(), registered.end(), [key](const auto& value)
                {
                    return value.resourceKey == key;
                });
                if (preview != registered.end() && preview->texture && preview->width && preview->height)
                {
                    image = *preview;
                    break;
                }
                submitFrame();
            }
            Check(image.texture, std::string("Terrain RVT panel did not request the GPU image ") + key);
            Check(drewPreview(image), std::string("Terrain RVT panel did not draw the GPU image ") + key);

            auto overlay = gui.CaptureDrawData(ImGui::GetDrawData());
            Check(bool(overlay), "Terrain RVT panel GUI overlay capture failed");
            submitFrame(std::move(overlay));
            const auto resolved = fixture.api.QueryRegisteredRenderTexturePreviews();
            const auto recorded = std::find_if(resolved.begin(), resolved.end(), [&](const auto& value)
            {
                return value.registration == image.registration;
            });
            Check(recorded != resolved.end() && recorded->status == "valid (direct)" &&
                recorded->frameSerial > image.frameSerial &&
                (!onlineFrames || recorded->frameSerial == onlineFrames->back().serial),
                std::string("Terrain RVT GUI overlay did not bind the current GPU image ") + key +
                (recorded == resolved.end() ? " (retired)" : " (" + recorded->status + ")"));
            return image;
        };
        draw();
        Check(labels.find(u8"请求 On  |  生效 On") != std::string::npos &&
            labels.find(u8"帧 " + std::to_string(diagnostics.frameIndex) + u8"  |  Base 驻留 " +
                std::to_string(diagnostics.baseResidentPages)) != std::string::npos &&
            labels.find(u8"RVT 接管的 PCG 样条 " + std::to_string(splineSources)) != std::string::npos &&
            labels.find(u8"PCG 驻留 " + std::to_string(diagnostics.decalResidentPages) + " / " +
                std::to_string(diagnostics.decalCapacity) + u8"  |  已映射 " +
                std::to_string(diagnostics.decalRoutedPages)) != std::string::npos &&
            labels.find(u8"Mip 映射页") != std::string::npos &&
            labels.find(u8"物理缓存纹理") != std::string::npos,
            "Terrain RVT panel did not show the accepted frame counters");

        const auto baseImage = drawPreview("terrain.rvt.baseColor");
        Check(baseImage.width == baseImage.height, "Terrain RVT Base preview must show a square physical array layer");
        if (verifyBasePhysicalTiles)
        {
            draw("Show Base physical tiles");
            const auto registered = fixture.api.QueryRegisteredRenderTexturePreviews();
            const auto visibleTile = [&](const auto& value)
            {
                return value.resourceKey == "terrain.rvt.baseColor" && value.texture &&
                    value.width == baseImage.width && value.height == baseImage.height && drewPreview(value);
            };
            const auto visibleTiles = std::count_if(registered.begin(), registered.end(), visibleTile);
            Check(visibleTiles >= 4, "Terrain RVT physical gallery did not draw a row of GPU array layers");
            auto overlay = gui.CaptureDrawData(ImGui::GetDrawData());
            Check(bool(overlay), "Terrain RVT physical gallery overlay capture failed");
            submitFrame(std::move(overlay));
            const auto resolved = fixture.api.QueryRegisteredRenderTexturePreviews();
            const auto directTiles = std::count_if(resolved.begin(), resolved.end(), [&](const auto& value)
            {
                return value.resourceKey == "terrain.rvt.baseColor" && value.status == "valid (direct)";
            });
            Check(directTiles >= 4, "Terrain RVT physical gallery did not bind multiple direct GPU array layers");
            std::cout << "TERRAIN_RVT_BASE_GALLERY directTiles=" << directTiles << std::endl;
            draw("Show Base physical tiles");
        }
        if (verifyScreenFeedback)
        {
            const auto feedback = drawPreview("terrain.rvt.feedback", "Screen mip and tile feedback");
            if (config.contains("expectedFeedbackSize"))
            {
                const auto& extent = config.at("expectedFeedbackSize");
                Check(feedback.width == extent.at(0).get<unsigned>() && feedback.height == extent.at(1).get<unsigned>(),
                    "Terrain RVT screen feedback has an unexpected resolution");
            }
            std::cout << "TERRAIN_RVT_SCREEN_FEEDBACK texture=" << feedback.width << 'x' << feedback.height << std::endl;
            draw("Screen mip and tile feedback");
        }
        if (verifyOnlineSlots)
        {
            fixture.renderer.InitializeGpuProfiler();
            Vans::VansProfiler::Get().SetCaptureEnabled(true);
            Vans::VansProfiler::Get().SetPaused(false);
            constexpr std::array<unsigned, 4> slotSequence{1, 2, 1, 2};
            for (std::size_t phase = 0; phase < slotSequence.size(); ++phase)
            {
                const unsigned slotCount = slotSequence[phase];
                if (phase != 0)
                {
                    onlineSettings.commandRecording.framesInFlight = slotCount;
                    const auto applied = ApplyRenderSettings(*device, &fixture.renderer, onlineSettings.commandRecording);
                    Check(applied.accepted, "Could not apply online RVT frame slot count: " + applied.error);
                }
                const auto backend = device->GetUpscalerDiagnostics();
                Check(device->GetConfiguredFramesInFlight() == slotCount &&
                    backend.effective.backend == VansUpscalerBackend::Off &&
                    backend.effective.quality == VansUpscaleQualityMode::NativeAA &&
                    backend.renderExtent == VansExtent2D{width, height},
                    "Online RVT frame slot change did not retain NativeAA and the fixture extent");

                std::vector<OnlineRvtFrame> frames;
                onlineFrames = &frames;
                const unsigned expectedSlots = (1u << slotCount) - 1u;
                const auto feedbackBySlot = [&]
                {
                    std::array<const OnlineRvtFrame*, 2> feedback{};
                    for (const auto& consumer : frames)
                    {
                        if (!consumer.feedbackUsable)
                            continue;
                        const auto producer = std::find_if(frames.begin(), frames.end(), [&](const auto& frame) {
                            return frame.serial == consumer.feedbackSerial;
                        });
                        if (producer != frames.end() && producer->slot < slotCount)
                            feedback[producer->slot] = &consumer;
                    }
                    return feedback;
                };
                for (unsigned frame = 0; frame < maxFrames; ++frame)
                {
                    submitFrame();
                    const auto feedback = feedbackBySlot();
                    if (std::all_of(feedback.begin(), feedback.begin() + slotCount,
                        [](const auto* reading) { return reading != nullptr; }))
                        break;
                }

                // Publish the browser snapshot after the warm-up frames allocate the slot images.
                fixture.api.QueryAvailableRenderTextures({});
                submitFrame();
                const auto sources = fixture.api.QueryAvailableRenderTextures({});
                const auto feedbackPreview = std::find_if(sources.begin(), sources.end(), [](const auto& source) {
                    return source.resourceKey == "terrain.rvt.feedback";
                });
                Check(feedbackPreview != sources.end() && feedbackPreview->frameSlots == slotCount,
                    "RVT feedback preview did not publish the active frame slot count");
                const auto checkPreviews = [&](const char* resource, const char* control)
                {
                    unsigned previewSlots = 0;
                    for (unsigned attempt = 0; attempt < 2 * slotCount && previewSlots != expectedSlots; ++attempt)
                    {
                        drawPreview(resource, attempt == 0 ? control : nullptr);
                        const auto& frame = frames.back();
                        Check(frame.slot < slotCount, "RVT preview recorded on an inactive frame slot");
                        previewSlots |= 1u << frame.slot;
                        std::cout << "TERRAIN_RVT_ONLINE_PREVIEW phase=" << phase << " slot=" << frame.slot
                            << " serial=" << frame.serial << " key=" << resource << std::endl;
                    }
                    Check(previewSlots == expectedSlots, std::string("RVT preview did not bind on every active slot: ") + resource);
                    draw(control);
                };
                checkPreviews("terrain.rvt.feedback", "Screen mip and tile feedback");
                checkPreviews("terrain.rvt.pcgAtlas", "Inspect PCG decal cache");
                for (unsigned frame = 0; frame < 3; ++frame)
                    submitFrame();
                onlineFrames = nullptr;

                Check(device->GetEffectiveFramesInFlight() == slotCount, "RVT work recorded with a different effective slot count");
                const auto feedback = feedbackBySlot();
                unsigned crowdSlots = 0;
                auto timings = std::make_unique<Vans::ProfileFrame>();
                for (const auto& frame : frames)
                {
                    Check(frame.slot < slotCount, "RVT submitted an inactive slot");
                    if (crowdSlots & (1u << frame.slot))
                        continue;
                    Vans::VansProfiler::Get().BuildFrameSnapshot(frame.profileFrame, *timings);
                    if (timings->gpuStatus != Vans::VansProfileGpuStatus::Complete)
                        continue;
                    const auto hasScope = [&](const char* name) {
                        return std::any_of(timings->events.begin(), timings->events.begin() + timings->eventCount,
                            [name](const auto& event) {
                                return (event.flags & Vans::ProfileEventFlagGpu) && std::string_view(event.name) == name;
                            });
                    };
                    if (hasScope("Terrain RVT Feedback") && hasScope("Crowd Cull and Pose") && hasScope("Crowd GBuffer"))
                    {
                        crowdSlots |= 1u << frame.slot;
                        std::cout << "TERRAIN_RVT_ONLINE_GPU_SCOPES phase=" << phase << " slot=" << frame.slot
                            << " serial=" << frame.serial << " rvtFeedback=1 crowdPrepare=1 crowdGBuffer=1" << std::endl;
                    }
                }
                for (unsigned slot = 0; slot < slotCount; ++slot)
                {
                    Check(feedback[slot], "RVT never consumed live feedback from slot " + std::to_string(slot) +
                        " in phase " + std::to_string(phase));
                    std::cout << "TERRAIN_RVT_ONLINE_FEEDBACK phase=" << phase << " slot=" << slot
                        << " sourceSerial=" << feedback[slot]->feedbackSerial << " observedSerial=" << feedback[slot]->serial
                        << " pcgRequests=" << feedback[slot]->pcgRequests << " pcgMapped=" << feedback[slot]->pcgPages << std::endl;
                }
                Check(crowdSlots == expectedSlots, "Retired RVT and Crowd GPU scopes are missing on an active slot");
            }
            diagnostics = fixture.api.GetTerrainRvtDiagnostics();
            std::cout << "TERRAIN_RVT_ONLINE_SLOTS_PASS slots=1,2,1,2" << std::endl;
        }
        Vans::EditorAPI::RenderTexturePreview pcgImage;
        if (diagnostics.decalResidentPages)
        {
            pcgImage = drawPreview("terrain.rvt.pcgAtlas", "Inspect PCG decal cache");
            Check(diagnostics.decalPageExtent && diagnostics.decalAtlasColumns,
                "Terrain RVT PCG preview did not receive physical atlas layout metadata");
            const auto atlasRows = (diagnostics.decalCapacity * 6 + diagnostics.decalAtlasColumns - 1) /
                diagnostics.decalAtlasColumns;
            Check(pcgImage.width == diagnostics.decalAtlasColumns * diagnostics.decalPageExtent &&
                pcgImage.height == atlasRows * diagnostics.decalPageExtent,
                "Terrain RVT PCG preview must show the whole physical atlas");
            ImGui::SetScrollY(panelWindow, panelWindow->ScrollMax.y);
            draw();
            std::array<unsigned, 6> channelSlots;
            channelSlots.fill(diagnostics.decalCapacity);
            for (const auto* list : ImGui::GetDrawData()->CmdLists)
                for (const auto& command : list->CmdBuffer)
                {
                    if (command.GetTexID() != pcgImage.texture)
                        continue;
                    for (unsigned offset = 0; offset + 6 <= command.ElemCount; offset += 6)
                    {
                        ImVec2 minimum(1.0f, 1.0f), maximum(0.0f, 0.0f);
                        for (unsigned index = 0; index < 6; ++index)
                        {
                            const auto& uv = list->VtxBuffer[command.VtxOffset +
                                list->IdxBuffer[command.IdxOffset + offset + index]].uv;
                            minimum.x = std::min(minimum.x, uv.x);
                            minimum.y = std::min(minimum.y, uv.y);
                            maximum.x = std::max(maximum.x, uv.x);
                            maximum.y = std::max(maximum.y, uv.y);
                        }
                        const float tileWidth = (maximum.x - minimum.x) * diagnostics.decalAtlasColumns;
                        const float tileHeight = (maximum.y - minimum.y) * atlasRows;
                        if (std::abs(tileWidth - 1.0f) > 0.001f || std::abs(tileHeight - 1.0f) > 0.001f)
                            continue;
                        const unsigned x = static_cast<unsigned>(std::round(minimum.x * diagnostics.decalAtlasColumns));
                        const unsigned y = static_cast<unsigned>(std::round(minimum.y * atlasRows));
                        const unsigned tile = y * diagnostics.decalAtlasColumns + x;
                        Check(tile < diagnostics.decalCapacity * 6, "Terrain RVT PCG detail sampled atlas padding");
                        channelSlots[tile / diagnostics.decalCapacity] = tile % diagnostics.decalCapacity;
                    }
                }
            Check(channelSlots.front() < diagnostics.decalCapacity &&
                std::all_of(channelSlots.begin(), channelSlots.end(), [&](unsigned slot)
                { return slot == channelSlots.front(); }),
                "Terrain RVT PCG detail must draw all six actual channel tiles for one physical slot");
            std::cout << "TERRAIN_RVT_PCG_ATLAS grid=" << diagnostics.decalAtlasColumns << 'x' << atlasRows
                << " tileExtent=" << diagnostics.decalPageExtent << " detailChannels=" << channelSlots.size()
                << " detailSlot=" << channelSlots.front() << std::endl;
            ImGui::SetScrollY(panelWindow, 0.0f);
        }

        unsigned evictedPages = 0;
        unsigned remappedSlots = 0;
        unsigned staticEvictions = 0;
        unsigned staticRemappedSlots = 0;
        unsigned travelFrames = 0;
        if (config.contains("travelCameras"))
        {
            using PageAddress = std::array<unsigned, 3>;
            std::vector<std::optional<PageAddress>> lastMappedAddress(diagnostics.decalCapacity);
            const auto inspectPhysicalSlots = [&](const auto& frame)
            {
                Check(frame.decalCapacity == lastMappedAddress.size(), "PCG physical capacity changed during camera travel");
                std::vector<bool> occupied(frame.decalCapacity);
                for (const auto& page : frame.decalPages)
                {
                    if (page.state != TerrainRvtPageState::Ready)
                        continue;
                    const auto slot = page.physicalSlot;
                    Check(slot < occupied.size() && !occupied[slot], "Two PCG pages claim one physical slot");
                    occupied[slot] = true;
                    if (!page.mapped)
                        continue;
                    const PageAddress address{page.mip, page.x, page.z};
                    if (lastMappedAddress[slot] && *lastMappedAddress[slot] != address)
                        ++remappedSlots;
                    lastMappedAddress[slot] = address;
                }
                evictedPages += frame.decalEvicted;
            };
            for (unsigned frame = 0; frame < staticWarmFrames; ++frame)
                submitFrame();
            inspectPhysicalSlots(fixture.api.GetTerrainRvtDiagnostics());
            evictedPages = remappedSlots = 0;
            for (unsigned frame = 0; frame < staticFrames; ++frame)
                inspectPhysicalSlots(submitFrame());
            staticEvictions = evictedPages;
            staticRemappedSlots = remappedSlots;
            std::cout << "TERRAIN_RVT_STATIC_CACHE frames=" << staticFrames
                << " staticEvictions=" << staticEvictions << " staticRemappedSlots=" << staticRemappedSlots << std::endl;
            evictedPages = remappedSlots = 0;
            for (const auto& camera : config.at("travelCameras"))
            {
                view.pose.position = CameraVector(camera.at("position"));
                view.pose.rotationDegrees = CameraVector(camera.at("rotation"));
                fixture.camera.ApplyView(view);
                for (unsigned frame = 0; frame < maxFrames && (frame == 0 || !evictedPages || !remappedSlots); ++frame)
                {
                    inspectPhysicalSlots(submitFrame());
                    ++travelFrames;
                }
            }
            Check(evictedPages && remappedSlots, "Camera travel did not evict and remap a PCG physical slot");
        }

        const auto capture = [&](const Vans::VansCameraViewSnapshot& captureView, const std::string& file,
            bool enabled, bool logProbes = false, bool verifyHistoryProbe = false)
        {
            if (file.empty())
                return;
            fixture.camera.ApplyView(captureView);
            Vans::EditorAPI::TerrainRvtDiagnosticsSnapshot captureDiagnostics;
            for (unsigned frame = 0; frame < levelCaptureWarmFrames; ++frame)
                captureDiagnostics = submitFrame();
            Check(captureDiagnostics.effective == enabled && (!enabled || captureDiagnostics.baseResidentPages),
                "Terrain RVT capture camera did not reach the requested cache state");
            const auto path = std::filesystem::absolute(file);
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(path)),
                "Terrain RVT display capture failed: " + path.string());
            if (captureDecalAttachments)
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureTerrainAttachments>(path)),
                    "Terrain RVT attachment capture failed: " + path.string());
            const auto serializePages = [](const auto& source)
            {
                Json result = Json::array();
                for (const auto& page : source)
                    result.push_back({{"mip", page.mip}, {"x", page.x}, {"z", page.z},
                        {"physicalSlot", page.state == TerrainRvtPageState::Ready ? Json(page.physicalSlot) : Json(nullptr)},
                        {"state", page.state == TerrainRvtPageState::Ready ? "Ready" :
                            page.state == TerrainRvtPageState::Queued ? "Queued" : "Absent"},
                        {"requested", page.requested}, {"mapped", page.mapped},
                        {"demandPixels", page.demandPixels}, {"contributorCount", page.contributorCount}});
                return result;
            };
            Json pageEvidence{{"date", "2026-11-05"}, {"type", "native RVT request and residency snapshot"},
                {"status", "captured before history quality assertion"},
                {"scope", "PCG requested/demandPixels are actual retired GPU feedback, including unadmitted pages; mapped/physicalSlot describe the accepted cache frame."},
                {"scene", config.value("scene", std::string{})}, {"frameIndex", captureDiagnostics.frameIndex},
                {"feedbackFrame", captureDiagnostics.feedbackFrame}, {"effective", captureDiagnostics.effective},
                {"worldSize", captureDiagnostics.worldSize}, {"pcgBaseAxis", captureDiagnostics.decalBasePagesPerAxis},
                {"pcgCapacity", captureDiagnostics.decalCapacity}, {"pcgPageExtent", captureDiagnostics.decalPageExtent},
                {"pcgAtlasColumns", captureDiagnostics.decalAtlasColumns},
                {"gpuPcgRequests", captureDiagnostics.feedbackPcgRequests},
                {"gpuPcgDropped", captureDiagnostics.feedbackPcgDropped},
                {"basePages", serializePages(captureDiagnostics.pages)}, {"pcgPages", serializePages(captureDiagnostics.decalPages)}};
            auto pagePath = path;
            pagePath.replace_filename(path.stem().string() + "_rvtPages.json");
            std::ofstream pageStream(pagePath);
            pageStream << pageEvidence.dump(2);
            Check(bool(pageStream), "Terrain RVT page snapshot could not be written: " + pagePath.string());
            std::cout << "TERRAIN_RVT_LEVEL_CAPTURE " << path.string() << std::endl;
            if (logProbes && config.contains("levelCaptureProbes"))
            {
                const auto& probes = config.at("levelCaptureProbes");
                Check(probes.is_array(), "Terrain RVT level capture probes must be an array");
                for (const auto& probe : probes)
                {
                    const auto position = ProbeVector(probe);
                    const auto levels = probeMipLevels(captureDiagnostics, position);
                    std::string mips;
                    for (unsigned mip = 0; mip < levels.size(); ++mip)
                        if (levels[mip])
                            mips += (mips.empty() ? "" : ",") + std::to_string(mip);
                    std::cout << "TERRAIN_RVT_LEVEL_PROBE x=" << position.x << " z=" << position.y
                        << " mips=" << (mips.empty() ? "none" : mips) << std::endl;
                }
            }
            if (verifyHistoryProbe)
            {
                const auto levels = probeMipLevels(captureDiagnostics, *pcgProbeXZ);
                const bool targetPair = maxProbeMip < levels.size() - 1 && levels[maxProbeMip] && levels[maxProbeMip + 1];
                const bool valid = probeMip(captureDiagnostics) <= maxProbeMip &&
                    adjacentProbeMip(captureDiagnostics) && targetPair;
                std::cout << "TERRAIN_RVT_HISTORY_PROBE frame=" << captureDiagnostics.frameIndex
                    << " targetMip=" << maxProbeMip << " pairReady=" << targetPair
                    << " nearestMip=" << probeMip(captureDiagnostics) << std::endl;
                if (!valid)
                    dumpProbeDiagnostics(captureDiagnostics, "close-after-travel-and-street");
                Check(valid, "Terrain RVT close capture lost its configured GPU mip pair after camera history; evidence=" + pagePath.string());
            }
        };
        capture(levelView, levelCapture, true, true);
        capture(closeView, closeCapture, true, true, requireAdjacentPcgProbeMip && pcgProbeXZ.has_value());

        draw("Enable Terrain RVT");
        Check(!fixture.api.GetTerrainSettings().rvtEnabled, "Terrain RVT checkbox did not disable working settings");
        const auto disabled = submitFrame();
        Check(!disabled.effective && disabled.routedSplineDecals == 0 && disabled.decalRoutedPages == 0,
            "Disabling Terrain RVT must release projected spline sources back to the normal pass");
        draw();
        Check(fixture.api.QueryRegisteredRenderTexturePreviews().empty(),
            "Disabling Terrain RVT must release the physical image preview");
        capture(levelView, levelCaptureDisabled, false);
        capture(closeView, closeCaptureDisabled, false);
        if (initialSettings.rvtEnabled)
            draw("Enable Terrain RVT");
        const auto restoredSettings = fixture.api.GetTerrainSettings();
        Check(restoredSettings.rvtEnabled == initialSettings.rvtEnabled &&
            restoredSettings.rvtTexelsPerMeter == initialSettings.rvtTexelsPerMeter,
            "Terrain RVT UI contract must restore the initial working settings");
        std::cout << "TERRAIN_RVT_EDITOR_UI_PASS frame=" << diagnostics.frameIndex << " baseTexture=" << baseImage.width << "x" << baseImage.height
            << " pcgTexture=" << pcgImage.width << "x" << pcgImage.height << " splineSources=" << splineSources
            << " mipLevels=" << mappedMipLevels(diagnostics) << " probeMip=" << probeMip(diagnostics)
            << " adjacentProbeMip=" << adjacentProbeMip(diagnostics)
            << " staticEvictions=" << staticEvictions << " staticRemappedSlots=" << staticRemappedSlots
            << " travelFrames=" << travelFrames << " travelEvictions=" << evictedPages
            << " evictedPages=" << evictedPages << " remappedSlots=" << remappedSlots << std::endl;
        return true;
    }
    catch (const std::exception& error)
    { std::cerr << "TERRAIN_RVT_EDITOR_UI_FAIL: " << error.what() << std::endl; return false; }
}
