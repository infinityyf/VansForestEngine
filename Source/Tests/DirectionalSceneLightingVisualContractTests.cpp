#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EngineCore/RenderCore/BRDFData/VansLight.h"
#include "../EngineCore/VansTimer.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <array>
#include <cmath>
#include <memory>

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

struct TimerPause final
{
    bool previous = VansTimer::IsTimePaused();
    TimerPause() { VansTimer::SetTimePaused(true); VansTimer::Reset(); }
    ~TimerPause() { VansTimer::SetTimePaused(previous); }
};

struct FixedPreviewFrameSource final : IVansRenderFrameSource
{
    VansScene* scene = nullptr;
    std::optional<VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(
        const VansRenderFramePreparationContext& context) override
    {
        // 此边界只固定 Main 的预览时钟；最终 packet 时钟另行逐帧验证。
        auto fixed = context;
        fixed.timing = {};
        return scene->PrepareMainThreadRenderFrame(fixed);
    }
};

class PreviewOverlay final : public IVansRenderFrameOverlay
{
    bool Record(VansGraphicsDevice& device) override
    { device.BeginUIRenderPass(); device.EndUIRenderPass(); return true; }
};

class CaptureViews final : public IVansRenderThreadTransaction
{
public:
    CaptureViews(std::filesystem::path output, Json& facts) : output(std::move(output)), facts(facts) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        // 复用已有 owner 的诊断读回，不在测试中重建布局转换或提交路径。
        std::string error;
        Check(backend.CaptureGIViews((output / "views").u8string(), error), error);
        Check(backend.CaptureSkyLighting((output / "sky").u8string(), error), error);
        auto& device = static_cast<VansVKDevice&>(backend);
        const auto& camera = device.GetCameraData();
        facts["gpuCameraFrameIndex"] = camera.frameParams.x;
        facts["gpuCameraElapsedSeconds"] = camera.frameParams.y;
        facts["jitterPhase"] = unsigned(camera.frameParams.x) & 1023u;
        facts["renderRecordingSerial"] = device.GetFrameRecordingSerial();
        facts["gpuProjectionColumns"] = Json::array();
        for (unsigned column = 0; column < 4; ++column)
        {
            const auto& value = camera.projectionMatrix[column];
            facts["gpuProjectionColumns"].push_back(Json::array({value.x, value.y, value.z, value.w}));
        }
        Check(camera.frameParams.y == 0.0f, "Directional visual GPU camera clock advanced");
        return true;
    }
private:
    std::filesystem::path output;
    Json& facts;
};

glm::vec3 Vector(const Json& value)
{
    Check(value.is_array() && value.size() == 3, "Expected three camera components");
    return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
}

Json Vector(const glm::vec3& value) { return Json::array({value.x, value.y, value.z}); }
Json Vector(const glm::vec4& value) { return Json::array({value.x, value.y, value.z, value.w}); }

Json Atmosphere(const VansAtmosphereLightingFrame& lighting)
{
    Json result = {{"preparedMainDirectionAndValidity", Vector(lighting.preparedMainLightDirectionAndValidity)},
        {"preparedMainColorAndIntensity", Vector(lighting.preparedMainLightColorAndIntensity)},
        {"celestialBodies", Json::array()}};
    for (const auto& body : lighting.celestialBodies)
        result["celestialBodies"].push_back({{"directionAndValidity", Vector(body.directionAndValidity)},
            {"topOfAtmosphereIrradiance", Vector(body.topOfAtmosphereIrradiance)},
            {"diskParameters", Vector(body.diskParameters)}});
    return result;
}

Json SourceLights(const VansLightManager& manager)
{
    Json result = Json::array();
    for (const auto& light : manager.GetDirectionLights())
        result.push_back({{"direction", Vector(light.m_Direction)}, {"color", Vector(light.m_Color)},
            {"intensity", light.m_Intensity}});
    return result;
}

Json Matrices(const VansRenderLightFrameData& frame)
{
    Json result = Json::array();
    for (const auto& light : frame.directionalLights)
    {
        Json item = Json::array();
        for (const auto& matrix : light.m_ShadowMatrix)
            for (unsigned column = 0; column < 4; ++column) item.push_back(Vector(matrix[column]));
        result.push_back(std::move(item));
    }
    return result;
}

Json FrameFacts(const VansRenderFramePacket& packet)
{
    const auto& scene = packet.Scene();
    const auto& time = packet.Timing();
    Json lights = Json::array();
    for (const auto& light : scene.light.directionalLights)
        lights.push_back({{"direction", Vector(light.m_Direction)}, {"color", Vector(light.m_Color)},
            {"intensity", light.m_Intensity}});
    return {{"time", {{"elapsedSeconds", time.elapsedSeconds}, {"deltaSeconds", time.deltaSeconds},
                {"renderDeltaSeconds", time.renderDeltaSeconds}}},
        {"windTimeSeconds", scene.wind.timeSeconds},
        {"rainVisualTimeSeconds", scene.surfaceWeather.visualTimeSeconds},
        {"autoExposure", scene.postProcess.enableAutoExposure},
        {"atmosphereLighting", Atmosphere(scene.atmosphereLighting)},
        {"sceneDirectionalLights", std::move(lights)}};
}

void WriteResult(const std::filesystem::path& output, const Json& result)
{
    std::ofstream file(output / "run.json");
    file << result.dump(2) << '\n';
    Check(bool(file), "Directional visual report write failed");
}
}

// 完整生产 Scene 的视觉验证入口；参数只改运行态，不写作者文档或烘焙资产。
bool TestDirectionalSceneLightingVisualContract(const std::string& projectRoot, const std::string& configPath)
{
    Json result;
    std::filesystem::path output;
    try
    {
        VANS_INIT_MAIN_THREAD(); VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        Json config; std::ifstream input(configPath); Check(bool(input), "Directional visual config missing"); input >> config;
        output = std::filesystem::absolute(config.at("output").get<std::string>());
        Check(!std::filesystem::exists(output), "Directional visual evidence directory must be fresh");
        std::filesystem::create_directories(output);
        result = {{"config", config}, {"scope", "Full project Scene and production render pipeline; explicit diagnostic captures, not FPS acceptance"},
            {"completedFrames", 0}, {"captures", Json::array()}, {"completed", false}};
        WriteResult(output, result);
        if (config.contains("engineRoot"))
        {
            std::string error;
            Check(Vans::VansProjectManager::Get().ConfigureEngineRoot(config.at("engineRoot"), error), error);
        }
        const unsigned width = config.at("width"), height = config.at("height");
        Check(width >= 64 && height >= 64 && width <= 4096 && height <= 4096, "Invalid directional visual window extent");
        Window window;
        Check(glfwInit() == GLFW_TRUE, "Directional visual GLFW init failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(width, height, "Forest directional lighting visual comparison", nullptr, nullptr);
        Check(window.handle != nullptr, "Directional visual window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{width, height}, &window);
        Check(device->IsInitialized(), "Directional visual GPU initialization failed");
        TimerPause pause;
        FixedPreviewFrameSource source;
        {
            // 完整 Scene 较大，遵循 Cloth 集成测试的堆上所有权，给正常帧准备调用保留线程栈。
            auto fixtureOwner = std::make_unique<VansTests::ScenePreviewFixture>(*device, &source);
            auto& fixture = *fixtureOwner;
            source.scene = &fixture.scene;
            const auto markStage = [&](const std::string& stage)
            {
                result["stage"] = stage;
                WriteResult(output, result);
                std::cout << "[DirectionalSceneVisual] stage=" << stage << std::endl;
            };
            // 在 Scene owner 析构之前保存最先发生的异常，避免清理故障掩盖验证首因。
            try
            {
            markStage("load_scene");
            fixture.Load(projectRoot, config.at("scene"), true, Vans::EditorAPI::RuntimeSceneLoadMode::Editor);
            markStage("fixed_exposure");
            auto post = fixture.api.GetPostProcessSettings();
            Check(post.available, "Directional visual post-process settings unavailable");
            std::get<bool>(Vans::EditorAPI::FindPostProcessField(post,"exposure.enableAutoExposure")->value) = false;
            std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value) = config.at("exposureCompensation").get<float>();
            fixture.api.ApplyPostProcessSettings(post);
            Check(!std::get<bool>(Vans::EditorAPI::FindPostProcessField(fixture.api.GetPostProcessSettings(),"exposure.enableAutoExposure")->value) &&
                std::get<float>(Vans::EditorAPI::FindPostProcessField(fixture.api.GetPostProcessSettings(),"exposure.exposureCompensation")->value) == std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value),
                "Directional visual fixed exposure was not applied");
            result["exposureCompensation"] = std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value);
            const auto rendering = fixture.api.GetUpscalerSettings();
            result["rendering"] = {{"backend", unsigned(rendering.effectiveBackend)}, {"quality", unsigned(rendering.effectiveQuality)},
                {"renderWidth", rendering.renderWidth}, {"renderHeight", rendering.renderHeight},
                {"outputWidth", rendering.outputWidth}, {"outputHeight", rendering.outputHeight},
                {"configuredFramesInFlight", device->GetConfiguredFramesInFlight()}, {"fallback", rendering.fallbackMessage}};
            markStage("fixed_camera");
            fixture.camera.DetachTransformPreservingPose();
            auto view = fixture.camera.CaptureView();
            const auto& camera = config.at("camera");
            view.pose.position = Vector(camera.at("position"));
            view.pose.rotationDegrees = Vector(camera.at("rotationDegrees"));
            view.lens.fieldOfView = camera.at("fieldOfView").get<float>();
            fixture.camera.ApplyView(view);
            markStage("source_lighting");
            auto lighting = fixture.api.GetLightingSettings();
            const unsigned directionalIndex = config.value("directionalIndex", 0u);
            Check(lighting.available && directionalIndex < lighting.directionalLights.size(), "Directional visual source light unavailable");
            const auto initialSources = SourceLights(*fixture.scene.GetLightManager());
            result["sourceDirectionalLights"] = initialSources;
            result["cloudSettings"] = {{"enabled", fixture.scene.GetEnvironmentSettings().volumetricClouds.enabled},
                {"density", fixture.scene.GetEnvironmentSettings().volumetricClouds.density},
                {"coverage", fixture.scene.GetEnvironmentSettings().volumetricClouds.coverage}};
            const unsigned warmup = config.value("warmupFrames", 180u), framesPerScale = config.value("framesPerScale", 180u);
            Check(warmup >= 1 && warmup <= 3600 && framesPerScale >= 1 && framesPerScale <= 3600, "Invalid directional visual frame budget");
            Json baselineAtmosphere, baselineMatrices, baselineClocks;
            unsigned completedFrames = 0;
            const auto render = [&](float scale, bool capture, const std::string& label)
            {
                VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
                // 不调用 Timer::Update，生产 packet 的真实时钟保持初值；Main wrapper 同时冻结天气。
                if (completedFrames == 0) markStage("first_frame_prepare");
                Check(fixture.renderer.BeginFrame(fixture.camera), "Directional visual frame preparation failed");
                if (completedFrames == 0) markStage("first_frame_facts");
                const auto* packet = fixture.renderer.GetOpenFrameForDiagnostics();
                Check(packet != nullptr, "Directional visual open packet unavailable");
                const auto& timing = packet->Timing();
                Check(timing.elapsedSeconds == 0 && timing.deltaSeconds == 0 && timing.renderDeltaSeconds == 0,
                    "Directional visual packet clock advanced");
                const auto facts = FrameFacts(*packet);
                const auto matrices = Matrices(packet->Scene().light);
                const Json clocks = {{"wind", facts.at("windTimeSeconds")}, {"rain", facts.at("rainVisualTimeSeconds")}};
                if (baselineAtmosphere.is_null())
                {
                    baselineAtmosphere = facts.at("atmosphereLighting"); baselineMatrices = matrices; baselineClocks = clocks;
                }
                Check(facts.at("atmosphereLighting") == baselineAtmosphere, "Directional scale modified sky/cloud source lighting");
                Check(matrices == baselineMatrices, "Directional scale modified fixed-camera CSM matrices");
                Check(clocks == baselineClocks, "Directional visual weather clock advanced");
                Check(!packet->Scene().postProcess.enableAutoExposure, "Directional visual auto exposure re-enabled");
                Check(SourceLights(*fixture.scene.GetLightManager()) == initialSources, "Directional scale modified a source light");
                const auto& effective = packet->Scene().light.directionalLights.at(directionalIndex);
                if (directionalIndex == 0)
                {
                    const float celestial = packet->Scene().atmosphereLighting.preparedMainLightColorAndIntensity.w;
                    Check(std::abs(effective.m_Intensity - celestial * scale) <= 1.e-6f * (1.f + std::abs(celestial)),
                        "Directional visual effective intensity does not match selected scale");
                }
                if (completedFrames == 0) markStage("first_frame_submit");
                const auto ticket = fixture.renderer.SubmitFrame(std::make_unique<PreviewOverlay>());
                Check(bool(ticket), "Directional visual frame submission failed");
                ++completedFrames;
                result["completedFrames"] = completedFrames;
                if (capture)
                {
                    Check(fixture.renderer.WaitForIdle(), "Directional visual capture retirement failed");
                    const auto outcome = fixture.renderer.GetFrameOutcome(ticket.frameId);
                    Check(outcome && outcome->status == VansRenderFrameStatus::PresentQueued,
                        "Directional visual capture frame was not presented");
                    const auto directory = output / label;
                    auto captureFacts = facts;
                    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(directory / "display.ppm")),
                        "Directional visual display capture failed");
                    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureViews>(directory, captureFacts)),
                        "Directional visual HDR/sky capture failed");
                    captureFacts["label"] = label; captureFacts["scale"] = scale; captureFacts["completedFrame"] = completedFrames;
                    captureFacts["exposureCompensation"] = std::get<float>(Vans::EditorAPI::FindPostProcessField(fixture.api.GetPostProcessSettings(),"exposure.exposureCompensation")->value);
                    result["captures"].push_back(std::move(captureFacts));
                    WriteResult(output, result);
                    std::cout << "[DirectionalSceneVisual] captured=" << label << " scale=" << scale
                        << " frame=" << completedFrames << std::endl;
                }
                if (completedFrames % 60 == 0)
                    std::cout << "[DirectionalSceneVisual] frame=" << completedFrames << " scale=" << scale << std::endl;
            };
            const auto apply = [&](float scale)
            {
                Check(std::isfinite(scale) && scale >= 0 && scale <= 1, "Invalid directional visual scale");
                Check(fixture.renderer.WaitForIdle(), "Directional visual stage transition retirement failed");
                lighting.directionalLights[directionalIndex].sceneDirectScale = scale;
                fixture.api.ApplyLightingSettings(lighting);
                Check(fixture.api.GetLightingSettings().directionalLights.at(directionalIndex).sceneDirectScale == scale,
                    "Directional visual scale was not applied through EngineAPI");
            };
            markStage("initial_scale");
            apply(1.0f);
            for (unsigned frame = 0; frame < warmup; ++frame) render(1.0f, false, "warmup");
            for (const auto& stage : config.at("sequence"))
            {
                const float scale = stage.at("scale").get<float>();
                const std::string label = stage.at("label");
                Check(!label.empty() && label.find_first_of("/\\:") == std::string::npos, "Invalid directional visual capture label");
                apply(scale);
                for (unsigned frame = 0; frame < framesPerScale; ++frame) render(scale, frame + 1 == framesPerScale, label);
            }
            Check(fixture.renderer.WaitForIdle(), "Directional visual final frame retirement failed");
            result["sourceAndAtmosphereInvariant"] = true;
            result["csmMatricesInvariant"] = true;
            result["fixedClocks"] = baselineClocks;
            result["completed"] = true;
            WriteResult(output, result);
            }
            catch (const std::exception& error)
            {
                result["completed"] = false; result["error"] = error.what();
                WriteResult(output, result);
                std::cerr << "DIRECTIONAL_SCENE_VISUAL_PRE_CLEANUP_FAIL stage="
                    << result.value("stage", std::string{}) << ": " << error.what() << std::endl;
                throw;
            }
        }
        std::cout << "DIRECTIONAL_SCENE_VISUAL_CAPTURE_PASS frames=" << result.at("completedFrames")
            << " captures=" << result.at("captures").size() << std::endl;
        return true;
    }
    catch (const std::exception& error)
    {
        result["completed"] = false; result["error"] = error.what();
        if (!output.empty() && std::filesystem::exists(output))
            try { WriteResult(output, result); } catch (...) {}
        std::cerr << "DIRECTIONAL_SCENE_VISUAL_CAPTURE_FAIL: " << error.what() << std::endl;
        return false;
    }
}
