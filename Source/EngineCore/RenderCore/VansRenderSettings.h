#pragma once

#include "VansRenderRuntimeConfig.h"

#include <variant>

namespace VansGraphics
{
	class VansGraphicsDevice;
	class IVansRenderThreadTransactionExecutor;

	struct VansUpscalerSettingsChange
	{
		VansUpscalerConfig config;
		VansRenderOutputConfig output;
	};

	struct VansRefreshPipelineCachePath {};

	using VansRenderSettingsChange = std::variant<VansRenderRuntimeConfig, VansUpscalerSettingsChange,
		VansCommandRecordingConfig, VansTransparencyConfig, VansSparseVolumeQuality, VansPathTracingConfig, VansRefreshPipelineCachePath>;

	struct VansRenderSettingsResult
	{
		bool accepted = false;
		VansUpscalerConfig effective;
		VansUpscalerFallbackReason fallbackReason = VansUpscalerFallbackReason::None;
		std::string fallbackMessage;
		VansExtent2D renderExtent;
		VansExtent2D outputExtent;
		std::string error;
	};

	// An executor applies runtime changes in render-thread order. A caller that
	// owns an unbound backend can apply at its own maintenance safe point.
	VansRenderSettingsResult ApplyRenderSettings(VansGraphicsDevice& backend,
		IVansRenderThreadTransactionExecutor* executor, VansRenderSettingsChange change);
}
