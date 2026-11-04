#pragma once

#include "MotionMatchingDTOs.h"

namespace Vans::EditorAPI
{
	class IMotionMatchingEditorAPI
	{
	public:
		virtual ~IMotionMatchingEditorAPI() = default;
		virtual MotionMatchingDebugSnapshot GetMotionMatchingDebugSnapshot() const = 0;
	};
}
