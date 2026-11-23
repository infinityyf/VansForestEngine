#pragma once

#include "VansBaseWindowComponent.h"

#include "../../EngineAPILayer/Public/EngineDTOs.h"

#include <string>

namespace Vans::EditorAPI
{
    class IUIEditorAPI;
}

namespace VansGraphics
{
    class VansUIEditorWindow : public VansBaseWindowComponent
    {
    public:
        void Open(std::string assetPath);
        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api) override;

    private:
        void DrawUIEditorContents(Vans::EditorAPI::IUIEditorAPI& api);
        void LoadPreview(Vans::EditorAPI::IUIEditorAPI& api, const std::string& path, bool visible);
        void UnloadPreview(Vans::EditorAPI::IUIEditorAPI& api);
        void DrawMetaPanel(Vans::EditorAPI::IUIEditorAPI& api, Vans::EditorAPI::UIDocumentSnapshot& snapshot);
        void DrawPreviewViewport(Vans::EditorAPI::IUIEditorAPI& api,
            const Vans::EditorAPI::UIDocumentSnapshot& snapshot);

        std::string m_AssetPath;
        std::string m_RequestedAssetPath;
        Vans::EditorAPI::UIDocumentId m_PreviewDocumentId = 0;
        Vans::EditorAPI::UIPreviewId m_PreviewId = 0;
        std::string m_LastStatus;
        bool m_LoadFailed = false;
    };
}
