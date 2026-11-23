#pragma once

#include "VansBaseWindowComponent.h"
#include <imgui.h>

namespace VansGraphics
{
	struct VansEditorDebugViewState;

	class VansMotionMatchingDebugWindow final : public VansBaseWindowComponent
	{
	public:
		explicit VansMotionMatchingDebugWindow(VansEditorDebugViewState& debugViewState)
			: m_DebugViewState(debugViewState)
		{
		}

		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;

	private:
		VansEditorDebugViewState& m_DebugViewState;
		ImGuiTextFilter m_CandidateFilter;
	};
}
