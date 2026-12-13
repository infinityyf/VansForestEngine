#include "VansRuntimeHost.h"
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
#include "../EngineCore/RenderCore/VansRenderSystem.h"
#include "../EngineCore/RenderCore/VansRenderProfileCapture.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RuntimeCore/VansPackageManifest.h"
#include "../EngineCore/RenderCore/VansSceneRuntimeFramePort.h"
#include "../EngineCore/RuntimeCore/VansRuntimePhaseGuard.h"
#include "../EngineCore/RuntimeCore/VansRuntimeWindow.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeUI/Public/VansUISystem.h"
#include "../EngineCore/SceneCore/VansAssetObjectBootstrapper.h"
#include "../EngineCore/SceneCore/VansPackagedResourcePlan.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "../EngineCore/Util/VansInputManager.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include "../EngineCore/Util/VansLog.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/VansTimer.h"

#include <algorithm>
#include <mutex>
#include <nlohmann/json.hpp>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace Vans
{
namespace
{
std::mutex g_ActiveRuntimeMutex;
VansRuntimeHost* g_ActiveRuntime = nullptr;

bool ClaimActiveRuntime(VansRuntimeHost* runtime)
{
	std::lock_guard<std::mutex> lock(g_ActiveRuntimeMutex);
	if (g_ActiveRuntime != nullptr && g_ActiveRuntime != runtime)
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

Vans::VansAssetArtifactFormat ArtifactFormatFromString(const std::string& value)
{
	if (value == "imported")
		return Vans::VansAssetArtifactFormat::Imported;
	if (value == "source")
		return Vans::VansAssetArtifactFormat::Source;
	if (value == "cooked" || value == "gaf-cooked")
		return Vans::VansAssetArtifactFormat::Cooked;
	return Vans::VansAssetArtifactFormat::None;
}

std::vector<Vans::VansAssetRecord> BuildRuntimeAssetRecords(
	const std::vector<Vans::VansPackagedAssetIndexRecord>& assetIndex)
{
	std::vector<Vans::VansAssetRecord> records;
	records.reserve(assetIndex.size());
	for (const Vans::VansPackagedAssetIndexRecord& indexRecord : assetIndex)
	{
		Vans::VansAssetGuid guid;
		if (!Vans::VansAssetGuid::TryParse(indexRecord.guid, guid))
			continue;

		Vans::VansAssetRecord record;
		record.guid = guid;
		record.type = Vans::VansAssetDatabase::ParseSerializedType(indexRecord.type);
		record.state = indexRecord.missing ? Vans::VansAssetState::Missing : Vans::VansAssetState::Discovered;
		record.sourcePath = indexRecord.sourcePath;
		record.authoringPath = indexRecord.authoringPath;
		record.artifactPath = indexRecord.artifactPath;
		record.metaPath = indexRecord.metaPath;
		record.artifactFormat = ArtifactFormatFromString(indexRecord.artifactFormat);
		if (record.sourcePath.empty() && record.artifactFormat == Vans::VansAssetArtifactFormat::Source)
			record.sourcePath = record.artifactPath;
		record.sourceHash = indexRecord.sourceHash;
		record.metaHash = indexRecord.metaHash;
		if (record.type == Vans::VansAssetType::Texture)
		{
			record.textureImport.available = true;
			record.textureImport.maxResidentDimension = indexRecord.maxResidentDimension;
		}
		records.push_back(std::move(record));
	}
	return records;
}
} // namespace

VansRuntimeHost::VansRuntimeHost() = default;

VansRuntimeHost::~VansRuntimeHost()
{
	Shutdown();
}

bool VansRuntimeHost::IsProjectReady() const
{
	switch (m_State)
	{
	case VansRuntimeLifecycleState::ProjectReady:
	case VansRuntimeLifecycleState::GraphicsReady:
	case VansRuntimeLifecycleState::SceneReady:
	case VansRuntimeLifecycleState::Running:
	case VansRuntimeLifecycleState::Quiesced:
		return true;
	default:
		return false;
	}
}

bool VansRuntimeHost::IsGraphicsReady() const
{
	return m_State == VansRuntimeLifecycleState::GraphicsReady || m_State == VansRuntimeLifecycleState::SceneReady ||
		   m_State == VansRuntimeLifecycleState::Running || m_State == VansRuntimeLifecycleState::Quiesced;
}

void VansRuntimeHost::SetError(std::string message)
{
	m_LastError = std::move(message);
}

bool VansRuntimeHost::InitializeCore()
{
	if (m_Services.IsStarted())
		return true;

	VANS_INIT_MAIN_THREAD();
	std::string error;
	VansEngine::VansAudioMixConfig audioConfig;
	if (!VansProjectManager::Get().GetAudioMixConfig(audioConfig, error))
	{
		SetError("Cannot read project audio configuration: " + error);
		return false;
	}
	if (!m_Services.Start(audioConfig.device, error))
	{
		SetError(std::move(error));
		return false;
	}

	if (!m_Services.IsAudioAvailable())
		VANS_LOG_WARN("[ForestRuntime] Audio system initialization failed; continuing without audio");

	return true;
}

void VansRuntimeHost::RollbackSceneSession()
{
	VansEngine::VansPhysicsSystem::GetInstance().SetPreSimulateCallback(nullptr);
	if (m_Services.IsSimulationRunning())
	{
		m_Services.PauseSimulation();
		m_Services.StopSimulation();
	}

	if (m_RenderSystem)
		m_RenderSystem->WaitForIdle();
	else if (m_Device)
		m_Device->WaitForDevice();

	if (m_ScriptContext)
	{
		m_ScriptContext->ShutdownLua();
		m_ScriptContext->SetScene(nullptr);
		m_ScriptContext.reset();
	}
	if (m_Scene)
	{
		if (m_Scene->IsSceneReady() || m_Scene->IsSceneSwitching())
			m_Scene->UnloadScene(m_Device.get());
		m_Scene->UnloadProjectResources(m_Device.get());
	}
	if (m_Scene)
		m_Scene->InjectCamera(nullptr);
	m_Camera.reset();
	m_State = VansRuntimeLifecycleState::GraphicsReady;
}

void VansRuntimeHost::ShutdownGraphics()
{
	// 只加载包的无窗口路径未启动 Physics，不触碰其主线程回调。
	if (m_Services.IsStarted())
		VansEngine::VansPhysicsSystem::GetInstance().SetPreSimulateCallback(nullptr);

	if (m_RenderSystem)
	{
		m_RenderSystem->WaitForIdle();
	}
	else if (m_Device)
	{
		m_Device->WaitForDevice();
	}

	// Noesis renderers are render-thread-affine and still reference the Views
	// owned by runtime UI documents. Stop frame execution while those documents
	// are intact; script teardown and scene unload may close their UI screens.
	// Joining here also makes the later pipeline-cache flush externally
	// synchronized with all render-thread child-cache users.
	if (m_RenderSystem && m_FrameExecutionStarted)
	{
		m_RenderSystem->ShutdownFrameExecution();
		m_FrameExecutionStarted = false;
	}
#if VANS_PROFILER_ENABLED
	// Profile capture owns Vulkan query pools. The render thread is joined and
	// the device is idle here; release them before the device is destroyed.
	if (m_Device)
		Vans::VansGpuProfiler::Get().Destroy();
#endif
	// With all IRenderer instances stopped, release Views and UI callbacks while
	// the Lua VM is still alive. Destroying Noesis documents after lua_close can
	// run dependency-object callbacks against an invalid scripting state.
	VansRuntime::VansUISystem::Get().Shutdown();

	if (m_ScriptContext)
	{
		m_ScriptContext->ShutdownLua();
		m_ScriptContext->SetScene(nullptr);
		m_ScriptContext.reset();
	}
	if (m_Scene)
	{
		if (m_Scene->IsSceneReady() || m_Scene->IsSceneSwitching())
			m_Scene->UnloadScene(m_Device.get());
		m_Scene->UnloadProjectResources(m_Device.get());
		m_Scene->BindRenderThreadTransactionExecutor(nullptr);
	}
	m_Camera.reset();
	if (m_Device)
		m_Device->GetPipelineCacheService().Flush(VansGraphics::VansPipelineCacheFlushReason::Manual);
	if (m_Device)
		m_Device->GetPipelineCacheService().Flush(VansGraphics::VansPipelineCacheFlushReason::Shutdown);
	// The headless/package-load path never creates a runtime window or
	// initializes the input manager. Keep shutdown symmetric with the
	// window lifecycle so the generic headless API does not assert on an
	// uninitialized main-thread contract.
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
	m_State = IsProjectReady() ? VansRuntimeLifecycleState::ProjectReady : VansRuntimeLifecycleState::Stopped;
}

bool VansRuntimeHost::LoadPackage(const char* manifestPath)
{
	if (IsProjectReady())
	{
		SetError("A package is already loaded by this runtime handle");
		return false;
	}
	if (!manifestPath || manifestPath[0] == '\0')
	{
		SetError("Package manifest path is empty");
		return false;
	}

	const fs::path manifest = fs::absolute(fs::path(manifestPath)).lexically_normal();
	auto packageReadLease = std::make_unique<VansPackageReadLease>();
	std::string leaseError;
	if (!packageReadLease->Open(manifest.parent_path().parent_path(), leaseError))
	{
		SetError(std::move(leaseError));
		return false;
	}
	const Vans::VansPackageManifestLoadResult manifestLoad = Vans::VansPackageManifestIO::Load(manifest);
	if (!manifestLoad)
	{
		SetError(manifestLoad.error);
		return false;
	}
	const Vans::VansPackageManifest& packageManifest = manifestLoad.manifest;
	const std::string& scene = packageManifest.scene;
	VansDirectoryMount contentMount;
	if (const auto mountError = VansMountDirectory(manifest.parent_path(), contentMount))
	{
		SetError("Cannot mount package content: " + mountError.Message());
		return false;
	}
	const fs::path contentRoot = contentMount.Root();
	const fs::path shaderArtifactEntry = fs::u8path(packageManifest.shaderArtifacts);
	const fs::path shaderArtifactRoot = contentRoot / shaderArtifactEntry;
	const auto requireEntry = [&](const fs::path& entry, const char* description)
	{
		VansReadFileLease file;
		if (const auto openError = contentMount.OpenRead(entry, file))
		{
			SetError(std::string(description) + ": " + entry.u8string() + " (" + openError.Message() + ")");
			return false;
		}
		return true;
	};
	const std::string& resourcePlan = packageManifest.resourcePlan;
	if (!requireEntry(shaderArtifactEntry / "cooked-shader-manifest.json", "Cannot open packaged shader artifact index") ||
		!requireEntry("ForestProject.json", "Cannot open packaged project configuration") ||
		!requireEntry(fs::u8path(scene), "Cannot open packaged scene") ||
		(!resourcePlan.empty() && !requireEntry(fs::u8path(resourcePlan), "Cannot open packaged resource plan")))
		return false;

	if (!ClaimActiveRuntime(this))
	{
		SetError("ForestRuntime supports one active runtime handle per process");
		return false;
	}
	VansRuntimePhaseGuard packageGuard(
		[this]
		{
			VansShaderArtifactCache::ResetRuntimeConfiguration();
			ReleaseActiveRuntime(this);
		});
	Vans::VansShaderArtifactCache::ConfigureCookedRuntime(shaderArtifactRoot);

	Vans::VansProjectManager& projectManager = Vans::VansProjectManager::Get();
	std::string engineRootError;
	if (!projectManager.ConfigureEngineRoot(contentRoot, engineRootError))
	{
		SetError(engineRootError);
		return false;
	}
	VansProjectOpenRequest openRequest;
	openRequest.m_ProjectRootPath = contentRoot.string();
	openRequest.m_Options.m_UpdateRecentProjects = false;
	openRequest.m_Options.m_LoadProjectSettings = true;
	openRequest.m_Options.m_AssetLoadMode = resourcePlan.empty()
		? VansProjectAssetLoadMode::Objects : VansProjectAssetLoadMode::None;
	openRequest.m_Options.m_AssetPolicy = VansAssetOperationPolicy::ReadOnly();
	if (!projectManager.OpenProject(openRequest).m_Opened)
	{
		SetError("Cannot open packaged project: " + contentRoot.string());
		return false;
	}
	projectManager.GetSceneManager().SetCurrentScene(scene);

	m_State = VansRuntimeLifecycleState::ProjectReady;
	m_ContentMount = std::move(contentMount);
	m_PackageReadLease = std::move(packageReadLease);
	m_LoadedScene = scene;
	m_ResourcePlan = resourcePlan;
	m_ProjectRoot = projectManager.GetProjectRootPath();
	m_LastError.clear();
	packageGuard.Commit();
	return true;
}

bool VansRuntimeHost::OpenWindow(int width, int height, const char* title)
{
	if (!IsProjectReady())
	{
		SetError("Runtime package is not loaded");
		return false;
	}
	if (IsGraphicsReady())
		return true;

	if (!InitializeCore())
		return false;
	VansRuntimePhaseGuard graphicsGuard([this] { ShutdownGraphics(); });

	m_Window = std::make_unique<Vans::VansRuntimeWindow>();
	std::string windowError;
	if (!m_Window->Create(width > 0 ? width : 1280, height > 0 ? height : 720, title, windowError))
	{
		SetError(windowError);
		return false;
	}
	Vans::VansInputManager::Get().Initialize(m_Window->GetGLFWWindow());
	Vans::VansInputManager::Get().SetCursorContext(Vans::VansCursorContext::Standalone);
	Vans::VansInputManager::Get().SetCursorMode(Vans::VansCursorMode::Captured);

	auto device =
		std::make_unique<VansGraphics::VansVKDevice>(VkExtent2D{static_cast<std::uint32_t>(width > 0 ? width : 1280),
																static_cast<std::uint32_t>(height > 0 ? height : 720)},
													 m_Window.get());
	if (!device->IsInitialized())
	{
		SetError("Vulkan device initialization failed");
		return false;
	}
	std::string settingsError;
	if (!device->ConfigureRenderSettingsForStartup(
		Vans::VansProjectManager::Get().GetProjectSettings().GetRenderRuntimeConfig(), settingsError))
	{
		SetError(settingsError.empty() ? "Runtime render settings application failed" : settingsError);
		return false;
	}

	m_Device = std::move(device);
	m_Device->SetRuntimeSwapchainPresentationEnabled(true);
	::m_GraphicsDevice = m_Device.get();
	m_Scene = std::make_unique<VansGraphics::VansScene>();
	m_Scene->GetReflectionProbeSystem()->SetContentIO(m_Services.ContentIO());
	m_Device->SetTextureStreamingIO(m_Services.ContentIO());
	::m_Scene = m_Scene.get();
	m_RenderSystem = std::make_unique<VansGraphics::VansRenderSystem>(*m_Device, *m_Scene, true);

	::RegisterEngineShaders(m_Device->SupportsRayQuery());
	if (!VansGraphics::VansSceneProjectResourceBuilder::LoadShadersFromRegistry(
			*m_Scene, Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot(),
			m_Device->GetLogicDevice()))
	{
		SetError("One or more required engine shaders failed to load");
		return false;
	}

	if (!m_RenderSystem->InitializeFrameExecution())
	{
		SetError("Render-system frame execution initialization failed");
		return false;
	}
	m_FrameExecutionStarted = true;
	m_Scene->BindRenderThreadTransactionExecutor(m_RenderSystem.get());
	const VkExtent2D outputExtent = m_Device->GetUpscalerOutputExtent();
	VansRuntime::VansUIInitDesc uiDesc{};
	uiDesc.m_Width = outputExtent.width;
	uiDesc.m_Height = outputExtent.height;
	if (!VansRuntime::VansUISystem::Get().InitializeWithDevice(uiDesc, m_Device.get()))
	{
		SetError("Runtime UI frontend initialization failed");
		return false;
	}
	m_State = VansRuntimeLifecycleState::GraphicsReady;
	m_LastError.clear();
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
	graphicsGuard.Commit();
	return true;
}

bool VansRuntimeHost::LoadCurrentScene()
{
	EndProfileFrame();
	if (m_ProfileCapture)
		m_ProfileCapture->PrepareFrame(false, std::chrono::steady_clock::now());
	if (!IsGraphicsReady() || !m_Scene || !m_Device)
	{
		SetError("Runtime window/graphics are not initialized");
		return false;
	}
	if (m_LoadedScene.empty())
	{
		SetError("No packaged scene is loaded");
		return false;
	}
	if (!m_RenderSystem || !m_RenderSystem->WaitForIdle())
	{
		SetError("Render thread failed to drain before loading the runtime scene");
		return false;
	}

	Vans::VansProjectManager& projectManager = Vans::VansProjectManager::Get();
	const fs::path sceneEntry = fs::u8path(m_LoadedScene);
	const fs::path scenePath = m_ContentMount.Root() / sceneEntry;
	// Prefab 解析依赖包内配置仓库，必须先发布索引中的内存资产。
	Vans::VansPackagedResourcePlan packagePlan;
	if (!m_ResourcePlan.empty())
	{
		std::string planError;
		if (!Vans::VansPackagedResourcePlanIO::Load(
			fs::u8path(m_ResourcePlan), m_ContentMount, packagePlan, planError))
		{
			SetError("Cannot load packaged resource plan: " + planError);
			return false;
		}
		std::vector<Vans::VansAssetRecord> packagedAssetRecords = BuildRuntimeAssetRecords(packagePlan.assetIndex);
		projectManager.SetPackagedAssetRecords(packagedAssetRecords);
		const Vans::VansAssetObjectBootstrapResult bootstrap =
			Vans::VansAssetObjectBootstrapper::Publish(packagedAssetRecords,
				projectManager.GetAssetObjectRepository(), {},
				projectManager.GetProjectSettings().GetNavigationSettings());
		if (!bootstrap)
		{
			SetError("Packaged configuration asset bootstrap failed: " + bootstrap.errors.front());
			return false;
		}
	}
	VansReadFileLease sceneFile;
	if (const auto sceneError = m_ContentMount.OpenRead(sceneEntry, sceneFile))
	{
		SetError("Cannot open packaged scene: " + scenePath.u8string() + " (" + sceneError.Message() + ")");
		return false;
	}
	const auto sceneProject = projectManager.CaptureSceneProjectContext();
	Vans::SceneDocumentLoadResult sceneDocumentLoad = Vans::VansSceneDocumentLoader::Load(
		sceneFile, scenePath, Vans::VansPrefabResolver::FromRepository(sceneProject.repository),
		sceneProject.Identity());
	if (!sceneDocumentLoad)
	{
		std::string message = "Cannot load packaged scene document: " + scenePath.string();
		if (!sceneDocumentLoad.diagnostics.empty() && !sceneDocumentLoad.diagnostics.front().message.empty())
			message += " (" + sceneDocumentLoad.diagnostics.front().message + ")";
		SetError(message);
		return false;
	}
	Vans::SceneDiagnostics diagnostics;
	const auto document = sceneDocumentLoad.document->CreateRuntimeSnapshot().ValidateForProject(sceneProject, diagnostics);
	if (!document)
	{
		SetError(diagnostics.empty() ? "Packaged scene snapshot is invalid" : diagnostics.front().message);
		return false;
	}
	for (const auto& diagnostic : diagnostics)
		VANS_LOG_WARN("[SceneDocument] " << diagnostic.propertyPointer << " " << diagnostic.message);
	VansRuntimePhaseGuard sceneGuard([this] { RollbackSceneSession(); });
	if (!m_ResourcePlan.empty())
	{
		if (!m_Scene->LoadPackagedProjectAssets(projectManager, packagePlan, m_Device.get()))
		{
			SetError("Packaged project asset loading failed for scene: " + scenePath.string());
			return false;
		}
	}
	else
	{
		Vans::VansAssetDatabase* database = projectManager.GetAssetDatabase();
		if (!database)
		{
			SetError("Packaged project has no asset database");
			return false;
		}
		if (!m_Scene->LoadProjectAssets(projectManager, document->Root(), scenePath, m_Device.get()))
		{
			SetError("Project asset loading failed for scene: " + scenePath.string());
			return false;
		}
	}

	std::string uiThemeError;
	if (!VansRuntime::VansUISystem::Get().ApplyGlobalThemeFromMemory(uiThemeError))
	{
		SetError("Runtime UI global theme application failed: " + uiThemeError);
		return false;
	}

	m_Camera = std::make_unique<VansGraphics::VansCamera>(m_Device.get());
	m_Scene->InjectCamera(m_Camera.get());

	m_ScriptContext = std::make_unique<VansScriptContext>();
	m_ScriptContext->VansScriptSetup();
	VANS_LOG("[ForestRuntime] Runtime script context ready");

    VansGraphics::VansPreparedSceneContent prepared;
    std::string preparationError;
    if (!m_Scene->PrepareSceneForRendering(*document, sceneProject, prepared, preparationError))
    {SetError("Scene content preparation failed: "+preparationError);return false;}
	const VansGraphics::VansSceneLoadResult sceneLoad = m_Scene->LoadSceneForRendering(
        prepared,sceneProject,m_Device.get(),VansGraphics::VansSceneLoadMode::Runtime);
	if (!sceneLoad.m_Loaded || !m_Scene->IsSceneReady())
	{
		std::string message = "Scene failed to become ready: " + scenePath.string();
		if (!sceneLoad.m_Error.empty())
			message += " (" + sceneLoad.m_Error + ")";
		SetError(std::move(message));
		return false;
	}

	m_ScriptContext->SetScene(m_Scene.get());
	std::string pluginError;
	if (!m_ScriptContext->StartRuntimePlugins(pluginError))
	{
		SetError("Runtime plugin initialization failed: " + pluginError);
		return false;
	}
	const VansEngine::VansPhysicsTiming& physicsTiming =
		projectManager.GetProjectSettings().GetPhysicsTiming();
	if (!VansEngine::VansPhysicsSystem::GetInstance().SetTiming(physicsTiming))
	{
		SetError("Project physics timing application failed");
		return false;
	}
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
	// Tick 未跟随 RenderFrame 时也要结束 CPU-only 帧；这类帧不能成为有效 GPU/FPS 样本。
	EndProfileFrame();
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
	if (m_ProfileCapture && m_RenderSystem)
		m_ProfileCloseRequested |= m_ProfileCapture->FinishFrame(m_ProfileCaptureFrame, *m_RenderSystem);
#endif
}

bool VansRuntimeHost::Tick()
{
	if (!IsProjectReady())
	{
		SetError("Runtime package is not loaded");
		return false;
	}

	BeginProfileFrame();
	VANS_PROFILE_SCOPE("Runtime::Tick", Vans::ProfileCategory::Frame);
	Vans::VansJobSystem::Get().ProcessMainThreadJobs();
	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::MainThread);
	VansGraphics::VansTimer::Update();
	if (IsGraphicsReady() && m_Window)
	{
		Vans::VansInputManager::Get().Update();
		m_Window->PollEvents();
		Vans::VansInputManager::Get().RefreshPolledState();
		Vans::VansEventBus::Get().Flush(Vans::VansEventLane::Input);
	}
	if (IsSceneReady() && m_Scene && m_Scene->IsSceneReady())
	{
		VansSceneRuntimeFramePort framePort(m_Scene.get(), m_ScriptContext.get());
		const VansRuntimeFramePolicy framePolicy{ true, m_Services.IsSimulationRunning(), true, true };
		const VansRuntimeFrameContext frameContext{ VansGraphics::VansTimer::GetDeltaTime() };
		VansRuntimeFrameScheduler::RunGameplay(framePort, nullptr, framePolicy, frameContext);
		VansRuntime::VansUISystem::Get().Update(static_cast<float>(VansGraphics::VansTimer::GetDeltaTime()));
	}
	return true;
}

bool VansRuntimeHost::RenderFrame()
{
	VansRuntimePhaseGuard profileGuard([this] { EndProfileFrame(); });
	VANS_PROFILE_SCOPE("Runtime::RenderFrame", Vans::ProfileCategory::Frame);
	if (!IsGraphicsReady() || !IsSceneReady() || !m_Window || !m_Device || !m_RenderSystem || !m_Camera)
	{
		SetError("Runtime scene is not ready to render");
		return false;
	}

	if (m_Window->HasFramebufferResizeRequest())
	{
		const auto [width, height] = m_Window->GetFramebufferSize();
		if (width <= 0 || height <= 0)
		{
			m_Window->WaitEventsTimeout(0.01);
			return true;
		}
		if (!m_RenderSystem->RequestSurfaceResize(
			static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)))
		{
			SetError("Runtime surface resize failed");
			return false;
		}
		m_Window->ClearFramebufferResizeRequest();
	}

	Vans::VansEventBus::Get().Flush(Vans::VansEventLane::RenderPrep);
	if (!m_RenderSystem->BeginFrame(*m_Camera))
	{
		SetError("Render-system frame preparation failed");
		return false;
	}
	const VansGraphics::VansRenderFrameSubmitResult submitResult = m_RenderSystem->SubmitFrame();
	if (submitResult.surfaceResizeRequired)
		m_Window->RequestFramebufferResize();
	if (!submitResult)
	{
		SetError("Render-system frame submission failed");
		return false;
	}
	m_LastError.clear();
	return true;
}

void VansRuntimeHost::Shutdown()
{
	EndProfileFrame();
	if (m_ProfileCapture)
	{
		if(m_RenderSystem)m_ProfileCapture->DumpIncomplete(*m_RenderSystem);
		m_ProfileCapture.reset();
#if VANS_PROFILER_ENABLED
		Vans::VansProfiler::Get().SetCaptureEnabled(false);
#endif
	}
	m_ProfileCloseRequested = false;
	if (!IsProjectReady() && !m_Services.HasActiveResources())
	{
		Vans::VansShaderArtifactCache::ResetRuntimeConfiguration();
		ReleaseActiveRuntime(this);
		return;
	}

	if (m_Services.IsStarted())
	{
		m_Services.PauseSimulation();
		m_Services.StopSimulation();
	}

	ShutdownGraphics();
	m_LoadedScene.clear();
	m_ResourcePlan.clear();
	m_ProjectRoot.clear();
	m_LastError.clear();
	Vans::VansProjectManager::Get().CloseProject();
	m_State = VansRuntimeLifecycleState::Stopped;
	m_Services.ShutdownServices();
	m_Services.ShutdownJobs();
	Vans::VansShaderArtifactCache::ResetRuntimeConfiguration();
	m_ContentMount.StopAccepting();
	m_ContentMount = {};
	m_PackageReadLease.reset();
	ReleaseActiveRuntime(this);
}

bool VansRuntimeHost::ShouldClose() const
{
	return m_ProfileCloseRequested || !m_Window || m_Window->ShouldClose();
}
} // namespace Vans
