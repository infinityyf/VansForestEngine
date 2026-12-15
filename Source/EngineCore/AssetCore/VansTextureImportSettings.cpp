#include "VansTextureImportSettings.h"
#include "VansTextureUsage.h"
#include "Importers/VansTextureArtifact.h"
#include "Serialization/VansSerializedValueAccess.h"
#include "VansAssetMeta.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <utility>

namespace Vans
{
bool ReadTextureImportSettings(const VansAssetMeta& meta,
    VansTextureAssetImportSettings& settings, std::string& error)
{
    error.clear();
    VansTextureAssetImportSettings parsed;
    using Kind = VansSerializedValue::Kind;
    const auto fields = meta.SerializedSettingsSnapshot();
    const auto check = [&](const char* name, Kind kind)
    {
        const auto* value = FindObjectField(fields, name);
        if (!value || (value->kind == kind && (kind != Kind::Int ||
            (value->intValue >= 0 && value->intValue <= (std::numeric_limits<int>::max)()))))
            return true;
        error = std::string("Invalid texture setting: ") + name;
        return false;
    };
    for (auto name : {"useCompress", "needMip", "sRGB"})
        if (!check(name, Kind::Bool)) return false;
    for (auto name : {"importChannel", "maxResidentDimension", "mipAtlasColumns", "mipAtlasRows"})
        if (!check(name, Kind::Int)) return false;
    for (auto name : {"usage", "colorSpace", "mipFilter", "precision", "addressMode"})
        if (!check(name, Kind::String)) return false;
    parsed.maxResidentDimension = meta.ReadIntSetting("maxResidentDimension", 0);
    parsed.usage = meta.ReadStringSetting("usage", "custom");
    const auto& name = parsed.usage;
    const auto* usage = FindTextureUsage(name);
    if (!usage && name != "custom")
    {
        error = "Unknown texture usage: " + name;
        return false;
    }
    if (usage)
    {
        // A preset owns its channel layout, transfer function and filter.
        for (const char* key : TextureUsageFields)
        {
            if (!FindObjectField(fields, key)) continue;
            error = "Texture usage " + name + " already defines " + key;
            return false;
        }
        parsed.linear = usage->linear;
        parsed.channelCount = usage->channels;
        parsed.mips.filter = usage->filter;
        parsed.compressed = usage->compressed;
    }
    else
    {
        std::string colorSpace = meta.ReadStringSetting("colorSpace", "");
        std::transform(colorSpace.begin(), colorSpace.end(), colorSpace.begin(),
            [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
        if (!colorSpace.empty() && colorSpace != "linear" && colorSpace != "srgb")
        {
            error = "Texture colorSpace must be linear or sRGB";
            return false;
        }
        parsed.linear = colorSpace.empty() ? !meta.ReadBoolSetting("sRGB", true) : colorSpace == "linear";
        parsed.channelCount = meta.ReadIntSetting("importChannel", parsed.channelCount);
        parsed.mips.filter = meta.ReadStringSetting("mipFilter", parsed.mips.filter);
    }
    parsed.available = true;
    parsed.compressed = meta.ReadBoolSetting("useCompress", parsed.compressed);
    parsed.mipmapped = meta.ReadBoolSetting("needMip", parsed.mipmapped);
    parsed.precision = meta.ReadStringSetting("precision", parsed.precision);
    parsed.mips.atlasColumns = meta.ReadIntSetting("mipAtlasColumns", parsed.mips.atlasColumns);
    parsed.mips.atlasRows = meta.ReadIntSetting("mipAtlasRows", parsed.mips.atlasRows);
    parsed.addressMode = meta.ReadStringSetting("addressMode", parsed.addressMode);
    if (parsed.channelCount < 1 || parsed.channelCount > 4)
    {
        error = "Texture importChannel must be in [1, 4]";
        return false;
    }
    if (parsed.precision == "8" || parsed.precision == "rgba8") parsed.precision = "low8";
    if (name == "normalXYZ" && parsed.compressed)
    {
        error = "normalXYZ requires uncompressed RGB. Use normal for BC5.";
        return false;
    }
    if (usage && parsed.precision != "low8")
    {
        error = "Texture usage " + name + " requires low8 precision";
        return false;
    }
    if (parsed.precision == "low8" && VansTextureArtifact::SelectFormat(
            parsed.channelCount, !parsed.linear, parsed.compressed) == VansCookedTextureFormat::Unknown)
    {
        error = "BC4/BC5 require linear data. Use linear colorSpace or disable useCompress for sRGB R/RG.";
        return false;
    }
    if (parsed.mips.atlasColumns < 1 || parsed.mips.atlasRows < 1 ||
        (parsed.mips.filter != "box" && !(usage && parsed.mips.filter == "normal") &&
         parsed.mips.filter != "normalCoverage" &&
         parsed.mips.filter != "colorCoverage" && parsed.mips.filter != "attributeCoverage"))
    {
        error = "Invalid texture mip filter or atlas layout";
        return false;
    }
    settings = std::move(parsed);
    return true;
}
}
