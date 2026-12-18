#pragma once

#include "VansUpscalerTypes.h"

#include <string>

namespace VansGraphics
{
	struct VansUpscaleResolution
	{
		VansExtent2D renderExtent;
		VansExtent2D outputExtent;
		float mipBias = 0.0f;
		bool valid = false;
		std::string error;
	};

	class VansUpscaleResolutionPolicy
	{
	public:
		static constexpr std::uint32_t MinimumOutputWidth = 320u;
		static constexpr std::uint32_t MinimumOutputHeight = 180u;
		static constexpr std::uint32_t MaximumOutputDimension = 16384u;

		static bool ValidateConfig(
			const VansUpscalerConfig& config,
			std::string& error);
		static bool ValidateOutputExtent(
			VansExtent2D outputExtent,
			bool allowWindowExtent,
			std::uint32_t deviceMaximumDimension,
			std::string& error);
		static VansExtent2D FitRuntimeOutput(VansExtent2D requested, std::uint32_t deviceLimit,
			std::uint64_t budget, std::uint64_t usage, std::uint64_t reserved, VansExtent2D resident = {});
		static VansUpscaleResolution Resolve(
			const VansUpscalerConfig& config,
			VansExtent2D outputExtent,
			VansExtent2D backendRecommendedRenderExtent = {});
		static float GetFSRScale(VansUpscaleQualityMode quality);
		static float ComputeMipBias(VansExtent2D renderExtent, VansExtent2D outputExtent);
	};
}
