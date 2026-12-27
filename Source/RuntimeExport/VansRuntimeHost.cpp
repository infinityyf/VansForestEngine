#include "VansRuntimeHost.h"
#include "../Graphics/Vulkan/VansStreamlineRuntime.h"
#include "../EngineCore/RuntimeCore/VansPackageReadLease.h"

#include "../EngineCore/AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../EngineCore/AssetCore/VansAssetDatabase.h"
#include "../EngineCore/AudioCore/VansAudioMixConfig.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include "../EngineCore/PhysicsCore/VansPhysics.h"
#include "../EngineCore/PhysicsCore/VansPhysicsVehicle.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/SceneCore/VansSceneProjectContext.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../EngineCore/RenderCore/VansCamera.h"
#include "../EngineCore/RenderCore/VansGraphicsDevice.h"
#include "../EngineCore/RenderCore/VansRenderSettings.h"
#include "../EngineCore/RenderCore/UpscalingCore/VansUpscaleResolutionPolicy.h"
#include "../EngineCore/RenderCore/VansRenderSystem.h"
#include "../EngineCore/RenderCore/VansRenderProfileCapture.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RuntimeCore/VansPackageManifest.h"
#include "../EngineCore/AudioCore/VansAudioSystem.h"
#include "../EngineCore/RenderCore/VansSceneRuntimeFramePort.h"
#include "../EngineCore/RuntimeCore/VansRuntimePhaseGuard.h"
#include "../EngineCore/RuntimeCore/VansRuntimeWindow.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeUI/Public/VansUISystem.h"
#include "../EngineCore/SceneCore/VansAssetObjectBootstrapper.h"
#include "../EngineCore/SceneCore/VansPackagedResourcePlan.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "../EngineCore/ScriptCore/VansLuaFileReader.h"
#include "../EngineCore/Util/VansInputManager.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include "../EngineCore/Util/VansLog.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/VansTimer.h"

#include <algorithm>
#include <mutex>
#include <nlohmann/json.hpp>
#include "../EngineCore/ProjectSystem/Storage/VansProjectSettingsStorage.h"
#include "../EngineCore/Util/VansUserPaths.h"
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace Vans
{
namespace
{
std::mutex g_ActiveRuntimeMutex;
VansRuntimeHost* g_ActiveRuntime = nullptr;

fs::path SettingsFile()
{
	return LocalUserPath(VansProjectManager::Get().GetConfig().UserKey() + "/Config/Settings.json");
}

bool ClaimActiveRuntime(VansRuntimeHost* runtime)
{
	std::lock_guard<std::mutex> lock(g_ActiveRuntimeMutex);
	if (g_ActiveRuntime || VansProjectManager::Get().IsProjectLoaded())
		return false;
	g_ActiveRuntime = runtime;
	return true;
}

void ReleaseActiveRuntime(VansRuntimeHost* runtime)
{
	std::lock_guard<std::mutex> lock(g_ActiveRuntimeMutex);
	if (g_ActiveRuntime == runtime)
		g_ActiveRuntime = nullptr;
}

} // namespace

VansRuntimeHost::VansRuntimeHost() = default;

VansRuntimeHost::~VansRuntimeHost()
{
	Shutdown();
}

bool VansRuntimeHost::IsProjectReady() const
{
	return m_State == VansRuntimeLifecycleState::ProjectReady || IsGraphicsReady();
}

bool VansRuntimeHost::IsGraphicsReady() const
{
	return m_State == VansRuntimeLifecycleState::GraphicsReady || IsSceneReady();
}

bool VansRuntimeHost::Fail(std::string message)
{
	if (m_RenderSystem && m_RenderSystem->GetState() == VansGraphics::VansRenderSystemState::Fatal)
	{
		m_Window->RequestClose();
		message += " (terminal render failure, restart the player)";
	}
	m_LastError = std::move(message);
	return false;
}

bool VansRuntimeHost::InitializeCore()
{
	if (m_Services.IsStarted())
		return true;

	VANS_INIT_MAIN_THREAD();
	std::string error;
	VansEngine::VansAudioMixConfig audioConfig;
	if (!VansProjectManager::Get().GetAudioMixConfig(audioConfig, error))
		return Fail("Cannot read project audio configuration: " + error);
	if (!m_Services.Start(audioConfig.device, error))
		return Fail(std::move(error));

	if (!m_Services.IsAudioAvailable())
		VANS_LOG_WARN("[ForestRuntime] Audio system initialization failed; continuing without audio");

	return true;
}

void VansRuntimeHost::ReleaseGraphics(bool closeWindow)
{
	m_PauseRequested = false;
	m_ReloadRequested = false;
	if (IsSceneReady() && VansGraphics::VansTimer::IsTimePaused())
		VansEngine::VansAudioSystem::GetInstance().SetPlaybackPaused(false);
	m_Services.StopSimulation();
	VansEngine::VansPhysicsSystem::GetInstance().SetPreSimulateCallback(nullptr);
	VansGraphics::VansTimer::SetTimePaused(true);
	if (m_RenderSystem)
		m_RenderSystem->WaitForIdle();
	else if (m_Device)
		m_Device->WaitForDevice();

	// 先结束在途帧和设备工作，再释放脚本持有的界面。
	if (closeWindow && m_FrameExecutionStarted)
	{
		m_RenderSystem->ShutdownFrameExecution();
		m_FrameExecutionStarted = false;
	}
#if VANS_PROFILER_ENABLED
	// Profile capture owns Vulkan query pools. The render thread is joined and
	// the device is idle here; release them before the device is destroyed.
	if (closeWindow && m_Device)
		Vans::VansGpuProfiler::Get().Destroy();
#endif
	// 在 Lua 虚拟机仍存活时解绑界面回调。仅重载场景时保留 UI 前端。
	if (closeWindow) VansRuntime::VansUISystem::Get().Shutdown();
	m_ScriptContext.reset();
	if (m_Scene)
	{
		if (m_Scene->IsSceneReady() || m_Scene->IsSceneSwitching())
			m_Scene->UnloadScene(m_Device.get());
		if (closeWindow || !m_Scene->AreResourcesLoaded())
			m_Scene->UnloadProjectResources(m_Device.get());
		m_Scene->InjectCamera(nullptr);
		if (closeWindow) m_Scene->BindRenderThreadTransactionExecutor(nullptr);
	}
	m_Camera.reset();
	m_Rendered = false;
	if (!closeWindow)
	{
		m_State = VansRuntimeLifecycleState::GraphicsReady;
		return;
	}
	// A failed Create never installed the input callbacks.
	if (m_Window && m_Window->GetNativeWindowHandle())
		Vans::VansInputManager::Get().Shutdown();
    // 项目 Pass 的旧代际仍持有 Shader 管线引用；在 Shader owner 释放前完成退役。
    if (m_Device && !m_Device->DrainDeferredDeletesAfterDeviceIdle())
        std::terminate();
	VansGraphics::VansShaderManager::Get().Clear();
	m_Scene.reset();
	::m_Scene = nullptr;
	m_RenderSystem.reset();
	m_Device.reset();
	::m_GraphicsDevice = nullptr;
	m_Window.reset();
}

bool VansRuntimeHost::LoadPackage(const char* manifestPath)
{
	if (m_State != VansRuntimeLifecycleState::Stopped)
		return Fail("A package is already loaded by this runtime handle");
	if (!manifestPath || manifestPath[0] == '\0')
		return Fail("Package manifest path is empty");

	VansRuntimePhaseGuard packageGuard([this] {
		if (m_State == VansRuntimeLifecycleState::Starting) Shutdown();
	});
	if (!ClaimActiveRuntime(this))
		return Fail("ForestRuntime supports one active runtime handle per process");
	m_State = VansRuntimeLifecycleState::Starting;
	VansLog::Get().SetUserKey({});

	std::error_code ec;
	const auto manifest = fs::absolute(fs::path(manifestPath), ec).lexically_normal();
	if (ec)
		return Fail("Cannot resolve package manifest path");
	m_PackageReadLease = std::make_unique<VansPackageReadLease>();
	std::string leaseError;
	if (!m_PackageReadLease->Open(manifest.parent_path().parent_path(), leaseError))
		return Fail(std::move(leaseError));
	const Vans::VansPackageManifestLoadResult manifestLoad = Vans::VansPackageManifestIO::Load(manifest);
	if (!manifestLoad)
		return Fail(manifestLoad.error);
	const Vans::VansPackageManifest& packageManifest = manifestLoad.manifest;
	const std::string& scene = packageManifest.scene;
	if (const auto mountError = VansMountPackage(manifest.parent_path(), fs::u8path(packageManifest.contentArchive), m_ContentMount))
		return Fail("Cannot mount package content: " + mountError.Message());
	if (m_ContentMount.PackageIndexHash() != packageManifest.archiveIndexHash)
		return Fail("Package manifest and archive index do not match");
	const fs::path contentRoot = m_ContentMount.Root();
	const fs::path shaderArtifactEntry = fs::u8path(packageManifest.shaderArtifacts);
	const auto requireEntry = [&](const fs::path& entry, const char* description)
	{
		VansReadFileLease file;
		if (const auto openError = m_ContentMount.OpenRead(entry, file))
			return Fail(std::string(description) + ": " + entry.u8string() + " (" + openError.Message() + ")");
		return true;
	};
    if (!requireEntry("ForestProject.json", "Cannot open packaged project configuration") ||
        !requireEntry(fs::u8path(scene), "Cannot open packaged scene"))
        return false;
    auto plan = std::make_unique<VansPackagedResourcePlan>();
    std::vector<VansAssetRecord> records;
    std::string planError;
    if (!VansPackagedResourcePlanIO::Load(fs::u8path(packageManifest.resourcePlan), m_ContentMount, *plan, planError) ||
        !VansPackagedResourcePlanIO::PrepareRuntime(*plan, records, planError))
        return Fail("Cannot load packaged resource plan: " + planError);

    if (!m_ContentMount.BindContentRoot())
        return Fail("Cannot bind the package content namespace");
    fs::path shaderRoot;
    if (m_ContentMount.ResolvePath(shaderArtifactEntry, shaderRoot) ||
        !VansShaderArtifactCache::ConfigureCookedRuntime(shaderRoot))
        return Fail("Missing or invalid packaged shader manifest: " + shaderArtifactEntry.u8string());

	Vans::VansProjectManager& projectManager = Vans::VansProjectManager::Get();
	std::string engineRootError;
	if (!projectManager.ConfigureEngineRoot(contentRoot, engineRootError))
		return Fail(engineRootError);
	VansProjectOpenRequest openRequest;
	openRequest.m_ProjectRootPath = contentRoot.string();
	openRequest.m_Options.m_UpdateRecentProjects = false;
	openRequest.m_Options.m_LoadProjectSettings = true;
	openRequest.m_Options.m_AssetLoadMode = VansProjectAssetLoadMode::None;
	openRequest.m_Options.m_AssetPolicy = VansAssetOperationPolicy::ReadOnly();
	const auto opened = projectManager.OpenProject(openRequest);
	if (!opened.m_Opened)
		return Fail("Cannot open packaged project: " + opened.m_Message);
	const auto userKey = projectManager.GetConfig().UserKey();
	VansLog::Get().SetUserKey(userKey);
	m_Diagnostics = VansLog::Get().DiagnosticsDirectory();
    VansAssetObjectRepository staged;
    const auto bootstrap = VansAssetObjectBootstrapper::Publish(records, staged, {},
        projectManager.GetProjectSettings().GetNavigationSettings());
    if (!bootstrap || !projectManager.GetAssetObjectRepository().ReplaceWith(staged, planError))
        return Fail("Packaged configuration asset bootstrap failed: " + (!bootstrap ? bootstrap.errors.front() : planError));
    projectManager.SetPackagedAssetRecords(std::move(records));
	projectManager.GetSceneManager().SetCurrentScene(scene);

	m_LoadedScene = scene;
	m_ProjectRoot = projectManager.GetProjectRootPath();
	m_BinaryRoot = contentRoot.parent_path() / fs::u8path(packageManifest.binaryRoot);
	m_ResourcePlan = std::move(plan);
	m_State = VansRuntimeLifecycleState::ProjectReady;
	packageGuard.Commit();

	ProjectDefaults();
	m_SettingsFile = SettingsFile();
	m_SettingsSnapshot = {};
	if (!RestoreSettings())
	{
		VANS_LOG_WARN("[Preferences] Using project defaults, writes disabled: " << m_LastError);
		m_SettingsSnapshot = {};
	}
	m_LastError.clear();
	return true;
}

void VansRuntimeHost::ProjectDefaults()
{
	m_Requests = {};
	m_Requests.mode = VansProjectManager::Get().GetConfig().defaultWindowMode;
	m_RenderSettings = VansProjectManager::Get().GetProjectSettings().GetRenderRuntimeConfig();
	// Mailbox can replace the interpolated frame before scanout. Saved and
	// explicit presentation requests are applied after these project defaults.
	m_PresentMode = m_RenderSettings.startupResources.dlssFrameGeneration &&
		m_RenderSettings.upscaler.backend == VansGraphics::VansUpscalerBackend::DLSS
		? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
	m_RestoredGraphics = false;
	m_Rendered = false;
}

bool VansRuntimeHost::RestoreSettings()
{
	if (m_SettingsFile.empty()) return Fail("Local user directory unavailable");
	VansUserSettings saved;
	if (!VansProjectSettingsStorage::LoadUserSettings(m_SettingsFile, saved, m_SettingsSnapshot, m_LastError))
		return false;
	if (saved.mode.empty())
		saved.mode = saved.width || saved.height ? "windowed" : m_Requests.mode;
	if (!VansRuntimeWindow::ValidDisplayRequest(saved.mode, 0, saved.width, saved.height, saved.refresh))
		return Fail("Invalid stored display request");
	const auto text = [](const std::string& value) { return value.empty() ? nullptr : value.c_str(); };
	if (!SetGraphics(text(saved.upscaler), text(saved.quality), saved.outputWidth, saved.outputHeight,
		text(saved.present), saved.fps, saved.backgroundFps))
		return false;
	m_RestoredGraphics = !saved.upscaler.empty() || !saved.quality.empty() || saved.outputWidth >= 0;
	m_Requests = std::move(saved);
	VANS_LOG("[Preferences] Restored " << m_Requests.mode << " " << m_Requests.width << "x" << m_Requests.height
		<< " fps=" << m_Requests.fps << " background=" << m_Requests.backgroundFps);
	return true;
}

bool VansRuntimeHost::SaveSettings(bool reset)
{
	if (!IsProjectReady() || (reset ? IsGraphicsReady() : !m_Rendered))
		return Fail("Reset before creating the window or save after submitting a frame");
	if (m_SettingsFile.empty() || m_SettingsFile != SettingsFile())
		return Fail("Local user directory unavailable");
	if (!VansProjectSettingsStorage::SaveUserSettings(m_SettingsFile, reset ? VansUserSettings{} : m_Requests,
		m_SettingsSnapshot, m_LastError))
		return false;
	if (reset) ProjectDefaults();
	return true;
}

bool VansRuntimeHost::OpenWindow(int width, int height, const char* title)
{
	if (!IsProjectReady())
		return Fail("Runtime package is not loaded");
	if (IsGraphicsReady())
	{
		m_LastError.clear();
		return true;
	}

	if (!InitializeCore())
		return false;
	VansRuntimePhaseGuard graphicsGuard([this] { ReleaseGraphics(true); });

	m_Window = std::make_unique<Vans::VansRuntimeWindow>();
	std::string windowError;
	const bool restore = width <= 0 && height <= 0;
	if (width <= 0) width = 1280;
	if (height <= 0) height = 720;
	if (!title || !*title)
		title = VansProjectManager::Get().GetConfig().projectName.c_str();
	if (!m_Window->Create(width, height, title, windowError, true))
		return Fail(windowError);
	if (!restore)
	{
		m_Requests.mode = "windowed";
		m_Requests.width = width;
		m_Requests.height = height;
		m_Requests.refresh = 0;
	}
	// Resolve saved modes on the primary display before sampling the initial framebuffer.
	else if ((m_Requests.width || m_Requests.mode != "windowed") &&
		!m_Window->SetDisplay(m_Requests.mode, 0, m_Requests.width, m_Requests.height, m_Requests.refresh))
	{
		VANS_LOG_WARN("[Preferences] Display unavailable, retaining windowed mode");
		m_Requests.mode = "windowed";
		m_Requests.width = m_Requests.height = m_Requests.refresh = 0;
		if (!m_Window->SetDisplay("windowed", 0, 0, 0, 0))
			return Fail("Cannot restore a visible window");
	}
	auto& input = VansInputManager::Get();
	input.Initialize(m_Window->GetGLFWWindow());
	input.SetCursorContext(VansCursorContext::Standalone);
	// Keep the system pointer available until gameplay explicitly takes mouse look.
	input.SetCursorMode(VansCursorMode::Visible);

	const auto framebuffer = m_Window->GetFramebufferSize();
	m_RenderSettings.startupResources.prepareNRC = m_RenderSettings.pathTracing.RequestsNRC();
	// A loaded DLSS-G plugin intercepts Vulkan WSI even in eOff mode. Keep
	// FIFO launches on the original presentation path, including its semaphores.
	if (m_RenderSettings.startupResources.dlssFrameGeneration && m_PresentMode == VK_PRESENT_MODE_FIFO_KHR)
	{
		m_RenderSettings.startupResources.dlssFrameGeneration = false;
		VANS_LOG("[DLSS-G] FIFO startup, skipping frame generation until restart");
	}
	auto device = std::make_unique<VansGraphics::VansVKDevice>(
		VkExtent2D{static_cast<uint32_t>(framebuffer.width), static_cast<uint32_t>(framebuffer.height)}, m_Window.get(),
		VansGraphics::VansPresentationMode::Window, false, m_PresentMode, m_RenderSettings.startupResources);
	if (!device->IsInitialized())
		return Fail("Vulkan device initialization failed");
	std::string settingsError;
	device->SetRuntimeSwapchainPresentationEnabled(true);
	if (!device->ConfigureRenderSettingsForStartup(m_RenderSettings, settingsError))
	{
		if (!m_RestoredGraphics || device->HasDeviceLost()) return Fail(settingsError);
		VANS_LOG_WARN("[Preferences] Using project graphics: " << settingsError);
		const auto defaults = VansProjectManager::Get().GetProjectSettings().GetRenderRuntimeConfig();
		if (!device->ConfigureRenderSettingsForStartup(defaults, settingsError)) return Fail(settingsError);
		m_RenderSettings = defaults;
		m_Requests.upscaler.clear();
		m_Requests.quality.clear();
		m_Requests.outputWidth = m_Requests.outputHeight = -1;
		m_RestoredGraphics = false;
	}

	m_Device = std::move(device);
	::m_GraphicsDevice = m_Device.get();
	m_Scene = std::make_unique<VansGraphics::VansScene>();
	// The registry resolves optional world shadow programs before the first render pass.
	m_Scene->SetStartupResources(m_RenderSettings.startupResources);
	m_Scene->GetReflectionProbeSystem()->SetContentIO(m_Services.ContentIO());
	m_Device->SetTextureStreamingIO(m_Services.ContentIO());
	::m_Scene = m_Scene.get();
	m_RenderSystem = std::make_unique<VansGraphics::VansRenderSystem>(*m_Device, *m_Scene, true);

	::RegisterEngineShaders(m_Device->GetShaderTarget());
	if (!VansGraphics::VansSceneProjectResourceBuilder::LoadShadersFromRegistry(
			*m_Scene, Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot(),
			m_Device->GetLogicDevice()))
		return Fail("One or more required engine shaders failed to load");

	if (!m_RenderSystem->InitializeFrameExecution())
		return Fail("Render-system frame execution initialization failed");
	m_FrameExecutionStarted = true;
	m_Scene->BindRenderThreadTransactionExecutor(m_RenderSystem.get());
	const VkExtent2D outputExtent = m_Device->GetUpscalerOutputExtent();
	if (!VansRuntime::VansUISystem::Get().Initialize({outputExtent.width, outputExtent.height}))
		return Fail("Runtime UI frontend initialization failed");
	UpdateViewport();
#ifndef FOREST_SHIPPING
	auto profileOptions = VansGraphics::VansRenderProfileCaptureOptions::FromEnvironment();
	if (!profileOptions.outputDirectory.empty())
	{
		profileOptions.collectMetadata = [this]
		{
			const auto snapshot = m_Scene ? m_Scene->GetReflectionProbeSystem()->GetEditorSnapshot() : nullptr;
			nlohmann::json residency{{"available", snapshot != nullptr}};
			if (snapshot)
			{
				const auto resident = std::count_if(snapshot->results.begin(), snapshot->results.end(),
					[](const auto& probe) { return probe.valid; });
				residency.update({{"logicalProbes", snapshot->results.size()}, {"residentProbes", resident},
					{"publishedPages", snapshot->pageCount}, {"physicalPageBytes", snapshot->bytes}});
			}
			return nlohmann::json{{"reflectionResidency", std::move(residency)}};
		};
		// GPU 查询池在既有渲染线程控制点初始化；普通 Runtime 不启用自动采样。
		m_RenderSystem->InitializeGpuProfiler();
		m_ProfileCapture = std::make_unique<VansGraphics::VansRenderProfileCapture>(std::move(profileOptions));
	}
#endif
	m_State = VansRuntimeLifecycleState::GraphicsReady;
	m_LastError.clear();
	graphicsGuard.Commit();
	return true;
}

bool VansRuntimeHost::SetDisplay(const char* mode, int monitor, int width, int height, int refresh)
{
	if (!mode || !IsGraphicsReady() || !m_RenderSystem->WaitForIdle())
		return Fail("Display change requires an idle runtime window");
	if (!m_Window->SetDisplay(mode, monitor, width, height, refresh))
		return Fail("Display mode, monitor or resolution unavailable");
	m_Requests.mode = mode;
	m_Requests.width = width;
	m_Requests.height = height;
	m_Requests.refresh = refresh;
	m_Rendered = false;
	m_LastError.clear();
	UpdateViewport();
	return true;
}

bool VansRuntimeHost::SetGraphics(const char* backend, const char* quality,
	int width, int height, const char* present, int fps, int backgroundFps)
{
	using namespace VansGraphics;
	if (!IsProjectReady()) return Fail("Runtime package is not loaded");
	if (fps < -1 || fps > 1000 || backgroundFps < -1 || backgroundFps > 1000)
		return Fail("Invalid frame limit");
	auto next = m_RenderSettings;
	if (backend && !ParseUpscalerBackend(backend, next.upscaler.backend))
		return Fail("Invalid upscaler backend");
	if (quality && !ParseUpscaleQuality(quality, next.upscaler.quality))
		return Fail("Invalid upscaler quality");
	if (!quality && next.upscaler.backend == VansUpscalerBackend::Off)
		next.upscaler.quality = VansUpscaleQualityMode::NativeAA;
	if (width != -1 || height != -1)
		next.output = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
	if (!VansUpscaleResolutionPolicy::ValidateConfig(next.upscaler, m_LastError) ||
		!VansUpscaleResolutionPolicy::ValidateOutputExtent({next.output.width, next.output.height}, true, 0, m_LastError))
		return false;
	auto mode = m_PresentMode;
	if (present)
	{
		const std::string_view value(present);
		if (value == "fifo") mode = VK_PRESENT_MODE_FIFO_KHR;
		else if (value == "mailbox") mode = VK_PRESENT_MODE_MAILBOX_KHR;
		else if (value == "immediate") mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
		else return Fail("Invalid presentation mode");
	}
	if (IsGraphicsReady())
	{
		if (mode != m_PresentMode && !m_RenderSystem->WaitForIdle())
			return Fail("Presentation change requires an idle renderer");
		if (next.upscaler != m_RenderSettings.upscaler || next.output.width != m_RenderSettings.output.width ||
			next.output.height != m_RenderSettings.output.height || width == 0)
		{
			const auto result = ApplyRenderSettings(*m_Device, m_RenderSystem.get(),
				VansUpscalerSettingsChange{next.upscaler, next.output});
			if (!result.accepted) return Fail(result.error);
			VansRuntime::VansUISystem::Get().SetScreenSize(result.outputExtent.width, result.outputExtent.height);
			UpdateViewport();
		}
		if (mode != m_PresentMode)
		{
			m_Device->GetSurface().requestedPresentMode = mode;
			m_Window->RequestFramebufferResize();
		}
	}
	if (backend) m_Requests.upscaler = backend;
	if (quality) m_Requests.quality = quality;
	else if (backend && next.upscaler.backend == VansUpscalerBackend::Off) m_Requests.quality.clear();
	if (width >= 0)
	{
		m_Requests.outputWidth = width;
		m_Requests.outputHeight = height;
	}
	if (present) m_Requests.present = present;
	if (fps >= 0) m_Requests.fps = fps;
	if (backgroundFps >= 0) m_Requests.backgroundFps = backgroundFps;
	m_Rendered = false;
	m_RenderSettings = next;
	m_PresentMode = mode;
	if (backend || quality || width >= 0) m_RestoredGraphics = false;
	m_LastError.clear();
	return true;
}

void VansRuntimeHost::UpdateViewport()
{
	const auto client = VansInputManager::Get().GetWindowLogicalSize();
	VansRuntime::VansUISystem::Get().SetSceneViewport(0, 0, float(client.width), float(client.height));
}

bool VansRuntimeHost::LoadCurrentScene()
{
	EndProfileFrame();
#if VANS_PROFILER_ENABLED
	if (m_ProfileCapture) m_ProfileCapture->PrepareFrame(false, std::chrono::steady_clock::now());
#endif
	if (!IsGraphicsReady() || !m_Scene || !m_Device)
		return Fail("Runtime window/graphics are not initialized");
	if (m_LoadedScene.empty())
		return Fail("No packaged scene is loaded");
	if (!m_RenderSystem || !m_RenderSystem->WaitForIdle())
		return Fail("Render thread failed to drain before loading the runtime scene");

	Vans::VansProjectManager& projectManager = Vans::VansProjectManager::Get();
	const fs::path sceneEntry = fs::u8path(m_LoadedScene);
	const fs::path scenePath = m_ContentMount.Root() / sceneEntry;
	VansReadFileLease sceneFile;
	if (const auto sceneError = m_ContentMount.OpenRead(sceneEntry, sceneFile))
		return Fail("Cannot open packaged scene: " + sceneEntry.u8string() + " (" + sceneError.Message() + ")");
	const auto sceneProject = projectManager.CaptureSceneProjectContext();
	Vans::SceneDocumentLoadResult sceneDocumentLoad = Vans::VansSceneDocumentLoader::Load(
		sceneFile, scenePath, Vans::VansPrefabResolver::FromRepository(sceneProject.repository),
		sceneProject.Identity());
	if (!sceneDocumentLoad)
	{
		std::string message = "Cannot load packaged scene document: " + sceneEntry.u8string();
		if (!sceneDocumentLoad.diagnostics.empty() && !sceneDocumentLoad.diagnostics.front().message.empty())
			message += " (" + sceneDocumentLoad.diagnostics.front().message + ")";
		return Fail(message);
	}
	Vans::SceneDiagnostics diagnostics;
	const auto document = sceneDocumentLoad.document->CreateRuntimeSnapshot().ValidateForProject(sceneProject, diagnostics);
	if (!document)
		return Fail(diagnostics.empty() ? "Packaged scene snapshot is invalid" : diagnostics.front().message);
	for (const auto& diagnostic : diagnostics)
		VANS_LOG_WARN("[SceneDocument] " << diagnostic.propertyPointer << " " << diagnostic.message);
	if (IsSceneReady())
		ReleaseGraphics(false);
	VansRuntimePhaseGuard sceneGuard([this] { ReleaseGraphics(false); });
	if (!m_Scene->AreResourcesLoaded() &&
		!m_Scene->LoadPackagedProjectAssets(projectManager, *m_ResourcePlan, m_Device.get()))
        return Fail("Packaged project asset loading failed for scene: " + sceneEntry.u8string());

	std::string uiThemeError;
	if (!VansRuntime::VansUISystem::Get().ApplyGlobalThemeFromMemory(uiThemeError))
		return Fail("Runtime UI global theme application failed: " + uiThemeError);

	m_Camera = std::make_unique<VansGraphics::VansCamera>(m_Device.get());
	m_Scene->InjectCamera(m_Camera.get());

	m_ScriptContext = std::make_unique<VansScriptContext>([this] { m_Window->RequestClose(); });
	m_ScriptContext->VansScriptSetup();
	auto* state = m_ScriptContext->GetLuaState();
	VansSetLuaProjectBinaryRoot(state, m_BinaryRoot);
	// Standalone only. A resize invalidates the last submission until RenderFrame succeeds.
	// The VM may be in an input callback or gameplay update. Apply requests only
	// at the next frame boundary, never unload the calling VM on its own stack.
	const luaL_Reg runtimeBindings[] = {
		{"set_paused", [](lua_State* L) {
			auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
			luaL_checktype(L, 1, LUA_TBOOLEAN);
			const bool accepted = host->IsSceneReady() && !host->m_ReloadRequested;
			if (accepted) host->m_PauseRequested = lua_toboolean(L, 1) != 0;
			lua_pushboolean(L, accepted);
			return 1;
		}},
		{"reload_scene", [](lua_State* L) {
			auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
			if (host->IsSceneReady()) host->m_ReloadRequested = true;
			lua_pushboolean(L, host->m_ReloadRequested);
			return 1;
		}},
		{"set_display", [](lua_State* L) {
			auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
			lua_pushboolean(L, host->IsSceneReady() && host->SetDisplay(luaL_checkstring(L, 1),
				0, int(luaL_optinteger(L, 2, 0)), int(luaL_optinteger(L, 3, 0)), 0));
			return 1;
		}},
		{"set_fixed_view_sampling", [](lua_State* L) {
            auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
            luaL_checktype(L, 1, LUA_TBOOLEAN);
            host->m_Camera->SetFixedViewSampling(lua_toboolean(L, 1)!=0);
            return 0;
        }},
        {"get_graphics", [](lua_State* L) {
            auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
            const auto& settings = host->m_RenderSettings;
            const auto extent = host->m_Device->GetUpscalerOutputExtent();
            const auto framebuffer = host->m_Window->GetFramebufferSize();
            lua_pushinteger(L, extent.width);
            lua_pushinteger(L, extent.height);
            lua_pushinteger(L, host->m_RenderSystem->GetRenderWidth());
            lua_pushinteger(L, host->m_RenderSystem->GetRenderHeight());
            lua_pushinteger(L, framebuffer.width);
            lua_pushinteger(L, framebuffer.height);
            lua_pushboolean(L, settings.output.UsesWindowExtent());
            lua_pushboolean(L, settings.upscaler.backend == VansGraphics::VansUpscalerBackend::Off);
            lua_pushinteger(L, host->m_Requests.fps);
            return 9;
        }},
        {"set_texture_limit", [](lua_State* L) {
            auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
            const auto limit = luaL_checkinteger(L, 1);
            if (limit < 0 || limit > 16384) return luaL_argerror(L, 1, "Invalid texture size");
            const auto extent = host->m_Device->GetUpscalerOutputExtent();
            const float scale = float(extent.width) / (std::max)(1u, host->m_RenderSystem->GetRenderWidth());
            host->m_Scene->SetTextureDetail(static_cast<uint32_t>(limit), (std::max)(1.f, scale));
            return 0;
        }},
        {"set_graphics", [](lua_State* L) {
			auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
			lua_pushboolean(L, host->IsSceneReady() && host->SetGraphics(luaL_optstring(L, 1, nullptr),
				luaL_optstring(L, 2, nullptr), int(luaL_optinteger(L, 3, -1)), int(luaL_optinteger(L, 4, -1)),
				luaL_optstring(L, 5, nullptr), int(luaL_optinteger(L, 6, -1)), int(luaL_optinteger(L, 7, -1))));
			return 1;
		}},
		{"save_settings", [](lua_State* L) {
			auto* host = static_cast<VansRuntimeHost*>(lua_touserdata(L, lua_upvalueindex(1)));
			if (!host->m_Rendered) return 0;
			lua_pushboolean(L, host->SaveSettings(false));
			return 1;
		}},
		{nullptr, nullptr}
	};
	lua_getglobal(state, "vans");
	lua_pushlightuserdata(state, this);
	luaL_setfuncs(state, runtimeBindings, 1);
	lua_pop(state, 1);
	VANS_LOG("[ForestRuntime] Runtime script context ready");

    VansGraphics::VansPreparedSceneContent prepared;
    std::string preparationError;
    if (!m_Scene->PrepareSceneForRendering(*document, sceneProject, prepared, preparationError))
        return Fail("Scene content preparation failed: " + preparationError);
	const VansGraphics::VansSceneLoadResult sceneLoad = m_Scene->LoadSceneForRendering(
        prepared,sceneProject,m_Device.get(),VansGraphics::VansSceneLoadMode::Runtime);
	if (!sceneLoad.m_Loaded || !m_Scene->IsSceneReady())
	{
		std::string message = "Scene failed to become ready: " + sceneEntry.u8string();
		if (!sceneLoad.m_Error.empty())
			message += " (" + sceneLoad.m_Error + ")";
		return Fail(std::move(message));
	}

	m_ScriptContext->SetScene(m_Scene.get());
	std::string pluginError;
	if (!m_ScriptContext->StartRuntimePlugins(pluginError))
		return Fail("Runtime plugin initialization failed: " + pluginError);
	const VansEngine::VansPhysicsTiming& physicsTiming =
		projectManager.GetProjectSettings().GetPhysicsTiming();
	if (!VansEngine::VansPhysicsSystem::GetInstance().SetTiming(physicsTiming))
		return Fail("Project physics timing application failed");
	VansGraphics::VansTimer::SetPhysicsDeltaTime(
		static_cast<double>(physicsTiming.fixedTimeStep));
	VansEngine::VansPhysicsSystem::GetInstance().SetPreSimulateCallback(
		[scene = m_Scene.get()](float deltaTimeSeconds)
		{
			if (scene && scene->GetVehicle())
				scene->GetVehicle()->Step(deltaTimeSeconds);
		});
	m_Services.StartSimulation();
	VANS_LOG("[ForestRuntime] Runtime play simulation started");
	VansGraphics::VansTimer::Reset();
	VansGraphics::VansTimer::SetTimePaused(false);
	m_State = VansRuntimeLifecycleState::SceneReady;
	m_LastError.clear();
	sceneGuard.Commit();
	return true;
}

void VansRuntimeHost::BeginProfileFrame()
{
#if VANS_PROFILER_ENABLED
	if (!m_ProfileCapture) return;
	const bool ready = IsSceneReady() && m_Scene && m_Scene->IsSceneReady() && !m_Scene->IsSceneSwitching();
	m_ProfileCaptureFrame = m_ProfileCapture->PrepareFrame(ready, std::chrono::steady_clock::now(), m_RenderSystem.get());
	Vans::VansProfiler::Get().SetCaptureEnabled(m_ProfileCaptureFrame);
	if (ready)
	{
		Vans::VansProfiler::Get().BeginFrame();
		m_ProfileFrameOpen = true;
	}
#endif
}

void VansRuntimeHost::EndProfileFrame()
{
#if VANS_PROFILER_ENABLED
	if (!m_ProfileFrameOpen) return;
	Vans::VansProfiler::Get().EndFrame();
	m_ProfileFrameOpen = false;
	if (m_ProfileCapture && m_RenderSystem && m_ProfileCapture->FinishFrame(m_ProfileCaptureFrame, *m_RenderSystem))
		m_Window->RequestClose();
#endif
}

bool VansRuntimeHost::Tick()
{
	if (!IsProjectReady())
		return Fail("Runtime package is not loaded");

	m_LastError.clear();
	// Tick 未跟随 RenderFrame 时也要结束 CPU-only 帧；这类帧不能成为有效 GPU/FPS 样本。
	EndProfileFrame();
	auto& streamline = VansGraphics::VansStreamlineRuntime::Get();
	if (IsSceneReady() && m_RenderSystem)
		streamline.BeginSimulation(m_RenderSystem->NextFrameId().Value());
	VansRuntimePhaseGuard simulation([&streamline] { streamline.EndSimulation(); });
	if (IsGraphicsReady() && m_Window)
	{
		Vans::VansInputManager::Get().Update();
		m_Window->PollEvents(m_Requests.fps, m_Requests.backgroundFps);
		if (m_Window->ShouldClose()) return true;
	}
	if (m_ReloadRequested)
	{
		m_ReloadRequested = false;
		VANS_LOG("[ForestRuntime] Reloading current scene");
		if (!LoadCurrentScene()) return false;
	}
	if (IsSceneReady() && m_PauseRequested != VansGraphics::VansTimer::IsTimePaused())
	{
		if (m_PauseRequested) m_Services.PauseSimulation();
		else m_Services.StartSimulation();
		VansEngine::VansAudioSystem::GetInstance().SetPlaybackPaused(m_PauseRequested);
		VansGraphics::VansTimer::SetTimePaused(m_PauseRequested);
		VANS_LOG("[ForestRuntime] paused=" << m_PauseRequested << " gameTime=" << VansGraphics::VansTimer::GetFrameTime());
	}
	BeginProfileFrame();
	VANS_PROFILE_SCOPE("Runtime::Tick", Vans::ProfileCategory::Frame);
	Vans::VansJobSystem::Get().ProcessMainThreadJobs();
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::MainThread);
	// At the slowest supported 1 FPS, a normal background tick still advances gameplay.
	VansGraphics::VansTimer::Update(2.0);
	if (IsGraphicsReady() && m_Window)
	{
		if (m_Window->HasFramebufferResizeRequest()) UpdateViewport();
		Vans::VansInputManager::Get().RefreshPolledState();
		Vans::VansEventBus::Get().Flush(Vans::VansEventLane::Input);
	}
	if (IsSceneReady() && m_Scene && m_Scene->IsSceneReady())
	{
		if (!VansGraphics::VansTimer::IsTimePaused())
		{
			VansSceneRuntimeFramePort framePort(m_Scene.get(), m_ScriptContext.get());
			const VansRuntimeFramePolicy framePolicy{ true, m_Services.IsSimulationRunning(), true, true };
			const VansRuntimeFrameContext frameContext{ VansGraphics::VansTimer::GetDeltaTime() };
			VansRuntimeFrameScheduler::RunGameplay(framePort, nullptr, framePolicy, frameContext);
		}
		VansRuntime::VansUISystem::Get().Update(static_cast<float>(VansGraphics::VansTimer::GetRealDeltaTime()));
	}
	return true;
}

bool VansRuntimeHost::RenderFrame()
{
	VansRuntimePhaseGuard profileGuard([this] { EndProfileFrame(); });
	VANS_PROFILE_SCOPE("Runtime::RenderFrame", Vans::ProfileCategory::Frame);
	if (!IsGraphicsReady() || !IsSceneReady() || !m_Window || !m_Device || !m_RenderSystem || !m_Camera)
		return Fail("Runtime scene is not ready to render");

	if (ShouldClose()) return true;
	if (m_Window->HasFramebufferResizeRequest())
	{
		const auto [width, height] = m_Window->GetFramebufferSize();
		if (width <= 0 || height <= 0)
		{
			m_LastError.clear();
			return true;
		}
		if (!m_RenderSystem->RequestSurfaceResize(
			static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)))
			return Fail("Runtime surface resize failed");
		// The device stores the resolved extent. Re-evaluate a window-relative
		// request against the new surface, including the existing budget checks.
		auto output = m_Device->GetUpscalerOutputExtent();
		if (m_RenderSettings.output.UsesWindowExtent() &&
			(output.width != static_cast<uint32_t>(width) || output.height != static_cast<uint32_t>(height)))
		{
			const auto resized = VansGraphics::ApplyRenderSettings(*m_Device, m_RenderSystem.get(),
				VansGraphics::VansUpscalerSettingsChange{m_RenderSettings.upscaler, m_RenderSettings.output});
			if (!resized.accepted)
				VANS_LOG_WARN("[Preferences] Retaining previous output after resize: " << resized.error);
			output = m_Device->GetUpscalerOutputExtent();
		}
		VansRuntime::VansUISystem::Get().SetScreenSize(output.width, output.height);
		UpdateViewport();
		m_Window->ClearFramebufferResizeRequest();
	}

	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::RenderPrep);
	if (!m_RenderSystem->BeginFrame(*m_Camera))
		return Fail("Render-system frame preparation failed");
	const VansGraphics::VansRenderFrameSubmitResult submitResult = m_RenderSystem->SubmitFrame();
	if (submitResult.surfaceResizeRequired)
		m_Window->RequestFramebufferResize();
	if (!submitResult)
		return Fail("Render-system frame submission failed");
	m_Rendered = !submitResult.surfaceResizeRequired;
	m_LastError.clear();
	return true;
}

void VansRuntimeHost::Shutdown()
{
	const bool rollback = m_State == VansRuntimeLifecycleState::Starting;
	if (!rollback && !IsProjectReady()) return;
	m_State = VansRuntimeLifecycleState::Stopping;
	EndProfileFrame();
#if VANS_PROFILER_ENABLED
	if (m_ProfileCapture)
	{
		if (m_RenderSystem) m_ProfileCapture->DumpIncomplete(*m_RenderSystem, m_RenderSystem->GetState());
		m_ProfileCapture.reset();
		Vans::VansProfiler::Get().SetCaptureEnabled(false);
	}
#endif
	if (m_Window) ReleaseGraphics(true);
	m_Diagnostics.clear();
	m_LoadedScene.clear();
	m_ResourcePlan.reset();
	m_BinaryRoot.clear();
	m_ProjectRoot.clear();
	if (!rollback) m_LastError.clear();
	auto& project = VansProjectManager::Get();
	if (project.IsProjectLoaded()) project.CloseProject();
	m_Services.Shutdown();
	Vans::VansShaderArtifactCache::ResetRuntimeConfiguration();
	m_ContentMount.StopAccepting();
	m_ContentMount = {};
	m_PackageReadLease.reset();
	VansLog::Get().SetUserKey({});
	ReleaseActiveRuntime(this);
	m_State = VansRuntimeLifecycleState::Stopped;
}

bool VansRuntimeHost::ShouldClose() const
{
	return !m_Window || m_Window->ShouldClose();
}
} // namespace Vans
