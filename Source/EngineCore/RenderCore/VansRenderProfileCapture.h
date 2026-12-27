#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <nlohmann/json_fwd.hpp>

namespace VansGraphics
{
class IVansRenderThreadTransactionExecutor;
enum class VansRenderSystemState;

struct VansRenderProfileCaptureOptions
{
	std::string outputDirectory;
	std::uint64_t warmupFrames = 128;
	double warmupSeconds=30.0,minimumMeasurementSeconds=0.0;
	bool requireStableMeasurement=true;
	bool captureFixedWindow = false;
	std::optional<std::uint32_t> measurementFrames;
	bool exitAfterDump = false;
    bool captureDisplay = false;
    bool captureGIViews = false;
    bool capturePathTracing = false;
    bool captureSkyLighting = false;
	std::function<nlohmann::json()> collectMetadata;

	static VansRenderProfileCaptureOptions FromEnvironment();
};

// Host 持有的可选采样会话；不拥有主帧边界，也不改变正常帧提交顺序。
class VansRenderProfileCapture final
{
public:
	explicit VansRenderProfileCapture(VansRenderProfileCaptureOptions options);
	~VansRenderProfileCapture();
	VansRenderProfileCapture(const VansRenderProfileCapture&) = delete;
	VansRenderProfileCapture& operator=(const VansRenderProfileCapture&) = delete;

	bool PrepareFrame(bool sceneReady, std::chrono::steady_clock::time_point now,
        IVansRenderThreadTransactionExecutor* transactions = nullptr);
	// 返回关闭请求，由 Host 走原有退出流程。仅完成稳态测量后读取一次显存快照。
	bool FinishFrame(bool capturedThisFrame, IVansRenderThreadTransactionExecutor& transactions);
	// Fatal exits may only save host data, including during warmup.
	void DumpIncomplete(IVansRenderThreadTransactionExecutor& transactions, VansRenderSystemState state) const;
	bool IsConfigured() const { return !m_Options.outputDirectory.empty(); }
	bool IsFinished() const { return m_Dumped; }
    // Explicit visual inspection only. Retires submitted work and reads the
    // actual display; callers must exclude this operation from FPS acceptance.
    static bool SaveDisplay(IVansRenderThreadTransactionExecutor& transactions,
        const std::string& path,std::string& error);

private:
	bool DumpReport() const;
    void DumpDiagnosticViews(IVansRenderThreadTransactionExecutor& transactions) const;
	VansRenderProfileCaptureOptions m_Options;
	std::chrono::steady_clock::time_point m_ReadyAt{};
	std::uint64_t m_ReadyFrames = 0;
	std::uint32_t m_LastStableWindows = 0;
	std::uint64_t m_LastRestarts = 0;
	bool m_Dumped = false;
    bool m_SkyLightingCaptureAttempted = false;
};
}
