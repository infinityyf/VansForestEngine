#pragma once

#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/WaterDTOs.h"

namespace VansGraphics
{
    struct WaterPreset
    {
        const char* name;
        const char* description;
        Vans::EditorAPI::Vec3 absorption;
        Vans::EditorAPI::Vec3 scattering;
        float ior;
        float specularIntensity;
    };

    class VansWaterWindow : public VansBaseWindowComponent
    {
    private:
        int m_WaterLayer = 0;
        int m_DetailMip = 0;
        int m_BackgroundMip = 0;
        int m_FftLod = 0;
        int m_FftField = 0;
        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;
        void ApplyPreset(Vans::EditorAPI::WaterSettingsSnapshot& settings, const WaterPreset& preset);
    };

    extern const WaterPreset kWaterPresets[];
    extern const int kWaterPresetCount;
}
