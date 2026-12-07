#include "../VansEditorWidgets.h"
#include "VansWaterWindow.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "../../EngineAPILayer/Public/IWaterEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace VansGraphics
{
namespace
{
    bool EditVec2(const char* label, Vans::EditorAPI::Vec2& value, float speed, float minValue, float maxValue, const char* format)
    {
        float values[2] = { value.x, value.y };
        if (!VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat2(label, values, speed, minValue, maxValue, format); }))
            return false;

        value = { values[0], values[1] };
        return true;
    }

    bool EditVec3(const char* label, Vans::EditorAPI::Vec3& value, float speed, float minValue, float maxValue, const char* format)
    {
        float values[3] = { value.x, value.y, value.z };
        if (!VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat3(label, values, speed, minValue, maxValue, format); }))
            return false;

        value = { values[0], values[1], values[2] };
        return true;
    }

    bool EditColor4(const char* label, Vans::EditorAPI::Vec4& value)
    {
        float values[4] = { value.x, value.y, value.z, value.w };
        if (!VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::ColorEdit4(label, values); }))
            return false;

        value = { values[0], values[1], values[2], values[3] };
        return true;
    }

    void DisplayWaterTexture(
        Vans::EditorAPI::IRenderEditorAPI& editorAPI,
        const char* label,
        const char* textureName,
        std::uint32_t requestedLayer = 0u,
        std::uint32_t requestedMip = 0u)
    {
        ImGui::Text("%s", label);
        ImGui::SameLine();
        ImGui::TextDisabled("layer %u, mip %u", requestedLayer, requestedMip);

        const auto previews = editorAPI.QueryRenderTextureDiagnostics(
            Vans::EditorAPI::RenderTextureDiagnosticGroup::Water, textureName,
            requestedLayer, requestedMip);
        const auto preview = previews.empty() ? Vans::EditorAPI::RenderTexturePreview{} : previews.front();
        if (!preview.texture || preview.width == 0 || preview.height == 0)
        {
            ImGui::TextDisabled("(not created)");
            return;
        }

        const float aspect = static_cast<float>(preview.width) / static_cast<float>(preview.height);
        float width = ImGui::GetContentRegionAvail().x * 0.95f;
        float height = width / aspect;
        constexpr float MAX_PREVIEW_HEIGHT = 220.0f;
        if (height > MAX_PREVIEW_HEIGHT)
        {
            height = MAX_PREVIEW_HEIGHT;
            width = height * aspect;
        }
        ImGui::Image(preview.texture, ImVec2(width, height));
    }
}

const WaterPreset kWaterPresets[] = {
    {
        "Tropical Ocean", "Warm clear ocean",
        { 0.35f, 0.12f, 0.03f }, { 0.02f, 0.05f, 0.08f },
        1.33f, 1.2f
    },
    {
        "Temperate Lake", "Calm inland water",
        { 0.20f, 0.10f, 0.04f }, { 0.03f, 0.05f, 0.07f },
        1.34f, 0.7f
    },
    {
        "Arctic Sea", "Cold bright water",
        { 0.30f, 0.08f, 0.02f }, { 0.01f, 0.02f, 0.04f },
        1.33f, 1.5f
    },
    {
        "Muddy River", "Sediment-heavy river",
        { 0.10f, 0.08f, 0.22f }, { 0.08f, 0.06f, 0.02f },
        1.34f, 0.3f
    }
};
const int kWaterPresetCount = 4;

void VansWaterWindow::ApplyPreset(Vans::EditorAPI::WaterSettingsSnapshot& settings, const WaterPreset& preset)
{
    settings.medium.absorptionCoeff = preset.absorption;
    settings.medium.scatteringCoeff = preset.scattering;
    settings.medium.ior = preset.ior;
    settings.specularIntensity = preset.specularIntensity;
}

void VansWaterWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	Vans::EditorAPI::IWaterEditorAPI& waterAPI = editorAPI;
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Water))
        return;

    ImGui::SetNextWindowSize(ImVec2(460.0f, 720.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Water", VansEditorWindow::WindowOpenState(VansEditorWindowId::Water)))
    {
        ImGui::End();
        return;
    }
    Vans::EditorAPI::WaterSettingsSnapshot settings = waterAPI.GetWaterSettings();
    Vans::EditorAPI::WaterRuntimeStats stats = waterAPI.GetWaterRuntimeStats();

    if (!settings.available)
    {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Open a Scene with water settings to edit and preview water.");
        ImGui::PopTextWrapPos();
        ImGui::End();
        return;
    }

    VansEditorWidgets::ObjectHeading("Water", "Scene parameters / runtime statistics / texture previews");
    bool changed = false;

    if (ImGui::BeginTabBar("WaterTabs"))
    {
        if (ImGui::BeginTabItem("Parameters"))
        {
            VansEditorWidgets::VansScrollableBody properties("WaterParameters", 0.0f);
            if (VansEditorWidgets::SectionHeader("Presets", ImGuiTreeNodeFlags_DefaultOpen))
            {
                for (int i = 0; i < kWaterPresetCount; ++i)
                {
                    const WaterPreset& preset = kWaterPresets[i];
                    if (ImGui::Button(preset.name))
                    {
                        ApplyPreset(settings, preset);
                        changed = true;
                    }
                    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(preset.description).x);
                    ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
                    ImGui::TextWrapped("%s", preset.description);
                    ImGui::PopStyleColor();
                }
                VansGraphics::VansEditorWidgets::TaskSpacing();
            }

            changed |= VansGraphics::VansEditorWidgets::PropertyRow("Specular Intensity", [&] { return ImGui::DragFloat("Specular Intensity", &settings.specularIntensity, 0.01f, 0.0f, 10.0f, "%.3f"); });
            changed |= VansGraphics::VansEditorWidgets::PropertyRow("Water Roughness", [&] { return ImGui::DragFloat("Water Roughness", &settings.medium.waterRoughness, 0.001f, 0.001f, 1.0f, "%.4f"); });

            if (VansEditorWidgets::SectionHeader("Basic", ImGuiTreeNodeFlags_DefaultOpen))
            {
                ImGui::TextDisabled("Geometry: Infinite Ocean (V2)");
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Water Level (Y)", [&] { return ImGui::DragFloat("Water Level (Y)", &settings.waterLevel, 0.1f, -10000.0f, 10000.0f, "%.2f"); });
            }

            if (VansEditorWidgets::SectionHeader("Medium"))
            {
                changed |= EditVec3("Absorption (RGB)", settings.medium.absorptionCoeff, 0.001f, 0.0f, 10.0f, "%.4f");
                changed |= EditVec3("Scattering (RGB)", settings.medium.scatteringCoeff, 0.001f, 0.0f, 10.0f, "%.4f");
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("IOR", [&] { return ImGui::DragFloat("IOR", &settings.medium.ior, 0.001f, 1.0f, 3.0f, "%.4f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Anisotropy", [&] { return ImGui::DragFloat("Anisotropy", &settings.medium.anisotropy, 0.01f, -0.95f, 0.98f, "%.3f"); });
            }

            if (VansEditorWidgets::SectionHeader("Detail Normal", ImGuiTreeNodeFlags_DefaultOpen))
            {
                ImGui::TextDisabled("Encoding: %s; layers: %u",
                    settings.detailNormal.decodeMode == 0 ? "RG reconstruct Z" : "Unsupported",
                    settings.detailNormal.layerCount);
                ImGui::TextDisabled("Built-in: %s", stats.detailNormalRuntimeAlias.c_str());
                ImGui::SameLine();
                ImGui::TextColored(
                    stats.detailNormalAssetAvailable ? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success) : VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error),
                    stats.detailNormalAssetAvailable ? "loaded" : "missing");
                ImGui::TextDisabled("%u mips, %.1fx active anisotropy",
                    stats.detailNormalMipCount, stats.detailNormalAnisotropyActive);
                changed |= ImGui::Checkbox("Enable##DetailNormal", &settings.detailNormal.enabled);
                changed |= ImGui::Checkbox("Flip Green", &settings.detailNormal.flipGreen);
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Global Strength", [&] { return ImGui::DragFloat("Global Strength", &settings.detailNormal.globalStrength, 0.01f, 0.0f, 2.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Max Slope", [&] { return ImGui::DragFloat("Max Slope", &settings.detailNormal.maxSlope, 0.01f, 0.1f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Detail Mip Bias", [&] { return ImGui::DragFloat("Detail Mip Bias", &settings.detailNormal.mipBias, 0.02f, -2.0f, 2.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Requested Anisotropy", [&] { return ImGui::DragFloat("Requested Anisotropy", &settings.detailNormal.anisotropy, 0.25f, 1.0f, 16.0f, "%.1f"); });

                const char* roughnessModes[] = { "Base Only", "Distance Heuristic" };
                int roughnessMode = std::clamp(settings.effectiveRoughness.mode, 0, 1);
                if (ImGui::Combo("Effective Roughness", &roughnessMode, roughnessModes, IM_ARRAYSIZE(roughnessModes)))
                {
                    settings.effectiveRoughness.mode = roughnessMode;
                    changed = true;
                }
                if (roughnessMode == 1)
                {
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Roughness Distance Start", [&] { return ImGui::DragFloat("Roughness Distance Start", &settings.effectiveRoughness.distanceStartMeters, 0.5f, 0.0f, 10000.0f, "%.1f m"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Roughness Distance End", [&] { return ImGui::DragFloat("Roughness Distance End", &settings.effectiveRoughness.distanceEndMeters, 0.5f, 0.01f, 10000.0f, "%.1f m"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Distance Roughness Strength", [&] { return ImGui::DragFloat("Distance Roughness Strength", &settings.effectiveRoughness.distanceStrength, 0.005f, 0.0f, 0.5f, "%.3f"); });
                }

                for (std::size_t layerIndex = 0; layerIndex < settings.detailNormal.layers.size(); ++layerIndex)
                {
                    ImGui::PushID(static_cast<int>(layerIndex));
                    auto& layer = settings.detailNormal.layers[layerIndex];
                    const std::string label = "Layer " + std::to_string(layerIndex);
                    if (ImGui::TreeNode(label.c_str()))
                    {
                        changed |= ImGui::Checkbox("Enabled", &layer.enabled);
                        changed |= VansGraphics::VansEditorWidgets::PropertyRow("Tile Size", [&] { return ImGui::DragFloat("Tile Size", &layer.tileSizeMeters, 0.01f, 0.01f, 1000.0f, "%.3f m"); });
                        changed |= EditVec2("Direction", layer.direction, 0.01f, -1.0f, 1.0f, "%.3f");
                        changed |= VansGraphics::VansEditorWidgets::PropertyRow("Speed", [&] { return ImGui::DragFloat("Speed", &layer.speedMetersPerSecond, 0.005f, -100.0f, 100.0f, "%.3f m/s"); });
                        changed |= VansGraphics::VansEditorWidgets::PropertyRow("Phase", [&] { return ImGui::DragFloat("Phase", &layer.phase, 0.01f, -1000.0f, 1000.0f, "%.3f"); });
                        changed |= VansGraphics::VansEditorWidgets::PropertyRow("Strength", [&] { return ImGui::DragFloat("Strength", &layer.strength, 0.01f, 0.0f, 2.0f, "%.3f"); });
                        changed |= VansGraphics::VansEditorWidgets::PropertyRow("Fade Start", [&] { return ImGui::DragFloat("Fade Start", &layer.fadeStartMeters, 0.25f, 0.0f, 100000.0f, "%.1f m"); });
                        changed |= VansGraphics::VansEditorWidgets::PropertyRow("Fade End", [&] { return ImGui::DragFloat("Fade End", &layer.fadeEndMeters, 0.25f, 0.01f, 100000.0f, "%.1f m"); });
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
            }

            if (VansEditorWidgets::SectionHeader("Waves"))
            {
                const char* modeNames[] = { "Gerstner", "FFT", "Wave Particle" };
                int modeIndex = std::clamp(settings.spectrum.mode, 0, 2);
                if (ImGui::Combo("Wave Mode", &modeIndex, modeNames, 3))
                {
                    settings.spectrum.mode = modeIndex;
                    changed = true;
                }

                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Spectrum Cascades", [&] { return ImGui::SliderInt("Spectrum Cascades", &settings.spectrum.cascadeCount, 1, 4); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Base Coverage (m)", [&] { return ImGui::DragFloat("Base Coverage (m)", &settings.spectrum.baseCoverage, 1.0f, 4.0f, 2048.0f, "%.1f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Cascade Scale", [&] { return ImGui::DragFloat("Cascade Scale", &settings.spectrum.cascadeScale, 0.1f, 2.0f, 8.0f, "%.2f"); });
                ImGui::TextDisabled("FFT resolution: 256 (runtime invariant)");
                changed |= EditVec2("Wind Dir (XZ)", settings.spectrum.windDirection, 0.01f, -1.0f, 1.0f, "%.3f");
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Wind Speed", [&] { return ImGui::DragFloat("Wind Speed", &settings.spectrum.windSpeed, 0.1f, 0.0f, 100.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Choppiness", [&] { return ImGui::DragFloat("Choppiness", &settings.spectrum.choppiness, 0.01f, 0.0f, 3.0f, "%.3f"); });

                if (settings.spectrum.mode == 0)
                {
                    VansEditorWidgets::GroupHeader("Gerstner");
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Swell Amplitude", [&] { return ImGui::DragFloat("Swell Amplitude", &settings.spectrum.swellAmplitude, 0.01f, 0.0f, 20.0f, "%.3f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Gerstner Components", [&] { return ImGui::SliderInt("Gerstner Components", &settings.spectrum.gerstnerWaveCount, 0, 64); });
                }

                if (settings.spectrum.mode == 1)
                {
                    VansEditorWidgets::GroupHeader("Tessendorf Spectrum");
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Spectrum Amplitude", [&] { return ImGui::DragFloat("Spectrum Amplitude", &settings.spectrum.spectrumAmplitude, 0.00005f, 0.0f, 0.02f, "%.6f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Macro Min Wavelength", [&] { return ImGui::DragFloat("Macro Min Wavelength", &settings.spectrum.minWavelength, 0.01f, 0.05f, 8.0f, "%.3f m"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Small Wave Damping", [&] { return ImGui::DragFloat("Small Wave Damping", &settings.spectrum.smallWaveDamping, 0.0001f, 0.0f, 0.1f, "%.5f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Wind Dependency", [&] { return ImGui::DragFloat("Wind Dependency", &settings.spectrum.windDependency, 0.01f, 0.0f, 1.0f, "%.3f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Water Depth", [&] { return ImGui::DragFloat("Water Depth", &settings.spectrum.depth, 1.0f, 0.1f, 10000.0f, "%.1f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Repeat Period", [&] { return ImGui::DragFloat("Repeat Period", &settings.spectrum.repeatPeriod, 1.0f, 0.0f, 600.0f, "%.1f"); });
                    int spectrumSeed = static_cast<int>(settings.spectrum.randomSeed);
                    if (VansGraphics::VansEditorWidgets::PropertyRow("FFT Seed", [&] { return ImGui::DragInt("FFT Seed", &spectrumSeed, 1.0f, 0, 0x7fffffff); }))
                    {
                        settings.spectrum.randomSeed = static_cast<std::uint32_t>((std::max)(spectrumSeed, 0));
                        changed = true;
                    }
                }

                if (settings.spectrum.mode == 2)
                {
                    VansEditorWidgets::GroupHeader("Wave Particle");
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Particles / Cascade", [&] { return ImGui::SliderInt("Particles / Cascade", &settings.waveParticle.particlesPerCascade, 0, settings.maxParticlesPerCascade); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Height RMS", [&] { return ImGui::DragFloat("Height RMS", &settings.waveParticle.rmsAmplitude, 0.01f, 0.0f, 4.0f, "%.3f m"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Packet Radius / Wavelength", [&] { return ImGui::DragFloat("Packet Radius / Wavelength", &settings.waveParticle.packetWidth, 0.01f, 0.5f, 4.0f, "%.3f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Dispersion Scale", [&] { return ImGui::DragFloat("Dispersion Scale", &settings.waveParticle.dispersionScale, 0.01f, 0.0f, 4.0f, "%.3f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Direction Spread", [&] { return ImGui::DragFloat("Direction Spread", &settings.waveParticle.directionSpread, 0.01f, 0.0f, 3.1416f, "%.3f rad"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Cascade Amplitude Falloff", [&] { return ImGui::DragFloat("Cascade Amplitude Falloff", &settings.waveParticle.cascadeAmplitudeFalloff, 0.01f, 0.0f, 1.0f, "%.3f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Foam Threshold", [&] { return ImGui::DragFloat("Foam Threshold", &settings.waveParticle.foamThreshold, 0.01f, 0.0f, 2.0f, "%.3f"); });
                    changed |= VansGraphics::VansEditorWidgets::PropertyRow("Foam Softness", [&] { return ImGui::DragFloat("Foam Softness", &settings.waveParticle.foamSoftness, 0.01f, 0.01f, 2.0f, "%.3f"); });
                    int particleSeed = static_cast<int>(settings.waveParticle.randomSeed);
                    if (VansGraphics::VansEditorWidgets::PropertyRow("Particle Seed", [&] { return ImGui::DragInt("Particle Seed", &particleSeed, 1.0f, 0, 0x7fffffff); }))
                    {
                        settings.waveParticle.randomSeed = static_cast<std::uint32_t>((std::max)(particleSeed, 0));
                        changed = true;
                    }
                }
            }

            if (VansEditorWidgets::SectionHeader("River waves and flow"))
            {
                ImGui::TextDisabled("Local wave particles driven by river flow masks");
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Maximum wave height (m)", [&] { return ImGui::DragFloat("Maximum wave height (m)", &settings.river.maxHeight, .01f, 0.0f, 1.0f); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("River wavelength (m)", [&] { return ImGui::DragFloat("River wavelength (m)", &settings.river.wavelength, .01f, 1.0f, 5.0f); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Packet lifetime (s)", [&] { return ImGui::DragFloat("Packet lifetime (s)", &settings.river.lifetime, .01f, 2.0f, 20.0f); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Flow blend spacing (m)", [&] { return ImGui::DragFloat("Flow blend spacing (m)", &settings.river.flowGridSize, .01f, 0.5f, 8.0f); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Fine wave detail", [&] { return ImGui::DragFloat("Fine wave detail", &settings.river.fineDetailStrength, .01f, 0.f, 2.f); });
            }

            if (VansEditorWidgets::SectionHeader("Geometry LOD"))
            {
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("LOD Count", [&] { return ImGui::SliderInt("LOD Count", &settings.geometry.lodCount, 1, 10); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Base Patch Size", [&] { return ImGui::DragFloat("Base Patch Size", &settings.geometry.basePatchSize, 0.5f, 1.0f, 512.0f, "%.1f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Morph Start Ratio", [&] { return ImGui::DragFloat("Morph Start Ratio", &settings.geometry.morphStartRatio, 0.01f, 0.05f, 0.95f, "%.2f"); });
                ImGui::TextDisabled("Topology ratio: 2:1; mesh: immutable after initialization");
            }

            if (VansEditorWidgets::SectionHeader("Flow Map"))
            {
                changed |= ImGui::Checkbox("Enable##FlowMap", &settings.flowMap.enabled);
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Strength (m)", [&] { return ImGui::DragFloat("Strength (m)", &settings.flowMap.strength, 0.1f, 0.0f, 256.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Speed", [&] { return ImGui::DragFloat("Speed", &settings.flowMap.speed, 0.01f, 0.0f, 16.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Phase Length", [&] { return ImGui::DragFloat("Phase Length", &settings.flowMap.phaseLength, 0.01f, 0.05f, 32.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Noise Amount", [&] { return ImGui::DragFloat("Noise Amount", &settings.flowMap.noiseAmount, 0.01f, 0.0f, 2.0f, "%.3f"); });
                changed |= EditVec2("World Origin", settings.flowMap.worldOrigin, 0.5f, -100000.0f, 100000.0f, "%.1f");
                changed |= EditVec2("World Size", settings.flowMap.worldSize, 1.0f, 1.0f, 100000.0f, "%.1f");
                changed |= EditVec2("Fallback Direction", settings.flowMap.fallbackDirection, 0.01f, -1.0f, 1.0f, "%.3f");
            }

            if (VansEditorWidgets::SectionHeader("PBRWater Optics", ImGuiTreeNodeFlags_DefaultOpen))
            {
                changed |= ImGui::Checkbox("Enable Thin SSS", &settings.thinSSSEnabled);
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Max Cross Distance", [&] { return ImGui::DragFloat("Max Cross Distance", &settings.optics.maxCrossDistance, 0.5f, 1.0f, 200.0f, "%.1f m"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Max Refraction Cross Distance", [&] { return ImGui::DragFloat("Max Refraction Cross Distance", &settings.optics.maxRefractionCrossDistance, 0.5f, 1.0f, 200.0f, "%.1f m"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Refraction Strength", [&] { return ImGui::DragFloat("Refraction Strength", &settings.refractionDistortionStrength, 0.0005f, 0.0f, 0.1f, "%.4f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Dispersion Strength", [&] { return ImGui::DragFloat("Dispersion Strength", &settings.optics.waterDispersionStrength, 0.01f, 0.0f, 2.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Multi Scatter Scale", [&] { return ImGui::DragFloat("Multi Scatter Scale", &settings.optics.multiScatterScale, 0.01f, 0.0f, 8.0f, "%.3f"); });
                VansEditorWidgets::GroupHeader("Thin Layer SSS");
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Max Thickness (m)", [&] { return ImGui::DragFloat("Max Thickness (m)", &settings.maxThicknessDistance, 0.1f, 1.0f, 50.0f, "%.1f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Deep Water Fallback", [&] { return ImGui::DragFloat("Deep Water Fallback", &settings.deepWaterThicknessFallback, 0.01f, 0.0f, 1.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("SSS Path Scale", [&] { return ImGui::DragFloat("SSS Path Scale", &settings.optics.sssPathScale, 0.25f, 0.1f, 200.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("SSS Nonlinear Strength", [&] { return ImGui::DragFloat("SSS Nonlinear Strength", &settings.optics.sssNonlinearStrength, 0.01f, 0.0f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("SSS Scatter Boost", [&] { return ImGui::DragFloat("SSS Scatter Boost", &settings.optics.sssScatterBoost, 0.01f, 0.0f, 16.0f, "%.3f"); });
                VansEditorWidgets::GroupHeader("Backlit Transmission");
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Backlit Path Scale", [&] { return ImGui::DragFloat("Backlit Path Scale", &settings.optics.backlitPathScale, 0.25f, 0.1f, 200.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Backlit Phase G", [&] { return ImGui::DragFloat("Backlit Phase G", &settings.optics.backlitPhaseG, 0.0001f, 0.0f, 0.9999f, "%.4f"); });
            }

            if (VansEditorWidgets::SectionHeader("PBRWater Volume"))
            {
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Resolution Scale", [&] { return ImGui::DragFloat("Resolution Scale", &settings.volume.resolutionScale, 0.01f, 0.25f, 1.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Sample Count", [&] { return ImGui::SliderInt("Sample Count", &settings.volume.sampleCount, 1, 64); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Spatial Filter Iterations", [&] { return ImGui::SliderInt("Spatial Filter Iterations", &settings.volume.spatialFilterIterations, 0, 4); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Spatial Depth Sensitivity", [&] { return ImGui::DragFloat("Spatial Depth Sensitivity", &settings.volume.spatialDepthSensitivity, 0.01f, 0.0f, 32.0f, "%.2f"); });
            }

            if (VansEditorWidgets::SectionHeader("Color Mip & Shadows"))
            {
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Refraction Scatter Scale", [&] { return ImGui::DragFloat("Refraction Scatter Scale", &settings.colorMip.refractionScatterScale, 0.01f, 0.0f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Refraction Roughness Scale", [&] { return ImGui::DragFloat("Refraction Roughness Scale", &settings.colorMip.refractionRoughnessScale, 0.01f, 0.0f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Forward Scatter Mip Scale", [&] { return ImGui::DragFloat("Forward Scatter Mip Scale", &settings.colorMip.forwardScatterMipScale, 0.01f, 0.0f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Background Scatter Scale", [&] { return ImGui::DragFloat("Background Scatter Scale", &settings.colorMip.backgroundScatterScale, 0.01f, 0.0f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Color LOD Bias", [&] { return ImGui::DragFloat("Color LOD Bias", &settings.colorMip.lodBias, 0.02f, -4.0f, 4.0f, "%.2f"); });
                VansEditorWidgets::GroupHeader("Cascade Shadow");
                changed |= ImGui::Checkbox("Enable##WaterShadow", &settings.shadow.enabled);
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Shadow Quality", [&] { return ImGui::SliderInt("Shadow Quality", &settings.shadow.quality, 0, 1); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Shadow Depth Bias", [&] { return ImGui::DragFloat("Shadow Depth Bias", &settings.shadow.depthBias, 0.00001f, 0.0f, 0.05f, "%.6f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Shadow Normal Bias", [&] { return ImGui::DragFloat("Shadow Normal Bias", &settings.shadow.normalBias, 0.001f, 0.0f, 1.0f, "%.4f m"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Volume Shadow Step Stride", [&] { return ImGui::SliderInt("Volume Shadow Step Stride", &settings.shadow.volumeStepStride, 1, 8); });
                ImGui::TextDisabled("Cascade resource: %s", stats.shadowCascadeAvailable ? "available" : "unavailable");
            }


            if (VansEditorWidgets::SectionHeader("Refraction"))
            {
                changed |= ImGui::Checkbox("Enable##Refraction", &settings.refractionEnabled);
                ImGui::TextDisabled("Refraction strength and dispersion live in PBRWater Optics.");
            }

            if (VansEditorWidgets::SectionHeader("Screen-Space Reflection"))
            {
                changed |= ImGui::Checkbox("Enable##SSR", &settings.ssrEnabled);
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Max Distance (m)", [&] { return ImGui::DragFloat("Max Distance (m)", &settings.ssrMaxDistance, 1.0f, 10.0f, 2000.0f, "%.0f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Max Roughness", [&] { return ImGui::DragFloat("Max Roughness", &settings.ssrMaxRoughness, 0.01f, 0.0f, 1.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Roughness Fade Start", [&] { return ImGui::DragFloat("Roughness Fade Start", &settings.ssrRoughnessFadeStart, 0.01f, 0.0f, 1.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Color Mip Cone Scale", [&] { return ImGui::DragFloat("Color Mip Cone Scale", &settings.ssrColorMipConeScale, 0.01f, 0.0f, 4.0f, "%.3f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("SSR Color LOD Bias", [&] { return ImGui::DragFloat("SSR Color LOD Bias", &settings.ssrColorMipBias, 0.02f, -4.0f, 4.0f, "%.2f"); });
                changed |= VansGraphics::VansEditorWidgets::PropertyRow("Edge Fade", [&] { return ImGui::DragFloat("Edge Fade", &settings.ssrEdgeFadePixels, 0.5f, 0.0f, 128.0f, "%.1f px"); });
            }

            properties.Close();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("LOD Debug"))
        {
            VansEditorWidgets::VansScrollableBody properties("WaterLodDebug", 0.0f);
            if (stats.systemInitialized)
            {
                ImGui::Text("Patches: %u", stats.patchCount);
                ImGui::Text("Mesh Dim: %d", stats.meshDim);
                ImGui::Text("Base Patch Size: %.1f m", stats.basePatchSize);
                ImGui::Text("Index Count: %u", stats.indexCount);

                if (ImGui::TreeNode("Ring Patch Sizes"))
                {
                    float patchSize = stats.basePatchSize;
                    for (int i = 0; i < stats.lodLevels; ++i)
                    {
                        ImGui::Text("LOD %d: %.1f m", i, patchSize);
                        patchSize *= stats.geometryLodRatio;
                    }
                    ImGui::TreePop();
                }
            }
            else
            {
                ImGui::TextDisabled("Water system not initialized.");
            }

            properties.Close();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Textures"))
        {
            VansEditorWidgets::VansScrollableBody properties("WaterTextures", 0.0f);
            if (!stats.systemInitialized)
            {
                ImGui::TextDisabled("Water system not initialized.");
            }
            else
            {
                auto& waterLayer = m_WaterLayer;
                waterLayer = std::clamp(waterLayer, 0, stats.maxSpectrumCascade);
                VansGraphics::VansEditorWidgets::PropertyRow("Spectrum Cascade", [&] { return ImGui::SliderInt("Spectrum Cascade", &waterLayer, 0, stats.maxSpectrumCascade); });
                DisplayWaterTexture(renderAPI, "Water Displacement", "water.displacement", static_cast<std::uint32_t>(waterLayer));

                VansGraphics::VansEditorWidgets::TaskSpacing();
                DisplayWaterTexture(renderAPI, "Surface dPdx", "water.derivative", static_cast<std::uint32_t>(waterLayer * 2));

                VansGraphics::VansEditorWidgets::TaskSpacing();
                DisplayWaterTexture(renderAPI, "Flow Map", "water.flow_map");

                VansEditorWidgets::GroupHeader("Detail & Scene Color Pyramid");
                const int maxDetailMip = stats.detailNormalMipCount > 0u
                    ? static_cast<int>(stats.detailNormalMipCount - 1u) : 0;
                auto& detailMip = m_DetailMip;
                detailMip = std::clamp(detailMip, 0, maxDetailMip);
                VansGraphics::VansEditorWidgets::PropertyRow("Detail Normal Mip", [&] { return ImGui::SliderInt("Detail Normal Mip", &detailMip, 0, maxDetailMip); });
                DisplayWaterTexture(renderAPI, "Detail Wave Normal", "water.detail_normal", 0u, static_cast<std::uint32_t>(detailMip));

                const int maxBackgroundMip = stats.waterBackgroundPyramidMipCount > 0u
                    ? static_cast<int>(stats.waterBackgroundPyramidMipCount - 1u) : 0;
                auto& backgroundMip = m_BackgroundMip;
                backgroundMip = std::clamp(backgroundMip, 0, maxBackgroundMip);
                VansGraphics::VansEditorWidgets::PropertyRow("Water Background Mip", [&] { return ImGui::SliderInt("Water Background Mip", &backgroundMip, 0, maxBackgroundMip); });
                DisplayWaterTexture(renderAPI, "Water Background Pyramid", "water.background_pyramid", 0u, static_cast<std::uint32_t>(backgroundMip));

                if (stats.fftAvailable)
                {
                    VansEditorWidgets::GroupHeader("FFT Internal");

                    auto& fftLod = m_FftLod;
                    fftLod = std::clamp(fftLod, 0, stats.maxSpectrumCascade);
                    VansGraphics::VansEditorWidgets::PropertyRow("FFT H0 Cascade", [&] { return ImGui::SliderInt("FFT H0 Cascade", &fftLod, 0, stats.maxSpectrumCascade); });
                    DisplayWaterTexture(renderAPI, "FFT H0 Spectrum", "water.fft_h0", static_cast<std::uint32_t>(fftLod));

                    const char* fieldNames[] = { "Height", "Displacement X", "Displacement Z" };
                    auto& fftField = m_FftField;
                    VansEditorWidgets::PropertyRow("FFT Spatial Field", [&] {
                        return ImGui::Combo("FFT Spatial Field", &fftField, fieldNames, IM_ARRAYSIZE(fieldNames)); });
                    const std::uint32_t fieldLayer = static_cast<std::uint32_t>(fftLod * stats.fftFieldCount + fftField);

                    if (ImGui::BeginTable("FFTInternalTexTable", 2, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize)))
                    {
                        ImGui::TableNextColumn();
                        DisplayWaterTexture(renderAPI, "FFT Ping-Pong 0", "water.fft_ping0", fieldLayer);

                        ImGui::TableNextColumn();
                        DisplayWaterTexture(renderAPI, "FFT Ping-Pong 1", "water.fft_ping1", fieldLayer);

                        ImGui::EndTable();
                    }
                }

                VansGraphics::VansEditorWidgets::TaskSpacing();
                if (ImGui::BeginTable("WaterTexTable", 2, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize)))
                {
                    ImGui::TableNextColumn();
                    DisplayWaterTexture(renderAPI, "Reflection", "water.reflection");

                    ImGui::TableNextColumn();
                    DisplayWaterTexture(renderAPI, "Refraction", "water.refraction");

                    ImGui::TableNextColumn();

                    ImGui::TableNextColumn();
                    DisplayWaterTexture(renderAPI, "Thickness", "water.thickness");

                    ImGui::EndTable();
                }
            }

            properties.Close();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    if (changed)
    {
        waterAPI.ApplyWaterSettings(settings);
    }

    ImGui::End();
}

} // namespace VansGraphics
