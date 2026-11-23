#define IMGUI_DEFINE_MATH_OPERATORS
#include "../VansEditorConfiguration.h"
#include "VansSceneWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "imgui.h"
#include "../VansEditorWidgets.h"
#include "backends/imgui_impl_glfw.h"
#include "ImGuizmo.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdio>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "../../Util/VansSceneViewMath.h"
#include "../VansScenePickingService.h"
#include "../VansSceneViewCommands.h"
#include "../../AuthoringCore/VansEditorObjectReference.h"
#include "../VansSceneAssetPlacementService.h"
#include "../VansEditorWindow.h"
#include "../VansEditorSelectionService.h"
#include "../VansEditorDebugViewState.h"
#include "../VansSceneEditService.h"
#include "../../VansTimer.h"
#include "../../Util/VansLog.h"
#include "../../EngineAPILayer/Public/IGAFEditorAPI.h"
#include "../../EngineAPILayer/Public/IMotionMatchingEditorAPI.h"
#include "../../EngineAPILayer/Public/IPcgEditorAPI.h"
#include "../../EngineAPILayer/Public/IPlayModeEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "../../EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneInteractionEditorAPI.h"
#include "../../EngineAPILayer/Public/ITerrainEditorAPI.h"
#include "../../EngineAPILayer/Public/IVehicleEditorAPI.h"
#include "../../EngineAPILayer/Public/INavigationEditorAPI.h"
#include "VansGAFDebuggerWindow.h"
#include "VansSceneAnimationPreviewWindow.h"

namespace
{
void DrawSceneViewOverlay(const ImVec2& origin, const ImVec2& size, VansGraphics::VansCamera& camera,
    const Vans::EditorAPI::RenderTexturePreview& preview)
{
    using namespace VansGraphics;
    auto* draw = ImGui::GetWindowDrawList();
    const float scale = VansEditorTheme::ContentScale();
    const ImVec2 end = origin + size;
    const auto textColor = VansEditorTheme::ColorU32(VansEditorColor::Text);
    const auto shadow = VansEditorTheme::ColorU32(VansEditorColor::Surface0, 0.78f);

    draw->PushClipRect(origin, end, true);
    if (size.x >= 86.0f * scale && size.y >= 86.0f * scale)
    {
        struct Axis
        {
            glm::vec3 direction;
            const char* name;
            unsigned color;
        };
        const glm::mat3 view(camera.GetViewMatrix());
        std::array<Axis, 3> axes{{
            {view[0], "X", 0xEE5C52},
            {view[1], "Y", 0x8DD260},
            {view[2], "Z", 0x559FEE}
        }};
        std::sort(axes.begin(), axes.end(),
            [](const Axis& a, const Axis& b) { return a.direction.z < b.direction.z; });
        const ImVec2 center(end.x - 36.0f * scale, origin.y + 34.0f * scale);
        for (const auto& axis : axes)
        {
            const auto color = ImGui::GetColorU32(VansEditorTheme::FromSRGB(axis.color));
            const ImVec2 plane(axis.direction.x, -axis.direction.y);
            const ImVec2 tip = center + plane * (20.0f * scale);
            const float length = std::sqrt(plane.x * plane.x + plane.y * plane.y);
            if (length < 0.12f)
            {
                draw->AddCircleFilled(center, 3.5f * scale, color);
                continue;
            }
            const ImVec2 direction = plane * (1.0f / length);
            const ImVec2 normal(-direction.y, direction.x);
            const ImVec2 base = tip - direction * (6.0f * scale);
            draw->AddLine(center, base, shadow, 4.0f * scale);
            draw->AddLine(center, base, color, 2.0f * scale);
            draw->AddTriangleFilled(tip, base + normal * (3.5f * scale), base - normal * (3.5f * scale), color);
            const ImVec2 label = tip + direction * (9.0f * scale) - ImGui::CalcTextSize(axis.name) * 0.5f;
            draw->AddText(label + ImVec2(scale, scale), shadow, axis.name);
            draw->AddText(label, textColor, axis.name);
        }
    }

    char label[96];
    std::snprintf(label, sizeof(label), "FOV %.1f deg  |  %u x %u", camera.GetFov(), preview.width, preview.height);
    VansEditorFontScope caption(VansEditorFont::Caption);
    const ImVec2 padding(6.0f * scale, 3.0f * scale);
    const ImVec2 labelSize = ImGui::CalcTextSize(label);
    if (size.x > labelSize.x + 4.0f * padding.x && size.y > labelSize.y + 4.0f * padding.y)
    {
        const ImVec2 bottom = end - padding;
        const ImVec2 top = bottom - labelSize - padding * 2.0f;
        draw->AddRectFilled(top, bottom, shadow);
        draw->AddText(top + padding, textColor, label);
    }
    draw->PopClipRect();
}
}

void VansGraphics::VansSceneWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IPcgEditorAPI& pcgAPI = editorAPI;
	Vans::EditorAPI::IPlayModeEditorAPI& playModeAPI = editorAPI;
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI;
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI;
	Vans::EditorAPI::ITerrainEditorAPI& terrainAPI = editorAPI;
	Vans::EditorAPI::IVehicleEditorAPI& vehicleAPI = editorAPI;
	Vans::EditorAPI::INavigationEditorAPI& navigationAPI = editorAPI;
	Vans::EditorAPI::IGAFEditorAPI& gafAPI = editorAPI;
    m_InputRegion = {};
    const bool editing = playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
	using TerrainPhase = Vans::EditorAPI::TerrainBrushInputPhase;
	const auto finishTerrainStroke = [&](TerrainPhase phase)
	{
		if (!m_TerrainBrushDragging)
			return;
		Vans::EditorAPI::TerrainBrushInput input;
		input.phase = phase;
		const auto result = terrainAPI.ApplyTerrainBrushInput(input);
		if (!result.success)
			VANS_LOG_ERROR("[TerrainEditor] " << result.message);
		m_TerrainBrushDragging = false;
		m_TerrainBrushHit = false;
	};
	if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::GetIO().AppFocusLost || !editing)
		finishTerrainStroke(TerrainPhase::Cancel);
	else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		finishTerrainStroke(TerrainPhase::End);

	const auto pcgBrush = pcgAPI.GetPcgBrushSnapshot();
	const auto splineEditor = pcgAPI.GetPcgSplineStatus();
	const bool splineToolActive=splineEditor.editable && splineEditor.toolEnabled;
	if (m_SplineGizmoDragging && (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::GetIO().AppFocusLost ||
		ImGui::IsKeyPressed(ImGuiKey_Escape) || !splineToolActive))
		FinishSplineGizmo(pcgAPI,ImGui::IsKeyPressed(ImGuiKey_Escape)||!splineToolActive);
	if (m_PcgBrushDragging && (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::GetIO().AppFocusLost ||
		ImGui::IsKeyPressed(ImGuiKey_Escape) || !pcgBrush.enabled || !(pcgBrush.target == m_PcgDragTarget)))
	{
		Vans::EditorAPI::PcgBrushInput finish;
		finish.target = m_PcgDragTarget;
		finish.phase = ImGui::IsKeyPressed(ImGuiKey_Escape) ? Vans::EditorAPI::PcgBrushPhase::Cancel : Vans::EditorAPI::PcgBrushPhase::End;
		pcgAPI.ApplyPcgBrushInput(finish);
		m_PcgBrushDragging = false;
	}
    // -------------------------------------------------------------------------
    // 3. Scene 窗口 (游戏视图)
    // -------------------------------------------------------------------------
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        if (!ImGui::Begin("Scene"))
        {
            finishTerrainStroke(TerrainPhase::Cancel);
            VansEditorCameraInputState cameraInput;
            cameraInput.editMode = playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
            cameraInput.deltaTime = static_cast<float>(VansTimer::GetRealDeltaTime());
            m_CameraController.Update(m_Camera, cameraInput);
            m_ObjectPickPressed = false;
            ImGui::End();
            ImGui::PopStyleVar();
            return;
        }
        bool frameSelectionRequested = false;
        {
            const float scale = VansEditorTheme::ContentScale();
            const float padding = 4.0f * scale;
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(padding, 2.0f * scale));
            ImGui::Spacing();
            ImGui::Indent(padding);
            const float toolbarPadding = std::max(ImGui::GetStyle().FramePadding.y,
                (VansEditorTheme::Metrics().toolbarHeight - ImGui::GetFontSize() - ImGui::GetStyle().ItemSpacing.y) * 0.5f);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, toolbarPadding));

            if (editing)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled(u8"透视");
                VansEditorWidgets::SameLineIfFits(VansEditorTheme::Metrics().toolbarHeight);
            }
            if (VansEditorWidgets::IconButton("T (Translate)##gizmo", u8"平移 (T)", VansEditorIcon::Move,
                m_Gizmos.m_Mode == GizmoMode::Translate))
                m_Gizmos.m_Mode = GizmoMode::Translate;
            VansEditorWidgets::SameLineIfFits(VansEditorTheme::Metrics().toolbarHeight);

            if (VansEditorWidgets::IconButton("R (Rotate)##gizmo", u8"旋转 (R)", VansEditorIcon::Rotate,
                m_Gizmos.m_Mode == GizmoMode::Rotate))
                m_Gizmos.m_Mode = GizmoMode::Rotate;
            VansEditorWidgets::SameLineIfFits(VansEditorTheme::Metrics().toolbarHeight);

            if (VansEditorWidgets::IconButton("S (Scale)##gizmo", u8"缩放 (S)", VansEditorIcon::Scale,
                m_Gizmos.m_Mode == GizmoMode::Scale))
                m_Gizmos.m_Mode = GizmoMode::Scale;
            const float spaceWidth = 72.0f * scale;
            VansEditorWidgets::SameLineIfFits(spaceWidth);
            ImGui::SetNextItemWidth(spaceWidth);
            const bool world = m_Gizmos.m_Space == GizmoSpace::World;
            if (ImGui::BeginCombo("##GizmoSpace", world ? u8"世界" : u8"局部"))
            {
                if (ImGui::Selectable(u8"世界坐标", world))
                    m_Gizmos.m_Space = GizmoSpace::World;
                if (ImGui::Selectable(u8"局部坐标", !world))
                    m_Gizmos.m_Space = GizmoSpace::Local;
                ImGui::EndCombo();
            }
            VansEditorWidgets::SameLineIfFits(VansEditorTheme::Metrics().toolbarHeight);
            const auto& selection = Vans::VansEditorSelectionService::Get().Snapshot().objects;
            const bool hasSelection = std::any_of(selection.begin(), selection.end(), [](const auto& object)
            {
                return object.domain == Vans::EditorObjectDomain::SceneEntity ||
                    (object.domain == Vans::EditorObjectDomain::SceneSubObject &&
                        (object.subObjectKind == Vans::SceneSubObjectKind::Bone ||
                            object.subObjectKind == Vans::SceneSubObjectKind::Socket));
            });
            ImGui::BeginDisabled(!editing || !hasSelection);
            frameSelectionRequested = VansEditorWidgets::IconButton("##FrameSceneSelection",
                u8"聚焦选择 (F)", VansEditorIcon::FrameSelection);
            ImGui::EndDisabled();
            DrawNavigationPreviewToolbar(navigationAPI);

            ImGui::PopStyleVar();
            ImGui::Unindent(padding);
            ImGui::Spacing();
            ImGui::PopStyleVar();
        }

        // 获取当前窗口可用区域大小
        ImVec2 viewportSize = ImGui::GetContentRegionAvail();

        // ── No scene loaded: show an empty black region ───────────────────
        if (!runtimeSceneAPI.IsRuntimeSceneReady())
        {
            m_CameraController.Reset(m_Camera);
            Vans::VansSceneViewCommands::Clear();
            m_ObjectPickPressed = false;
            ImVec2 cursor = ImGui::GetCursorScreenPos();
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(cursor, ImVec2(cursor.x + viewportSize.x, cursor.y + viewportSize.y), IM_COL32(0, 0, 0, 255));
            ImGui::Dummy(viewportSize);
            ImGui::End();
            ImGui::PopStyleVar();
            return;
        }

        Vans::EditorAPI::RenderTexturePreview scenePreview = renderAPI.GetViewportPreview(0);

        Vans::EditorAPI::EditorTextureHandle sceneTexture = scenePreview.texture;

        if (sceneTexture)
        {
            // Preserve aspect ratio: fit the texture into the available viewport without stretching.
            ImVec2 avail = viewportSize;
            float texW = (float)scenePreview.width;
            float texH = (float)scenePreview.height;

            // Compute aspect-fit size
            ImVec2 drawSize = avail;
            if (texW > 0.0f && texH > 0.0f)
            {
                float texAspect = texW / texH;
                float availAspect = avail.x / (avail.y > 0.0f ? avail.y : 1.0f);
                if (availAspect > texAspect)
                {
                    // Limit by height
                    drawSize.y = avail.y;
                    drawSize.x = drawSize.y * texAspect;
                }
                else
                {
                    // Limit by width
                    drawSize.x = avail.x;
                    drawSize.y = drawSize.x / texAspect;
                }
            }

            // Center the image within the window content region
            ImVec2 cursor = ImGui::GetCursorPos();
            ImVec2 offset = ImVec2((avail.x - drawSize.x) * 0.5f, (avail.y - drawSize.y) * 0.5f);
            ImGui::SetCursorPos(ImVec2(cursor.x + offset.x, cursor.y + offset.y));

            m_InputRegion.interaction = VansEditorWidgets::ViewportImage(sceneTexture, drawSize);
            const bool sceneImageHovered = ImGui::IsItemHovered();

            // ── Gizmo overlay (drawn on top of the scene image) ───────────────
            // Use the exact screen-space rect of the rendered texture, not the
            // whole panel window, so gizmo clipping and NDC unprojection are accurate.
            ImVec2 imageScreenPos = ImGui::GetItemRectMin();

            // ── Drag-drop target (紧贴 Image，被 ImGui 识别为 Image 的 drop zone) ──
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload =
                    ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType))
                {
                    if (payload->DataSize > 0 && payload->Data)
                    {
                        Vans::EditorObjectHandle droppedHandle;
                        const bool validModelDrop = Vans::TryDeserializeEditorObjectHandle(
                            payload->Data,
                            static_cast<std::size_t>(payload->DataSize),
                            droppedHandle) &&
                            droppedHandle.domain == Vans::EditorObjectDomain::ProjectAsset &&
                            (droppedHandle.assetType == Vans::EditorAPI::AssetType::Model || droppedHandle.assetType == Vans::EditorAPI::AssetType::Prefab);
                        if (validModelDrop)
                        {
                            // Screen -> world: ray-ground plane intersection.
                            float ndcX = 2.0f * (ImGui::GetMousePos().x - imageScreenPos.x) / drawSize.x - 1.0f;
                            float ndcY = 1.0f - 2.0f * (ImGui::GetMousePos().y - imageScreenPos.y) / drawSize.y;

                            glm::vec3 rayOrigin(0.0f), rayDir(0.0f, -1.0f, 0.0f);
                            if (m_Camera)
                            {
                                glm::mat4 view = m_Camera->GetViewMatrix();
                                glm::mat4 proj = m_Camera->GetProjectiveMatrix();
                                glm::mat4 invPV = glm::inverse(proj * view);
                                glm::vec4 nearPt = invPV * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
                                glm::vec4 farPt = invPV * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
                                nearPt /= nearPt.w;
                                farPt /= farPt.w;
                                rayOrigin = glm::vec3(nearPt);
                                rayDir = glm::normalize(glm::vec3(farPt) - rayOrigin);
                            }

                            glm::vec3 worldPos(0.0f);
                            if (std::abs(rayDir.y) > 0.0001f)
                            {
                                float t = -rayOrigin.y / rayDir.y;
                                worldPos = (t > 0.0f) ? rayOrigin + rayDir * t
                                    : rayOrigin + rayDir * 5.0f;
                            }
                            else
                            {
                                glm::vec4 fwd4 = m_Camera ? m_Camera->GetForward() : glm::vec4(0, 0, -1, 0);
                                glm::vec3 fwd = glm::vec3(fwd4); fwd.y = 0.0f;
                                float len = glm::length(fwd);
                                worldPos = rayOrigin + (len > 0.0001f ? glm::normalize(fwd) : glm::vec3(0, 0, -1)) * 5.0f;
                            }

                            auto* editService = VansEditorWindow::GetSceneEditService();
                            if (droppedHandle.assetType == Vans::EditorAPI::AssetType::Prefab)
                                VansEditorWindow::QueuePrefabPlacement(droppedHandle.guid, {}, worldPos.x, worldPos.y, worldPos.z);
                            else if (editService)
                            {
                                const VansSceneAssetPlacementService::Result result =
                                    VansSceneAssetPlacementService::PlaceModelAsset(
                                        editorAPI,
                                        *editService,
                                        droppedHandle.guid,
                                        { worldPos.x, worldPos.y, worldPos.z });
                                if (!result)
                                    VANS_LOG_ERROR("[SceneWindow] Asset placement failed: " << result.message);
                            }
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            const auto* inputViewport = ImGui::GetWindowViewport();
            m_InputRegion.viewportId = inputViewport->ID;
            m_InputRegion.origin = {imageScreenPos.x-inputViewport->Pos.x, imageScreenPos.y-inputViewport->Pos.y};
            m_InputRegion.size = drawSize;
			const Vans::EditorAPI::TerrainEditorSnapshot terrainEditor =
				terrainAPI.GetTerrainEditorSnapshot();
			const bool terrainBrushActive = !splineToolActive && terrainEditor.available &&
				terrainEditor.editable && terrainEditor.brushEnabled;
			const bool pcgBrushActive = !splineToolActive && pcgBrush.available && pcgBrush.enabled && !pcgBrush.canvasStrokeActive;

			const bool previewHandleActive =
				VansEditorWindow::DrawSceneAnimationPreviewViewportHandle(
					editorAPI, m_Camera, imageScreenPos, drawSize);
			const bool navigationPicking=m_Camera && DrawNavigationPreview(navigationAPI,
                m_Camera->GetProjectiveMatrix()*m_Camera->GetViewMatrix(),
                {imageScreenPos.x,imageScreenPos.y},{drawSize.x,drawSize.y},
                sceneImageHovered && !previewHandleActive && !terrainBrushActive && !pcgBrushActive && !splineToolActive);
            const bool clothPicking=m_Camera && DrawClothAuthoring(editorAPI,
                m_Camera->GetProjectiveMatrix()*m_Camera->GetViewMatrix(),
                {imageScreenPos.x,imageScreenPos.y},{drawSize.x,drawSize.y},
                sceneImageHovered && !previewHandleActive && !terrainBrushActive && !pcgBrushActive && !splineToolActive && !navigationPicking);
			if (!previewHandleActive && !terrainBrushActive && !pcgBrushActive && !splineToolActive && !navigationPicking && !clothPicking)
			{
				if (editing)
					m_Gizmos.HandleHotkeys();
				m_Gizmos.Draw(editorAPI, m_SceneEdits, m_Camera, imageScreenPos, drawSize,
					m_DebugViewState);
			}

            // ── Vehicle physics debug visualization ───────────────────────
            Vans::EditorAPI::VehicleDebugSnapshot vehicleDebug;
            if (m_DebugViewState.vehicleDebugGizmos)
                vehicleDebug = vehicleAPI.GetVehicleDebugSnapshot();

            if (m_DebugViewState.vehicleDebugGizmos && vehicleDebug.available)
            {
                const glm::mat4 view = m_Camera->GetViewMatrix();
                const glm::mat4 proj = m_Camera->GetProjectiveMatrix();
                const glm::mat4 viewProj = proj * view;
                ImDrawList* dl = ImGui::GetWindowDrawList();

                auto toGlm = [](const Vans::EditorAPI::Vec3& value) { return glm::vec3(value.x, value.y, value.z); };
                auto projectWorld = [&](const glm::vec3& world, ImVec2& screen) -> bool
                {
                    glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
                    if (clip.w <= 1e-5f)
                        return false;
                    glm::vec3 ndc = glm::vec3(clip) / clip.w;
                    screen = ImVec2(
                        imageScreenPos.x + (ndc.x * 0.5f + 0.5f) * drawSize.x,
                        imageScreenPos.y + (-ndc.y * 0.5f + 0.5f) * drawSize.y);
                    return ndc.z >= 0.0f && ndc.z <= 1.0f;
                };
                auto drawLineWorld = [&](const glm::vec3& a, const glm::vec3& b, ImU32 color, float thickness)
                {
                    ImVec2 sa, sb;
                    if (projectWorld(a, sa) && projectWorld(b, sb))
                        dl->AddLine(sa, sb, color, thickness);
                };
                auto drawPointWorld = [&](const glm::vec3& p, ImU32 color, float radius)
                {
                    ImVec2 sp;
                    if (projectWorld(p, sp))
                        dl->AddCircleFilled(sp, radius, color);
                };
                auto drawLabelWorld = [&](const glm::vec3& p, ImU32 color, const char* text)
                {
                    ImVec2 sp;
                    if (projectWorld(p, sp))
                        dl->AddText(ImVec2(sp.x + 6.0f, sp.y - 8.0f), color, text);
                };
                auto drawRingWorld = [&](const glm::vec3& center, const glm::vec3& axisA,
                                         const glm::vec3& axisB, float radius, ImU32 color)
                {
                    constexpr int kSegments = 40;
                    glm::vec3 prev = center + axisA * radius;
                    for (int i = 1; i <= kSegments; ++i)
                    {
                        const float angle = (float)i / (float)kSegments * 6.28318530718f;
                        glm::vec3 cur = center + (axisA * std::cos(angle) + axisB * std::sin(angle)) * radius;
                        drawLineWorld(prev, cur, color, 1.75f);
                        prev = cur;
                    }
                };
                auto drawOrientedBox = [&](
                    const glm::vec3& center,
                    const glm::vec3& axisX,
                    const glm::vec3& axisY,
                    const glm::vec3& axisZ,
                    const glm::vec3& halfExtents,
                    ImU32 color)
                {
                    const glm::vec3 corners[8] = {
                        center - axisX * halfExtents.x - axisY * halfExtents.y - axisZ * halfExtents.z,
                        center + axisX * halfExtents.x - axisY * halfExtents.y - axisZ * halfExtents.z,
                        center + axisX * halfExtents.x + axisY * halfExtents.y - axisZ * halfExtents.z,
                        center - axisX * halfExtents.x + axisY * halfExtents.y - axisZ * halfExtents.z,
                        center - axisX * halfExtents.x - axisY * halfExtents.y + axisZ * halfExtents.z,
                        center + axisX * halfExtents.x - axisY * halfExtents.y + axisZ * halfExtents.z,
                        center + axisX * halfExtents.x + axisY * halfExtents.y + axisZ * halfExtents.z,
                        center - axisX * halfExtents.x + axisY * halfExtents.y + axisZ * halfExtents.z
                    };
                    const int edges[12][2] = {
                        {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
                    };
                    for (const auto& edge : edges)
                        drawLineWorld(corners[edge[0]], corners[edge[1]], color, 2.0f);
                };

                const auto& chassis = vehicleDebug.chassis;
                drawOrientedBox(
                    toGlm(chassis.center),
                    glm::normalize(toGlm(chassis.axisX)),
                    glm::normalize(toGlm(chassis.axisY)),
                    glm::normalize(toGlm(chassis.axisZ)),
                    toGlm(chassis.halfExtents),
                    IM_COL32(70, 170, 255, 235));
                drawLabelWorld(toGlm(chassis.center), IM_COL32(120, 210, 255, 255), "chassis collider");

                for (uint32_t wi = 0; wi < vehicleDebug.wheels.size(); ++wi)
                {
                    const auto& wheel = vehicleDebug.wheels[wi];
                    const float radius = wheel.radius;
                    const float halfWidth = wheel.halfWidth;
                    const glm::vec3 center = toGlm(wheel.center);
                    const glm::vec3 lat = glm::normalize(toGlm(wheel.lateralAxis));
                    const glm::vec3 vrt = glm::normalize(toGlm(wheel.verticalAxis));
                    const glm::vec3 lng = glm::normalize(toGlm(wheel.longitudinalAxis));

                    drawRingWorld(center, vrt, lng, radius, IM_COL32(255, 220, 40, 245));
                    drawLineWorld(center - lat * halfWidth, center + lat * halfWidth, IM_COL32(50, 255, 255, 245), 2.0f);
                    drawPointWorld(center, IM_COL32(255, 255, 255, 245), 3.5f);

                    const glm::vec3 attach = toGlm(wheel.suspensionAttach);
                    const glm::vec3 rayEnd = toGlm(wheel.suspensionRayEnd);
                    drawPointWorld(attach, IM_COL32(255, 120, 40, 245), 4.0f);
                    drawLineWorld(attach, center, IM_COL32(255, 150, 40, 220), 2.0f);
                    drawLineWorld(attach, rayEnd, IM_COL32(255, 60, 80, 190), 1.5f);

                    char label[96];
                    snprintf(label, sizeof(label), "W%u r=%.2f hw=%.2f", wi, radius, halfWidth);
                    drawLabelWorld(center + vrt * (radius + 0.05f), IM_COL32(255, 245, 140, 255), label);
                }
            }

			const auto& motionMatchingOverlay = m_DebugViewState.motionMatchingOverlay;
			if (motionMatchingOverlay.enabled && m_Camera)
			{
				Vans::EditorAPI::IMotionMatchingEditorAPI& motionMatchingAPI = editorAPI;
				const glm::mat4 viewProj = m_Camera->GetProjectiveMatrix() * m_Camera->GetViewMatrix();
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				const auto motionMatchingDebug = motionMatchingAPI.GetMotionMatchingDebugSnapshot();
				drawList->PushClipRect(imageScreenPos, imageScreenPos + drawSize, true);
				auto toGlm = [](const Vans::EditorAPI::Vec3& value)
				{
					return glm::vec3(value.x, value.y, value.z);
				};
				auto projectWorld = [&](const glm::vec3& world, ImVec2& screen) -> bool
				{
					const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
					if (clip.w <= 1e-5f)
						return false;
					const glm::vec3 ndc = glm::vec3(clip) / clip.w;
					screen = ImVec2(
						imageScreenPos.x + (ndc.x * 0.5f + 0.5f) * drawSize.x,
						imageScreenPos.y + (-ndc.y * 0.5f + 0.5f) * drawSize.y);
					return ndc.z >= 0.0f && ndc.z <= 1.0f;
				};
				auto drawLine = [&](const glm::vec3& from, const glm::vec3& to,
				                    ImU32 color, float thickness)
				{
					ImVec2 a, b;
					if (projectWorld(from, a) && projectWorld(to, b))
						drawList->AddLine(a, b, color, thickness);
				};
				auto drawPoint = [&](const glm::vec3& world, ImU32 color, float radius)
				{
					ImVec2 point;
					if (projectWorld(world, point))
						drawList->AddCircleFilled(point, radius, color);
				};
				auto drawVelocity = [&](const glm::vec3& root, const Vans::EditorAPI::Vec3& velocity,
				                        ImU32 color)
				{
					const glm::vec3 value = toGlm(velocity);
					drawLine(root, root + value * 0.35f, color, 2.5f);
				};

				for (const auto& visual : motionMatchingDebug.visuals)
				{
					const glm::vec3 root = toGlm(visual.rootPosition);
					drawPoint(root, IM_COL32(255, 255, 255, 245), 4.5f);
					if (motionMatchingOverlay.history)
					{
						glm::vec3 previous = root;
						for (auto it = visual.historyPositions.rbegin(); it != visual.historyPositions.rend(); ++it)
						{
							const glm::vec3 point = toGlm(*it);
							drawLine(previous, point, IM_COL32(120, 120, 120, 190), 1.5f);
							drawPoint(point, IM_COL32(150, 150, 150, 210), 2.5f);
							previous = point;
						}
					}
					if (motionMatchingOverlay.futureTrajectory)
					{
						glm::vec3 previous = root;
						for (const auto& future : visual.futurePositions)
						{
							const glm::vec3 point = toGlm(future);
							drawLine(previous, point, IM_COL32(255, 160, 32, 230), 2.0f);
							drawPoint(point, IM_COL32(255, 185, 70, 245), 3.0f);
							previous = point;
						}
					}
					if (motionMatchingOverlay.futureVelocities)
					{
						const std::size_t sampleCount = (std::min)(
							visual.futurePositions.size(), visual.futureVelocities.size());
						for (std::size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
						{
							const glm::vec3 point = toGlm(visual.futurePositions[sampleIndex]);
							const glm::vec3 velocity = toGlm(visual.futureVelocities[sampleIndex]);
							drawLine(point, point + velocity * 0.20f,
								IM_COL32(255, 210, 80, 220), 1.5f);
						}
					}
					if (motionMatchingOverlay.actualVelocity)
						drawVelocity(root, visual.actualVelocity, IM_COL32(0, 220, 255, 245));
					if (motionMatchingOverlay.plannedVelocity)
						drawVelocity(root, visual.plannedVelocity, IM_COL32(120, 180, 255, 220));
					if (motionMatchingOverlay.desiredVelocity)
						drawVelocity(root, visual.desiredVelocity, IM_COL32(80, 255, 100, 245));
					if (motionMatchingOverlay.activeClipVelocity)
						drawVelocity(root, visual.activeClipVelocity, IM_COL32(255, 80, 220, 245));
					if (motionMatchingOverlay.selectedCandidateVelocity)
						drawVelocity(root, visual.selectedCandidateVelocity, IM_COL32(255, 184, 52, 235));
					if (motionMatchingOverlay.appliedRootMotionVelocity)
						drawVelocity(root, visual.appliedRootMotionVelocity, IM_COL32(196, 110, 255, 245));
					if (motionMatchingOverlay.pivot && visual.hasPredictedPivot)
					{
						const glm::vec3 pivot = toGlm(visual.predictedPivotPosition);
						drawPoint(pivot,
							visual.pivotDatabaseAvailable ? IM_COL32(255, 80, 40, 255) : IM_COL32(255, 210, 40, 255),
							6.0f);
					}
					if (motionMatchingOverlay.labels)
					{
						ImVec2 screen;
						if (projectWorld(root, screen))
						{
							char label[384];
							snprintf(label, sizeof(label),
								"[%s%s] %s -> %s  motion %.1f  input %.1f  ref %.1f/s  %s",
								visual.runtimeNodeName.empty() ? "Motion Matching" : visual.runtimeNodeName.c_str(),
								visual.retargetSource ? " / Retarget Source" : "",
								visual.activeClip.c_str(), visual.selectedClip.c_str(),
								visual.directionChangeDegrees,
								visual.inputDirectionChangeDegrees,
								visual.movementReferenceYawRate,
								visual.pivotRequested ? "PIVOT" : "MOVE");
							drawList->AddText(ImVec2(screen.x + 8.0f, screen.y - 18.0f),
								IM_COL32(255, 255, 210, 245), label);
						}
					}
				}
				drawList->PopClipRect();
			}

			// 打击窗口的调试开关由 GAF Debugger 统一管理；Scene 只读取 DTO 绘制，
			// 不直接依赖战斗服务或物理运行时。
			if (VansGAFDebuggerWindow::CombatOverlayEnabled() && m_Camera)
			{
				const glm::mat4 viewProj = m_Camera->GetProjectiveMatrix() * m_Camera->GetViewMatrix();
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				const auto combatDebug = gafAPI.GetGAFCombatDebugSnapshot();
				const auto toGlm = [](const Vans::EditorAPI::Vec3& value)
				{
					return glm::vec3(value.x, value.y, value.z);
				};
				const auto projectWorld = [&](const glm::vec3& world, ImVec2& screen) -> bool
				{
					const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
					if (clip.w <= 1e-5f)
						return false;
					const glm::vec3 ndc = glm::vec3(clip) / clip.w;
					screen = ImVec2(
						imageScreenPos.x + (ndc.x * 0.5f + 0.5f) * drawSize.x,
						imageScreenPos.y + (-ndc.y * 0.5f + 0.5f) * drawSize.y);
					return ndc.z >= 0.0f && ndc.z <= 1.0f;
				};
				const auto drawLine = [&](const glm::vec3& from, const glm::vec3& to,
				                          ImU32 color, float thickness)
				{
					ImVec2 a, b;
					if (projectWorld(from, a) && projectWorld(to, b))
						drawList->AddLine(a, b, color, thickness);
				};
				const auto drawPoint = [&](const glm::vec3& world, ImU32 color, float radius)
				{
					ImVec2 point;
					if (projectWorld(world, point))
						drawList->AddCircleFilled(point, radius, color);
				};

				for (const auto& window : combatDebug.windows)
				{
					const ImU32 color = window.active
						? IM_COL32(255, 92, 40, 245) : IM_COL32(145, 145, 145, 175);
					const glm::vec3 origin = toGlm(window.origin);
					if (VansGAFDebuggerWindow::ShowCombatWeaponPath())
					{
						const glm::vec3 previousBase = toGlm(window.previousBase);
						const glm::vec3 previousTip = toGlm(window.previousTip);
						const glm::vec3 currentBase = toGlm(window.currentBase);
						const glm::vec3 currentTip = toGlm(window.currentTip);
						drawLine(previousBase, previousTip, IM_COL32(255, 188, 60, 180), 1.5f);
						drawLine(previousBase, currentBase, color, 2.0f);
						drawLine(previousTip, currentTip, color, 2.0f);
						drawLine(currentBase, currentTip, color, 3.0f);
						drawPoint(currentBase, color, 4.0f);
						drawPoint(currentTip, color, 5.0f);
					}
					if (VansGAFDebuggerWindow::ShowCombatSector())
					{
						glm::vec3 forward = toGlm(window.forward);
						forward.y = 0.0f;
						if (glm::dot(forward, forward) < 1e-6f)
							forward = glm::vec3(0.0f, 0.0f, 1.0f);
						else
							forward = glm::normalize(forward);
						const float forwardAngle = std::atan2(forward.x, forward.z);
						const float halfAngle = window.halfAngleDegrees * 0.01745329251994329577f;
						glm::vec3 previous = origin;
						constexpr int segmentCount = 28;
						for (int segment = 0; segment <= segmentCount; ++segment)
						{
							const float factor = static_cast<float>(segment) / segmentCount;
							const float angle = forwardAngle - halfAngle + factor * halfAngle * 2.0f;
							const glm::vec3 point = origin + glm::vec3(std::sin(angle), 0.0f, std::cos(angle)) * window.range;
							if (segment == 0)
								drawLine(origin, point, color, 1.5f);
							else
								drawLine(previous, point, color, 1.5f);
							if (segment == segmentCount)
								drawLine(point, origin, color, 1.5f);
							previous = point;
						}
					}
				}

				if (VansGAFDebuggerWindow::ShowCombatHurtBodies())
				{
					for (const auto& body : combatDebug.hurtBodies)
					{
						const ImU32 color = body.hit
							? IM_COL32(255, 45, 45, 255) : IM_COL32(75, 255, 130, 225);
						const glm::vec3 center = toGlm(body.center);
						const glm::vec3 axis = glm::normalize(toGlm(body.axis));
						const glm::vec3 bottom = center - axis * body.halfHeight;
						const glm::vec3 top = center + axis * body.halfHeight;
						const glm::vec3 radialU = glm::normalize(glm::cross(axis,
							std::abs(axis.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1)));
						const glm::vec3 radialV = glm::cross(axis, radialU);
						drawLine(bottom, top, color, 2.0f);
						constexpr int segmentCount = 24;
						for (int segment = 0; segment < segmentCount; ++segment)
						{
							const float angleA = static_cast<float>(segment) / segmentCount * 6.28318530717958647692f;
							const float angleB = static_cast<float>(segment + 1) / segmentCount * 6.28318530717958647692f;
							const glm::vec3 radialA = body.radius * (std::cos(angleA) * radialU + std::sin(angleA) * radialV);
							const glm::vec3 radialB = body.radius * (std::cos(angleB) * radialU + std::sin(angleB) * radialV);
							drawLine(bottom + radialA, bottom + radialB, color, 1.5f);
							drawLine(top + radialA, top + radialB, color, 1.5f);
							if ((segment % 6) == 0)
								drawLine(bottom + radialA, top + radialA, color, 1.0f);
							// 两组大圆的外半圈显示胶囊端帽。
							for (const glm::vec3& radial : { radialU, radialV })
							{
								const float a = angleA * 0.5f, b = angleB * 0.5f;
								for (float sign : { -1.0f, 1.0f })
								{
									const glm::vec3 cap = center + axis * (sign * body.halfHeight);
									drawLine(cap + body.radius * (radial * std::cos(a) + axis * (sign * std::sin(a))),
										cap + body.radius * (radial * std::cos(b) + axis * (sign * std::sin(b))), color, 1.0f);
								}
							}
						}
						drawPoint(center, color, 3.5f);
					}
				}
			}

            // ── Object picking: LMB click when gizmo is not being dragged ─────
            const ImVec2 mousePos = ImGui::GetMousePos();
            const bool mouseInsideSceneImage =
                ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                mousePos.x >= imageScreenPos.x &&
                mousePos.y >= imageScreenPos.y &&
                mousePos.x <= imageScreenPos.x + drawSize.x &&
                mousePos.y <= imageScreenPos.y + drawSize.y;

            if (m_Camera)
            {
                const bool canFrame = !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
                    !ImGuizmo::IsUsing() && !previewHandleActive && !terrainBrushActive && !pcgBrushActive &&
                    !splineToolActive && !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
                    playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
                if (canFrame && (frameSelectionRequested ||
                    (VansEditorWidgets::CanReceiveViewportCommands(m_InputRegion.interaction) &&
                        ImGui::IsKeyPressed(ImGuiKey_F, false))))
                    Vans::VansSceneViewCommands::RequestFrameSelection();
                Vans::EditorAPI::EditorSceneBounds frameBounds;
                if (Vans::VansSceneViewCommands::ConsumeFrameSelection(editorAPI, frameBounds))
                    m_CameraController.Frame(m_Camera, frameBounds, drawSize.x / std::max(drawSize.y, 1.0f));
                const ImVec2 mouseDelta = ImGui::GetIO().MouseDelta;
                VansEditorCameraInputState cameraInput;
                cameraInput.editMode = playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
                cameraInput.viewportHovered = mouseInsideSceneImage;
                cameraInput.rightMouseClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                cameraInput.rightMouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
                cameraInput.cancelFraming = ImGui::GetIO().AppFocusLost || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                    (mouseInsideSceneImage && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ||
                    ImGuizmo::IsUsing() || splineToolActive;
                cameraInput.mouseDeltaX = mouseDelta.x;
                cameraInput.mouseDeltaY = mouseDelta.y;
                cameraInput.forwardAxis =
                    (ImGui::IsKeyDown(ImGuiKey_W) ? 1.0f : 0.0f) -
                    (ImGui::IsKeyDown(ImGuiKey_S) ? 1.0f : 0.0f);
                cameraInput.rightAxis =
                    (ImGui::IsKeyDown(ImGuiKey_D) ? 1.0f : 0.0f) -
                    (ImGui::IsKeyDown(ImGuiKey_A) ? 1.0f : 0.0f);
                cameraInput.upAxis =
                    (ImGui::IsKeyDown(ImGuiKey_E) ? 1.0f : 0.0f) -
                    (ImGui::IsKeyDown(ImGuiKey_Q) ? 1.0f : 0.0f);
                cameraInput.deltaTime = static_cast<float>(VansTimer::GetRealDeltaTime());
                m_CameraController.Update(m_Camera, cameraInput);
            }

			const auto buildTerrainRay = [&]()
			{
				Vans::EditorAPI::Ray ray;
				if (!m_Camera || drawSize.x <= 0.0f || drawSize.y <= 0.0f)
					return ray;
				const float ndcX = 2.0f * (mousePos.x - imageScreenPos.x) / drawSize.x - 1.0f;
				const float ndcY = 1.0f - 2.0f * (mousePos.y - imageScreenPos.y) / drawSize.y;
				const glm::mat4 inverseViewProjection = glm::inverse(
					m_Camera->GetProjectiveMatrix() * m_Camera->GetViewMatrix());
				glm::vec4 nearPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
				glm::vec4 farPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
				nearPoint /= nearPoint.w;
				farPoint /= farPoint.w;
				const glm::vec3 direction = glm::normalize(glm::vec3(farPoint - nearPoint));
				ray.origin = { nearPoint.x, nearPoint.y, nearPoint.z };
				ray.direction = { direction.x, direction.y, direction.z };
				return ray;
			};

			if (splineToolActive && m_Camera)
			{
				const auto snapshot=pcgAPI.GetPcgSplineSnapshot();
				DrawSplineTools(pcgAPI,*snapshot,{imageScreenPos.x,imageScreenPos.y},{drawSize.x,drawSize.y},mouseInsideSceneImage);
				if (mouseInsideSceneImage && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver())
					pcgAPI.AppendPcgSplinePoint(buildTerrainRay());
			}
			if (terrainBrushActive && m_Camera)
			{
				Vans::EditorAPI::TerrainBrushInput input;
				input.ray = buildTerrainRay();
				input.invert = ImGui::IsKeyDown(ImGuiKey_LeftShift) ||
					ImGui::IsKeyDown(ImGuiKey_RightShift);
				input.deltaTimeSeconds = std::max(
					static_cast<float>(VansTimer::GetRealDeltaTime()), 1.0f / 240.0f);
				bool submitBrushInput = false;
				if (mouseInsideSceneImage &&
					ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver())
				{
					input.phase = TerrainPhase::Begin;
					m_TerrainBrushDragging = true;
					submitBrushInput = true;
				}
				else if (m_TerrainBrushDragging && mouseInsideSceneImage &&
					ImGui::IsMouseDown(ImGuiMouseButton_Left))
				{
					input.phase = TerrainPhase::Update;
					submitBrushInput = true;
				}
				else if (mouseInsideSceneImage)
				{
					input.phase = TerrainPhase::Hover;
					submitBrushInput = true;
				}

				if (submitBrushInput)
				{
					const auto brushResult = terrainAPI.ApplyTerrainBrushInput(input);
					if (!brushResult.success && input.phase != TerrainPhase::Hover)
						VANS_LOG_ERROR("[TerrainEditor] " << brushResult.message);
					m_TerrainBrushHit = brushResult.hit;
					if (brushResult.hit)
						m_TerrainBrushWorldPosition = brushResult.worldPosition;
				}
				else if (!m_TerrainBrushDragging)
					m_TerrainBrushHit = false;

				if (m_TerrainBrushHit)
				{
					const glm::mat4 viewProjection = m_Camera->GetProjectiveMatrix() *
						m_Camera->GetViewMatrix();
					const glm::vec3 center(m_TerrainBrushWorldPosition.x,
						m_TerrainBrushWorldPosition.y + 0.05f,
						m_TerrainBrushWorldPosition.z);
					std::vector<ImVec2> ring;
					ring.reserve(65);
					for (int segment = 0; segment <= 64; ++segment)
					{
						const float angle = static_cast<float>(segment) / 64.0f * 6.28318530717958647692f;
						const glm::vec3 world = center + terrainEditor.radius *
							glm::vec3(std::cos(angle), 0.0f, std::sin(angle));
						const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0f);
						if (clip.w <= 1.0e-5f) continue;
						const glm::vec3 ndc = glm::vec3(clip) / clip.w;
						ring.emplace_back(
							imageScreenPos.x + (ndc.x * 0.5f + 0.5f) * drawSize.x,
							imageScreenPos.y + (-ndc.y * 0.5f + 0.5f) * drawSize.y);
					}
					if (ring.size() > 2)
					{
						const bool paintTool = terrainEditor.tool == Vans::EditorAPI::TerrainBrushTool::PaintLayer ||
							terrainEditor.tool == Vans::EditorAPI::TerrainBrushTool::EraseLayer ||
							terrainEditor.tool == Vans::EditorAPI::TerrainBrushTool::SmoothWeights;
						ImDrawList* drawList = ImGui::GetWindowDrawList();
						drawList->PushClipRect(imageScreenPos,
							ImVec2(imageScreenPos.x + drawSize.x, imageScreenPos.y + drawSize.y), true);
						drawList->AddPolyline(ring.data(), static_cast<int>(ring.size()),
							paintTool ? IM_COL32(80, 235, 135, 245) : IM_COL32(255, 190, 55, 245),
							ImDrawFlags_None, 2.0f);
						drawList->PopClipRect();
					}
				}
			}
			else
			{
				finishTerrainStroke(TerrainPhase::Cancel);
				m_TerrainBrushHit = false;
			}


            if (pcgBrushActive && m_Camera)
            {
                using namespace Vans::EditorAPI;
                PcgBrushInput input;
                input.target=pcgBrush.target;
                const auto ray=buildTerrainRay();
                input.rayOrigin={ray.origin.x,ray.origin.y,ray.origin.z};
                input.rayDirection={ray.direction.x,ray.direction.y,ray.direction.z};
                input.erase=ImGui::GetIO().KeyShift;
                const bool canPaint=mouseInsideSceneImage && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                    !ImGui::GetIO().AppFocusLost && !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
                    !ImGuizmo::IsOver();
                if (m_PcgBrushDragging && !canPaint) input.phase=PcgBrushPhase::Break;
                else if (canPaint && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) input.phase=PcgBrushPhase::Begin;
                else if (canPaint && m_PcgBrushDragging) input.phase=PcgBrushPhase::Update;
                else input.phase=PcgBrushPhase::Hover;
                if (canPaint || m_PcgBrushDragging)
                {
					const auto result=pcgAPI.ApplyPcgBrushInput(input);
                    m_PcgBrushDragging=result.strokeActive;
                    m_PcgDragTarget=input.target;
                    if (!result.success && !result.message.empty()) m_PcgBrushMessage=result.message;
                    else m_PcgBrushMessage.clear();
                    if (canPaint && result.hit)
                    {
                        const glm::mat4 vp=m_Camera->GetProjectiveMatrix()*m_Camera->GetViewMatrix();
                        auto* draw=ImGui::GetWindowDrawList();
                        draw->PushClipRect(imageScreenPos,ImVec2(imageScreenPos.x+drawSize.x,imageScreenPos.y+drawSize.y),true);
                        bool previousValid=false;
                        ImVec2 previous;
                        for (const auto& point : result.ring)
                        {
                            const glm::vec4 clip=vp*glm::vec4(point[0],point[1],point[2],1);
                            if (!std::isfinite(clip.w) || clip.w<=0 || !std::isfinite(clip.x) || !std::isfinite(clip.y))
                            { previousValid=false; continue; }
                            const ImVec2 current(imageScreenPos.x+(clip.x/clip.w*.5f+.5f)*drawSize.x,
                                imageScreenPos.y+(-clip.y/clip.w*.5f+.5f)*drawSize.y);
                            if (previousValid) draw->AddLine(previous,current,
                                input.erase?IM_COL32(245,110,85,255):IM_COL32(95,225,125,255),2);
                            previous=current; previousValid=true;
                        }
                        draw->PopClipRect();
                    }
                }
                if (!m_PcgBrushMessage.empty())
                    ImGui::GetWindowDrawList()->AddText(ImVec2(imageScreenPos.x+10,imageScreenPos.y+10),
                        IM_COL32(255,170,90,255),m_PcgBrushMessage.c_str());
            }

            const bool canPick = playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit &&
                !terrainBrushActive && !pcgBrushActive && !splineToolActive && !navigationPicking && !clothPicking &&
                !previewHandleActive && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing() &&
                !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::GetIO().KeyAlt &&
                !ImGui::GetIO().AppFocusLost && !ImGui::GetDragDropPayload();
            if (sceneImageHovered && canPick && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                m_ObjectPickPressed = true;
                m_ObjectPickStart = mousePos;
            }
            if (!canPick || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f)) m_ObjectPickPressed = false;
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
            {
                if (m_ObjectPickPressed && sceneImageHovered && canPick && m_Camera)
                {
                    glm::vec3 rayOrigin(0.0f);
                    glm::vec3 rayDirection(0.0f);
                    float length = 0;
                    const glm::vec2 uv((m_ObjectPickStart.x - imageScreenPos.x) / drawSize.x,
                        (m_ObjectPickStart.y - imageScreenPos.y) / drawSize.y);
                    if (Vans::VansSceneViewMath::BuildRay(
                        m_Camera->GetProjectiveMatrix() * m_Camera->GetViewMatrix(),
                        uv, rayOrigin, rayDirection, length))
                    {
                        const Vans::EditorAPI::Ray ray{
                            {rayOrigin.x, rayOrigin.y, rayOrigin.z},
                            {rayDirection.x, rayDirection.y, rayDirection.z}};
                        const auto result = Vans::VansScenePickingService::Pick(sceneInteractionAPI, ray, length,
                            ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
                        if (!result.success && !result.message.empty()) VANS_LOG_WARN("[ScenePicking] " << result.message);
                    }
                }
                m_ObjectPickPressed = false;
            }
            if (editing && m_Camera)
                DrawSceneViewOverlay(imageScreenPos, drawSize, *m_Camera, scenePreview);
        }

        ImGui::End();
        ImGui::PopStyleVar();
    }
}
