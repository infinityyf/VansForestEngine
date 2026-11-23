#pragma once
#include "VansBaseWindowComponent.h"

#include <string>
namespace Vans::EditorAPI { class IRenderEditorAPI; }
namespace VansGraphics
{
	class VansEditorWorkspaces;

	class VansRenderDebugWindow : public VansBaseWindowComponent
	{
	public:
		explicit VansRenderDebugWindow(const VansEditorWorkspaces& workspaces) : m_Workspaces(workspaces) {}
		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
		void ShowWindow(Vans::EditorAPI::IRenderEditorAPI&);

	private:
		const VansEditorWorkspaces& m_Workspaces;
		int m_BufferGroup = 0;
		std::string m_SelectedResourceKey;
	};
}
