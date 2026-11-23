#pragma once
#include "VansBaseWindowComponent.h"
#include <string>
#include <vector>

namespace Vans::EditorAPI { class IRenderEditorAPI; struct RenderTexturePreview; }
namespace VansGraphics
{
    void DrawDiagnosticTextureGrid(const char* id,
        const std::vector<Vans::EditorAPI::RenderTexturePreview>& previews,
        std::string* selectedKey = nullptr);

    class VansGBufferWindow : public VansBaseWindowComponent
    {
    public:
        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
        void ShowWindow(Vans::EditorAPI::IRenderEditorAPI&);
    };
}
