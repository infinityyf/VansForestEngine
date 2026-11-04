#pragma once
#include "VansBaseWindowComponent.h"
namespace VansGraphics
{
	class VansRenderDebugWindow : public VansBaseWindowComponent
	{
	public:

	private:
		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
	};
}
