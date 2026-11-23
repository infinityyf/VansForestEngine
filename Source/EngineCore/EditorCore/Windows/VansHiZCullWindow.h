#pragma once

#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/EngineDTOs.h"

#include <vector>

namespace Vans::EditorAPI { class IRenderEditorAPI; }

namespace VansGraphics
{
	struct VansEditorDebugViewState;

	class VansHiZCullWindow final : public VansBaseWindowComponent
	{
	public:
		explicit VansHiZCullWindow(VansEditorDebugViewState& debugViewState)
			: m_DebugViewState(debugViewState)
		{
		}

		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;
		void ShowWindow(Vans::EditorAPI::IRenderEditorAPI& renderAPI);

	private:
		VansEditorDebugViewState& m_DebugViewState;
		std::vector<Vans::EditorAPI::MainCameraHiZCulledNodeSnapshot> m_CulledNodes;
	};
}
