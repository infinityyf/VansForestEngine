#pragma once

#include "VansBaseWindowComponent.h"

#include <memory>

namespace Vans::EditorAPI
{
class IAudioEditorAPI;
}

namespace VansGraphics
{
class VansInspectorWindow final : public VansBaseWindowComponent
{
public:
    explicit VansInspectorWindow(Vans::EditorAPI::IAudioEditorAPI& audioAPI);
    ~VansInspectorWindow() override;

private:
    void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;

    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
}
