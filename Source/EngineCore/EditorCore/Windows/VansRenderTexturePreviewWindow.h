#pragma once
#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/EngineDTOs.h"
#include <cstdint>
#include <string>
#include <vector>
namespace Vans::EditorAPI { class IRenderEditorAPI; }
namespace VansGraphics
{
class VansRenderTexturePreviewWindow final : public VansBaseWindowComponent
{
public:
    void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;
    // 注册器入口仅适配到渲染窄接口；窗口不依赖具体 EngineAPI。
    void ShowWindow(Vans::EditorAPI::IRenderEditorAPI& api);
    void FocusTextureSource(const Vans::EditorAPI::RenderTextureSourceInfo& source);
private:
    char m_TextureSearch[256]{};
    std::string m_SelectedTexture;
    Vans::EditorAPI::RenderTexturePreviewViewSpec m_TextureView;
    std::string m_TexturePreviewError;
    std::vector<std::uint64_t> m_OwnedRegistrations;
    bool m_OneToOne = false;
    bool m_FocusRequested = false;
    void SelectTextureSource(const Vans::EditorAPI::RenderTextureSourceInfo& source);
    void DrawBrowser(Vans::EditorAPI::IRenderEditorAPI& api);
    void ReleaseRegistrations(Vans::EditorAPI::IRenderEditorAPI& api);
};
}
