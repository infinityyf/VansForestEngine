#include "../EngineCore/SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../EngineCore/SceneCore/VansSceneResourceLoadContext.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneShaderPrograms.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VansShaderPrograms.h"
#include "../EngineCore/AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "MaterialTestSurface.h"
#include "../EngineCore/AssetCore/VansShaderUsage.h"
#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/Storage/VansMaterialAuthoringAssetStorage.h"
#include "../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"

#include <iostream>
#include <map>
#include <unordered_set>

bool RunMaterialShaderAssetChecks(const std::filesystem::path& assets)
{
    using namespace Vans;
    namespace fs = std::filesystem;
    try
    {
        const auto engine = ForestTests::SurfaceSource("Lit").parent_path().parent_path().parent_path().parent_path();
        std::map<std::string, VansShaderAuthoringAsset> definitions;
        std::vector<fs::path> materials;
        std::unordered_set<std::string> identities;
        std::string error;
        const auto identity = [&](const fs::path& file)
        {
            VansAssetMeta meta;
            if (!VansAssetMetaStorage::Load(VansAssetMeta::MetaPathFor(file), meta, error))
                throw std::runtime_error(file.u8string() + ": " + error);
            const auto guid = meta.guid.ToString();
            if (!meta.guid.IsValid() || !identities.insert(guid).second)
                throw std::runtime_error(file.u8string() + ": duplicate or invalid identity " + guid);
            return guid;
        };
        const auto load = [&](const fs::path& file)
        {
            const auto guid = identity(file);
            auto& shader = definitions[guid];
            if (!VansShaderAuthoringAssetStorage::Load(file, shader, error))
                throw std::runtime_error(file.u8string() + ": " + error);
            return guid;
        };
        for (const auto& entry : VansBuiltInAssetCatalog::Entries())
            if (entry.type == VansAssetType::Shader && load(engine / entry.sourcePath) != entry.guid)
                throw std::runtime_error(std::string("Built-in definition identity differs: ") + entry.sourcePath);
        for (const auto& file : fs::recursive_directory_iterator(assets))
        {
            if (file.path().extension() == ".vshader") load(file.path());
            if (file.path().extension() == ".mat") materials.push_back(file.path());
        }
        if (materials.empty()) throw std::runtime_error("Expected at least one material");
        std::map<std::string, unsigned> counts;
        unsigned failed = 0;
        for (const auto& file : materials)
        {
            VansMaterialAuthoringAsset asset, copy;
            VansMaterialValues values, decoded;
            const auto check = [&]()
            {
                error.clear();
                if (!VansMaterialAuthoringAssetStorage::Load(file, asset, error)) return false;
                if (identity(file) != asset.guid) { error = "material GUID disagrees with metadata"; return false; }
                const auto it = definitions.find(asset.ShaderGuid().ToString());
                if (it == definitions.end()) { error = "unknown Shader " + asset.ShaderGuid().ToString(); return false; }
                const auto& shader = it->second;
                if (!ResolveMaterialValues(shader, asset, values, error)) return false;
                const auto root = WriteMaterialAuthoringAssetRoot(asset);
                if (!ReadMaterialAuthoringAsset(root, copy, error) ||
                    !ResolveMaterialValues(shader, copy, decoded, error)) return false;
                if (!SerializedValuesEqual(root, WriteMaterialAuthoringAssetRoot(copy)) ||
                    !SerializedValuesEqual(values.parameters, decoded.parameters) ||
                    !SerializedValuesEqual(values.textures, decoded.textures))
                { error = "non-identical authoring or effective value round trip"; return false; }
                ++counts[it->first];
                return true;
            };
            if (!check())
            {
                ++failed;
                std::cerr << file.u8string() << ": " << error << '\n';
            }
        }
        for (const auto& [guid, count] : counts)
            std::cout << guid << " " << definitions.at(guid).surface << " " << count << '\n';
        std::cout << assets.u8string() << ": definitions=" << definitions.size()
            << " materials=" << materials.size() << " failed=" << failed << '\n';
        return failed == 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return false;
    }
}

bool CollectBuiltInSurfacePrograms(const std::filesystem::path& cache, std::vector<VansGraphics::VansShaderEntry>& programs)
{
    using namespace Vans;
    using namespace VansGraphics;
    const auto engine = ForestTests::SurfaceSource("Lit").parent_path().parent_path().parent_path().parent_path();
    std::vector<VansAssetRecord> records;
    VansSceneResourceBuildPlan plan;
    std::string error;
    for (const auto& entry : VansBuiltInAssetCatalog::Entries())
    {
        if (entry.type != VansAssetType::Shader) continue;
        auto& record = records.emplace_back();
        record.type = entry.type;
        record.state = VansAssetState::CpuReady;
        record.sourcePath = record.authoringPath = engine / entry.sourcePath;
        record.artifactFormat = VansAssetArtifactFormat::Source;
        if (!VansAssetGuid::TryParse(entry.guid, record.guid)) return false;
        auto definition = std::make_shared<VansShaderAuthoringAsset>();
        if (!VansShaderAuthoringAssetStorage::Load(record.sourcePath, *definition, error))
        { std::cerr << record.sourcePath << ": " << error << '\n'; return false; }
        AppendShaderPrograms(definition, record, cache, plan);
    }
    const auto context = VansSceneResourceLoadContext::ForEditor(engine, engine, records, cache, cache);
    if (!PrepareSceneShaderPrograms(plan.shaders, context, programs, error, &VansWindowsShaderTarget))
    { std::cerr << error << '\n'; return false; }
    for (const auto& record : records)
        if (std::none_of(programs.begin(), programs.end(), [&](const auto& program) {
            return program.assetGuid == record.guid.ToString();
        })) return false;
    return !records.empty();
}

std::string ForestTests::RegisterLitProgram(const std::string& usage)
{
    using namespace VansGraphics;
    std::vector<VansShaderEntry> programs;
    if (CollectBuiltInSurfacePrograms(std::filesystem::current_path()/"Library/Artifacts/Shaders", programs))
    {
        const auto id = Vans::ShaderProgramId(Vans::VansBuiltInAssetCatalog::LitShader, usage);
        for (auto& entry : programs)
            if (entry.name == id)
            {
                VansShaderManager::Get().RegisterShader(std::move(entry));
                return id;
            }
    }
    throw std::runtime_error("Cannot prepare Lit program for " + usage);
}

void ForestTests::BindLitGBuffer(VansGraphics::VansMaterial& material)
{
    using namespace VansGraphics;
    auto* shader = VansShaderManager::Get().FindGraphicsShader(
        Vans::ShaderProgramId(material.m_Config.shaderGuid.ToString(), VansPass::GBUFFER));
    if (!shader) throw std::runtime_error("Lit GBuffer was not loaded");
    material.SetPassShader(VansPass::GBUFFER, shader);
}

bool RunBuiltInSurfaceShaderCook(const std::filesystem::path& cache)
{
    using namespace Vans;
    using namespace VansGraphics;
    const auto engine = ForestTests::SurfaceSource("Lit").parent_path().parent_path().parent_path().parent_path();
    std::string error;
    std::vector<VansShaderEntry> programs;
    if (!CollectBuiltInSurfacePrograms(cache, programs)) return false;
    std::unordered_set<std::string> artifacts, surfaces;
    unsigned failed = 0;
    for (const auto& shader : programs)
    {
        std::vector<std::filesystem::path> files;
        for (const auto& stage : shader.explicitStageFiles) files.emplace_back(stage.second);
        VansShaderArtifactSelection selection;
        if (!PrepareShaderProgramForCook(shader.name, shader.relativePath, files, engine / "EngineAssets/Shaders",
            cache, selection, error, nullptr, {}, shader.definitionPath))
        {
            std::cerr << shader.name << ": " << error << std::endl;
            ++failed;
            continue;
        }
        std::cout << shader.name << " " << selection.artifactKey << std::endl;
        for (const auto& stage : files)
            std::cout << "  stage " << selection.artifactKey << ' ' << stage.generic_u8string() << '\n';
        artifacts.emplace(selection.artifactKey);
        surfaces.insert(shader.assetGuid);
    }
    std::cout << "surfaces=" << surfaces.size() << " programs=" << programs.size()
        << " artifacts=" << artifacts.size() << " failed=" << failed << '\n';
    return failed == 0 && !surfaces.empty();
}
