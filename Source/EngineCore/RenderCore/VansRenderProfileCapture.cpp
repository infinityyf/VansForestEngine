#include "VansRenderProfileCapture.h"

#include "VansGraphicsDevice.h"
#include "VansRenderThreadTransaction.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "../AssetCore/Serialization/VansDataPngEncoder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <limits>
#include <utility>
#include <nlohmann/json.hpp>

namespace VansGraphics
{
namespace
{
class VansGpuMemoryReadTransaction final : public IVansRenderThreadTransaction
{
public:
	explicit VansGpuMemoryReadTransaction(VansGpuMemorySnapshot& output) : m_Output(output) {}
	bool Execute(VansGraphicsDevice& device) override
	{
		m_Output = device.QueryGpuMemorySnapshot();
		return true;
	}
private:
	VansGpuMemorySnapshot& m_Output;
};
class VansDisplayReadTransaction final : public IVansRenderThreadTransaction
{
public:
    VansDisplayReadTransaction(VansDisplayCapture& output,std::string& error):m_Output(output),m_Error(error){}
    bool Execute(VansGraphicsDevice& device) override{return device.CaptureFinalDisplay(m_Output,m_Error);}
private:
    VansDisplayCapture& m_Output;
    std::string& m_Error;
};
}

VansRenderProfileCaptureOptions VansRenderProfileCaptureOptions::FromEnvironment()
{
	VansRenderProfileCaptureOptions options;
#if VANS_PROFILER_ENABLED
	if (const char* value = std::getenv("FORESTENGINE_GPU_PROFILE_DUMP_DIR"))
		options.outputDirectory = value;
	if (const char* value = std::getenv("FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES"))
	{
		char* end = nullptr;
		const unsigned long long parsed = std::strtoull(value, &end, 10);
		if (end != value && *end == '\0' && value[0] != '-') options.warmupFrames = parsed;
	}
	if (const char* value = std::getenv("FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP"))
	{
		std::string normalized(value);
		std::transform(normalized.begin(), normalized.end(), normalized.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		options.exitAfterDump = normalized.empty() ||
			(normalized != "0" && normalized != "false" && normalized != "off" && normalized != "no");
	}
	if(const char* value=std::getenv("FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES"))
	{
		char* end=nullptr;
		const auto parsed=std::strtoull(value,&end,10);
		if(end!=value && *end=='\0' && value[0]!='-' && parsed>=2 &&
			parsed<=std::numeric_limits<std::uint32_t>::max())
			options.measurementFrames=static_cast<std::uint32_t>(parsed);
	}
    if(const char* value=std::getenv("FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY"))
        options.captureDisplay=std::string(value)=="1";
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

bool VansRenderProfileCapture::PrepareFrame(bool sceneReady, std::chrono::steady_clock::time_point now)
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
		m_ReadyAt = now;
		VANS_LOG("[Profiler] Scene ready; starting warmup, minimum 30 seconds and "
			<< m_Options.warmupFrames << " frames");
	}
	++m_ReadyFrames;
	const double readySeconds = std::chrono::duration<double>(now - m_ReadyAt).count();
	if (m_ReadyFrames < m_Options.warmupFrames || readySeconds < 30.0) return false;
	if (!profiler.GetStableCapture().IsActive())
	{
		profiler.SetPaused(false);
		auto settings=Vans::VansProfileCapture::Settings{};
		if(m_Options.measurementFrames)settings.measurementFrames=*m_Options.measurementFrames;
		profiler.StartStableCapture(settings);
		VANS_LOG("[Profiler] Warmup finished after " << readySeconds << " seconds / "
			<< m_ReadyFrames << " frames; checking CPU/GPU timing stability");
	}
	return true;
#else
	(void)sceneReady; (void)now;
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
	const bool saved = capture.DumpJson(m_Options.outputDirectory.c_str());
	m_Dumped = true;
	if (saved)
	{
		profiler.DumpFrameJson(m_Options.outputDirectory.c_str(), capture.GetSamples().back().frameIndex);
		profiler.DumpTraceJson(m_Options.outputDirectory.c_str());
		VansGpuMemorySnapshot memorySnapshot{};
		if (transactions.ExecuteRenderThreadTransaction(std::make_unique<VansGpuMemoryReadTransaction>(memorySnapshot))
			&& memorySnapshot.available)
		{
			const nlohmann::ordered_json memoryReport = {
				{"source", "VMA"}, {"samplePoint", "afterStableCapture"},
				{"allocationCount", memorySnapshot.allocationCount}, {"blockCount", memorySnapshot.blockCount},
				{"allocationBytes", memorySnapshot.allocationBytes}, {"blockBytes", memorySnapshot.blockBytes},
				{"deviceLocalAllocationBytes", memorySnapshot.deviceLocalAllocationBytes},
				{"deviceLocalBlockBytes", memorySnapshot.deviceLocalBlockBytes}
			};
			std::ofstream memoryFile(std::filesystem::path(m_Options.outputDirectory) / "gpu_memory_snapshot.json", std::ios::binary);
			if (memoryFile) { memoryFile << memoryReport.dump(2) << '\n'; memoryFile.flush(); }
			if (!memoryFile) VANS_LOG_ERROR("[Profiler] VMA memory snapshot could not be saved");
		}
		else VANS_LOG_ERROR("[Profiler] VMA memory snapshot is unavailable");
        DumpDisplay(transactions);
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

void VansRenderProfileCapture::DumpIncomplete(IVansRenderThreadTransactionExecutor& transactions) const
{
#if VANS_PROFILER_ENABLED
	if (!IsConfigured() || m_Dumped) return;
	auto& profiler = Vans::VansProfiler::Get();
	profiler.GetStableCapture().DumpJson(m_Options.outputDirectory.c_str());
	profiler.DumpFrameJson(m_Options.outputDirectory.c_str());
		profiler.DumpTraceJson(m_Options.outputDirectory.c_str());
    DumpDisplay(transactions);
	VANS_LOG("[Profiler] Capture ended before stability/measurement completed, no performance acceptance");
#else
    (void)transactions;
#endif
}
void VansRenderProfileCapture::DumpDisplay(IVansRenderThreadTransactionExecutor& transactions) const
{
#if VANS_PROFILER_ENABLED
        if(m_Options.captureDisplay)
        {
            VansDisplayCapture display;std::string error;
            if(transactions.ExecuteRenderThreadTransaction(std::make_unique<VansDisplayReadTransaction>(display,error)))
            {
                std::vector<uint8_t> rgba(size_t(display.width)*display.height*4,255);
                for(size_t pixel=0;pixel<display.rgb.size()/3;++pixel)
                    std::copy_n(display.rgb.data()+pixel*3,3,rgba.data()+pixel*4);
                std::string png;
                if(!Vans::VansDataPngEncoder::EncodeRGBA8(display.width,display.height,rgba,png,error))
                    VANS_LOG_ERROR("[Profiler] Final display encoding failed: "<<error);
                else {
                    std::ofstream file(std::filesystem::path(m_Options.outputDirectory)/"final_display.png",std::ios::binary);
                    file.write(png.data(),std::streamsize(png.size()));
                    if(!file)VANS_LOG_ERROR("[Profiler] Final display capture could not be saved");
                    else VANS_LOG("[Profiler] Final display captured after measurement: "<<display.width<<'x'<<display.height);
                }
            }
            else VANS_LOG_ERROR("[Profiler] Final display capture failed: "<<error);
        }
#else
    (void)transactions;
#endif
}

}
