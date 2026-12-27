#include "VansStreamlineRuntime.h"

#include "../../EngineCore/Util/VansLog.h"

#if defined(VANS_HAS_STREAMLINE)
#include "../../EngineCore/VansWindowsModulePath.h"
#include <sl.h>
#include <sl_dlss.h>
#include <sl_dlss_d.h>
#include <sl_security.h>
#include "VansStreamlineMatrix.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <vector>

namespace
{
#if defined(VANS_HAS_STREAMLINE)
	template<typename T>
	T* Resolve(HMODULE module, const char* name)
	{
		return reinterpret_cast<T*>(GetProcAddress(module, name));
	}

	sl::DLSSMode ToNativeMode(VansGraphics::VansStreamlineDLSSMode mode)
	{
		switch (mode)
		{
		case VansGraphics::VansStreamlineDLSSMode::DLAA: return sl::DLSSMode::eDLAA;
		case VansGraphics::VansStreamlineDLSSMode::Quality: return sl::DLSSMode::eMaxQuality;
		case VansGraphics::VansStreamlineDLSSMode::Balanced: return sl::DLSSMode::eBalanced;
		case VansGraphics::VansStreamlineDLSSMode::Performance: return sl::DLSSMode::eMaxPerformance;
		case VansGraphics::VansStreamlineDLSSMode::UltraPerformance: return sl::DLSSMode::eUltraPerformance;
		default: return sl::DLSSMode::eOff;
		}
	}

	void StreamlineLogMessage(sl::LogType type, const char* message)
	{
		if (message == nullptr || *message == '\0')
			return;
		const bool isUnusedCommandStateHook =
			std::strstr(message, "Hook sl.common:Vulkan:CmdBindPipeline is NOT supported") != nullptr ||
			std::strstr(message, "Hook sl.common:Vulkan:CmdBindDescriptorSets is NOT supported") != nullptr ||
			std::strstr(message, "Hook sl.common:Vulkan:BeginCommandBuffer is NOT supported") != nullptr;
		if (isUnusedCommandStateHook)
		{
			// ForestEngine uses Streamline's documented manual Vulkan hook path and
			// disables command-list state tracking. These three sl.common hooks are
			// therefore intentionally absent; the mandatory presentation/swapchain
			// hooks still come from the interposer dispatch table.
			VANS_LOG("[Streamline] Optional command-state hook is disabled by the "
				"manual Vulkan integration");
			return;
		}
		switch (type)
		{
		case sl::LogType::eError:
			VANS_LOG_ERROR("[Streamline] " << message);
			break;
		case sl::LogType::eWarn:
			if (std::strstr(message, "Exceeded VRAM budget") != nullptr)
			{
				// Sustained pressure can produce this warning on every successful dispatch.
				static std::atomic<std::int64_t> nextBudgetLogSecond{0};
				const auto now = std::chrono::duration_cast<std::chrono::seconds>(
					std::chrono::steady_clock::now().time_since_epoch()).count();
				auto next = nextBudgetLogSecond.load(std::memory_order_relaxed);
				if (now < next || !nextBudgetLogSecond.compare_exchange_strong(
					next, now + 5, std::memory_order_relaxed)) break;
			}
			VANS_LOG_WARN("[Streamline] " << message);
			break;
		default:
			// Streamline emits substantial per-context informational output at its
			// default level. Engine diagnostics already expose context and dispatch
			// state, so only surface actionable SDK warnings and errors here.
			break;
		}
	}


	sl::Resource ToResource(
		const VansGraphics::VansStreamlineImageResource& source)
	{
		sl::Resource resource(
			sl::ResourceType::eTex2d,
			reinterpret_cast<void*>(source.image),
			nullptr,
			reinterpret_cast<void*>(source.view),
			static_cast<std::uint32_t>(source.layout));
		resource.width = source.createInfo.extent.width;
		resource.height = source.createInfo.extent.height;
		resource.nativeFormat = static_cast<std::uint32_t>(source.createInfo.format);
		resource.mipLevels = source.createInfo.mipLevels;
		resource.arrayLayers = source.createInfo.arrayLayers;
		resource.flags = source.createInfo.flags;
		resource.usage = source.createInfo.usage;
		return resource;
	}
#endif
}

namespace VansGraphics
{
	VansStreamlineRuntime& VansStreamlineRuntime::Get()
	{
		static VansStreamlineRuntime runtime;
		return runtime;
	}

	bool VansStreamlineRuntime::ResolveCoreFunctions()
	{
#if defined(VANS_HAS_STREAMLINE)
		m_Init = Resolve<PFun_slInit>(m_Module, "slInit");
		m_Shutdown = Resolve<PFun_slShutdown>(m_Module, "slShutdown");
		m_IsFeatureSupported = Resolve<PFun_slIsFeatureSupported>(
			m_Module, "slIsFeatureSupported");
		m_IsFeatureLoaded = Resolve<PFun_slIsFeatureLoaded>(m_Module, "slIsFeatureLoaded");
		m_GetFeatureFunction = Resolve<PFun_slGetFeatureFunction>(m_Module, "slGetFeatureFunction");
		m_GetFeatureVersion = Resolve<PFun_slGetFeatureVersion>(m_Module, "slGetFeatureVersion");
		m_SetTagForFrame = Resolve<PFun_slSetTagForFrame>(m_Module, "slSetTagForFrame");
		m_SetConstants = Resolve<PFun_slSetConstants>(m_Module, "slSetConstants");
		m_EvaluateFeature = Resolve<PFun_slEvaluateFeature>(m_Module, "slEvaluateFeature");
		m_GetNewFrameToken = Resolve<PFun_slGetNewFrameToken>(m_Module, "slGetNewFrameToken");
		m_FreeResources = Resolve<PFun_slFreeResources>(m_Module, "slFreeResources");
		return m_Init != nullptr && m_Shutdown != nullptr &&
			m_IsFeatureSupported != nullptr && m_IsFeatureLoaded != nullptr &&
			m_GetFeatureFunction != nullptr &&
			m_GetFeatureVersion != nullptr && m_SetTagForFrame != nullptr &&
			m_SetConstants != nullptr && m_EvaluateFeature != nullptr &&
			m_GetNewFrameToken != nullptr && m_FreeResources != nullptr;
#else
		return false;
#endif
	}

	bool VansStreamlineRuntime::ResolveDLSSFunctions()
	{
#if defined(VANS_HAS_STREAMLINE)
		auto* getFeatureFunction =
			reinterpret_cast<PFun_slGetFeatureFunction*>(m_GetFeatureFunction);
		if (getFeatureFunction == nullptr)
			return false;
		void* optimal = nullptr;
		void* options = nullptr;
		if (getFeatureFunction(
			sl::kFeatureDLSS, "slDLSSGetOptimalSettings", optimal) != sl::Result::eOk ||
			getFeatureFunction(
			sl::kFeatureDLSS, "slDLSSSetOptions", options) != sl::Result::eOk)
		{
			return false;
		}
		m_DLSSGetOptimalSettings = optimal;
		m_DLSSSetOptions = options;
		return optimal != nullptr && options != nullptr;
#else
		return false;
#endif
	}

	HMODULE VansStreamlineRuntime::TryInitializeVulkanLoader(bool requestFrameGeneration)
	{
#if !defined(VANS_HAS_STREAMLINE)
		m_DLSSAvailability = VansStreamlineDLSSAvailability::NotInitialized;
		m_UnavailableReason = "Streamline SDK is not compiled in";
		return nullptr;
#else
		if (m_Initialized && m_Module != nullptr)
			return m_Module;

		const auto runtimeDirectory = Vans::VansCurrentModuleDirectory();
		if (runtimeDirectory.empty())
		{
			m_DLSSAvailability = VansStreamlineDLSSAvailability::RuntimeUnavailable;
			m_UnavailableReason = "Cannot resolve module directory for Streamline";
			return nullptr;
		}
		const std::array<const wchar_t*, 4> requiredModules =
		{
			L"sl.interposer.dll", L"sl.common.dll", L"sl.dlss.dll", L"nvngx_dlss.dll"
		};
		for (const wchar_t* moduleName : requiredModules)
		{
			const std::filesystem::path modulePath = runtimeDirectory / moduleName;
			if (!std::filesystem::is_regular_file(modulePath))
			{
				m_DLSSAvailability =
					VansStreamlineDLSSAvailability::MissingRuntimeBinary;
				m_UnavailableReason = "Required Streamline runtime binary is missing: " +
					modulePath.filename().string();
				return nullptr;
			}
		}
		// The official secure-loading contract applies the embedded Streamline
		// certificate check to sl.* modules. The interposer then performs secure
		// plugin loading itself. nvngx_dlss.dll is Authenticode-signed by NVIDIA,
		// but intentionally does not carry Streamline's secondary certificate.
		for (const wchar_t* moduleName :
			{ L"sl.interposer.dll", L"sl.common.dll", L"sl.dlss.dll" })
		{
			const std::filesystem::path modulePath = runtimeDirectory / moduleName;
			if (!sl::security::verifyEmbeddedSignature(modulePath.c_str()))
			{
				m_DLSSAvailability =
					VansStreamlineDLSSAvailability::RuntimeIntegrityRejected;
				m_UnavailableReason = "Streamline runtime signature verification failed: " +
					modulePath.filename().string();
				return nullptr;
			}
		}

		const std::filesystem::path interposerPath =
			runtimeDirectory / L"sl.interposer.dll";
		m_Module = LoadLibraryExW(
			interposerPath.c_str(), nullptr,
			LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (m_Module == nullptr || !ResolveCoreFunctions())
		{
			m_DLSSAvailability = VansStreamlineDLSSAvailability::RuntimeUnavailable;
			m_UnavailableReason = "Cannot load Streamline core API";
			if (m_Module != nullptr)
				FreeLibrary(m_Module);
			m_Module = nullptr;
			return nullptr;
		}

		const wchar_t* pluginPath = runtimeDirectory.c_str();
		const bool haveRR = std::filesystem::is_regular_file(runtimeDirectory / L"sl.dlss_d.dll") &&
            std::filesystem::is_regular_file(runtimeDirectory / L"nvngx_dlssd.dll") &&
            sl::security::verifyEmbeddedSignature((runtimeDirectory / L"sl.dlss_d.dll").c_str());
		std::vector<sl::Feature> features{ sl::kFeatureDLSS };
		if (haveRR) features.push_back(sl::kFeatureDLSS_RR);
		if (requestFrameGeneration)
		{
			bool complete = std::filesystem::is_regular_file(runtimeDirectory / L"nvngx_dlssg.dll") &&
				std::filesystem::is_regular_file(runtimeDirectory / L"NvLowLatencyVk.dll");
			for (const auto* name : { L"sl.dlss_g.dll", L"sl.pcl.dll", L"sl.reflex.dll" })
			{
				const auto module = runtimeDirectory / name;
				complete = complete && std::filesystem::is_regular_file(module) &&
					sl::security::verifyEmbeddedSignature(module.c_str());
			}
			if (complete)
			{
				features.insert(features.end(), { sl::kFeaturePCL, sl::kFeatureReflex, sl::kFeatureDLSS_G });
				m_Generation.requested = true;
			}
			else VANS_LOG_WARN("[DLSS-G] Runtime incomplete or signature rejected, continuing without generation");
		}
		sl::Preferences preferences{};
		preferences.pathsToPlugins = &pluginPath;
		preferences.numPathsToPlugins = 1;
		preferences.featuresToLoad = features.data();
		preferences.numFeaturesToLoad = static_cast<std::uint32_t>(features.size());
		preferences.flags =
			sl::PreferenceFlags::eDisableCLStateTracking |
			sl::PreferenceFlags::eDisableDebugText |
			sl::PreferenceFlags::eUseManualHooking |
			sl::PreferenceFlags::eUseFrameBasedResourceTagging;
		preferences.logLevel = sl::LogLevel::eDefault;
		preferences.logMessageCallback = StreamlineLogMessage;
		preferences.engine = sl::EngineType::eCustom;
		preferences.engineVersion = "ForestEngine-1";
		preferences.projectId = "af65ac87-c163-4bc6-bc41-9e1ea730a9c2";
		preferences.renderAPI = sl::RenderAPI::eVulkan;
		auto* init = reinterpret_cast<PFun_slInit*>(m_Init);
		if (init(preferences, sl::kSDKVersion) != sl::Result::eOk)
		{
			m_DLSSAvailability = VansStreamlineDLSSAvailability::RuntimeUnavailable;
			m_UnavailableReason = "slInit rejected the Vulkan/DLSS configuration";
			FreeLibrary(m_Module);
			m_Module = nullptr;
			return nullptr;
		}

		m_Initialized = true;
		m_DLSSAvailability = VansStreamlineDLSSAvailability::CapabilityPending;
		m_UnavailableReason = "DLSS device capability has not been queried";
		VANS_LOG("[Streamline] Initialized SDK "
			<< SL_VERSION_MAJOR << '.' << SL_VERSION_MINOR << '.' << SL_VERSION_PATCH);
		return m_Module;
#endif
	}

	void VansStreamlineRuntime::RefreshDeviceCapabilities(
		VkPhysicalDevice physicalDevice)
	{
		m_DLSSAvailable = false;
#if defined(VANS_HAS_STREAMLINE)
		if (!m_Initialized)
			return;
		if (physicalDevice == VK_NULL_HANDLE)
		{
			m_DLSSAvailability = VansStreamlineDLSSAvailability::UnsupportedDevice;
			m_UnavailableReason =
				"Streamline DLSS capability query requires an active Vulkan physical device";
			return;
		}

		sl::AdapterInfo adapter{};
		adapter.vkPhysicalDevice = reinterpret_cast<void*>(physicalDevice);
		auto* isSupported = reinterpret_cast<PFun_slIsFeatureSupported*>(
			m_IsFeatureSupported);
		const sl::Result supportResult = isSupported(sl::kFeatureDLSS, adapter);
		if (supportResult != sl::Result::eOk)
		{
			switch (supportResult)
			{
			case sl::Result::eErrorDriverOutOfDate:
				m_DLSSAvailability = VansStreamlineDLSSAvailability::DriverOutOfDate;
				m_UnavailableReason =
					"Streamline DLSS requires a newer NVIDIA display driver";
				break;
			case sl::Result::eErrorNoSupportedAdapterFound:
			case sl::Result::eErrorAdapterNotSupported:
			case sl::Result::eErrorFeatureNotSupported:
				m_DLSSAvailability = VansStreamlineDLSSAvailability::UnsupportedDevice;
				m_UnavailableReason =
					"Streamline DLSS is not supported by the selected Vulkan device";
				break;
			default:
				m_DLSSAvailability = VansStreamlineDLSSAvailability::RuntimeUnavailable;
				m_UnavailableReason =
					"Streamline DLSS capability query failed, result=" +
					std::to_string(static_cast<int>(supportResult));
				break;
			}
			VANS_LOG_WARN("[Streamline] " << m_UnavailableReason);
			return;
		}

		bool loaded = false;
		auto* isLoaded = reinterpret_cast<PFun_slIsFeatureLoaded*>(m_IsFeatureLoaded);
		if (isLoaded(sl::kFeatureDLSS, loaded) != sl::Result::eOk || !loaded)
		{
			m_DLSSAvailability = VansStreamlineDLSSAvailability::RuntimeUnavailable;
			m_UnavailableReason = "Streamline DLSS plugin failed to load";
			VANS_LOG_WARN("[Streamline] " << m_UnavailableReason);
			return;
		}
		if (!ResolveDLSSFunctions())
		{
			m_DLSSAvailability = VansStreamlineDLSSAvailability::RuntimeUnavailable;
			m_UnavailableReason = "Streamline DLSS feature entry points are unavailable";
			VANS_LOG_WARN("[Streamline] " << m_UnavailableReason);
			return;
		}
		m_RRSetOptions = m_RRGetOptimalSettings = nullptr;
        auto* getFunction = reinterpret_cast<PFun_slGetFeatureFunction*>(m_GetFeatureFunction);
        if (isLoaded(sl::kFeatureDLSS_RR,loaded)==sl::Result::eOk && loaded &&
            isSupported(sl::kFeatureDLSS_RR,adapter)==sl::Result::eOk &&
            getFunction(sl::kFeatureDLSS_RR,"slDLSSDGetOptimalSettings",m_RRGetOptimalSettings)==sl::Result::eOk &&
            getFunction(sl::kFeatureDLSS_RR,"slDLSSDSetOptions",m_RRSetOptions)==sl::Result::eOk &&
            m_RRSetOptions && m_RRGetOptimalSettings)
        { VANS_LOG("[Streamline] DLSS Ray Reconstruction available"); }
        else m_RRSetOptions = m_RRGetOptimalSettings = nullptr;
		if (m_Generation.requested) ResolveFrameGeneration(physicalDevice);
        sl::FeatureVersion version{};
		auto* getVersion = reinterpret_cast<PFun_slGetFeatureVersion*>(m_GetFeatureVersion);
		if (getVersion(sl::kFeatureDLSS, version) == sl::Result::eOk)
		{
			std::ostringstream stream;
			stream << version.versionSL.toStr();
			m_FeatureVersion = stream.str();
		}
		else
		{
			m_FeatureVersion = "Streamline 2.11.1";
		}
		m_DLSSAvailable = true;
		m_DLSSAvailability = VansStreamlineDLSSAvailability::Available;
		m_UnavailableReason.clear();
		VANS_LOG("[Streamline] DLSS available, featureVersion=" << m_FeatureVersion);
#endif
	}

	bool VansStreamlineRuntime::QueryOptimalSettings(
		VansStreamlineDLSSMode mode,
		std::uint32_t outputWidth,
		std::uint32_t outputHeight,
		VansStreamlineOptimalSettings& settings)
	{
		settings = {};
#if !defined(VANS_HAS_STREAMLINE)
		return false;
#else
		if (!m_DLSSAvailable || m_DLSSGetOptimalSettings == nullptr ||
			outputWidth == 0 || outputHeight == 0)
		{
			return false;
		}
		sl::DLSSOptions options{};
		options.mode = ToNativeMode(mode);
		options.outputWidth = outputWidth;
		options.outputHeight = outputHeight;
		options.colorBuffersHDR = sl::Boolean::eTrue;
		sl::DLSSOptimalSettings native{};
		auto* query = reinterpret_cast<PFun_slDLSSGetOptimalSettings*>(
			m_DLSSGetOptimalSettings);
		if (query(options, native) != sl::Result::eOk)
			return false;
		settings.renderWidth = native.optimalRenderWidth;
		settings.renderHeight = native.optimalRenderHeight;
		settings.minRenderWidth = native.renderWidthMin;
		settings.minRenderHeight = native.renderHeightMin;
		settings.maxRenderWidth = native.renderWidthMax;
		settings.maxRenderHeight = native.renderHeightMax;
		VANS_LOG("[DLSS] input=" << settings.renderWidth << "x" << settings.renderHeight
            << " range=" << settings.minRenderWidth << "x" << settings.minRenderHeight << ".."
            << settings.maxRenderWidth << "x" << settings.maxRenderHeight);
        return settings.renderWidth > 0 && settings.renderHeight > 0;
#endif
	}

	bool VansStreamlineRuntime::ConfigureDLSS(
		VansStreamlineDLSSMode mode,
		std::uint32_t outputWidth,
		std::uint32_t outputHeight,
		bool useExternalExposure)
	{
#if !defined(VANS_HAS_STREAMLINE)
		return false;
#else
		if (!m_DLSSAvailable || m_DLSSSetOptions == nullptr)
			return false;
		sl::DLSSOptions options{};
		options.mode = ToNativeMode(mode);
		options.outputWidth = outputWidth;
		options.outputHeight = outputHeight;
		options.colorBuffersHDR = sl::Boolean::eTrue;
		options.useAutoExposure = useExternalExposure
			? sl::Boolean::eFalse : sl::Boolean::eTrue;
		options.alphaUpscalingEnabled = sl::Boolean::eFalse;
		options.dlaaPreset = sl::DLSSPreset::ePresetK;
		options.qualityPreset = sl::DLSSPreset::ePresetK;
		options.balancedPreset = sl::DLSSPreset::ePresetK;
		options.performancePreset = sl::DLSSPreset::ePresetM;
		options.ultraPerformancePreset = sl::DLSSPreset::ePresetL;
		auto* setOptions = reinterpret_cast<PFun_slDLSSSetOptions*>(m_DLSSSetOptions);
		if (setOptions(sl::ViewportHandle(0u), options) != sl::Result::eOk) return false;
        m_Mode = mode;
        return true;
#endif
	}

	bool VansStreamlineRuntime::EvaluateDLSS(
		const VansStreamlineDLSSDispatch& dispatch)
	{
#if !defined(VANS_HAS_STREAMLINE)
		return false;
#else
		if (!m_DLSSAvailable || dispatch.commandBuffer == VK_NULL_HANDLE ||
			dispatch.color.image == VK_NULL_HANDLE ||
			dispatch.depth.image == VK_NULL_HANDLE ||
			dispatch.motionVectors.image == VK_NULL_HANDLE ||
			dispatch.output.image == VK_NULL_HANDLE)
		{
			return false;
		}
		auto* getFrameToken = reinterpret_cast<PFun_slGetNewFrameToken*>(m_GetNewFrameToken);
		auto* frameToken = static_cast<sl::FrameToken*>(m_Generation.render);
		if ((!frameToken && getFrameToken(frameToken, &dispatch.frameTokenIndex) != sl::Result::eOk) ||
			frameToken == nullptr)
		{
			return false;
		}
		const sl::ViewportHandle viewport(0u);
        const bool rr = dispatch.normalRoughness.image != VK_NULL_HANDLE;
        if (rr)
        {
            if (!IsRRAvailable() || !dispatch.diffuseAlbedo.image || !dispatch.specularAlbedo.image ||
                !dispatch.specularHitDistance.image) return false;
            sl::DLSSDOptions options{};
            options.mode = ToNativeMode(m_Mode);
            options.outputWidth = dispatch.outputWidth;
            options.outputHeight = dispatch.outputHeight;
            options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
            options.worldToCameraView = ToStreamlineRowVectorMatrix(dispatch.view);
            options.cameraViewToWorld = ToStreamlineRowVectorMatrix(glm::inverse(dispatch.view));
            if (!m_UsingRR)
            {
                sl::DLSSDOptimalSettings info{};
                auto query = reinterpret_cast<PFun_slDLSSDGetOptimalSettings*>(m_RRGetOptimalSettings);
                if (query(options,info)!=sl::Result::eOk) return false;
                VANS_LOG("[DLSS RR] input=" << dispatch.renderWidth << "x" << dispatch.renderHeight <<
                    " recommended=" << info.optimalRenderWidth << "x" << info.optimalRenderHeight <<
                    " min=" << info.renderWidthMin << "x" << info.renderHeightMin);
            }
            auto set = reinterpret_cast<PFun_slDLSSDSetOptions*>(m_RRSetOptions);
            if (set(viewport,options)!=sl::Result::eOk) return false;
        }

		sl::Resource color = ToResource(dispatch.color);
		sl::Resource depth = ToResource(dispatch.depth);
		sl::Resource motion = ToResource(dispatch.motionVectors);
		sl::Resource output = ToResource(dispatch.output);
		sl::Resource exposure = ToResource(dispatch.exposure);
        sl::Resource biasCurrentColorHint=ToResource(dispatch.biasCurrentColorHint);
        sl::Resource diffuse=ToResource(dispatch.diffuseAlbedo), specular=ToResource(dispatch.specularAlbedo);
        sl::Resource normal=ToResource(dispatch.normalRoughness), hit=ToResource(dispatch.specularHitDistance);
		const sl::Extent renderExtent{ 0, 0, dispatch.renderWidth, dispatch.renderHeight };
		const sl::Extent outputExtent{ 0, 0, dispatch.outputWidth, dispatch.outputHeight };
		const sl::Extent exposureExtent{ 0, 0, 1, 1 };
		std::vector<sl::ResourceTag> tags;
		// These images stay unchanged by the host until the evaluate call below
		// returns. eOnlyValidNow permits immediate reuse and can make Streamline
		// copy otherwise stable frame inputs before DLSS consumes them.
		constexpr auto tagLifetime = sl::ResourceLifecycle::eValidUntilEvaluate;
		tags.emplace_back(&color, sl::kBufferTypeScalingInputColor,
			tagLifetime, &renderExtent);
		tags.emplace_back(&output, sl::kBufferTypeScalingOutputColor,
			tagLifetime, &outputExtent);
		// Present preserves the tagged depth and motion layouts until DLSS-G consumes them.
		const auto sharedLifetime = m_Generation.eligible ? sl::ResourceLifecycle::eValidUntilPresent : tagLifetime;
		tags.emplace_back(&depth, sl::kBufferTypeDepth, sharedLifetime, &renderExtent);
		tags.emplace_back(&motion, sl::kBufferTypeMotionVectors, sharedLifetime, &renderExtent);
		if (dispatch.exposure.image != VK_NULL_HANDLE)
		{
			tags.emplace_back(&exposure, sl::kBufferTypeExposure,
				tagLifetime, &exposureExtent);
		}
        // This public tag preserves the supplied Vulkan state in the SDK.
        // TransparencyHint drops that state; do not publish a tag with an
        // unenforceable resource-lifetime/layout contract.
        if (rr)
        {
            tags.emplace_back(&diffuse,sl::kBufferTypeAlbedo,tagLifetime,&renderExtent);
            tags.emplace_back(&specular,sl::kBufferTypeSpecularAlbedo,tagLifetime,&renderExtent);
            tags.emplace_back(&normal,sl::kBufferTypeNormalRoughness,tagLifetime,&renderExtent);
            tags.emplace_back(&hit,sl::kBufferTypeSpecularHitDistance,tagLifetime,&renderExtent);
        }
        if(dispatch.biasCurrentColorHint.image!=VK_NULL_HANDLE)
            tags.emplace_back(&biasCurrentColorHint,sl::kBufferTypeBiasCurrentColorHint,tagLifetime,&renderExtent);
		auto* commandBuffer = reinterpret_cast<sl::CommandBuffer*>(dispatch.commandBuffer);
		auto* setTags = reinterpret_cast<PFun_slSetTagForFrame*>(m_SetTagForFrame);
		if (setTags(*frameToken, viewport, tags.data(),
			static_cast<std::uint32_t>(tags.size()), commandBuffer) != sl::Result::eOk)
		{
			return false;
		}
		const glm::mat4 currentViewProjection = dispatch.projection * dispatch.view;
		const glm::mat4 clipToPrevious =
			dispatch.previousViewProjection * glm::inverse(currentViewProjection);
		sl::Constants constants{};
		constants.cameraViewToClip = ToStreamlineRowVectorMatrix(dispatch.projection);
		constants.clipToCameraView = ToStreamlineRowVectorMatrix(glm::inverse(dispatch.projection));
		constants.clipToPrevClip = ToStreamlineRowVectorMatrix(clipToPrevious);
		constants.prevClipToClip = ToStreamlineRowVectorMatrix(glm::inverse(clipToPrevious));
		constants.jitterOffset = sl::float2(
			dispatch.jitterPixels.x, dispatch.jitterPixels.y);
		constants.mvecScale = sl::float2(
			dispatch.motionVectorScale.x,
			dispatch.motionVectorScale.y);
		constants.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
		constants.cameraPos = sl::float3(
			dispatch.cameraPosition.x,
			dispatch.cameraPosition.y,
			dispatch.cameraPosition.z);
		constants.cameraUp = sl::float3(
			dispatch.cameraUp.x, dispatch.cameraUp.y, dispatch.cameraUp.z);
		constants.cameraRight = sl::float3(
			dispatch.cameraRight.x, dispatch.cameraRight.y, dispatch.cameraRight.z);
		constants.cameraFwd = sl::float3(
			dispatch.cameraForward.x,
			dispatch.cameraForward.y,
			dispatch.cameraForward.z);
		constants.cameraNear = dispatch.cameraNear;
		constants.cameraFar = dispatch.cameraFar;
		constants.cameraFOV = dispatch.cameraFovRadians;
		// The view frustum survives render resolution changes. Use the same unjittered
		// perspective projection supplied above, including when viewport and lens aspects differ.
		constants.cameraAspectRatio = glm::abs(dispatch.projection[1][1] / dispatch.projection[0][0]);
		constants.depthInverted = sl::Boolean::eFalse;
		constants.cameraMotionIncluded = sl::Boolean::eTrue;
		constants.motionVectors3D = sl::Boolean::eFalse;
		constants.motionVectorsDilated = sl::Boolean::eFalse;
		constants.motionVectorsJittered = sl::Boolean::eFalse;
		constants.reset = (dispatch.reset || rr != m_UsingRR) ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		auto* setConstants = reinterpret_cast<PFun_slSetConstants*>(m_SetConstants);
		if (setConstants(constants, *frameToken, viewport) != sl::Result::eOk)
			return false;

		const sl::BaseStructure* inputs[] = { &viewport };
		auto* evaluate = reinterpret_cast<PFun_slEvaluateFeature*>(m_EvaluateFeature);
		const sl::Result result = evaluate(rr ? sl::kFeatureDLSS_RR : sl::kFeatureDLSS, *frameToken, inputs, 1, commandBuffer);
		// Streamline 2.11 reports this budget warning only after evaluation succeeds.
		if (result == sl::Result::eOk || result == sl::Result::eWarnOutOfVRAM)
        {
            if (rr != m_UsingRR) VANS_LOG("[DLSS] Ray Reconstruction active=" << rr);
            m_UsingRR = rr;
			m_Generation.inputsReady = m_Generation.eligible;
            return true;
        }
		VANS_LOG_WARN("[DLSS] slEvaluateFeature returned " << static_cast<int>(result));
		return false;
#endif
	}

	void VansStreamlineRuntime::TagHudlessColor(const VansStreamlineImageResource& image, VkCommandBuffer command)
	{
#if defined(VANS_HAS_STREAMLINE)
		if (!HasFrameGenerationInputs()) return;
		auto resource = ToResource(image);
		const sl::Extent extent{ 0, 0, resource.width, resource.height };
		sl::ResourceTag tags[]{
			{ &resource, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, &extent },
			{ nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}, &extent }
		};
		auto* set = reinterpret_cast<PFun_slSetTagForFrame*>(m_SetTagForFrame);
		m_Generation.tagged = set(*static_cast<sl::FrameToken*>(m_Generation.render), sl::ViewportHandle(0u),
			tags, 2, reinterpret_cast<sl::CommandBuffer*>(command)) == sl::Result::eOk;
		if (!m_Generation.tagged) VANS_LOG_WARN("[DLSS-G] HUD-less color rejected");
#endif
	}

	void VansStreamlineRuntime::ReleaseDLSSResources()
	{
		ReleaseFrameGeneration();
#if defined(VANS_HAS_STREAMLINE)
		if (m_DLSSAvailable && m_FreeResources != nullptr)
		{
			auto* freeResources = reinterpret_cast<PFun_slFreeResources*>(m_FreeResources);
			if (IsRRAvailable()) freeResources(sl::kFeatureDLSS_RR, sl::ViewportHandle(0u));
            m_UsingRR = false;
            freeResources(sl::kFeatureDLSS, sl::ViewportHandle(0u));
		}
#endif
	}

	void VansStreamlineRuntime::ShutdownBeforeVulkan()
	{
#if defined(VANS_HAS_STREAMLINE)
		if (m_Initialized && m_Shutdown != nullptr)
		{
			auto* shutdown = reinterpret_cast<PFun_slShutdown*>(m_Shutdown);
			VANS_LOG("[Streamline] Shutting down before Vulkan device destruction");
			const sl::Result result = shutdown();
			if (result != sl::Result::eOk)
			{
				VANS_LOG_ERROR("[Streamline] slShutdown failed, result="
					<< static_cast<int>(result));
			}
			else
			{
				VANS_LOG("[Streamline] Shutdown complete");
			}
		}
#endif
		m_Initialized = false;
		m_Generation = {};
		m_UsingRR = false;
		m_DLSSAvailable = false;
		m_DLSSAvailability = VansStreamlineDLSSAvailability::NotInitialized;
		m_RRSetOptions = m_RRGetOptimalSettings = nullptr;
        m_DLSSGetOptimalSettings = nullptr;
		m_DLSSSetOptions = nullptr;
		m_Init = nullptr;
		m_Shutdown = nullptr;
		m_IsFeatureSupported = nullptr;
		m_IsFeatureLoaded = nullptr;
		m_GetFeatureFunction = nullptr;
		m_GetFeatureVersion = nullptr;
		m_SetTagForFrame = nullptr;
		m_SetConstants = nullptr;
		m_EvaluateFeature = nullptr;
		m_GetNewFrameToken = nullptr;
		m_FreeResources = nullptr;
		m_UnavailableReason = "Streamline has been shut down";
	}
}
