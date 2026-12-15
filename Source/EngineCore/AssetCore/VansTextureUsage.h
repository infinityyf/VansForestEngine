#pragma once

#include <string_view>

namespace Vans
{
// Only an explicit asset choice selects a preset. Unspecified inputs remain manually configured.
struct VansTextureUsage
{
    const char* name;
    const char* slot;
    int channels;
    bool linear;
    bool compressed;
    const char* filter;
};

inline constexpr const char* TextureUsageFields[] = {
    "sRGB", "colorSpace", "importChannel", "normalMap", "mipFilter"
};

inline constexpr VansTextureUsage TextureUsages[] = {
    {"baseColor", "basecolor", 4, false, true, "box"},
    {"baseColorCutout", "basecolor", 4, false, true, "colorCoverage"},
    {"linearBaseColor", "basecolor", 4, true, false, "box"},
    {"emissive", "emissive", 4, false, true, "box"},
    {"linearEmissive", "emissive", 4, true, false, "box"},
    {"normal", "normal", 2, true, true, "normal"},
    {"normalXYZ", "normal", 4, true, false, "normal"},
    {"normalCoverage", "normal", 4, true, false, "normalCoverage"},
    {"roughness", "roughness", 1, true, true, "box"},
    {"metallic", "metallic", 1, true, true, "box"},
    {"metallicSpecular", "metallic", 2, true, true, "box"},
    {"ao", "ao", 1, true, true, "box"},
    {"opacity", "opacity", 1, true, false, "box"},
    {"thickness", "thickness", 1, true, false, "box"},
    {"cavity", "cavity", 1, true, false, "box"},
    {"scatterMask", "scatter_mask", 1, true, false, "box"},
    {"sheenMask", "sheenMask", 1, true, false, "box"},
    {"fiberDirection", "fiberDirection", 2, true, false, "box"},
    {"translucency", "translucency", 1, true, false, "box"},
    {"flow", "flow", 2, true, false, "box"},
    {"attributeCoverage", "", 4, true, false, "attributeCoverage"},
    {"coverage", "coverage", 4, true, false, "box"},
    {"packedMask", "", 4, true, false, "box"},
    {"particle", "", 4, false, false, "box"},
    {"linearParticle", "", 4, true, false, "box"}
};

inline const VansTextureUsage* FindTextureUsage(std::string_view name)
{
    for (const auto& usage : TextureUsages)
        if (name == usage.name) return &usage;
    return nullptr;
}

inline bool TextureUsageMatchesSlot(std::string_view name, std::string_view slot, std::string_view material)
{
    if (name.empty() || name == "custom") return true;
    const auto* usage = FindTextureUsage(name);
    if (!usage) return false;
    if (slot == "alpha") slot = "opacity";
    if (slot == "metal") slot = "metallic";
    if (name == "packedMask")
        return slot == "ao" || slot == "roughness" || slot == "metallic" ||
            slot == "reflection" || slot == "opacity" || slot == "coverage";
    if (slot == "normal" && material == "decal") return name == "normalCoverage";
    return !slot.empty() && slot == usage->slot;
}
}
