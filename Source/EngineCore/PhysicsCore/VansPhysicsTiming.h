#pragma once

#include <cmath>
#include <cstdint>

namespace VansEngine
{
	struct VansPhysicsTiming
	{
		static constexpr std::uint32_t kMaximumSupportedSubsteps = 16;
		static constexpr std::uint32_t kMaximumSupportedClothSteps = 16;
        static constexpr double kMinimumClothFixedTimeStep = 0.001;
        static constexpr double kMaximumClothFixedTimeStep = static_cast<double>(1.0f / 30.0f);

		float fixedTimeStep = 1.0f / 60.0f;
		std::uint32_t maximumSubsteps = 8;
		float clothFixedTimeStep = 1.0f / 120.0f;
		std::uint32_t clothMaximumSteps = 8;

		bool IsValid() const
		{
			return std::isfinite(fixedTimeStep) && fixedTimeStep > 0.0f &&
				maximumSubsteps > 0 && maximumSubsteps <= kMaximumSupportedSubsteps &&
				std::isfinite(clothFixedTimeStep) && clothFixedTimeStep >= kMinimumClothFixedTimeStep && clothFixedTimeStep <= kMaximumClothFixedTimeStep &&
				clothMaximumSteps > 0 && clothMaximumSteps <= kMaximumSupportedClothSteps;
		}
	};
}
