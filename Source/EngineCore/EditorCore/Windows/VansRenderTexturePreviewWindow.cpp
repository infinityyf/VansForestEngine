#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "VansRenderTexturePreviewWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "imgui.h"
#include <algorithm>

namespace VansGraphics
{
void VansRenderTexturePreviewWindow::SelectTextureSource(const Vans::EditorAPI::RenderTextureSourceInfo& source)
{
    m_SelectedTexture = source.resourceKey;
    m_TextureView = VansDefaultTexturePreview(source.resourceKey);
    m_TexturePreviewError.clear();
    if (source.format.find("D32") != std::string::npos)
        m_TextureView.channel = Vans::EditorAPI::RenderTexturePreviewChannel::R;
}

void VansRenderTexturePreviewWindow::FocusTextureSource(const Vans::EditorAPI::RenderTextureSourceInfo& source)
{
    if (m_SelectedTexture != source.resourceKey)
        SelectTextureSource(source);
    m_FocusRequested = true;
}

void VansRenderTexturePreviewWindow::DrawBrowser(Vans::EditorAPI::IRenderEditorAPI& api)
{
    using namespace VansEditorWidgets;
    const VansPanelIdentity identity;
    const float scale = VansEditorTheme::ContentScale();
    const auto available = ImGui::GetContentRegionAvail();
    const int columns = available.x >= 1100.0f * scale ? 3 : (available.x >= 680.0f * scale ? 2 : 1);
    const auto drawSources = [&](float height) {
        PanelHeader(u8"渲染资源", VansEditorIcon::Texture);
        CompactPropertyRow(u8"筛选", [&] { return ImGui::InputText("Search resource / owner", m_TextureSearch, sizeof(m_TextureSearch)); });
        const auto sources = api.QueryAvailableRenderTextures({m_TextureSearch});
        if (ImGui::BeginChild("RenderTextureSources", ImVec2(0, height), true))
        {
            if (sources.empty()) ImGui::TextWrapped(u8"没有匹配的渲染资源。请检查筛选条件及当前渲染状态。");
            for (const auto& source : sources)
            {
                ImGui::PushID(source.resourceKey.c_str());
                if (IconSelectable(source.name.c_str(), source.name.c_str(), VansEditorIcon::Texture, m_SelectedTexture == source.resourceKey))
                    SelectTextureSource(source);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nOwner: %s\n%s %u x %u, %u slots\n%s", source.resourceKey.c_str(), source.owner.c_str(),
                    source.format.c_str(), source.width, source.height, source.frameSlots, source.status.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    };
    const auto drawSettings = [&] {
        PanelHeader(u8"显示设置", VansEditorIcon::Settings);
        if (m_SelectedTexture.empty()) ImGui::TextWrapped(u8"选择渲染资源，设置显示方式后固定到预览区。");
        else
        {
            ImGui::TextWrapped("%s", m_SelectedTexture.c_str());
            int layer = static_cast<int>(m_TextureView.layer), mip = static_cast<int>(m_TextureView.mipLevel);
            if (CompactPropertyRow(u8"层 / Layer", [&] { return ImGui::InputInt("Layer", &layer); })) m_TextureView.layer = static_cast<unsigned>(std::max(layer, 0));
            if (CompactPropertyRow(u8"Mip", [&] { return ImGui::InputInt("Mip", &mip); })) m_TextureView.mipLevel = static_cast<unsigned>(std::max(mip, 0));
            const char* channels[] = {"RGBA", "R", "G", "B", "A"};
            { VansPropertyCombo combo("Channel", channels[static_cast<int>(m_TextureView.channel)], 0, u8"通道", true);
                if (combo) for (int i = 0; i < 5; ++i)
                    if (ImGui::Selectable(channels[i], static_cast<int>(m_TextureView.channel) == i)) m_TextureView.channel = static_cast<Vans::EditorAPI::RenderTexturePreviewChannel>(i);
            }
            CompactPropertyRow(u8"最小值", [&] { return ImGui::InputFloat("Minimum", &m_TextureView.minimum); });
            CompactPropertyRow(u8"最大值", [&] { return ImGui::InputFloat("Maximum", &m_TextureView.maximum); });
            CompactPropertyRow(u8"曝光", [&] { return ImGui::SliderFloat("Exposure", &m_TextureView.exposure, -16, 16); });
            CompactPropertyRow(u8"Gamma", [&] { return ImGui::SliderFloat("Gamma", &m_TextureView.gamma, .1f, 4); });
            BooleanProperty("Opaque visualization", u8"不透明显示", &m_TextureView.opaque, true);
            BooleanProperty("Previous produced frame", u8"上一已生成帧", &m_TextureView.previousFrame, true);
            if (HistoryButton("Pin preview", u8"固定预览"))
            {
                const auto result = api.RegisterRenderTexturePreview(m_SelectedTexture, m_TextureView);
                m_TexturePreviewError = result.error;
                if (result.accepted) m_OwnedRegistrations.push_back(result.registration);
            }
            if (!m_TexturePreviewError.empty())
            {
                ImGui::PushTextWrapPos(0);
                ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_TexturePreviewError.c_str());
                ImGui::PopTextWrapPos();
            }
        }
        TaskSpacing();
        BooleanProperty("Display at 1:1 scale", u8"原始像素 1:1", &m_OneToOne, true);
        ImGui::TextWrapped(u8"预览显示各资源实际生成帧；固定预览不会冻结渲染。");
    };
    const auto drawPreviews = [&] {
        PanelHeader(u8"纹理预览", VansEditorIcon::Grid);
        const auto previews = api.QueryRegisteredRenderTexturePreviews();
        if (previews.empty()) { ImGui::TextWrapped(u8"尚未固定预览。资源和显示参数在侧栏设置。"); return; }
        const int count = ImGui::GetContentRegionAvail().x >= 560.0f * scale ? 2 : 1;
        if (!ImGui::BeginTable("RegisteredTextureGrid", count, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize | ImGuiTableFlags_NoPadOuterX)) return;
        for (const auto& preview : previews)
        {
            ImGui::TableNextColumn();
            VansPanelIdentityScope originalIds(identity);
            ImGui::PushID(std::to_string(preview.registration).c_str());
            const VansPanelIdentity previewIdentity;
            bool remove = false;
            if (ImGui::BeginTable("PreviewHeader", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoPadOuterX))
            {
                ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, VansEditorTheme::Metrics().toolbarHeight - 4.0f * scale);
                ImGui::TableNextColumn(); PanelHeader(preview.name.c_str(), VansEditorIcon::Texture);
                ImGui::TableNextColumn();
                { VansPanelIdentityScope actionIdentity(previewIdentity); remove = IconButton("Unpin", u8"取消固定此预览", VansEditorIcon::Unlock); }
                ImGui::EndTable();
            }
            if (remove)
            {
                api.UnregisterRenderTexturePreview(preview.registration);
                m_OwnedRegistrations.erase(std::remove(m_OwnedRegistrations.begin(), m_OwnedRegistrations.end(), preview.registration), m_OwnedRegistrations.end());
                ImGui::PopID(); continue;
            }
            ImGui::TextWrapped("%s", preview.resourceKey.c_str());
            ImGui::TextWrapped(u8"代际 %llu | 帧 %llu | %s", static_cast<unsigned long long>(preview.generation), static_cast<unsigned long long>(preview.frameSerial), preview.status.c_str());
            if (preview.texture && preview.width && preview.height)
            {
                const float aspect = static_cast<float>(preview.width) / preview.height;
                const float maximumHeight = 360.0f * scale;
                const float contentWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().WindowPadding.x * 2);
                const float height = std::min(maximumHeight, m_OneToOne ? static_cast<float>(preview.height) : contentWidth / aspect);
                // 按资源代际保留独立图像滚动状态；1:1 不缩小真实像素，使用横纵滚动访问。
                ImGui::PushID(std::to_string(preview.generation).c_str());
                if (ImGui::BeginChild("PreviewImage", ImVec2(0, height + ImGui::GetStyle().WindowPadding.y * 2 +
                    (m_OneToOne ? ImGui::GetStyle().ScrollbarSize : 0)), true, ImGuiWindowFlags_HorizontalScrollbar))
                {
                    const float width = m_OneToOne ? static_cast<float>(preview.width) :
                        std::max(1.0f, std::min(ImGui::GetContentRegionAvail().x, maximumHeight * aspect));
                    ImGui::Image(preview.texture, ImVec2(width, width / aspect));
                }
                ImGui::EndChild(); ImGui::PopID();
            }
            else ImGui::TextWrapped(u8"图像尚未生成或已失效；保留资源状态供检查。");
            ImGui::PopID();
        }
        ImGui::EndTable();
    };

    if (columns == 1)
    {
        drawSources(180.0f * scale); TaskSpacing(); drawSettings(); TaskSpacing(); drawPreviews();
        return;
    }
    if (ImGui::BeginTable("RenderTextureWorkspace", columns, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize))
    {
        ImGui::TableSetupColumn("Resources", ImGuiTableColumnFlags_WidthFixed, (columns == 3 ? 240.0f : 300.0f) * scale);
        ImGui::TableSetupColumn("Previews", ImGuiTableColumnFlags_WidthStretch);
        if (columns == 3) ImGui::TableSetupColumn("Settings", ImGuiTableColumnFlags_WidthFixed, 300.0f * scale);
        ImGui::TableNextColumn();
        ImGui::BeginChild("TextureCatalogPanel", ImVec2(0, 0), false);
        { VansPanelIdentityScope scope(identity); drawSources(columns == 3 ? std::max(100.0f * scale, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3) : 180.0f * scale); if (columns == 2) { TaskSpacing(); drawSettings(); } }
        ImGui::EndChild();
        ImGui::TableNextColumn();
        ImGui::BeginChild("TexturePreviewPanel", ImVec2(0, 0), false);
        { VansPanelIdentityScope scope(identity); drawPreviews(); }
        ImGui::EndChild();
        if (columns == 3)
        {
            ImGui::TableNextColumn();
            ImGui::BeginChild("TextureSettingsPanel", ImVec2(0, 0), false);
            { VansPanelIdentityScope scope(identity); drawSettings(); }
            ImGui::EndChild();
        }
        ImGui::EndTable();
    }
}

void VansRenderTexturePreviewWindow::ReleaseRegistrations(Vans::EditorAPI::IRenderEditorAPI& api)
{
    for (const auto id : m_OwnedRegistrations) api.UnregisterRenderTexturePreview(id);
    m_OwnedRegistrations.clear();
}
void VansRenderTexturePreviewWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
    ShowWindow(static_cast<Vans::EditorAPI::IRenderEditorAPI&>(editorAPI));
}
void VansRenderTexturePreviewWindow::ShowWindow(Vans::EditorAPI::IRenderEditorAPI& api)
{
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::RenderTexturePreview))
    {
        ReleaseRegistrations(api);
        return;
    }
    if (m_FocusRequested)
    {
        VansEditorWidgets::PrepareCompanionWindow("Inspector");
        ImGui::SetNextWindowFocus();
        m_FocusRequested = false;
    }
    else
        VansEditorWidgets::PrepareDocumentWindow();
    if (ImGui::Begin("RenderTexture Preview", VansEditorWindow::WindowOpenState(VansEditorWindowId::RenderTexturePreview))) DrawBrowser(api);
    ImGui::End();
}
}
