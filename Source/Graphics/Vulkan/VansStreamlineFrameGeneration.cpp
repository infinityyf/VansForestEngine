#include "VansStreamlineRuntime.h"
#include "../../EngineCore/Util/VansLog.h"

#if defined(VANS_HAS_STREAMLINE)
#include <sl.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>

namespace
{
	void ReportPresentationError(const sl::APIError& error)
	{
		VANS_LOG_WARN("[DLSS-G] Asynchronous Vulkan result=" << static_cast<int>(error.vkRes));
	}

	bool Mark(void* function, void* token, sl::PCLMarker marker)
	{
		if (!token) return false;
		auto result = reinterpret_cast<PFun_slPCLSetMarker*>(function)(marker, *static_cast<sl::FrameToken*>(token));
		if (result == sl::Result::eOk) return true;
		VANS_LOG_WARN("[Reflex] Marker=" << static_cast<int>(marker) << " result=" << static_cast<int>(result));
		return false;
	}
}
#endif

namespace VansGraphics
{
	void VansStreamlineRuntime::ResolveFrameGeneration(VkPhysicalDevice physicalDevice)
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		sl::AdapterInfo adapter{};
		adapter.vkPhysicalDevice = reinterpret_cast<void*>(physicalDevice);
		for (auto feature : { sl::kFeaturePCL, sl::kFeatureReflex, sl::kFeatureDLSS_G })
		{
			bool loaded = false;
			auto result = reinterpret_cast<PFun_slIsFeatureSupported*>(m_IsFeatureSupported)(feature, adapter);
			if (result != sl::Result::eOk ||
				reinterpret_cast<PFun_slIsFeatureLoaded*>(m_IsFeatureLoaded)(feature, loaded) != sl::Result::eOk || !loaded)
			{
				VANS_LOG_WARN("[DLSS-G] Feature unavailable id=" << feature << " result=" << static_cast<int>(result));
				return;
			}
		}
		const auto bind = [this](sl::Feature feature, const char* name, void*& fn) {
			return reinterpret_cast<PFun_slGetFeatureFunction*>(m_GetFeatureFunction)(feature, name, fn) == sl::Result::eOk && fn;
		};
		void *reflexGet = nullptr, *reflexSet = nullptr, *pclSet = nullptr, *pclGet = nullptr;
		if (!bind(sl::kFeatureDLSS_G, "slDLSSGGetState", fg.getState) ||
			!bind(sl::kFeatureDLSS_G, "slDLSSGSetOptions", fg.setOptions) ||
			!bind(sl::kFeaturePCL, "slPCLSetMarker", fg.marker) ||
			!bind(sl::kFeaturePCL, "slPCLSetOptions", pclSet) ||
			!bind(sl::kFeaturePCL, "slPCLGetState", pclGet) ||
			!bind(sl::kFeatureReflex, "slReflexSleep", fg.sleep) ||
			!bind(sl::kFeatureReflex, "slReflexGetState", reflexGet) ||
			!bind(sl::kFeatureReflex, "slReflexSetOptions", reflexSet))
		{
			VANS_LOG_WARN("[DLSS-G] Missing feature entry point");
			return;
		}
		sl::ReflexState reflex{};
		sl::DLSSGState state{};
		if (reinterpret_cast<PFun_slReflexGetState*>(reflexGet)(reflex) != sl::Result::eOk || !reflex.lowLatencyAvailable ||
			reinterpret_cast<PFun_slDLSSGGetState*>(fg.getState)(sl::ViewportHandle(0u), state, nullptr) != sl::Result::eOk ||
			!state.numFramesToGenerateMax)
		{
			VANS_LOG_WARN("[DLSS-G] Capability check failed lowLatency=" << reflex.lowLatencyAvailable
				<< " maxGenerated=" << state.numFramesToGenerateMax);
			return;
		}
		sl::PCLOptions pcl{};
		pcl.idThread = GetCurrentThreadId();
		sl::PCLState stats{};
		sl::ReflexOptions options{};
		options.mode = sl::ReflexMode::eLowLatency;
		if (reinterpret_cast<PFun_slPCLSetOptions*>(pclSet)(pcl) != sl::Result::eOk ||
			reinterpret_cast<PFun_slPCLGetState*>(pclGet)(stats) != sl::Result::eOk ||
			reinterpret_cast<PFun_slReflexSetOptions*>(reflexSet)(options) != sl::Result::eOk)
		{
			VANS_LOG_WARN("[DLSS-G] Reflex or PCL setup failed");
			return;
		}
		fg.pingMessage = stats.statsWindowMessage;
		fg.minimum = state.minWidthOrHeight;
		fg.available = true;
		VANS_LOG("[DLSS-G] Reflex ready, minimum=" << fg.minimum << " maxGenerated=" << state.numFramesToGenerateMax);
#endif
	}

	void VansStreamlineRuntime::BeginSimulation(std::uint64_t packet)
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (!fg.available) return;
		// Main can build N while Render consumes N-1. A skipped Tick does not
		// enqueue a packet and its slot can safely be replaced by the next Tick.
		auto& pending = fg.pending[packet % 3];
		pending = {};
		sl::FrameToken* token = nullptr;
		if (reinterpret_cast<PFun_slGetNewFrameToken*>(m_GetNewFrameToken)(token, nullptr) != sl::Result::eOk ||
			!token || reinterpret_cast<PFun_slReflexSleep*>(fg.sleep)(*token) != sl::Result::eOk ||
			!Mark(fg.marker, token, sl::PCLMarker::eSimulationStart)) return;
		fg.simulation = token;
		pending = { packet, token };
		MSG msg{};
		if (fg.pingMessage && PeekMessageW(&msg, nullptr, fg.pingMessage, fg.pingMessage, PM_REMOVE))
			Mark(fg.marker, token, sl::PCLMarker::ePCLatencyPing);
#endif
	}

	void VansStreamlineRuntime::EndSimulation()
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (fg.simulation) Mark(fg.marker, fg.simulation, sl::PCLMarker::eSimulationEnd);
		fg.simulation = nullptr;
#endif
	}

	bool VansStreamlineRuntime::SetGenerationMode(bool enable)
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (!fg.available || enable == fg.enabled) return fg.enabled;
		sl::DLSSGOptions options{};
		options.mode = enable ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
		options.numFramesToGenerate = 1;
		options.onErrorCallback = ReportPresentationError;
		// Block the presenting queue until the tagged Vulkan inputs can be reused.
		options.queueParallelismMode = sl::DLSSGQueueParallelismMode::eBlockPresentingClientQueue;
		auto result = reinterpret_cast<PFun_slDLSSGSetOptions*>(fg.setOptions)(sl::ViewportHandle(0u), options);
		if (result != sl::Result::eOk)
		{
			fg.failed = true;
			VANS_LOG_WARN("[DLSS-G] SetOptions failed result=" << static_cast<int>(result));
			return false;
		}
		fg.enabled = enable;
		VANS_LOG("[DLSS-G] Requested multiplier=" << (enable ? 2 : 1));
		return enable;
#else
		return false;
#endif
	}

	void VansStreamlineRuntime::BeginRender(std::uint64_t packet, VkExtent2D extent, VkPresentModeKHR present)
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (!fg.available) return;
		auto& pending = fg.pending[packet % 3];
		fg.render = pending.packet == packet ? pending.token : nullptr;
		pending = {};
		fg.inputsReady = fg.tagged = false;
		fg.eligible = Mark(fg.marker, fg.render, sl::PCLMarker::eRenderSubmitStart) && !fg.failed &&
			extent.width >= fg.minimum && extent.height >= fg.minimum &&
			(present == VK_PRESENT_MODE_MAILBOX_KHR || present == VK_PRESENT_MODE_IMMEDIATE_KHR);
		if (!fg.eligible && !packet)
			VANS_LOG_WARN("[DLSS-G] Ineligible first frame size=" << extent.width << "x" << extent.height << " mode=" << present);
#endif
	}

	void VansStreamlineRuntime::BeginPresent()
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (!fg.available) return;
		const bool submit = Mark(fg.marker, fg.render, sl::PCLMarker::eRenderSubmitEnd);
		const bool present = Mark(fg.marker, fg.render, sl::PCLMarker::ePresentStart);
		SetGenerationMode(submit && present && fg.tagged && !fg.failed);
#endif
	}

	void VansStreamlineRuntime::EndPresent(VkResult result)
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (!fg.available) return;
		Mark(fg.marker, fg.render, sl::PCLMarker::ePresentEnd);
		fg.render = nullptr;
		if (!fg.enabled || (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)) return;
		sl::DLSSGState state{};
		auto query = reinterpret_cast<PFun_slDLSSGGetState*>(fg.getState)(sl::ViewportHandle(0u), state, nullptr);
		++fg.submitted;
		fg.presented += state.numFramesActuallyPresented;
		if (query != sl::Result::eOk || state.status != sl::DLSSGStatus::eOk)
		{
			VANS_LOG_WARN("[DLSS-G] State query=" << static_cast<int>(query) << " status=" << static_cast<unsigned>(state.status));
			fg.failed = true;
		}
		if (fg.submitted <= 4 || fg.submitted % 120 == 0)
			VANS_LOG("[DLSS-G] rendered=" << fg.submitted << " presented=" << fg.presented
				<< " last=" << state.numFramesActuallyPresented << " status=" << static_cast<unsigned>(state.status));
#endif
	}

	void VansStreamlineRuntime::ReleaseFrameGeneration()
	{
#if defined(VANS_HAS_STREAMLINE)
		auto& fg = m_Generation;
		if (!fg.available) return;
		SetGenerationMode(false);
		if (fg.submitted)
		{
			VANS_LOG("[DLSS-G] Retired rendered=" << fg.submitted << " presented=" << fg.presented);
			fg.submitted = fg.presented = 0;
		}
		fg.inputsReady = fg.tagged = fg.eligible = false;
		fg.render = nullptr;
#endif
	}
}
