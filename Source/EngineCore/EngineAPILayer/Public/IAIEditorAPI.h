#pragma once

#include "AIEditorDTOs.h"

namespace Vans::EditorAPI
{
	class IAIEditorAPI
	{
	public:
		virtual ~IAIEditorAPI() = default;
		virtual VansAIDiagnosticsSnapshot GetAIDiagnosticsSnapshot() const = 0;
	};
}
