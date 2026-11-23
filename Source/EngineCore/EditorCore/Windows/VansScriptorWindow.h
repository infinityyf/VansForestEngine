#pragma once
#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/IScriptLifecycleEditorAPI.h"
#include <string>
#include <vector>
#include <filesystem>

namespace VansGraphics
{
    // -----------------------------------------------------------------------
    // Script browser window - lists all .lua files found under the current
    // configured project script roots and allows selecting and editing them.
    // -----------------------------------------------------------------------
    class VansScriptorWindow : public VansBaseWindowComponent
    {
    public:
        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
        bool HasUnsavedChanges() const { return m_Dirty; }
        bool SavePendingChanges(Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI);

    private:
        void DrawScriptorContents(Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI);
        void RefreshFileList();
        bool LoadFile(const std::filesystem::path& path);
        bool SaveCurrentFile(Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI);

        std::vector<std::filesystem::path> m_LuaFiles;
        std::vector<std::string> m_ScriptRoots;
        std::filesystem::path m_PendingScript;
        bool m_NeedsRefresh = true;
        std::string m_ProjectRootPath;

        // ---- Editor buffer ----
        std::string m_EditBuffer;          // in-memory editor content
        std::filesystem::path m_LoadedPath; // path that m_EditBuffer corresponds to
        bool m_Dirty = false;              // unsaved changes?
        std::string m_StatusMessage;
        bool m_StatusIsError = false;

        // ---- Font scale for the text editor ----
        float m_EditorFontScale = 1.0f;
        static constexpr float FONT_SCALE_MIN = 0.5f;
        static constexpr float FONT_SCALE_MAX = 3.0f;
        static constexpr float FONT_SCALE_STEP = 0.1f;
    };
}
