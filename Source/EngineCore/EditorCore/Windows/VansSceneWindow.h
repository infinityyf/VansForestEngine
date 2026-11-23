#pragma once
#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/EditorMathDTOs.h"
#include "../../EngineAPILayer/Public/PcgEditorDTOs.h"
#include "../../EngineAPILayer/Public/PcgSplineDTOs.h"
#include "../VansGizmos.h"
#include "../VansEditorCameraController.h"
#include "../VansEditorWidgets.h"
#include <string>
#include <vector>
#include <memory>

namespace Vans
{
	class VansSceneEditService;
}
namespace Vans::EditorAPI { class IPcgEditorAPI; class INavigationEditorAPI; }

namespace VansGraphics
{
	class VansCamera;
	struct VansEditorDebugViewState;
	struct VansEditorSceneInputRegion
	{
		ImGuiID viewportId = 0;
		ImVec2 origin{};
		ImVec2 size{};
		VansEditorWidgets::ViewportImageInteraction interaction;
	};

	class VansSceneWindow : public VansBaseWindowComponent
	{
	public:
		explicit VansSceneWindow(VansEditorDebugViewState& debugViewState)
			: m_DebugViewState(debugViewState)
		{
		}

        const VansEditorSceneInputRegion& InputRegion() const { return m_InputRegion; }
		void SetSceneEditService(Vans::VansSceneEditService* sceneEdits)
		{
			m_SceneEdits = sceneEdits;
		}

		void RegistCamera(VansCamera* camera)
		{
			m_Camera = camera;
		}

	private:
		VansEditorDebugViewState& m_DebugViewState;

        VansEditorSceneInputRegion m_InputRegion;
		VansGraphics::VansCamera* m_Camera = nullptr;
		Vans::VansSceneEditService* m_SceneEdits = nullptr;
		VansEditorCameraController m_CameraController;
		bool m_ObjectPickPressed = false;
		ImVec2 m_ObjectPickStart;
		bool m_TerrainBrushDragging = false;
		bool m_TerrainBrushHit = false;
		Vans::EditorAPI::Vec3 m_TerrainBrushWorldPosition;
		bool m_PcgBrushDragging = false;
		Vans::EditorAPI::PcgBrushTarget m_PcgDragTarget;
		std::string m_PcgBrushMessage;
		bool m_SplineGizmoDragging=false;
		int m_SplineHandle=0;
		Vans::EditorAPI::PcgSplineEditRequest m_SplineGizmoEdit;
		std::string m_SplineGizmoPoint;
		void FinishSplineGizmo(Vans::EditorAPI::IPcgEditorAPI&,bool cancel);
		void DrawSplineTools(Vans::EditorAPI::IPcgEditorAPI&,const Vans::EditorAPI::PcgSplineSnapshot&,
			glm::vec2 origin,glm::vec2 size,bool mouseInside);

		VansGizmos m_Gizmos;
        struct NavigationToolState;
        std::shared_ptr<NavigationToolState> m_NavigationTools;
        void DrawNavigationPreviewToolbar(Vans::EditorAPI::INavigationEditorAPI&);
        bool DrawNavigationPreview(Vans::EditorAPI::INavigationEditorAPI&,const glm::mat4& viewProjection,
            glm::vec2 origin,glm::vec2 size,bool interactive);
        bool DrawClothAuthoring(Vans::EditorAPI::IEngineEditorAPI&,const glm::mat4& viewProjection,
            glm::vec2 origin,glm::vec2 size,bool interactive);
		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;
	};
}
