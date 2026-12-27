#include "VansFrozenPackage.h"
#include "VansGamePackageBuilder.h"
#include "VansPackagePublication.h"
#include "VansPakWriter.h"
#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/Storage/VansJsonFileStorage.h"
#include "../ProjectSystem/VansPackageSettings.h"
#include "../RuntimeCore/VansPackageManifest.h"
#include "../SceneCore/VansPackagedResourcePlan.h"
#include "../Util/VansFileFingerprint.h"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <algorithm>
#include <Windows.h>

namespace Vans
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr auto Inventory = "Frozen.json";
constexpr auto Bootstrap = "Content/ForestPackage.json";

// Never follow a junction out of a snapshot. Inventory keys are derived only from
// the tree itself, so no JSON value can become an arbitrary source or destination.
template<class F>
void VisitInputs(const fs::path& root, F visit)
{
    bool hasLauncher = false;
    for (const auto& file : fs::recursive_directory_iterator(root))
    {
        const auto& path = file.path();
        const auto attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Invalid frozen input: " + path.generic_u8string());
        if (file.is_directory())
            continue;
        auto relative = path.lexically_relative(root);
        if (relative == Inventory)
            continue;
        fs::path entry;
        if (!file.is_regular_file() || VansNormalizeContentEntry(relative, entry) || entry != relative ||
            (*entry.begin() != "Content" && *entry.begin() != "Binaries" &&
                (entry.has_parent_path() || (entry.extension() != ".txt" && entry.extension() != ".exe"))))
            throw std::runtime_error("Unexpected frozen input: " + relative.generic_u8string());
        if ((!entry.has_parent_path() && entry.extension() == ".exe") || entry == "Binaries/Windows/ForestGameLauncher.exe")
        {
            if (hasLauncher) throw std::runtime_error("Multiple frozen launchers");
            hasLauncher = true;
        }
        visit(entry, path);
    }
}

VansFileFingerprint Fingerprint(const fs::path& input)
{
    VansFileFingerprint value;
    std::string error;
    if (!ComputeFileFingerprint(input, value, &error))
        throw std::runtime_error(error);
    return value;
}

bool CheckPackage(const VansDirectoryMount& mount, const VansPackageManifest& info, std::string& error)
{
    for (const auto& entry : {fs::path("ForestProject.json"), fs::u8path(info.scene),
        fs::u8path(info.shaderArtifacts) / "cooked-shader-manifest.json"})
    {
        if (!mount.ContainsPacked(entry))
        {
            error = "Missing frozen resource: " + entry.generic_u8string();
            return false;
        }
    }
    VansPackagedResourcePlan plan;
    std::vector<VansAssetRecord> records;
    return VansPackagedResourcePlanIO::Load(fs::u8path(info.resourcePlan), mount, plan, error) &&
           VansPackagedResourcePlanIO::PrepareRuntime(plan, records, error);
}
}

bool VansPackagePathWithin(const fs::path& child, const fs::path& parent)
{
    const auto root = parent.lexically_normal(), path = child.lexically_normal();
    return std::mismatch(root.begin(), root.end(), path.begin(), path.end(),
        [](const auto& a, const auto& b) { return !_wcsicmp(a.c_str(), b.c_str()); }).first == root.end();
}

bool VansSealFrozenPackage(const fs::path& root, int zstdLevel, std::string& error)
{
    try
    {
        Json inventory = {{"zstdLevel", zstdLevel}, {"files", Json::object()}};
        auto& files = inventory.at("files");
        VisitInputs(root, [&](const fs::path& name, const fs::path& path)
        {
            const auto value = Fingerprint(path);
            files[name.generic_u8string()] = {value.size, value.contentHash};
        });
        return VansJsonFileStorage::WriteAtomic(root / Inventory, inventory, error);
    }
    catch (const std::exception& ex)
    {
        error = ex.what();
        return false;
    }
}

VansGamePackageResult VansGamePackageBuilder::PackFrozen(const std::string& frozenRoot,
    const std::string& output, bool overwrite, std::optional<int> levelOverride)
{
    VansGamePackageResult result;
    try
    {
        if (output.empty() || frozenRoot.empty())
            throw std::runtime_error("Frozen input and destination are required");
        const auto root = fs::canonical(fs::u8path(frozenRoot));
        const auto dest = fs::absolute(fs::u8path(output)).lexically_normal();
        if (VansPackagePathWithin(root, dest) || VansPackagePathWithin(dest, root) || fs::exists(dest / Inventory))
            throw std::runtime_error("Package and frozen directories must be independent");
        const auto index = root / Inventory;
        if (GetFileAttributesW(index.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
            throw std::runtime_error("Missing or invalid frozen inventory");
        Json inventory;
        if (!VansJsonFileStorage::Read(index, inventory, result.message))
            return result;
        if (!inventory.is_object() || inventory.size() != 2 || !inventory.contains("files") ||
            !inventory.at("files").is_object() || !inventory.at("files").contains(Bootstrap) ||
            !inventory.contains("zstdLevel") || !inventory.at("zstdLevel").is_number_unsigned())
            throw std::runtime_error("Invalid frozen inventory");
        auto& files = inventory.at("files");
        const auto configured = inventory.at("zstdLevel").get<std::uint64_t>();
        if (configured < 1 || configured > VansPackageSettings::MaxZstdLevel ||
            (levelOverride && (*levelOverride < 0 || *levelOverride > VansPackageSettings::MaxZstdLevel)))
            throw std::runtime_error("Invalid package compression level");
        const int level = levelOverride.value_or(static_cast<int>(configured));
        auto publication = VansPackagePublication::Begin(dest, overwrite, result.message);
        if (!publication)
            return result;
        const auto& stage = publication->StagePath();
        VansPakInputs payload;
        VisitInputs(root, [&](const fs::path& relative, const fs::path& path)
        {
            const auto name = relative.generic_u8string();
            const auto it = files.find(name);
            if (it == files.end() || !it->is_array() || it->size() != 2 ||
                !it->at(0).is_number_unsigned() || !it->at(1).is_number_unsigned())
                throw std::runtime_error("Unexpected or invalid frozen entry: " + name);
            const VansFrozenFile file{path, it->at(0).get<uint64_t>(), it->at(1).get<uint64_t>()};
            files.erase(it);
            if (fs::file_size(path) != file.size)
                throw std::runtime_error("Frozen file size changed: " + name);
            if (*relative.begin() == "Content" && relative != Bootstrap)
            {
                const auto key = relative.lexically_relative("Content").generic_u8string();
                if (!payload.emplace(key, file).second)
                    throw std::runtime_error("Duplicate frozen entry: " + name);
            }
            else
            {
                const auto target = stage / relative;
                fs::create_directories(target.parent_path());
                fs::copy_file(path, target);
                const auto value = Fingerprint(target);
                if (file.size != value.size || file.hash != value.contentHash)
                    throw std::runtime_error("Frozen file changed: " + name);
                ++result.copiedFileCount;
            }
        });
        if (!files.empty())
            throw std::runtime_error("Missing frozen input: " + files.begin().key());
        auto loaded = VansPackageManifestIO::Load(stage / Bootstrap);
        if (!loaded)
            throw std::runtime_error(loaded.error);
        auto& info = loaded.manifest;
        const auto content = stage / "Content";
        if (info.contentArchive != VansPackageManifest{}.contentArchive || payload.count(info.contentArchive))
            throw std::runtime_error("Invalid archive destination");
        {
            VansDirectoryMount verified;
            if (!VansWritePak(content / fs::u8path(info.contentArchive), payload, level, verified, result.message) ||
                !CheckPackage(verified, info, result.message))
                return result;
            info.archiveIndexHash = verified.PackageIndexHash();
        }
        if (!VansPackageManifestIO::Save(stage / Bootstrap, info, result.message) || !publication->Publish(result.message))
            return result;
        ++result.copiedFileCount;
        result.success = true;
        result.outputPath = dest.generic_u8string();
        const auto warning = std::move(result.message);
        result.message = "Package built successfully (" + (level ? "Zstd " + std::to_string(level) : "Store") + ")";
        result.message += " index=" + std::to_string(info.archiveIndexHash);
        if (!warning.empty()) result.message += "; " + warning;
    }
    catch (const std::exception& ex)
    {
        result.message = ex.what();
    }
    return result;
}
}
