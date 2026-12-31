#include "VansSceneShaderPrograms.h"

#include "../VansGBufferLayout.h"
#include "../VegetationCore/VansVegetationSystem.h"
#include "../../AssetCore/VansSurfaceTemplate.h"
#include "../../AssetCore/VansShaderUsage.h"
#include "../VansShaderManager.h"
#include "../VansShaderPrograms.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../SceneCore/VansSceneResourceLoadContext.h"
#include "../../SceneCore/VansSceneResourcePlan.h"

#include <algorithm>
#include <filesystem>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
namespace
{
VkShaderStageFlagBits ParseShaderStageName(const std::string& stageName)
{
    static const std::unordered_map<std::string, VkShaderStageFlagBits> stages = {
        { "vertex", VK_SHADER_STAGE_VERTEX_BIT },
        { "fragment", VK_SHADER_STAGE_FRAGMENT_BIT },
        { "compute", VK_SHADER_STAGE_COMPUTE_BIT },
        { "geometry", VK_SHADER_STAGE_GEOMETRY_BIT },
        { "rayGen", VK_SHADER_STAGE_RAYGEN_BIT_KHR },
        { "miss", VK_SHADER_STAGE_MISS_BIT_KHR },
        { "closestHit", VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR },
        { "anyHit", VK_SHADER_STAGE_ANY_HIT_BIT_KHR },
        { "intersection", VK_SHADER_STAGE_INTERSECTION_BIT_KHR },
    };
    auto it = stages.find(stageName);
    return it != stages.end() ? it->second : static_cast<VkShaderStageFlagBits>(0);
}

auto ProgramIdentity(const VansShaderEntry& entry)
{
    return std::tie(entry.assetGuid, entry.usage, entry.definitionPath, entry.kind, entry.relativePath, entry.explicitStageFiles,
        entry.artifactRoot, entry.pushConstantSize, entry.depthTest, entry.depthWrite, entry.depthCompareOp,
        entry.cullMode, entry.enableAlphaBlend, entry.enableDecalBlend, entry.colorAttachmentCount,
        entry.enableAdditiveBlend, entry.additiveBlendAttachmentMask, entry.enablePremultipliedAlphaBlend,
        entry.materialPasses, entry.polygonMode, entry.frontFace, entry.primitiveTopology,
        entry.patchControlPoints, entry.colorAttachmentBlends);
}

std::string DescribeProgram(const VansShaderEntry& entry)
{
    return (entry.assetGuid.empty() ? "built-in" : entry.assetGuid) + " at '" + entry.relativePath + "'";
}

bool ReportProgramConflict(const VansShaderEntry& first, const VansShaderEntry& second, std::string& error)
{
    error = "Shader program '" + second.name + "' has conflicting definitions: " +
        DescribeProgram(first) + " and " + DescribeProgram(second);
    if (first.assetGuid == second.assetGuid)
        error += " (source, stages, or pipeline state differ)";
    return false;
}

// 这里的状态只由渲染用途决定。模板源码与 .vshader 分开寻址，二者同时参与编译。
bool SurfaceStages(const Vans::VansSceneShaderResourceRequest& request, VansShaderEntry& entry,
    const Vans::VansSceneResourceLoadContext& context, std::string& error)
{
    const auto& name = request.prototype;
    const auto& use = request.usage;
    const auto stages = [&](const std::string& vertex, const std::string& fragment)
    {
        entry.relativePath = context.ResolveEnginePath("EngineAssets/Shaders").string();
        entry.explicitStageFiles = {
            {VK_SHADER_STAGE_VERTEX_BIT, (std::filesystem::path(entry.relativePath) / (vertex + ".vert")).string()},
            {VK_SHADER_STAGE_FRAGMENT_BIT, (std::filesystem::path(entry.relativePath) / (fragment + ".frag")).string()}};
    };
    entry.materialPasses = {use};
    if (use == VansPass::GBUFFER)
    {
        entry.colorAttachmentCount = VansGBufferColorAttachmentCount;
        const std::string deformed = "Common/DeformedSurface";
        if (name == "Lit") stages(deformed, "Surfaces/Lit");
        else if (name == "Skin") stages(deformed, "UnlitSkin/Deferred/UnlitSkin");
        else if (name == "Subsurface") stages(deformed, "Subsurface/Deferred/Subsurface");
        else if (name == "Emissive" || name == "PBREmissive") stages(deformed, "Emissive/Deferred/Emissive");
        else if (name == "Cloth")
        {
            entry.cullMode = VK_CULL_MODE_NONE;
            stages(deformed, "Cloth/Deferred/Cloth");
        }
        else if (name == "GrassGBuffer")
        {
            entry.cullMode = VK_CULL_MODE_NONE;
            entry.pushConstantSize = sizeof(GrassDrawPushConstants);
            stages("Grass/Deferred/Grass", "Grass/Deferred/Grass");
        }
    }
    else if (use == VansPass::SHADOW || use == VansPass::PUNCTUAL_SHADOW)
    {
        const bool punctual = use == VansPass::PUNCTUAL_SHADOW;
        const std::string folder = punctual ? "PunctualShadow" : "Shadow";
        const std::string vertex = "Common/" + folder + "Surface";
        if (!punctual) entry.colorAttachmentCount = 0;
        if (punctual && name != "HairPunctualShadow") entry.frontFace = VK_FRONT_FACE_CLOCKWISE;
        if (!punctual || name == "ClothPunctualShadow" || name == "HairPunctualShadow")
            entry.cullMode = VK_CULL_MODE_NONE;
        if (name == "Lit" + folder) stages(vertex, "Surfaces/" + name);
        else if (name == "Cloth" + folder) stages(vertex, "Cloth/" + folder + "/" + name);
        else if (name == "Hair" + folder) stages("Hair/" + folder + "/" + name, "Hair/" + folder + "/" + name);
        else if (name == folder) stages(folder + "/" + name, folder + "/" + name);
    }
    else if (use == VansPass::DECAL_MODIFIER || use == VansPass::ROAD_DECAL_MODIFIER ||
        use == VansPass::SPLINE_DECAL_MODIFIER)
    {
        entry.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        entry.depthWrite = VK_FALSE;
        entry.cullMode = VK_CULL_MODE_FRONT_BIT;
        entry.enableDecalBlend = true;
        stages(name + "/" + name, name + "/" + name);
    }
    else
    {
        const bool capture = use == VansPass::TRANSPARENCY_CAPTURE || use == VansPass::HAIR_QUERY_CAPTURE ||
            use == VansPass::HAIR_QUERY_CAPTURE_SKY;
        entry.depthWrite = VK_FALSE;
        if (capture) entry.colorAttachmentCount = 0;
        if (name == "TransmissionGlass" || name == "TransmissionGlassCapture")
        {
            entry.enablePremultipliedAlphaBlend = !capture;
            stages("Transmission/Glass/" + name, "Transmission/Glass/" + name);
        }
        else if (name == "TransparentSimpleColor" || name == "SimpleColorCapture")
        {
            entry.cullMode = VK_CULL_MODE_NONE;
            entry.enableAlphaBlend = !capture;
            const std::string path = "UnlitTransparent/SimpleColor/SimpleColor" + std::string(capture ? "Capture" : "");
            stages(path, path);
        }
        else if (name.rfind("Hair", 0) == 0)
        {
            entry.cullMode = VK_CULL_MODE_NONE;
            if (capture) stages("Hair/Capture/HairCapture", "Hair/Capture/" + name);
            else
            {
                entry.colorAttachmentCount = 1;
                entry.enableAdditiveBlend = true;
                const std::string path = "Hair/" + name.substr(4) + "/" + name;
                stages(path, path);
            }
        }
    }
    if (!entry.explicitStageFiles.empty()) return true;
    error = "Invalid template " + name + " for " + request.name;
    return false;
}

bool BuildEntry(const Vans::VansSceneShaderResourceRequest& shaderRequest,
    const Vans::VansSceneResourceLoadContext& loadContext, VansShaderEntry& entry, std::string& error)
{
    Vans::VansAssetGuid guid;
    if (shaderRequest.name.empty() || !Vans::VansAssetGuid::TryParse(shaderRequest.assetGuid, guid) || !guid.IsValid())
    {
        error = "Shader requires a program name and a valid asset GUID: '" + shaderRequest.name + "'";
        return false;
    }
    if (shaderRequest.usage.empty() ||
        shaderRequest.name != Vans::ShaderProgramId(guid.ToString(), shaderRequest.usage))
    {
        error = "Shader requires a unique asset and usage identity: " + shaderRequest.name +
            ", expected " + Vans::ShaderProgramId(guid.ToString(), shaderRequest.usage);
        return false;
    }
    const auto resolved = loadContext.ResolveShader(shaderRequest);
    if (!resolved.valid)
    {
        error = "Shader program '" + shaderRequest.name + "' cannot be resolved from the asset index: " + resolved.error;
        return false;
    }
    entry.name = shaderRequest.name;
    entry.assetGuid = guid.ToString();
    if (!loadContext.IsPackagedRuntime()) entry.definitionPath = resolved.sourcePath;
    entry.relativePath = resolved.sourcePath.parent_path().lexically_normal().make_preferred().string();
    entry.artifactRoot = shaderRequest.artifactRoot.lexically_normal().make_preferred();
    entry.kind = shaderRequest.kind;
    entry.usage = shaderRequest.usage;
    entry.definition = shaderRequest.definition;
    if (!shaderRequest.prototype.empty())
        return SurfaceStages(shaderRequest, entry, loadContext, error);
    entry.pushConstantSize = std::max(shaderRequest.pushConstantSize, 0);
    entry.depthTest = shaderRequest.depthTest ? VK_TRUE : VK_FALSE;
    entry.depthWrite = shaderRequest.depthWrite ? VK_TRUE : VK_FALSE;
    if (shaderRequest.cull == "none") entry.cullMode = VK_CULL_MODE_NONE;
    else if (shaderRequest.cull == "front") entry.cullMode = VK_CULL_MODE_FRONT_BIT;
    else if (shaderRequest.cull != "back")
    {
        error = "Invalid cull mode for " + entry.name;
        return false;
    }
    if (shaderRequest.frontFace == "clockwise") entry.frontFace = VK_FRONT_FACE_CLOCKWISE;
    else if (shaderRequest.frontFace != "counterClockwise")
    {
        error = "Invalid front face for " + entry.name;
        return false;
    }
    entry.enableAlphaBlend = shaderRequest.alphaBlend;
    entry.colorAttachmentCount = shaderRequest.colorAttachmentCount;
    entry.colorAttachmentBlends = shaderRequest.colorAttachmentBlends;
    if (entry.kind == Vans::VansShaderProgramKind::Graphics) entry.materialPasses = {entry.usage};

    for (const auto& [stageName, stageFile] : shaderRequest.stages)
    {
        const auto stage = ParseShaderStageName(stageName);
        if (stage == 0 || stageFile.empty())
        {
            error = "Shader program '" + entry.name + "' has an invalid stage '" + stageName + "'";
            return false;
        }
        auto path = std::filesystem::path(stageFile);
        if (path.is_relative())
            path = resolved.sourcePath.parent_path() / path;
        const auto normalized = path.lexically_normal().make_preferred().string();
        entry.explicitStageFiles.emplace(stage, normalized);
    }
    return true;
}
}

bool ShaderUsageEnabled(const std::string& use, const VansSceneFeatures& features)
{
    if (use == VansPass::PUNCTUAL_SHADOW) return features.punctualShadows;
    if (use == VansPass::TRANSPARENCY_CAPTURE || use == VansPass::HAIR_QUERY_CAPTURE ||
        use == VansPass::HAIR_QUERY_CAPTURE_SKY) return features.capture;
    if (use == VansPass::ROAD_DECAL_MODIFIER || use == VansPass::SPLINE_DECAL_MODIFIER)
        return features.decals && features.pcg;
    return true;
}

bool PrepareSceneShaderPrograms(const std::vector<Vans::VansSceneShaderResourceRequest>& requests,
    const Vans::VansSceneResourceLoadContext& loadContext, std::vector<VansShaderEntry>& output, std::string& error,
    const VansShaderTargetCapabilities* target)
{
    std::vector<VansShaderEntry> programs;
    programs.reserve(requests.size());
    std::unordered_map<std::string, std::size_t> byName;
    const auto& capabilities = target ? *target : VansShaderManager::Get().Target();
    for (const auto& request : requests)
    {
        if (!ShaderUsageEnabled(request.usage, capabilities.features)) continue;
        if ((request.prototype == "Skin" && !capabilities.lightingFeatures.skin) ||
            (request.prototype == "Subsurface" && !capabilities.lightingFeatures.subsurface) ||
            (request.prototype == "Cloth" && !capabilities.lightingFeatures.cloth) ||
            (request.prototype == "GrassGBuffer" && !capabilities.features.vegetation) ||
            (request.prototype == "HairVisibility" && !capabilities.features.hair))
        {
            error = "Target does not support " + request.prototype + " required by " + request.assetGuid;
            return false;
        }
        VansShaderEntry entry;
        if (!BuildEntry(request, loadContext, entry, error))
            return false;

        const auto sameName = byName.find(entry.name);
        if (sameName != byName.end())
        {
            const auto& first = programs[sameName->second];
            if (ProgramIdentity(first) != ProgramIdentity(entry))
                return ReportProgramConflict(first, entry, error);
            continue;
        }
        const auto index = programs.size();
        byName.emplace(entry.name, index);
        if (entry.cullMode == VK_CULL_MODE_BACK_BIT && Vans::SurfaceHasCullVariant(request.prototype))
        {
            auto twoSided = entry;
            twoSided.name += "/twoSided";
            twoSided.cullMode = VK_CULL_MODE_NONE;
            programs.push_back(std::move(twoSided));
            byName.at(entry.name) = programs.size();
        }
        programs.push_back(std::move(entry));
    }
    output = std::move(programs);
    error.clear();
    return true;
}

bool ValidateRegisteredSceneShaderPrograms(const std::vector<VansShaderEntry>& programs,
    const VansShaderManager& registry, std::string& error,
    std::vector<VansShaderEntry>* replacements)
{
    std::vector<VansShaderEntry> changes;
    for (const auto& entry : programs)
    {
        const auto* current = registry.FindShaderEntry(entry.name);
        if (current && ProgramIdentity(*current) == ProgramIdentity(entry))
            continue;
        if (!current) continue;
        if (!replacements || entry.assetGuid.empty() || current->assetGuid != entry.assetGuid ||
            current->usage != entry.usage || current->kind != entry.kind)
            return ReportProgramConflict(*current, entry, error);
        changes.push_back(entry);
    }
    if (replacements)
        *replacements = std::move(changes);
    return true;
}
}
