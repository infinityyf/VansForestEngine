#pragma once

#include "VansBaseWindowComponent.h"
#include <imgui.h>
#include <string>

namespace VansGraphics
{
	struct VansEditorDebugViewState;

	class VansSkeletonDebugWindow final : public VansBaseWindowComponent
	{
	public:
		explicit VansSkeletonDebugWindow(VansEditorDebugViewState& debugViewState)
			: m_DebugViewState(debugViewState)
		{
		}

		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;

	private:
		VansEditorDebugViewState& m_DebugViewState;
		ImGuiTextFilter m_Filter;
		ImGuiID m_InspectedRig = 0;
		std::string m_InspectedBone;
	};
}
