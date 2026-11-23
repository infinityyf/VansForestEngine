#include "VansSceneShaderPrograms.h"

#include "../VansGBufferLayout.h"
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
        { "vert", VK_SHADER_STAGE_VERTEX_BIT },
        { "fragment", VK_SHADER_STAGE_FRAGMENT_BIT },
        { "frag", VK_SHADER_STAGE_FRAGMENT_BIT },
        { "compute", VK_SHADER_STAGE_COMPUTE_BIT },
        { "comp", VK_SHADER_STAGE_COMPUTE_BIT },
        { "geometry", VK_SHADER_STAGE_GEOMETRY_BIT },
        { "geom", VK_SHADER_STAGE_GEOMETRY_BIT },
        { "tessControl", VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT },
        { "tesc", VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT },
        { "tessEval", VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT },
        { "tese", VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT },
        { "rayGen", VK_SHADER_STAGE_RAYGEN_BIT_KHR },
        { "rgen", VK_SHADER_STAGE_RAYGEN_BIT_KHR },
        { "miss", VK_SHADER_STAGE_MISS_BIT_KHR },
        { "rmiss", VK_SHADER_STAGE_MISS_BIT_KHR },
        { "closestHit", VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR },
        { "rchit", VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR },
        { "anyHit", VK_SHADER_STAGE_ANY_HIT_BIT_KHR },
        { "rahit", VK_SHADER_STAGE_ANY_HIT_BIT_KHR },
        { "intersection", VK_SHADER_STAGE_INTERSECTION_BIT_KHR },
        { "rint", VK_SHADER_STAGE_INTERSECTION_BIT_KHR },
    };
    auto it = stages.find(stageName);
    return it != stages.end() ? it->second : static_cast<VkShaderStageFlagBits>(0);
}

VkCompareOp ParseCompareOp(const std::string& value, VkCompareOp fallback)
{
    static const std::unordered_map<std::string, VkCompareOp> ops = {
        { "never", VK_COMPARE_OP_NEVER },
        { "less", VK_COMPARE_OP_LESS },
        { "equal", VK_COMPARE_OP_EQUAL },
        { "lessOrEqual", VK_COMPARE_OP_LESS_OR_EQUAL },
        { "greater", VK_COMPARE_OP_GREATER },
        { "notEqual", VK_COMPARE_OP_NOT_EQUAL },
        { "greaterOrEqual", VK_COMPARE_OP_GREATER_OR_EQUAL },
        { "always", VK_COMPARE_OP_ALWAYS },
    };
    auto it = ops.find(value);
    return it != ops.end() ? it->second : fallback;
}

VkCullModeFlags ParseCullMode(const std::string& value, VkCullModeFlags fallback)
{
    if (value == "none") return VK_CULL_MODE_NONE;
    if (value == "front") return VK_CULL_MODE_FRONT_BIT;
    if (value == "back") return VK_CULL_MODE_BACK_BIT;
    if (value == "frontAndBack") return VK_CULL_MODE_FRONT_AND_BACK;
    return fallback;
}

VkPolygonMode ParsePolygonMode(const std::string& value, VkPolygonMode fallback)
{
    if (value == "fill") return VK_POLYGON_MODE_FILL;
    if (value == "line" || value == "wireframe") return VK_POLYGON_MODE_LINE;
    if (value == "point") return VK_POLYGON_MODE_POINT;
    return fallback;
}

VkFrontFace ParseFrontFace(const std::string& value, VkFrontFace fallback)
{
    if (value == "clockwise" || value == "cw") return VK_FRONT_FACE_CLOCKWISE;
    if (value == "counterClockwise" || value == "ccw") return VK_FRONT_FACE_COUNTER_CLOCKWISE;
    return fallback;
}

VkPrimitiveTopology ParsePrimitiveTopology(const std::string& value, VkPrimitiveTopology fallback)
{
    static const std::unordered_map<std::string, VkPrimitiveTopology> topologies = {
        { "pointList", VK_PRIMITIVE_TOPOLOGY_POINT_LIST },
        { "lineList", VK_PRIMITIVE_TOPOLOGY_LINE_LIST },
        { "lineStrip", VK_PRIMITIVE_TOPOLOGY_LINE_STRIP },
        { "triangleList", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST },
        { "triangleStrip", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP },
        { "triangleFan", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN },
        { "lineListWithAdjacency", VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY },
        { "lineStripWithAdjacency", VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY },
        { "triangleListWithAdjacency", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY },
        { "triangleStripWithAdjacency", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY },
        { "patchList", VK_PRIMITIVE_TOPOLOGY_PATCH_LIST },
    };
    auto it = topologies.find(value);
    return it != topologies.end() ? it->second : fallback;
}

bool IsReservedProgramName(const std::string& name)
{
    static const auto names = []
    {
        std::unordered_set<std::string> result;
        VisitBuiltInShaderPrograms(VansWindowsShaderTarget, VansBuiltInShaderSet::Package,
            [&](VansShaderEntry&& entry) { result.insert(std::move(entry.name)); });
        return result;
    }();
    return names.find(name) != names.end();
}

auto ProgramIdentity(const VansShaderEntry& entry)
{
    return std::tie(entry.assetGuid, entry.kind, entry.relativePath, entry.explicitStageFiles,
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

bool BuildEntry(const Vans::VansSceneShaderResourceRequest& shaderRequest,
    const Vans::VansSceneResourceLoadContext& loadContext, VansShaderEntry& entry, std::string& error)
{
    Vans::VansAssetGuid guid;
    if (shaderRequest.name.empty() || !Vans::VansAssetGuid::TryParse(shaderRequest.assetGuid, guid) || !guid.IsValid())
    {
        error = "Shader requires a program name and a valid asset GUID: '" + shaderRequest.name + "'";
        return false;
    }
    if (IsReservedProgramName(shaderRequest.name))
    {
        error = "Shader program '" + shaderRequest.name + "' is reserved by the engine (asset " + guid.ToString() + ")";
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
    entry.relativePath = resolved.sourcePath.lexically_normal().make_preferred().string();
    entry.artifactRoot = shaderRequest.artifactRoot.lexically_normal().make_preferred();
    entry.kind = shaderRequest.kind == "compute"
        ? VansManagedShaderKind::Compute
        : (shaderRequest.kind == "rayTracing" || shaderRequest.kind == "raytracing"
            ? VansManagedShaderKind::RayTracing
            : VansManagedShaderKind::Graphics);
    entry.pushConstantSize = std::max(shaderRequest.pushConstantSize, 0);
    entry.depthTest = shaderRequest.depthTest ? VK_TRUE : VK_FALSE;
    entry.depthWrite = shaderRequest.depthWrite ? VK_TRUE : VK_FALSE;
    entry.depthCompareOp = ParseCompareOp(shaderRequest.depthCompare, VK_COMPARE_OP_LESS_OR_EQUAL);
    entry.cullMode = ParseCullMode(shaderRequest.cull, VK_CULL_MODE_BACK_BIT);
    entry.enableAlphaBlend = shaderRequest.alphaBlend;
    entry.enableDecalBlend = shaderRequest.decalBlend;
    entry.enableAdditiveBlend = shaderRequest.additiveBlend;
    entry.additiveBlendAttachmentMask = shaderRequest.additiveBlendAttachmentMask;
    entry.enablePremultipliedAlphaBlend = shaderRequest.premultipliedAlphaBlend;
    entry.colorAttachmentCount = shaderRequest.colorAttachmentCount;
    entry.colorAttachmentBlends = shaderRequest.colorAttachmentBlends;
    if (entry.colorAttachmentCount < 0 && shaderRequest.renderPath == "deferredSurface")
        entry.colorAttachmentCount = VansGBufferColorAttachmentCount;
    entry.polygonMode = ParsePolygonMode(shaderRequest.polygonMode, VK_POLYGON_MODE_FILL);
    entry.frontFace = ParseFrontFace(shaderRequest.frontFace, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    entry.primitiveTopology = ParsePrimitiveTopology(shaderRequest.primitiveTopology, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    entry.patchControlPoints = std::max(shaderRequest.patchControlPoints, 1u);
    entry.materialPasses = shaderRequest.materialPasses;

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
            path = resolved.sourcePath / path;
        const auto normalized = path.lexically_normal().make_preferred().string();
        const auto [found, inserted] = entry.explicitStageFiles.emplace(stage, normalized);
        if (!inserted && found->second != normalized)
        {
            error = "Shader program '" + entry.name + "' assigns conflicting files to stage '" + stageName + "'";
            return false;
        }
    }
    return true;
}
}

bool PrepareSceneShaderPrograms(const std::vector<Vans::VansSceneShaderResourceRequest>& requests,
    const Vans::VansSceneResourceLoadContext& loadContext, std::vector<VansShaderEntry>& output, std::string& error)
{
    std::vector<VansShaderEntry> programs;
    programs.reserve(requests.size());
    std::unordered_map<std::string, std::size_t> byName;
    std::unordered_map<std::string, std::size_t> byGuid;
    for (const auto& request : requests)
    {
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
        const auto sameGuid = byGuid.find(entry.assetGuid);
        if (sameGuid != byGuid.end())
        {
            error = "Shader asset " + entry.assetGuid + " declares two shader programs: '" +
                programs[sameGuid->second].name + "' and '" + entry.name + "'";
            return false;
        }

        const auto index = programs.size();
        byName.emplace(entry.name, index);
        byGuid.emplace(entry.assetGuid, index);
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
        if (replacements)
        {
            const auto* previous = registry.FindProjectShaderEntryByAsset(entry.assetGuid);
            if (previous && (!current || current == previous))
            {
                changes.push_back(entry);
                continue;
            }
        }
        if (current)
            return ReportProgramConflict(*current, entry, error);
    }
    if (replacements)
        *replacements = std::move(changes);
    return true;
}
}
