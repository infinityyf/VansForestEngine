#include "../VansEditorWidgets.h"
#include "VansLightWindow.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IRuntimeCommandHistoryEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneSettingsEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
{
    namespace VansEditorWidgets = VansGraphics::VansEditorWidgets;

    enum class SceneSettingsGroup : uint32_t
    {
        None = 0,
		PhysicalAtmosphere = 1u << 0,
		HeightFog = 1u << 1,
		Clouds = 1u << 2
    };

    struct LightingControls
    {
        template<class... Args> void WrappedHint(const char* format, Args... args)
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled(format, args...);
            ImGui::PopTextWrapPos();
        }

        bool commandMergeBoundaryReached = false;
        SceneSettingsGroup activeSceneSettingsGroup = SceneSettingsGroup::None;
        uint32_t sceneSettingsCommitMask = 0;

        void TrackCommandMergeBoundary()
        {
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                commandMergeBoundaryReached = true;
                sceneSettingsCommitMask |= static_cast<uint32_t>(activeSceneSettingsGroup);
            }
        }

        bool ConsumeSceneSettingsCommit(SceneSettingsGroup group)
        {
            const uint32_t bit = static_cast<uint32_t>(group);
            if ((sceneSettingsCommitMask & bit) == 0)
                return false;
            sceneSettingsCommitMask &= ~bit;
            return true;
        }

        bool DragFloatTracked(
            const char* label,
            float* value,
            float speed,
            float minValue,
            float maxValue,
            const char* format)
        {
            const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat(label, value, speed, minValue, maxValue, format); });
            TrackCommandMergeBoundary();
            return changed;
        }

        bool DragFloat3Tracked(
            const char* label,
            float value[3],
            float speed,
            float minValue,
            float maxValue,
            const char* format)
        {
            const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat3(label, value, speed, minValue, maxValue, format); });
            TrackCommandMergeBoundary();
            return changed;
        }

        float Dot(const Vans::EditorAPI::Vec3& a, const Vans::EditorAPI::Vec3& b)
        {
            return a.x * b.x + a.y * b.y + a.z * b.z;
        }

        Vans::EditorAPI::Vec3 Normalize(const Vans::EditorAPI::Vec3& value)
        {
            const float lengthSq = Dot(value, value);
            if (lengthSq <= 1e-6f)
            {
                return { 0.0f, -1.0f, 0.0f };
            }

            const float invLength = 1.0f / std::sqrt(lengthSq);
            return { value.x * invLength, value.y * invLength, value.z * invLength };
        }

        Vans::EditorAPI::Vec3 NormalizeLightDirection(
            const Vans::EditorAPI::Vec3& direction,
            const Vans::EditorAPI::Vec3& fallbackDirection)
        {
            constexpr float MIN_DIRECTION_LENGTH_SQ = 1e-6f;

            if (Dot(direction, direction) > MIN_DIRECTION_LENGTH_SQ)
            {
                return Normalize(direction);
            }

            if (Dot(fallbackDirection, fallbackDirection) > MIN_DIRECTION_LENGTH_SQ)
            {
                return Normalize(fallbackDirection);
            }

            return { 0.0f, -1.0f, 0.0f };
        }

        bool EditColor3(const char* label, Vans::EditorAPI::Vec3& color)
        {
            float colorValue[3] = { color.x, color.y, color.z };
            const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::ColorEdit3(label, colorValue); });
            TrackCommandMergeBoundary();
            if (!changed)
            {
                return false;
            }

            color = { colorValue[0], colorValue[1], colorValue[2] };
            return true;
        }

        bool EditFloat3(
            const char* label,
            Vans::EditorAPI::Vec3& value,
            float speed,
            float minValue,
            float maxValue,
            const char* format)
        {
            float valueArray[3] = { value.x, value.y, value.z };
            if (!DragFloat3Tracked(label, valueArray, speed, minValue, maxValue, format))
            {
                return false;
            }

            value = { valueArray[0], valueArray[1], valueArray[2] };
            return true;
        }

        bool EditDirection3(const char* label, Vans::EditorAPI::Vec3& direction)
        {
            const Vans::EditorAPI::Vec3 previousDirection = direction;
            if (!EditFloat3(label, direction, 0.01f, -1.0f, 1.0f, "%.3f"))
            {
                return false;
            }

            direction = NormalizeLightDirection(direction, previousDirection);
            return true;
        }

        float ToDegrees(float radians)
        {
            constexpr float RAD_TO_DEG = 57.29577951308232f;
            return radians * RAD_TO_DEG;
        }

        float ToRadians(float degrees)
        {
            constexpr float DEG_TO_RAD = 0.017453292519943295f;
            return degrees * DEG_TO_RAD;
        }

        bool ComboTracked(const char* label, int* value, const char* const items[], int count)
        {
            const bool changed = VansEditorWidgets::PropertyRow(label, [&] {
                return ImGui::Combo(label, value, items, count); });
            TrackCommandMergeBoundary();
            return changed;
        }

        bool EditPunctualShadow(
            Vans::EditorAPI::PointLightSettings::PunctualShadowSettings& shadow,
            bool forceEveryFrame = false, bool areaSource = false)
        {
            bool changed = false;
            changed |= CheckboxTracked("Cast Shadows", &shadow.castShadows);
            const char* policies[] = { "Disabled", "Auto", "Hero", "Distance Dynamic" };
            changed |= ComboTracked("Shadow Policy", &shadow.policy, policies, 4);
            if (shadow.policy == 3)
                WrappedHint("Near lights win; Max Distance controls the smooth priority falloff.");
            changed |= VansGraphics::VansEditorWidgets::PropertyRow("Shadow Priority", [&] { return ImGui::SliderInt("Shadow Priority", &shadow.priority, 0, 255); });
            TrackCommandMergeBoundary();

            int resolutionIndex = shadow.resolution == 128 ? 1 : shadow.resolution == 256 ? 2 :
                shadow.resolution == 512 ? 3 : shadow.resolution == 1024 ? 4 : 0;
            const char* resolutions[] = { "Auto", "128", "256", "512", "1024" };
            if (ComboTracked("Shadow Resolution", &resolutionIndex, resolutions, 5))
            {
                const int values[] = { 0, 128, 256, 512, 1024 };
                shadow.resolution = values[resolutionIndex];
                changed = true;
            }
            if (areaSource)
                WrappedHint("Rect shadows use six cube faces at half resolution (minimum 128 per face).");
            const char* updateModes[] = { "Every Frame", "On Change", "Budgeted" };
            if (forceEveryFrame)
            {
                shadow.updateMode = 0;
                ImGui::BeginDisabled();
                ComboTracked("Shadow Update", &shadow.updateMode, updateModes, 3);
                ImGui::EndDisabled();
                WrappedHint("Point shadows render all six faces every frame.");
            }
            else
            {
                changed |= ComboTracked("Shadow Update", &shadow.updateMode, updateModes, 3);
            }
            const char* fallbacks[] = { "None", "Screen Space" };
            changed |= ComboTracked(areaSource ? "Contact / Fallback" : "Shadow Fallback", &shadow.fallback, fallbacks, 2);
            if (areaSource)
                WrappedHint("Screen Space adds short contact detail for thin geometry; one Rect light per tile.");
            changed |= DragFloatTracked("Shadow Max Distance", &shadow.maxDistance, 0.25f, 0.01f, 10000.0f, "%.2f");
            changed |= DragFloatTracked("Shadow Near Plane", &shadow.nearPlane, 0.005f, 0.0f, 10.0f, "%.3f");
            changed |= DragFloatTracked("Depth Bias (texels)", &shadow.depthBiasTexels, 0.02f, 0.0f, 16.0f, "%.2f");
            changed |= DragFloatTracked("Normal Bias (texels)", &shadow.normalBiasTexels, 0.02f, 0.0f, 16.0f, "%.2f");
            if (areaSource)
                WrappedHint("Softness follows Width and Height. Effective Normal Bias is at least 0.5 texel.");
            else
                changed |= DragFloatTracked("Source Radius", &shadow.sourceRadius, 0.002f, 0.0f, 10.0f, "%.3f");
            changed |= CheckboxTracked("Affects Volumetric Fog", &shadow.affectsFog);
            changed |= CheckboxTracked("Affects GI", &shadow.affectsGI);
            changed |= VansGraphics::VansEditorWidgets::PropertyRow("Shadow Caster Mask", [&] { return ImGui::InputScalar("Shadow Caster Mask", ImGuiDataType_U32, &shadow.shadowCasterMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal); });
            TrackCommandMergeBoundary();
            return changed;
        }

        bool DragDoubleTracked(
            const char* label,
            double* value,
            float speed,
            double minValue,
            double maxValue,
            const char* format)
        {
            const bool changed = VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragScalar(
                label, ImGuiDataType_Double, value, speed, &minValue, &maxValue, format); });
            TrackCommandMergeBoundary();
            return changed;
        }

        bool DragDouble3Tracked(
            const char* label,
            double value[3],
            float speed,
            double minValue,
            double maxValue,
            const char* format)
        {
            const bool changed = VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragScalarN(
                label, ImGuiDataType_Double, value, 3, speed, &minValue, &maxValue, format); });
            TrackCommandMergeBoundary();
            return changed;
        }

        bool CheckboxTracked(const char* label, bool* value)
        {
            const bool changed = ImGui::Checkbox(label, value);
            TrackCommandMergeBoundary();
            return changed;
        }

        bool EditCoefficientPerKilometer(
            const char* label,
            std::array<float, 3>& coefficientPerMeter)
        {
            float coefficientPerKilometer[3] = {
                coefficientPerMeter[0] * 1000.0f,
                coefficientPerMeter[1] * 1000.0f,
                coefficientPerMeter[2] * 1000.0f
            };
            if (!DragFloat3Tracked(
                label, coefficientPerKilometer, 0.0001f, 0.0f, 1.0f, "%.6f /km"))
            {
                return false;
            }
            for (std::size_t channel = 0; channel < 3; ++channel)
                coefficientPerMeter[channel] = coefficientPerKilometer[channel] * 0.001f;
            return true;
        }

        bool EditScalarCoefficientPerKilometer(
            const char* label,
            float& coefficientPerMeter)
        {
            float coefficientPerKilometer = coefficientPerMeter * 1000.0f;
            if (!DragFloatTracked(
                label, &coefficientPerKilometer,
                0.001f, 0.0f, 1000.0f, "%.6f /km"))
            {
                return false;
            }
            coefficientPerMeter = coefficientPerKilometer * 0.001f;
            return true;
        }

        bool EditColorArray3(const char* label, std::array<float, 3>& value)
        {
            const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::ColorEdit3(
                label, value.data(), ImGuiColorEditFlags_Float); });
            TrackCommandMergeBoundary();
            return changed;
        }
        bool DrawLightCookie(VansGraphics::VansLightCookieSettings& c)
        {
            bool changed = false;
            if (!ImGui::TreeNode("Cookie")) return false;
            changed |= CheckboxTracked("Enabled", &c.enabled);
            WrappedHint("Select the cookie texture in the light component Inspector.");
            changed |= VansGraphics::VansEditorWidgets::PropertyRow("Strength", [&] { return ImGui::SliderFloat("Strength", &c.strength, 0.0f, 1.0f); });
            TrackCommandMergeBoundary();
            changed |= DragFloatTracked("Width", &c.sizeX, 0.1f, 0.001f, 10000.0f, "%.3f");
            changed |= DragFloatTracked("Height", &c.sizeY, 0.1f, 0.001f, 10000.0f, "%.3f");
            changed |= DragFloatTracked("Scale X", &c.scaleX, 0.01f, 0.0f, 0.0f, "%.3f");
            changed |= DragFloatTracked("Scale Y", &c.scaleY, 0.01f, 0.0f, 0.0f, "%.3f");
            changed |= DragFloatTracked("Offset X", &c.offsetX, 0.01f, 0.0f, 0.0f, "%.3f");
            changed |= DragFloatTracked("Offset Y", &c.offsetY, 0.01f, 0.0f, 0.0f, "%.3f");
            changed |= DragFloatTracked("Rotation", &c.rotationDegrees, 1.0f, 0.0f, 0.0f, "%.3f");
            changed |= CheckboxTracked("Repeat", &c.repeat);
            changed |= CheckboxTracked("Use Alpha", &c.useAlpha);
            TrackCommandMergeBoundary();
            ImGui::TreePop();
            return changed;
        }
        bool DrawDirectionalLights(std::vector<Vans::EditorAPI::DirectionalLightSettings>& directionLights)
        {
            if (!VansEditorWidgets::SectionHeader("Directional Lights", ImGuiTreeNodeFlags_DefaultOpen))
            {
                return false;
            }

            bool changed = false;
            for (int lightIndex = 0; lightIndex < static_cast<int>(directionLights.size()); ++lightIndex)
            {
                ImGui::PushID(lightIndex);
                std::string treeLabel = "Directional Light " + std::to_string(lightIndex);
                if (ImGui::TreeNode(treeLabel.c_str()))
                {
                    changed |= EditDirection3("Direction", directionLights[lightIndex].direction);
                    changed |= EditColor3("Color", directionLights[lightIndex].color);
                    changed |= DrawLightCookie(directionLights[lightIndex].cookie);
                    changed |= DragFloatTracked("Intensity", &directionLights[lightIndex].intensity, 0.1f, 0.0f, 1000.0f, "%.2f");
                    changed |= DragFloatTracked(u8"场景直射贡献", &directionLights[lightIndex].sceneDirectScale, 0.01f, 0.0f, 1.0f, "%.3f");
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            return changed;
        }

        bool DrawPointLights(std::vector<Vans::EditorAPI::PointLightSettings>& pointLights)
        {
            if (!VansEditorWidgets::SectionHeader("Point Lights", ImGuiTreeNodeFlags_DefaultOpen))
            {
                return false;
            }

            bool changed = false;
            for (int lightIndex = 0; lightIndex < static_cast<int>(pointLights.size()); ++lightIndex)
            {
                ImGui::PushID(lightIndex);
                std::string treeLabel = "Point Light " + std::to_string(lightIndex);
                if (ImGui::TreeNode(treeLabel.c_str()))
                {
                    changed |= EditFloat3("Position", pointLights[lightIndex].position, 0.05f, -10000.0f, 10000.0f, "%.3f");
                    changed |= EditColor3("Color", pointLights[lightIndex].color);
                    changed |= DrawLightCookie(pointLights[lightIndex].cookie);
                    changed |= DragFloatTracked("Intensity", &pointLights[lightIndex].intensity, 0.1f, 0.0f, 1000.0f, "%.2f");
                    changed |= DragFloatTracked("Radius", &pointLights[lightIndex].radius, 0.1f, 0.01f, 10000.0f, "%.2f");
                    pointLights[lightIndex].radius = std::max(pointLights[lightIndex].radius, 0.01f);
                    changed |= EditPunctualShadow(pointLights[lightIndex].shadow, true);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            return changed;
        }

        bool DrawSpotLights(std::vector<Vans::EditorAPI::SpotLightSettings>& spotLights)
        {
            if (!VansEditorWidgets::SectionHeader("Spot Lights", ImGuiTreeNodeFlags_DefaultOpen))
            {
                return false;
            }

            bool changed = false;
            for (int lightIndex = 0; lightIndex < static_cast<int>(spotLights.size()); ++lightIndex)
            {
                ImGui::PushID(lightIndex);
                std::string treeLabel = "Spot Light " + std::to_string(lightIndex);
                if (ImGui::TreeNode(treeLabel.c_str()))
                {
                    changed |= EditFloat3("Position", spotLights[lightIndex].position, 0.05f, -10000.0f, 10000.0f, "%.3f");
                    changed |= EditDirection3("Direction", spotLights[lightIndex].direction);
                    changed |= EditColor3("Color", spotLights[lightIndex].color);
                    changed |= DrawLightCookie(spotLights[lightIndex].cookie);
                    changed |= DragFloatTracked("Intensity", &spotLights[lightIndex].intensity, 0.1f, 0.0f, 1000.0f, "%.2f");
                    changed |= DragFloatTracked("Radius", &spotLights[lightIndex].radius, 0.1f, 0.01f, 10000.0f, "%.2f");

                    float innerCutoffDegrees = ToDegrees(spotLights[lightIndex].innerCutoffRadians);
                    float outerCutoffDegrees = ToDegrees(spotLights[lightIndex].outerCutoffRadians);
                    bool cutoffChanged = false;
                    cutoffChanged |= DragFloatTracked("Inner Cutoff", &innerCutoffDegrees, 0.1f, 0.1f, 89.0f, "%.2f deg");
                    cutoffChanged |= DragFloatTracked("Outer Cutoff", &outerCutoffDegrees, 0.1f, 0.1f, 89.5f, "%.2f deg");
                    if (cutoffChanged)
                    {
                        innerCutoffDegrees = std::clamp(innerCutoffDegrees, 0.1f, 89.0f);
                        outerCutoffDegrees = std::clamp(outerCutoffDegrees, innerCutoffDegrees, 89.5f);
                        spotLights[lightIndex].innerCutoffRadians = ToRadians(innerCutoffDegrees);
                        spotLights[lightIndex].outerCutoffRadians = ToRadians(outerCutoffDegrees);
                        changed = true;
                    }

                    spotLights[lightIndex].radius = std::max(spotLights[lightIndex].radius, 0.01f);
                    changed |= EditPunctualShadow(spotLights[lightIndex].shadow);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            return changed;
        }

        bool DrawRectLights(std::vector<Vans::EditorAPI::RectLightSettings>& rectLights)
        {
            if (!VansEditorWidgets::SectionHeader("Rect Lights", ImGuiTreeNodeFlags_DefaultOpen))
                return false;

            bool changed = false;
            for (int lightIndex = 0; lightIndex < static_cast<int>(rectLights.size()); ++lightIndex)
            {
                ImGui::PushID(lightIndex);
                const std::string treeLabel = "Rect Light " + std::to_string(lightIndex);
                if (ImGui::TreeNode(treeLabel.c_str()))
                {
                    auto& light = rectLights[lightIndex];
                    changed |= EditFloat3("Position", light.position, 0.05f, -10000.0f, 10000.0f, "%.3f");
                    changed |= EditDirection3("Normal", light.normal);
                    changed |= EditColor3("Color", light.color);
                    changed |= DrawLightCookie(light.cookie);
                    changed |= DragFloatTracked("Luminous Flux (lm)", &light.luminousFluxLumens, 10.0f, 0.0f, 10000000.0f, "%.1f");
                    changed |= DragFloatTracked("Width", &light.width, 0.02f, 0.01f, 10000.0f, "%.2f");
                    changed |= DragFloatTracked("Height", &light.height, 0.02f, 0.01f, 10000.0f, "%.2f");
                    changed |= DragFloatTracked("Range", &light.range, 0.1f, 0.01f, 10000.0f, "%.2f");
                    changed |= CheckboxTracked("Two Sided", &light.twoSided);
                    changed |= EditPunctualShadow(light.shadow, false, true);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            return changed;
        }

        void DrawPhysicalAtmosphereParameters(
            Vans::EditorAPI::ISceneSettingsEditorAPI& editorAPI)
        {
            if (!VansEditorWidgets::SectionHeader("Physical Atmosphere", ImGuiTreeNodeFlags_DefaultOpen))
                return;
            ImGui::PushID("PhysicalAtmosphere");

            Vans::VansSceneEnvironmentSettingsConfig environment = editorAPI.GetEnvironmentSettings();
            auto& planet = environment.planet;
            auto& atmosphere = environment.physicalAtmosphere;
            bool changed = false;
            activeSceneSettingsGroup = SceneSettingsGroup::PhysicalAtmosphere;

            changed |= CheckboxTracked("Enabled", &atmosphere.enabled);
            if (ImGui::TreeNodeEx("Planet", ImGuiTreeNodeFlags_DefaultOpen))
            {
                changed |= DragDouble3Tracked("Center World", planet.centerWorldMeters.data(),
                    10.0f, -1.0e9, 1.0e9, "%.3f m");
                changed |= DragDoubleTracked("Ground Radius", &planet.bottomRadiusMeters,
                    100.0f, 1000.0, 1.0e9, "%.1f m");
                changed |= DragDoubleTracked("Atmosphere Height", &planet.atmosphereHeightMeters,
                    100.0f, 100.0, 1.0e7, "%.1f m");
                changed |= EditColorArray3("Ground Albedo", atmosphere.groundAlbedo);
                ImGui::TreePop();
            }

            if (ImGui::TreeNodeEx("Rayleigh", ImGuiTreeNodeFlags_DefaultOpen))
            {
                changed |= EditCoefficientPerKilometer("Scattering At Ground",
                    atmosphere.rayleigh.scatteringPerMeterAtGround);
                changed |= DragFloatTracked("Density Scale Height",
                    &atmosphere.rayleigh.densityScaleHeightMeters,
                    50.0f, 1.0f, 200000.0f, "%.1f m");
                ImGui::TreePop();
            }

            if (ImGui::TreeNodeEx("Mie / Aerosols", ImGuiTreeNodeFlags_DefaultOpen))
            {
                changed |= EditCoefficientPerKilometer("Scattering At Ground",
                    atmosphere.mie.scatteringPerMeterAtGround);
                changed |= EditCoefficientPerKilometer("Absorption At Ground",
                    atmosphere.mie.absorptionPerMeterAtGround);
                changed |= DragFloatTracked("Density Scale Height",
                    &atmosphere.mie.densityScaleHeightMeters,
                    20.0f, 1.0f, 100000.0f, "%.1f m");
                changed |= DragFloatTracked("Anisotropy", &atmosphere.mie.anisotropy,
                    0.005f, -0.98f, 0.98f, "%.3f");
                ImGui::TreePop();
            }

            if (ImGui::TreeNode("Ozone Absorption"))
            {
                changed |= EditCoefficientPerKilometer("Absorption",
                    atmosphere.ozone.absorptionPerMeter);
                changed |= DragFloatTracked("Center Altitude",
                    &atmosphere.ozone.centerAltitudeMeters,
                    100.0f, 0.0f, 200000.0f, "%.1f m");
                changed |= DragFloatTracked("Half Width", &atmosphere.ozone.halfWidthMeters,
                    100.0f, 1.0f, 200000.0f, "%.1f m");
                ImGui::TreePop();
            }

            if (ImGui::TreeNodeEx("Aerial Perspective", ImGuiTreeNodeFlags_DefaultOpen))
            {
                changed |= DragFloatTracked("Distance Scale",
                    &atmosphere.aerialPerspective.distanceScale,
                    0.01f, 0.01f, 8.0f, "%.3f");
                WrappedHint("Physical atmosphere is the only far-distance aerial medium.");
                ImGui::TreePop();
            }
            if (ImGui::TreeNodeEx("Volumetric Lighting", ImGuiTreeNodeFlags_DefaultOpen))
            {
                changed |= DragFloatTracked("Main Light Scattering",
                    &atmosphere.mainLightVolumetricScatteringScale,
                    0.01f, 0.0f, 8.0f, "%.3f");
                WrappedHint("Scales direct atmospheric in-scattering only; optical depth is unchanged.");
                ImGui::TreePop();
            }

            if (ImGui::TreeNode("Celestial Disks"))
            {
                for (std::size_t bodyIndex = 0;
                    bodyIndex < atmosphere.celestialBodies.size(); ++bodyIndex)
                {
                    auto& body = atmosphere.celestialBodies[bodyIndex];
                    ImGui::PushID(static_cast<int>(bodyIndex));
                    const char* label = body.name.empty() ? "Celestial Body" : body.name.c_str();
                    if (ImGui::TreeNode(label))
                    {
                        changed |= CheckboxTracked("Disk Enabled", &body.disk.enabled);
                        float angularRadiusDegrees = ToDegrees(body.disk.angularRadiusRadians);
                        float featherDegrees = ToDegrees(body.disk.featherRadians);
                        bool angleChanged = false;
                        angleChanged |= DragFloatTracked("Angular Radius", &angularRadiusDegrees,
                            0.001f, 0.001f, 10.0f, "%.4f deg");
                        angleChanged |= DragFloatTracked("Edge Feather", &featherDegrees,
                            0.001f, 0.0f, 5.0f, "%.4f deg");
                        if (angleChanged)
                        {
                            body.disk.angularRadiusRadians = ToRadians(angularRadiusDegrees);
                            body.disk.featherRadians = ToRadians(featherDegrees);
                            changed = true;
                        }
                        changed |= DragFloatTracked("Radiance Scale", &body.disk.radianceScale,
                            0.01f, 0.0f, 100.0f, "%.3f");
                        changed |= DragFloatTracked("Cloud Occlusion", &body.disk.occlusionStrength,
                            0.05f, 0.0f, 32.0f, "%.3f");
                        WrappedHint("Light: %s", body.lightEntityId.c_str());
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }

            ImGui::PopID();
            activeSceneSettingsGroup = SceneSettingsGroup::None;
            if (changed)
                editorAPI.ApplyEnvironmentSettings(environment);
            if (ConsumeSceneSettingsCommit(SceneSettingsGroup::PhysicalAtmosphere))
                editorAPI.CommitEnvironmentSettings();
        }

        void DrawHeightFogParameters(
            Vans::EditorAPI::ISceneSettingsEditorAPI& editorAPI)
        {
            if (!VansEditorWidgets::SectionHeader("Near-Ground Height Fog", ImGuiTreeNodeFlags_DefaultOpen))
                return;
            ImGui::PushID("HeightFog");

            Vans::VansSceneEnvironmentSettingsConfig environment = editorAPI.GetEnvironmentSettings();
            auto& fog = environment.heightFog;
            bool changed = false;
            activeSceneSettingsGroup = SceneSettingsGroup::HeightFog;

            changed |= CheckboxTracked("Enabled", &fog.enabled);
            changed |= DragFloatTracked("Ground Height (World Y)",
                &fog.groundHeightWorldMeters, 1.0f, -10000.0f, 100000.0f, "%.1f m");
            changed |= DragFloatTracked("Visibility At Ground",
                &fog.visibilityAtGroundMeters, 5.0f, 20.0f, 10000.0f, "%.1f m");
            changed |= DragFloatTracked("Density Falloff Height",
                &fog.densityFalloffHeightMeters, 2.0f, 5.0f, 2000.0f, "%.1f m");
            changed |= DragFloatTracked("Start Distance", &fog.startDistanceMeters,
                1.0f, 0.0f, (std::max)(fog.maximumDistanceMeters - 1.0f, 0.0f), "%.1f m");
            changed |= DragFloatTracked("Near Fade Distance", &fog.nearFadeDistanceMeters,
                1.0f, 0.0f, 500.0f, "%.1f m");
            changed |= DragFloatTracked("Maximum Distance", &fog.maximumDistanceMeters,
                5.0f, fog.startDistanceMeters + 1.0f, 10000.0f, "%.1f m");
            changed |= DragFloatTracked("Far Fade Distance", &fog.farFadeDistanceMeters,
                2.0f, 0.0f, fog.maximumDistanceMeters - fog.startDistanceMeters, "%.1f m");
            changed |= EditColorArray3("Single Scattering Albedo",
                fog.singleScatteringAlbedo);
            changed |= DragFloatTracked("Anisotropy", &fog.anisotropy,
                0.005f, -0.9f, 0.9f, "%.3f");
            changed |= EditColorArray3("Emissive Per Meter", fog.emissivePerMeter);
            changed |= DragFloatTracked("Sky Lighting Scale", &fog.skyLightingScale,
                0.01f, 0.0f, 4.0f, "%.3f");
            changed |= DragFloatTracked("Main Light Volumetric Scale",
                &fog.mainLightVolumetricScale, 0.01f, 0.0f, 4.0f, "%.3f");
            changed |= CheckboxTracked("Receive Cloud Shadows", &fog.receiveCloudShadows);

            fog.nearFadeDistanceMeters = std::min(fog.nearFadeDistanceMeters,
                fog.maximumDistanceMeters - fog.startDistanceMeters);
            fog.farFadeDistanceMeters = std::min(fog.farFadeDistanceMeters,
                fog.maximumDistanceMeters - fog.startDistanceMeters -
                fog.nearFadeDistanceMeters);
            const float derivedExtinction = 1.0f /
                (std::max)(fog.visibilityAtGroundMeters, 1.0f);
            WrappedHint("Derived ground extinction: %.6f /m (T=e^-1 at visibility).",
                derivedExtinction);
            WrappedHint("This medium is integrated only by the near volumetric grid.");

            ImGui::PopID();
            activeSceneSettingsGroup = SceneSettingsGroup::None;
            if (changed)
                editorAPI.ApplyEnvironmentSettings(environment);
            if (ConsumeSceneSettingsCommit(SceneSettingsGroup::HeightFog))
                editorAPI.CommitEnvironmentSettings();
        }
        void DrawCloudParameters(Vans::EditorAPI::ISceneSettingsEditorAPI& editorAPI)
        {
            if (!VansEditorWidgets::SectionHeader("Volumetric Clouds", ImGuiTreeNodeFlags_DefaultOpen))
            {
                return;
            }
            ImGui::PushID("VolumetricClouds");

            Vans::VansSceneEnvironmentSettingsConfig environment = editorAPI.GetEnvironmentSettings();
            Vans::VansSceneVolumetricCloudSettingsConfig& cloudParams = environment.volumetricClouds;
            bool changed = false;
            activeSceneSettingsGroup = SceneSettingsGroup::Clouds;
            changed |= CheckboxTracked("Enabled", &cloudParams.enabled);

            float cloudBaseHeight = cloudParams.cloudMinHeight;
            float cloudThickness = std::max(cloudParams.cloudMaxHeight - cloudParams.cloudMinHeight, 100.0f);
            bool heightChanged = false;
            heightChanged |= DragFloatTracked("Cloud Base Height", &cloudBaseHeight, 10.0f, 0.0f, 20000.0f, "%.0f m");
            heightChanged |= DragFloatTracked("Cloud Thickness", &cloudThickness, 10.0f, 100.0f, 30000.0f, "%.0f m");
            if (heightChanged)
            {
                cloudBaseHeight = std::clamp(cloudBaseHeight, 0.0f, 20000.0f);
                cloudThickness = std::clamp(cloudThickness, 100.0f, 30000.0f);
                cloudParams.cloudMinHeight = cloudBaseHeight;
                cloudParams.cloudMaxHeight = cloudBaseHeight + cloudThickness;
                changed = true;
            }

            changed |= DragFloatTracked("Density", &cloudParams.density, 0.001f, 0.0f, 0.5f, "%.4f");
            changed |= DragFloatTracked("Coverage", &cloudParams.coverage, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Sun Brightness", &cloudParams.sunBrightness, 0.01f, 0.0f, 10.0f, "%.3f");

            VansGraphics::VansEditorWidgets::TaskSpacing();
            changed |= DragFloatTracked("Main Tile", &cloudParams.mainTileMeters, 100.0f, 5000.0f, 200000.0f, "%.0f m");
            changed |= DragFloatTracked("Detail Tile", &cloudParams.detailTileMeters, 50.0f, 1000.0f, 50000.0f, "%.0f m");
            changed |= DragFloatTracked("Main Height Scale", &cloudParams.mainHeightScale, 0.01f, 0.0f, 8.0f, "%.2f");
            changed |= DragFloatTracked("Detail Height Scale", &cloudParams.detailHeightScale, 0.01f, 0.0f, 16.0f, "%.2f");

            VansGraphics::VansEditorWidgets::TaskSpacing();
            changed |= DragFloatTracked("Overcast Threshold", &cloudParams.thresholdLowCoverage, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Clear Threshold", &cloudParams.thresholdHighCoverage, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Density Smooth Low", &cloudParams.densityRemapLow, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Density Smooth High", &cloudParams.densityRemapHigh, 0.005f, 0.01f, 1.0f, "%.3f");

            VansGraphics::VansEditorWidgets::TaskSpacing();
            changed |= DragFloatTracked("Main Erosion", &cloudParams.mainErosionStrength, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Detail Erosion", &cloudParams.detailErosionStrength, 0.01f, 0.0f, 3.0f, "%.3f");
            changed |= DragFloatTracked("Edge Erosion", &cloudParams.edgeErosionStrength, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Vertical Shape Power", &cloudParams.verticalShapePower, 0.01f, 0.1f, 4.0f, "%.3f");
            changed |= DragFloatTracked("Detail Erosion Low", &cloudParams.detailErosionLow, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Detail Erosion High", &cloudParams.detailErosionHigh, 0.005f, 0.01f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Detail Edge Strength", &cloudParams.detailEdgeStrength, 0.01f, 0.0f, 3.0f, "%.3f");

            VansEditorWidgets::GroupHeader("Cloud Shadow");
            changed |= CheckboxTracked("Enabled##CloudShadow", &cloudParams.shadow.enabled);
            changed |= DragFloatTracked("Atmosphere Strength",
                &cloudParams.shadow.atmosphereStrength, 0.01f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Ambient Occlusion Strength",
                &cloudParams.shadow.ambientOcclusionStrength, 0.01f, 0.0f, 1.0f, "%.3f");
            WrappedHint(
                "Strength mixes physical cloud transmittance in irradiance space.");

            VansEditorWidgets::GroupHeader("HP Optical");
            changed |= DragFloatTracked("Sigma T Ref", &cloudParams.sigmaTRef, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("View Absorption", &cloudParams.viewAbsorption, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Light Absorption", &cloudParams.lightAbsorption, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Single Scattering Albedo", &cloudParams.singleScatteringAlbedo, 0.0005f, 0.0f, 0.9999f, "%.4f");
            changed |= DragFloatTracked("Scattering Tint R", &cloudParams.scatteringTintR, 0.01f, 0.0f, 4.0f, "%.3f");
            changed |= DragFloatTracked("Scattering Tint G", &cloudParams.scatteringTintG, 0.01f, 0.0f, 4.0f, "%.3f");
            changed |= DragFloatTracked("Scattering Tint B", &cloudParams.scatteringTintB, 0.01f, 0.0f, 4.0f, "%.3f");

            VansEditorWidgets::GroupHeader("HP Directional MS");
            changed |= DragFloatTracked("Forward Eccentricity", &cloudParams.forwardEccentricity, 0.005f, 0.0f, 0.95f, "%.3f");
            changed |= DragFloatTracked("Backward Eccentricity", &cloudParams.backwardEccentricity, 0.005f, 0.0f, 0.95f, "%.3f");
            changed |= DragFloatTracked("MS Attenuation", &cloudParams.msAttenuation, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("MS Contribution", &cloudParams.msContribution, 0.005f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("MS Eccentricity", &cloudParams.msEccentricity, 0.005f, 0.0f, 1.0f, "%.3f");

            VansEditorWidgets::GroupHeader("HP Diffuse Field");
            changed |= DragFloatTracked("Scatter Source OD Scale", &cloudParams.scatterSourceODScale, 0.005f, 0.001f, 2.0f, "%.3f");
            changed |= DragFloatTracked("Scatter Source Curve", &cloudParams.scatterSourceCurvePow, 0.01f, 0.01f, 4.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Intensity", &cloudParams.phiFwdIntensity, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Depth Pow", &cloudParams.phiFwdDepthPow, 0.01f, 0.01f, 4.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Depth Bias", &cloudParams.phiFwdDepthBias, 0.005f, -1.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Build Scale", &cloudParams.phiFwdMSBuildScale, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Compress", &cloudParams.phiFwdCompress, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Max Distance", &cloudParams.phiFwdMaxDistance, 50.0f, 100.0f, 30000.0f, "%.0f m");
            changed |= DragFloatTracked("Phi Fwd Cone Ratio", &cloudParams.phiFwdConeRatio, 0.01f, 1.01f, 3.0f, "%.3f");
            changed |= DragFloatTracked("Phi Fwd Min Step", &cloudParams.phiFwdMinStep, 5.0f, 1.0f, 1000.0f, "%.0f m");
            changed |= DragFloatTracked("Light Step Count", &cloudParams.lightStepCount, 1.0f, 1.0f, 16.0f, "%.0f");

            VansEditorWidgets::GroupHeader("HP Boundary / AO");
            changed |= DragFloatTracked("AO Upward Scale", &cloudParams.aoUpwardScale, 0.01f, 0.0f, 5.0f, "%.3f");
            changed |= DragFloatTracked("Ambient Bottom", &cloudParams.ambientBottomStrength, 0.01f, 0.0f, 2.0f, "%.3f");
            changed |= DragFloatTracked("Ambient Top", &cloudParams.ambientTopStrength, 0.01f, 0.0f, 2.0f, "%.3f");
            changed |= DragFloatTracked("Ambient Dusk Warmth", &cloudParams.ambientDuskWarmth, 0.01f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Boundary Confidence", &cloudParams.boundaryConfidence, 0.01f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Boundary Wrap", &cloudParams.boundaryWrap, 0.01f, 0.0f, 1.0f, "%.3f");
            changed |= DragFloatTracked("Boundary Gradient Step", &cloudParams.boundaryGradientStep, 10.0f, 50.0f, 2000.0f, "%.0f m");
            changed |= DragFloatTracked("Boundary Gradient Strength", &cloudParams.boundaryGradientStrength, 0.01f, 0.0f, 1.0f, "%.3f");

            VansEditorWidgets::GroupHeader("HP Debug");
            changed |= DragFloatTracked("Shading Debug Mode", &cloudParams.shadingDebugMode, 1.0f, 0.0f, 8.0f, "%.0f");
            ImGui::PopID();
            activeSceneSettingsGroup = SceneSettingsGroup::None;

            if (ImGui::Button("Reset Cloud Defaults"))
            {
                environment.volumetricClouds = {};
                editorAPI.ApplyEnvironmentSettings(environment);
                editorAPI.CommitEnvironmentSettings();
                commandMergeBoundaryReached = true;
                return;
            }

            cloudParams.mainTileMeters = std::max(cloudParams.mainTileMeters, 1000.0f);
            cloudParams.detailTileMeters = std::max(cloudParams.detailTileMeters, 500.0f);
            cloudParams.densityRemapHigh = std::max(cloudParams.densityRemapHigh, cloudParams.densityRemapLow + 0.01f);
            cloudParams.detailErosionHigh = std::max(cloudParams.detailErosionHigh, cloudParams.detailErosionLow + 0.01f);

            if (changed)
            {
                editorAPI.ApplyEnvironmentSettings(environment);
            }
            if (ConsumeSceneSettingsCommit(SceneSettingsGroup::Clouds))
                editorAPI.CommitEnvironmentSettings();
        }
    };
}

void VansGraphics::VansLightWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI = editorAPI;
	Vans::EditorAPI::ISceneSettingsEditorAPI& sceneSettingsAPI = editorAPI;
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Light))
        return;

    LightingControls controls;
    ImGui::SetNextWindowSize(ImVec2(460.0f, 720.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Light Info", VansEditorWindow::WindowOpenState(VansEditorWindowId::Light)))
    {
        ImGui::End();
        return;
    }
	Vans::EditorAPI::LightingSettingsSnapshot lightingSettings = sceneSettingsAPI.GetLightingSettings();
	if (!lightingSettings.available)
	{
		ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Load a Scene to preview lights and edit its environment.");
        ImGui::PopTextWrapPos();
		ImGui::End();
		return;
	}
	VansEditorWidgets::ObjectHeading("Scene lighting", "Lights / Sky / Atmosphere / Clouds");
	ImGui::PushTextWrapPos(0.0f);
	ImGui::TextDisabled("Light controls preview the active runtime. Edit light components in Inspector to save them. Environment changes are saved with the Scene in Edit mode.");
	ImGui::PopTextWrapPos();
	VansEditorWidgets::VansScrollableBody properties("LightingProperties", 0.0f);

    bool lightChanged = false;
    lightChanged |= controls.DrawDirectionalLights(lightingSettings.directionalLights);
    lightChanged |= controls.DrawPointLights(lightingSettings.pointLights);
    lightChanged |= controls.DrawSpotLights(lightingSettings.spotLights);
    lightChanged |= controls.DrawRectLights(lightingSettings.rectLights);

    if (lightChanged)
    {
        sceneSettingsAPI.ApplyLightingSettings(lightingSettings);
    }

	VansGraphics::VansEditorWidgets::TaskSpacing();
	// 天空数据源的作者控制独立于物理大气和 Reflection Probe 配置。
    if (VansEditorWidgets::SectionHeader("Sky Lighting", ImGuiTreeNodeFlags_DefaultOpen))
    {
        auto environment = sceneSettingsAPI.GetEnvironmentSettings();
        if (VansGraphics::VansEditorWidgets::PropertyRow("Intensity", [&] { return ImGui::DragFloat("Intensity", &environment.skyLighting.intensity, 0.01f, 0.0f, 1000.0f, "%.3f"); }))
            sceneSettingsAPI.ApplyEnvironmentSettings(environment);
        if (ImGui::IsItemDeactivatedAfterEdit()) sceneSettingsAPI.CommitEnvironmentSettings();
        const auto state = sceneSettingsAPI.GetSkyLightingRebuildState();
        const bool pending = state == Vans::VansSkyLightingRebuildState::Queued || state == Vans::VansSkyLightingRebuildState::Capturing;
        ImGui::BeginDisabled(pending);
        if (ImGui::Button("Rebuild Sky Environment") && !sceneSettingsAPI.RequestSkyLightingRebuild())
            ImGui::OpenPopup("Sky environment rebuild unavailable");
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("Sky environment rebuild unavailable"))
        {
            ImGui::TextUnformatted("Rebuild is available in a ready Edit scene.");
            ImGui::EndPopup();
        }
        if (pending) ImGui::TextDisabled("Sky rebuild in progress");
        else if (state == Vans::VansSkyLightingRebuildState::Failed) ImGui::TextDisabled("Sky rebuild failed. The previous environment is active.");
    }
    controls.DrawPhysicalAtmosphereParameters(sceneSettingsAPI);
	controls.DrawHeightFogParameters(sceneSettingsAPI);
    controls.DrawCloudParameters(sceneSettingsAPI);

    if (controls.commandMergeBoundaryReached)
    {
        runtimeHistoryAPI.BreakCommandMergeGroup();
    }

	properties.Close();
    ImGui::End();
}
