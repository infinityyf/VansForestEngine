#pragma once

#include "VansBaseWindowComponent.h"

namespace VansGraphics
{
    class VansLightWindow final : public VansBaseWindowComponent
    {
    private:
        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
    };
}
