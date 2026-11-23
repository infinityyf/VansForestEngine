#include "VansGBufferWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorWidgets.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
    void DrawDiagnosticTile(const Vans::EditorAPI::RenderTexturePreview& preview, float height, std::string& selectedKey)
    {
        using namespace VansGraphics;
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        if (ImGui::InvisibleButton("Preview", ImVec2(width, height)))
            selectedKey = preview.resourceKey;
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(min, max, VansEditorTheme::ColorU32(VansEditorColor::Surface1));
        if (preview.texture && preview.width && preview.height)
        {
            const float aspect = static_cast<float>(preview.width) / preview.height;
            const float imageWidth = std::min(width, height * aspect);
            const float imageHeight = imageWidth / aspect;
            const ImVec2 imageMin(min.x + std::floor((width - imageWidth) * 0.5f),
                min.y + std::floor((height - imageHeight) * 0.5f));
            draw->AddImage(preview.texture, imageMin, ImVec2(imageMin.x + imageWidth, imageMin.y + imageHeight));
        }
        else
        {
            const char* unavailable = u8"图像尚未生成或已失效。";
            const ImVec2 text = ImGui::CalcTextSize(unavailable);
            draw->PushClipRect(min, max, true);
            draw->AddText(ImVec2(min.x + std::max(0.0f, (width - text.x) * 0.5f),
                min.y + std::max(0.0f, (height - text.y) * 0.5f)),
                VansEditorTheme::ColorU32(VansEditorColor::Muted), unavailable);
            draw->PopClipRect();
        }
        draw->AddRect(min, max, selectedKey == preview.resourceKey
            ? VansEditorTheme::ColorU32(VansEditorColor::Accent) : ImGui::GetColorU32(ImGuiCol_Border));
    }
}

void VansGraphics::DrawDiagnosticTextureGrid(const char* tableId,
    const std::vector<Vans::EditorAPI::RenderTexturePreview>& previews, std::string* selectedKey)
{
    if (previews.empty())
    {
        ImGui::TextWrapped(u8"当前没有可用的渲染纹理预览。");
        return;
    }
    const auto available = ImGui::GetContentRegionAvail();
    const float scale = VansEditorTheme::ContentScale();
    const int columns = available.x >= (selectedKey ? 276.0f : 560.0f) * scale ? 2 : 1;
    const bool fourTiles = selectedKey && columns == 2 && previews.size() == 4;
    const auto& style = ImGui::GetStyle();
    const float rowControls = VansEditorTheme::Metrics().rowHeight + ImGui::GetTextLineHeight()
        + 2.0f * (style.ItemSpacing.y + style.CellPadding.y);
    const float tileHeight = std::floor(std::max(ImGui::GetFrameHeight() * 4.0f, available.y * 0.5f - rowControls));
    if (ImGui::BeginTable(tableId, columns, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize | ImGuiTableFlags_Resizable))
    {
        for (const auto& preview : previews)
        {
            ImGui::TableNextColumn();
            ImGui::PushID(preview.resourceKey.c_str());
            if (selectedKey)
            {
                if (VansEditorWidgets::IconSelectable("SelectTexture", preview.name.c_str(),
                    VansEditorIcon::Texture, *selectedKey == preview.resourceKey))
                    *selectedKey = preview.resourceKey;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s", preview.name.c_str());
            }
            else
            {
                VansEditorWidgets::PanelHeader(preview.name.c_str(), VansEditorIcon::Texture);
                if (!preview.status.empty()) ImGui::TextWrapped("%s", preview.status.c_str());
            }
            if (fourTiles)
            {
                if (preview.frameSerial)
                    ImGui::TextDisabled(u8"%u × %u  |  帧 %llu", preview.width, preview.height,
                        static_cast<unsigned long long>(preview.frameSerial));
                else
                    ImGui::TextDisabled(u8"%u × %u  |  帧 —", preview.width, preview.height);
                DrawDiagnosticTile(preview, tileHeight, *selectedKey);
                ImGui::PopID();
                continue;
            }
            if (!preview.texture || preview.width == 0 || preview.height == 0)
            {
                ImGui::TextWrapped(u8"图像尚未生成或已失效。");
                ImGui::PopID();
                continue;
            }
            if (selectedKey && preview.frameSerial)
                ImGui::TextDisabled(u8"%u × %u  |  帧 %llu", preview.width, preview.height,
                    static_cast<unsigned long long>(preview.frameSerial));
            else
                ImGui::TextDisabled("%u x %u", preview.width, preview.height);
            const float cellWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
            const float aspect = static_cast<float>(preview.width) / preview.height;
            const float width = std::min(cellWidth, available.x * aspect);
            ImGui::Image(preview.texture, ImVec2(width, width / aspect));
            if (selectedKey && ImGui::IsItemClicked())
                *selectedKey = preview.resourceKey;
            const auto border = selectedKey && *selectedKey == preview.resourceKey
                ? VansEditorTheme::ColorU32(VansEditorColor::Accent) : ImGui::GetColorU32(ImGuiCol_Border);
            ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), border);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

void VansGraphics::VansGBufferWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
    ShowWindow(static_cast<Vans::EditorAPI::IRenderEditorAPI&>(editorAPI));
}
void VansGraphics::VansGBufferWindow::ShowWindow(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
{
    if (VansEditorWindow::IsWindowOpen(VansEditorWindowId::GBuffer))
    {
        VansEditorWidgets::PrepareDocumentWindow();
        if (ImGui::Begin("GBuffer Visualization", VansEditorWindow::WindowOpenState(VansEditorWindowId::GBuffer)))
            DrawDiagnosticTextureGrid("GBufferTable", renderAPI.QueryRenderTextureDiagnostics(Vans::EditorAPI::RenderTextureDiagnosticGroup::GBuffer));
        ImGui::End();
    }
    if (VansEditorWindow::IsWindowOpen(VansEditorWindowId::WaterGBuffer))
    {
        VansEditorWidgets::PrepareDocumentWindow();
        if (ImGui::Begin("Water GBuffer Visualization", VansEditorWindow::WindowOpenState(VansEditorWindowId::WaterGBuffer)))
        {
            ImGui::TextWrapped(u8"水体专用输出，用于检查水像素与场景 GBuffer 的隔离。");
            DrawDiagnosticTextureGrid("WaterGBufferTable", renderAPI.QueryRenderTextureDiagnostics(Vans::EditorAPI::RenderTextureDiagnosticGroup::WaterGBuffer));
        }
        ImGui::End();
    }
}
