#include "VansUIEditorWindow.h"

#include "../VansEditorConfiguration.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IUIEditorAPI.h"
#include "../../Util/VansLog.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <utility>

using namespace VansGraphics;
using Vans::EditorAPI::UIDocumentSnapshot;
using Vans::EditorAPI::UIPreviewRequest;

void VansUIEditorWindow::Open(std::string assetPath)
{
    m_RequestedAssetPath = std::move(assetPath);
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::UIEditor) = true;
}

void VansUIEditorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api)
{
    Vans::EditorAPI::IUIEditorAPI& uiAPI = api;
    DrawUIEditorContents(uiAPI);
}

void VansUIEditorWindow::DrawUIEditorContents(Vans::EditorAPI::IUIEditorAPI& api)
{
    bool* open = VansEditorWindow::WindowOpenState(VansEditorWindowId::UIEditor);
    if (!*open)
    {
        UnloadPreview(api);
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f), ImGuiCond_FirstUseEver);
    if (!m_RequestedAssetPath.empty())
    {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
    }
    const bool contentVisible = ImGui::Begin("UI Editor", open);
    if (!contentVisible || !*open)
    {
        ImGui::End();
        if (!*open)
        {
            m_RequestedAssetPath.clear();
            UnloadPreview(api);
        }
        return;
    }

    UIDocumentSnapshot snapshot = api.GetUIDocumentSnapshot(m_PreviewDocumentId);
    if (m_PreviewDocumentId && !snapshot.valid)
    {
        UnloadPreview(api);
        m_LastStatus.clear();
    }

    if (!m_RequestedAssetPath.empty())
    {
        m_AssetPath = std::exchange(m_RequestedAssetPath, {});
        LoadPreview(api, m_AssetPath, true);
        snapshot = api.GetUIDocumentSnapshot(m_PreviewDocumentId);
    }

    ImGui::TextUnformatted("UI document path");
    const float scale = VansEditorTheme::ContentScale();
    const float actionWidth = 72.0f * scale;
    const float actionsWidth = actionWidth * 2.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(availableWidth > actionsWidth + VansEditorTheme::Metrics().labelMinimum
        ? availableWidth - actionsWidth : -1.0f);
    const bool pathSubmitted = ImGui::InputTextWithHint("##uipath", "Project path to a UI screen, component or XAML asset",
        &m_AssetPath, ImGuiInputTextFlags_EnterReturnsTrue);
    VansEditorWidgets::SameLineIfFits(actionWidth);
    ImGui::BeginDisabled(m_AssetPath.empty());
    const bool loadPressed = VansEditorWidgets::PrimaryButton("Load", ImVec2(actionWidth, 0.0f));
    ImGui::EndDisabled();
    VansEditorWidgets::SameLineIfFits(actionWidth);
    ImGui::BeginDisabled(!snapshot.valid);
    const bool unloadPressed = ImGui::Button("Unload", ImVec2(actionWidth, 0.0f));
    ImGui::EndDisabled();

    if (unloadPressed)
    {
        UnloadPreview(api);
        snapshot = {};
    }
    else if (!m_AssetPath.empty() && (pathSubmitted || loadPressed))
    {
        LoadPreview(api, m_AssetPath, true);
        snapshot = api.GetUIDocumentSnapshot(m_PreviewDocumentId);
    }
    else if (snapshot.valid && ImGui::Shortcut(ImGuiKey_F5))
    {
        LoadPreview(api, snapshot.sourcePath, snapshot.visible);
        snapshot = api.GetUIDocumentSnapshot(m_PreviewDocumentId);
    }

    if (!m_LastStatus.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(
            m_LoadFailed ? VansEditorColor::Error : VansEditorColor::Secondary));
        ImGui::TextWrapped("%s", m_LastStatus.c_str());
        ImGui::PopStyleColor();
    }
    VansEditorWidgets::TaskSpacing();

    const float width = ImGui::GetContentRegionAvail().x;
    const float metaWidth = std::min(280.0f * scale, width * 0.4f);
    if (ImGui::BeginChild("UIEdMeta", ImVec2(metaWidth, 0.0f)))
        DrawMetaPanel(api, snapshot);
    ImGui::EndChild();

    ImGui::SameLine();

    if (ImGui::BeginChild("UIEdPreview", ImVec2(0.0f, 0.0f),
        0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        DrawPreviewViewport(api, snapshot);
    }
    ImGui::EndChild();

    ImGui::End();
}

void VansUIEditorWindow::LoadPreview(
    Vans::EditorAPI::IUIEditorAPI& api, const std::string& path, bool visible)
{
    const auto result = api.OpenUIDocument(path);
    if (!result.success)
    {
        m_LoadFailed = true;
        m_LastStatus = result.error.empty() ? "Failed to load UI document." : result.error;
        VANS_LOG_WARN("[UIEditor] " << m_LastStatus);
        return;
    }

    UIPreviewRequest request{};
    request.documentId = result.documentId;
    const auto preview = api.RequestUIPreview(request);
    if (!preview.success)
    {
        api.CloseUIDocument(result.documentId);
        m_LoadFailed = true;
        m_LastStatus = preview.message.empty() ? "Failed to render UI preview." : preview.message;
        VANS_LOG_WARN("[UIEditor] " << m_LastStatus);
        return;
    }

    UnloadPreview(api);
    m_AssetPath = result.sourcePath;
    m_PreviewDocumentId = result.documentId;
    m_PreviewId = preview.previewId;
    api.SetUIDocumentVisible(m_PreviewDocumentId, visible);
    VANS_LOG("[UIEditor] Preview ready: " << m_AssetPath << " document=" << m_PreviewDocumentId
        << " preview=" << m_PreviewId << " size=" << request.width << "x" << request.height);
    m_LastStatus.clear();
}

void VansUIEditorWindow::UnloadPreview(Vans::EditorAPI::IUIEditorAPI& api)
{
    if (m_PreviewDocumentId)
        api.CloseUIDocument(m_PreviewDocumentId);
    m_PreviewDocumentId = 0;
    m_PreviewId = 0;
    m_LoadFailed = false;
    m_LastStatus.clear();
}

void VansUIEditorWindow::DrawMetaPanel(Vans::EditorAPI::IUIEditorAPI& api, UIDocumentSnapshot& snapshot)
{
    VansEditorWidgets::GroupHeader("Document");
    if (!snapshot.valid)
    {
        ImGui::TextDisabled("No document loaded.");
        return;
    }

    ImGui::TextWrapped("%s", snapshot.name.c_str());
    ImGui::TextWrapped("%s", snapshot.sourcePath.c_str());
    ImGui::TextUnformatted(snapshot.visible ? "Visible" : "Hidden");
    ImGui::SameLine();
    if (ImGui::Button(snapshot.visible ? "Hide" : "Show"))
    {
        snapshot.visible = !snapshot.visible;
        api.SetUIDocumentVisible(snapshot.documentId, snapshot.visible);
    }

    ImGui::TextWrapped("XAML asset %s", snapshot.xamlAssetGuid.c_str());
    if (snapshot.assetKind == "Screen")
    {
        VansGraphics::VansEditorWidgets::TaskSpacing();
        VansEditorWidgets::GroupHeader("Screen");
        ImGui::Text("Layer: %s", snapshot.layer.c_str());
        ImGui::Text("Z Order: %d", snapshot.zOrder);

        ImGui::Spacing();
        VansEditorWidgets::GroupHeader("Resources");
        for (const std::string& theme : snapshot.themeAssetGuids)
            ImGui::TextWrapped("Theme %s", theme.c_str());
        for (const std::string& token : snapshot.tokenAssetGuids)
            ImGui::TextWrapped("Tokens %s", token.c_str());
        for (const std::string& loc : snapshot.localizationAssetGuids)
            ImGui::TextWrapped("Localization %s", loc.c_str());
        for (const std::string& dependency : snapshot.dependencies)
            ImGui::TextWrapped("Dependency %s", dependency.c_str());
        if (snapshot.themeAssetGuids.empty() && snapshot.tokenAssetGuids.empty() &&
            snapshot.localizationAssetGuids.empty() && snapshot.dependencies.empty())
        {
            ImGui::TextDisabled("No resources declared.");
        }

        ImGui::Spacing();
        VansEditorWidgets::GroupHeader("Budget");
        ImGui::Text("Draw Calls <= %u", snapshot.performanceBudget.maxDrawCalls);
        ImGui::Text("Texture MB <= %u", snapshot.performanceBudget.maxTextureMemoryMB);
        ImGui::Text("Layout <= %.2f ms", snapshot.performanceBudget.maxLayoutMs);
        ImGui::Text("Binding Updates <= %u", snapshot.performanceBudget.maxBindingUpdatesPerFrame);
        ImGui::Text("Animations <= %u", snapshot.performanceBudget.maxAnimations);
    }

    if (snapshot.assetKind == "Component")
    {
        VansEditorWidgets::TaskSpacing();
        VansEditorWidgets::GroupHeader("Component");
        if (!snapshot.defaultState.empty())
            ImGui::TextWrapped("Default state %s", snapshot.defaultState.c_str());
        for (const auto& property : snapshot.componentProperties)
        {
            const std::string& target = property.binding.empty() ? property.name : property.binding;
            ImGui::TextWrapped("%s (%s) -> %s", property.name.c_str(), property.type.c_str(), target.c_str());
        }
    }

    if (snapshot.assetKind == "Screen" || snapshot.assetKind == "Component")
    {
        ImGui::Spacing();
        VansEditorWidgets::GroupHeader("Events");
        if (snapshot.events.empty())
            ImGui::TextDisabled("No declared events.");
        for (const auto& event : snapshot.events)
        {
            if (event.action.empty())
                ImGui::TextWrapped("%s.%s", event.source.c_str(), event.eventName.c_str());
            else
                ImGui::TextWrapped("%s.%s -> %s", event.source.c_str(), event.eventName.c_str(), event.action.c_str());
        }
    }

    VansEditorWidgets::TaskSpacing();
    if (VansEditorWidgets::SectionHeader("Diagnostics", ImGuiTreeNodeFlags_DefaultOpen))
    {
        for (const auto& message : api.GetUIDiagnostics(snapshot.documentId).messages)
            ImGui::TextWrapped("%s", message.c_str());
    }
}

void VansUIEditorWindow::DrawPreviewViewport(
    Vans::EditorAPI::IUIEditorAPI& api, const UIDocumentSnapshot& snapshot)
{
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x <= 0.0f || avail.y <= 0.0f)
        return;

    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(cursor, ImVec2(cursor.x + avail.x, cursor.y + avail.y),
        VansEditorTheme::ColorU32(VansEditorColor::Surface0));
    const auto texture = snapshot.visible ? api.GetUIPreviewTexture(m_PreviewId) : nullptr;
    if (texture)
    {
        constexpr UIPreviewRequest request{};
        const float aspect = static_cast<float>(request.width) / request.height;
        const float width = std::min(avail.x, avail.y * aspect);
        const float height = width / aspect;
        const ImVec2 min(cursor.x + (avail.x - width) * 0.5f, cursor.y + (avail.y - height) * 0.5f);
        drawList->AddImage(texture, min, ImVec2(min.x + width, min.y + height));
    }
    else
    {
        const char* message = !snapshot.valid ? "Load a UI asset to preview"
            : (!snapshot.visible ? "Preview hidden" : "Preview texture unavailable");
        const ImVec2 textSize = ImGui::CalcTextSize(message, nullptr, false, avail.x);
        drawList->AddText(nullptr, 0.0f,
            ImVec2(cursor.x + std::max(0.0f, (avail.x - textSize.x) * 0.5f),
                cursor.y + std::max(0.0f, (avail.y - textSize.y) * 0.5f)),
            VansEditorTheme::ColorU32(VansEditorColor::Muted), message, nullptr, avail.x);
    }
    ImGui::Dummy(avail);
}
