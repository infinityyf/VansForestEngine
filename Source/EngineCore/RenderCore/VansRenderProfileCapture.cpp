#include "VansRenderProfileCapture.h"

#include "VansGraphicsDevice.h"
#include "VansRenderSystem.h"
#include "VansRenderThreadTransaction.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "../AssetCore/Serialization/VansDataPngEncoder.h"

#include <algorithm>
#include <cctype>
#include "VansRenderDiagnostics.h"
#include <filesystem>
#include <memory>
#include <limits>
#include <utility>
#include <nlohmann/json.hpp>

namespace VansGraphics
{
namespace
{
// The executor completes or rejects the read before the caller's output references expire.
template<class Read>
bool ReadDiagnostic(IVansRenderThreadTransactionExecutor& executor, Read read)
{
    struct Transaction final : IVansRenderThreadTransaction
    {
        explicit Transaction(Read operation) : capture(std::move(operation)) {}
        bool Execute(VansGraphicsDevice& device) override { return capture(device); }
        Read capture;
    };
    return executor.ExecuteRenderThreadTransaction(std::make_unique<Transaction>(std::move(read)));
}
}

VansRenderProfileCaptureOptions VansRenderProfileCaptureOptions::FromEnvironment()
{
	VansRenderProfileCaptureOptions options;
#if VANS_PROFILER_ENABLED
	if (const char* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_DUMP_DIR"))
		options.outputDirectory = value;
	if (const char* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_FIXED_WINDOW"))
		options.captureFixedWindow = std::string(value) == "1";
	if (const char* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES"))
	{
		char* end = nullptr;
		const unsigned long long parsed = std::strtoull(value, &end, 10);
		if (end != value && *end == '\0' && value[0] != '-') options.warmupFrames = parsed;
	}
	if (const char* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP"))
	{
		std::string normalized(value);
		std::transform(normalized.begin(), normalized.end(), normalized.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		options.exitAfterDump = normalized.empty() ||
			(normalized != "0" && normalized != "false" && normalized != "off" && normalized != "no");
	}
	if(const char* value=VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES"))
	{
		char* end=nullptr;
		const auto parsed=std::strtoull(value,&end,10);
		if(end!=value && *end=='\0' && value[0]!='-' && parsed>=2 &&
			parsed<=std::numeric_limits<std::uint32_t>::max())
			options.measurementFrames=static_cast<std::uint32_t>(parsed);
	}
    if(const char* value=VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY"))
        options.captureDisplay=std::string(value)=="1";
    if(const char* value=VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_CAPTURE_GI_VIEWS"))
        options.captureGIViews=std::string(value)=="1";
    if (const char* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_CAPTURE_PATH_TRACING"))
        options.capturePathTracing = std::string(value) == "1";
    if (const char* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_CAPTURE_SKY_LIGHTING"))
        options.captureSkyLighting = std::string(value) == "1";
#endif
	return options;
}

VansRenderProfileCapture::VansRenderProfileCapture(VansRenderProfileCaptureOptions options)
	: m_Options(std::move(options)) {}

VansRenderProfileCapture::~VansRenderProfileCapture()
{
#if VANS_PROFILER_ENABLED
	if (IsConfigured()) Vans::VansProfiler::Get().CancelStableCapture();
#endif
}

bool VansRenderProfileCapture::PrepareFrame(bool sceneReady, std::chrono::steady_clock::time_point now,
    IVansRenderThreadTransactionExecutor* transactions)
{
#if VANS_PROFILER_ENABLED
	if (!IsConfigured() || m_Dumped) return false;
	auto& profiler = Vans::VansProfiler::Get();
	if (!sceneReady)
	{
		m_ReadyFrames = 0;
		m_LastStableWindows = 0;
		m_LastRestarts = 0;
		profiler.CancelStableCapture();
		return false;
	}
	if (m_ReadyFrames == 0)
	{
        if (m_Options.captureSkyLighting && transactions && !m_SkyLightingCaptureAttempted)
        {
            m_SkyLightingCaptureAttempted = true;
            std::string error;
            const auto directory = (std::filesystem::path(m_Options.outputDirectory) / "sky_lighting").u8string();
            if (ReadDiagnostic(*transactions, [&](VansGraphicsDevice& device) {
                return device.CaptureSkyLighting(directory, error);
            }))
                VANS_LOG("[Profiler] Shared sky lighting diagnostic resources captured before warmup");
            else
                VANS_LOG_ERROR("[Profiler] Sky lighting capture failed: " << (error.empty() ? "readback transaction was rejected" : error));
            now = std::chrono::steady_clock::now();
        }
		m_ReadyAt = now;
		VANS_LOG("[Profiler] Scene ready; starting warmup, minimum "<<m_Options.warmupSeconds<<" seconds and "
			<< m_Options.warmupFrames << " frames");
	}
	++m_ReadyFrames;
	const double readySeconds = std::chrono::duration<double>(now - m_ReadyAt).count();
	if (m_ReadyFrames < m_Options.warmupFrames || readySeconds < m_Options.warmupSeconds) return false;
	if (!profiler.GetStableCapture().IsActive())
	{
		profiler.SetPaused(false);
		auto settings=Vans::VansProfileCapture::Settings{};
		if(m_Options.measurementFrames)settings.measurementFrames=*m_Options.measurementFrames;
        settings.minimumMeasurementSeconds=m_Options.minimumMeasurementSeconds;
		settings.requireStableMeasurement = m_Options.requireStableMeasurement && !m_Options.captureFixedWindow;
		if (m_Options.captureFixedWindow) settings.stableWindows = 0;
		profiler.StartStableCapture(settings);
		VANS_LOG("[Profiler] Warmup finished after " << readySeconds << " seconds / "
			<< m_ReadyFrames << " frames; " << (m_Options.captureFixedWindow
				? "recording a fixed window including timing spikes" : "checking CPU/GPU timing stability"));
	}
	return true;
#else
	(void)sceneReady; (void)now; (void)transactions;
	return false;
#endif
}

bool VansRenderProfileCapture::FinishFrame(bool capturedThisFrame, IVansRenderThreadTransactionExecutor& transactions)
{
#if VANS_PROFILER_ENABLED
	if (!capturedThisFrame || m_Dumped || !IsConfigured()) return false;
	auto& profiler = Vans::VansProfiler::Get();
	const auto& capture = profiler.GetStableCapture();
	if (capture.GetStableWindows() != m_LastStableWindows || capture.GetRestartCount() != m_LastRestarts)
	{
		m_LastStableWindows = capture.GetStableWindows();
		m_LastRestarts = capture.GetRestartCount();
		VANS_LOG("[Profiler] Stability windows=" << capture.GetStableWindows()
			<< "/3 restarts=" << capture.GetRestartCount() << " missingFrames=" << capture.GetMissingFrames());
	}
	if (capture.GetPhase() != Vans::VansProfileCapture::Phase::Complete) return false;
	const bool saved = DumpReport();
	m_Dumped = true;
	if (saved)
	{
		profiler.DumpFrameJson(m_Options.outputDirectory.c_str(), capture.GetSamples().back().frameIndex);
		profiler.DumpTraceJson(m_Options.outputDirectory.c_str());
		VansGpuMemorySnapshot memorySnapshot{};
        std::string allocationMap,allocationMapError;
		if (ReadDiagnostic(transactions, [&](VansGraphicsDevice& device) {
			memorySnapshot = device.QueryGpuMemorySnapshot();
			if (memorySnapshot.available && !device.CaptureGpuMemoryAllocationMap(allocationMap, allocationMapError))
				allocationMap.clear();
			return true;
		}) && memorySnapshot.available)
		{
			const nlohmann::ordered_json memoryReport = {
				{"source", "VMA"}, {"samplePoint", "afterStableCapture"},
				{"allocationCount", memorySnapshot.allocationCount}, {"blockCount", memorySnapshot.blockCount},
				{"allocationBytes", memorySnapshot.allocationBytes}, {"blockBytes", memorySnapshot.blockBytes},
				{"deviceLocalAllocationBytes", memorySnapshot.deviceLocalAllocationBytes},
				{"deviceLocalBlockBytes", memorySnapshot.deviceLocalBlockBytes}
			};
			const std::filesystem::path directory(m_Options.outputDirectory);
			if (!Vans::VansProfileCapture::WriteArtifact(directory / "gpu_memory_snapshot.json", memoryReport.dump(2)))
				VANS_LOG_ERROR("[Profiler] VMA memory snapshot could not be saved");
            if(!allocationMap.empty())
            {
				if (!Vans::VansProfileCapture::WriteArtifact(directory / "gpu_allocation_map.json", allocationMap))
					VANS_LOG_ERROR("[Profiler] VMA allocation map could not be saved");
            }
            else if(!allocationMapError.empty())VANS_LOG_WARN("[Profiler] "<<allocationMapError);
		}
		else VANS_LOG_ERROR("[Profiler] VMA memory snapshot is unavailable");
        DumpDiagnosticViews(transactions);
		VANS_LOG("[Profiler] Stable capture saved samples=" << capture.GetSamples().size()
			<< " first=" << capture.GetSamples().front().frameIndex << " last=" << capture.GetSamples().back().frameIndex
			<< " restarts=" << capture.GetRestartCount() << " to " << m_Options.outputDirectory);
	}
	else VANS_LOG_ERROR("[Profiler] Stable capture report could not be saved");
	profiler.CancelStableCapture();
	return m_Options.exitAfterDump;
#else
	(void)capturedThisFrame; (void)transactions;
	return false;
#endif
}

void VansRenderProfileCapture::DumpIncomplete(IVansRenderThreadTransactionExecutor& transactions,
	VansRenderSystemState state) const
{
#if VANS_PROFILER_ENABLED
	if (!IsConfigured() || m_Dumped) return;
	auto& profiler = Vans::VansProfiler::Get();
	if (state == VansRenderSystemState::Fatal)
	{
		// Neither view readbacks nor a host metadata callback may re-enter a failed renderer.
		const auto& capture = profiler.GetStableCapture();
		const nlohmann::ordered_json failure = {
			{"accepted", false}, {"reason", "renderSystemFatal"}, {"readyFrames", m_ReadyFrames},
			{"warmupFrames", m_Options.warmupFrames}, {"captureActive", capture.IsActive()},
			{"samples", capture.GetSamples().size()}
		};
		const auto directory = std::filesystem::path(m_Options.outputDirectory);
		if (!Vans::VansProfileCapture::WriteArtifact(directory / "profile_failure.json", failure.dump(2)))
			VANS_LOG_ERROR("[Profiler] Could not save the fatal capture status");
		if (capture.IsActive() && capture.GetPhase() != Vans::VansProfileCapture::Phase::Complete)
			capture.DumpJson(m_Options.outputDirectory.c_str(), nullptr);
		VANS_LOG_WARN("[Profiler] Render system failed after " << m_ReadyFrames
			<< " ready frames. Skipping GPU readback.");
	}
	else
	{
		DumpReport();
		DumpDiagnosticViews(transactions);
	}
	profiler.DumpFrameJson(m_Options.outputDirectory.c_str());
	profiler.DumpTraceJson(m_Options.outputDirectory.c_str());
	VANS_LOG("[Profiler] Capture ended before stability/measurement completed, no performance acceptance");
#else
	(void)transactions; (void)state;
#endif
}

bool VansRenderProfileCapture::DumpReport() const
{
#if VANS_PROFILER_ENABLED
	const auto& capture = Vans::VansProfiler::Get().GetStableCapture();
	if (!capture.IsActive()) return false;
	nlohmann::json metadata;
	if (m_Options.collectMetadata)
	{
		try
		{
			metadata = m_Options.collectMetadata();
		}
		catch (const std::exception& error)
		{
			VANS_LOG_ERROR("[Profiler] Capture metadata unavailable: " << error.what());
		}
	}
	return capture.DumpJson(m_Options.outputDirectory.c_str(), metadata.is_object() ? &metadata : nullptr);
#else
	return false;
#endif
}

void VansRenderProfileCapture::DumpDiagnosticViews(IVansRenderThreadTransactionExecutor& transactions) const
{
#if VANS_PROFILER_ENABLED
    if (m_Options.capturePathTracing)
    {
        std::string error;
        const auto directory = (std::filesystem::path(m_Options.outputDirectory) / "path_tracing").u8string();
        if (!ReadDiagnostic(transactions, [&](VansGraphicsDevice& device) { return device.CapturePathTracing(directory, error); }))
            VANS_LOG_ERROR("[Profiler] Path tracing capture failed: " << error);
    }
    if(m_Options.captureGIViews)
    {
        std::string error;
        const auto directory = (std::filesystem::path(m_Options.outputDirectory) / "gi_views").u8string();
        if (!ReadDiagnostic(transactions, [&](VansGraphicsDevice& device) {
            return device.CaptureGIViews(directory, error);
        }))
            VANS_LOG_ERROR("[Profiler] GI view capture failed: "<<error);
        else VANS_LOG("[Profiler] GI diagnostic views captured after measurement");
    }
    if(m_Options.captureDisplay)
    {
        std::string error;
        if(!SaveDisplay(transactions,(std::filesystem::path(m_Options.outputDirectory)/"final_display.png").u8string(),error))
            VANS_LOG_ERROR("[Profiler] Final display capture failed: "<<error);
        else VANS_LOG("[Profiler] Final display captured after measurement");
    }
#else
    (void)transactions;
#endif
}

bool VansRenderProfileCapture::SaveDisplay(IVansRenderThreadTransactionExecutor& transactions,
    const std::string& path,std::string& error)
{
    error.clear();
    try
    {
        VansDisplayCapture display;
        if (!ReadDiagnostic(transactions, [&](VansGraphicsDevice& device) {
            return device.CaptureFinalDisplay(display, error);
        }))
        {if(error.empty())error="Display readback transaction failed";return false;}
        if(!display.width || !display.height || display.rgb.size()!=size_t(display.width)*display.height*3)
        {error="Display readback has invalid dimensions";return false;}
        std::vector<uint8_t> rgba(size_t(display.width)*display.height*4,255);
        for(size_t pixel=0;pixel<display.rgb.size()/3;++pixel)
            std::copy_n(display.rgb.data()+pixel*3,3,rgba.data()+pixel*4);
        std::string png;
        if(!Vans::VansDataPngEncoder::EncodeRGBA8(display.width,display.height,rgba,png,error))return false;
        const auto target=std::filesystem::u8path(path);
        std::filesystem::create_directories(target.parent_path());
		if (!Vans::VansProfileCapture::WriteArtifact(target, png, false))
		{error="Display PNG could not be saved";return false;}
        return true;
    }
    catch(const std::exception& exception){error=exception.what();return false;}
}

}
