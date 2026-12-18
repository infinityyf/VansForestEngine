#include "VansPackageManifest.h"

#include "../AssetCore/Storage/VansFileStorage.h"
#include "../IOCore/VansReadFile.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <system_error>

namespace Vans
{
namespace
{
constexpr const char* PackageFormat = "ForestGamePackage";
constexpr std::uint64_t MaxPackageManifestBytes = 1024 * 1024;

bool IsPortableRelativePath(const std::string& value)
{
    if (value.empty() || value.find('\0') != std::string::npos)
        return false;
    const auto path = std::filesystem::u8path(value);
    return !path.has_root_path() && std::find(path.begin(), path.end(), "..") == path.end();
}
}

bool VansPackageManifestIO::Validate(const VansPackageManifest& manifest, std::string& error)
{
    if (manifest.platform != "Windows")
    {
        error = "Unsupported package platform: " + manifest.platform;
        return false;
    }
    if (manifest.startupMode != "play")
    {
        error = "Unsupported package startup mode: " + manifest.startupMode;
        return false;
    }
    const std::pair<const char*, const std::string*> entries[] = {
        {"binaryRoot", &manifest.binaryRoot}, {"scene", &manifest.scene},
        {"contentArchive", &manifest.contentArchive}, {"resourcePlan", &manifest.resourcePlan},
        {"resourcePlanReport", &manifest.resourcePlanReport}, {"shaderArtifacts", &manifest.shaderArtifacts}
    };
    for (const auto& [key, value] : entries)
    {
        if (value == &manifest.resourcePlanReport && value->empty())
            continue;
        if (!IsPortableRelativePath(*value))
        {
            error = std::string("Package ") + key + " must be a portable relative path";
            return false;
        }
    }
    error.clear();
    return true;
}

VansPackageManifestLoadResult VansPackageManifestIO::Load(const std::filesystem::path& path)
{
    VansPackageManifestLoadResult result;
    try
    {
        const auto absolutePath = std::filesystem::absolute(path);
        VansDirectoryMount bootstrap;
        if (const auto mountError = VansMountDirectory(absolutePath.parent_path(), bootstrap))
        {
            result.error = "Cannot mount package manifest root: " + mountError.Message();
            return result;
        }
        std::string bytes;
        if (const auto readError = bootstrap.ReadAll(absolutePath.filename(), bytes, MaxPackageManifestBytes))
        {
            result.error = "Cannot read package manifest: " + path.u8string() + " (" + readError.Message() + ")";
            return result;
        }

        const nlohmann::json root = nlohmann::json::parse(bytes);
        if (root.value("format", std::string{}) != PackageFormat)
        {
            result.error = "Unsupported package manifest format";
            return result;
        }
        result.manifest.platform = root.value("platform", std::string{});
        result.manifest.startupMode = root.value("startupMode", std::string{ "play" });
        result.manifest.generatedAt = root.value("generatedAt", std::string{});
        result.manifest.binaryRoot = root.value("binaryRoot", std::string{ "Binaries/Windows" });
        result.manifest.scene = root.value("scene", std::string{});
        result.manifest.contentArchive = root.at("contentArchive").get<std::string>();
        result.manifest.resourcePlan = root.value("resourcePlan", std::string{});
        result.manifest.resourcePlanReport = root.value("resourcePlanReport", std::string{});
		result.manifest.shaderArtifacts = root.value("shaderArtifacts", std::string{});
        result.manifest.copiedFileCount = root.value("copiedFileCount", std::uint64_t{ 0 });
        result.manifest.archiveIndexHash = root.value("archiveIndexHash", std::uint64_t{0});
        Validate(result.manifest, result.error);
        return result;
    }
    catch (const std::exception& exception)
    {
        result.error = "Cannot parse package manifest '" + path.u8string() + "': " + exception.what();
        return result;
    }
}

bool VansPackageManifestIO::Save(
    const std::filesystem::path& path,
    const VansPackageManifest& manifest,
    std::string& error)
{
    if (!Validate(manifest, error))
        return false;

    nlohmann::ordered_json root;
    root["format"] = PackageFormat;
    root["platform"] = manifest.platform;
    root["startupMode"] = manifest.startupMode;
    root["generatedAt"] = manifest.generatedAt;
    root["binaryRoot"] = manifest.binaryRoot;
    root["scene"] = manifest.scene;
    root["contentArchive"] = manifest.contentArchive;
    root["resourcePlan"] = manifest.resourcePlan;
    if (!manifest.resourcePlanReport.empty())
        root["resourcePlanReport"] = manifest.resourcePlanReport;
	root["shaderArtifacts"] = manifest.shaderArtifacts;
    root["copiedFileCount"] = manifest.copiedFileCount;
    root["archiveIndexHash"] = manifest.archiveIndexHash;

    return VansFileStorage::WriteAtomicBytes(path, root.dump(2) + '\n', error);
}
}
