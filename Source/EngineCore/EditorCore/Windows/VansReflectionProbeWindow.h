#pragma once

#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/ReflectionProbeDTOs.h"
#include <string>

namespace VansGraphics
{
	class VansReflectionProbeWindow : public VansBaseWindowComponent
	{
	public:

	private:
		std::string m_PlacementScene;
		Vans::EditorAPI::ReflectionProbePlacementSettingsSnapshot m_PlacementDraft;
		bool m_PlacementDirty = false;
		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;
	};
}
