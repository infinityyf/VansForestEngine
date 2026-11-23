#include "VansShaderManager.h"
#include "../AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../Util/VansLog.h"
#include "../RuntimeCore/VansThreadContract.h"

#include <algorithm>

namespace VansGraphics
{
const std::unordered_map<std::string, std::string> VansShaderManager::s_EmptyPassMap;

VansShaderManager& VansShaderManager::Get()
{
    static VansShaderManager instance;
    return instance;
}

void VansShaderManager::RegisterShader(VansShaderEntry entry)
{
    if (entry.name.empty())
    {
        VANS_LOG_ERROR("[VansShaderManager] Cannot register unnamed shader");
        return;
    }

    auto [it, inserted] = m_Shaders.emplace(entry.name, VansShaderRecord{});
    if (!inserted)
    {
        VANS_LOG_WARN("[VansShaderManager] Shader '" << entry.name << "' already registered. Ignoring duplicate.");
        return;
    }
    it->second.pipelineDesc = BuildPipelineDesc(entry, entry.relativePath);
    it->second.entry = std::move(entry);
    ++m_SourceRegistryRevision;
}

VansShaderEntry MakeGraphicsShaderEntry(const std::string& shaderName, VansShaderEntry entry)
{
    entry.name = shaderName;
    entry.kind = VansManagedShaderKind::Graphics;
    return entry;
}

VansShaderEntry MakeComputeShaderEntry(std::string shaderName, std::string relativePath,
    int pushConstantSize, std::string computeFile)
{
    VansShaderEntry entry;
    entry.name = std::move(shaderName);
    entry.relativePath = std::move(relativePath);
    entry.kind = VansManagedShaderKind::Compute;
    entry.pushConstantSize = pushConstantSize;
    if (!computeFile.empty())
        entry.explicitStageFiles.emplace(VK_SHADER_STAGE_COMPUTE_BIT, std::move(computeFile));
    return entry;
}

VansShaderEntry MakeRayTracingShaderEntry(std::string shaderName, std::string relativePath,
    int pushConstantSize)
{
    VansShaderEntry entry;
    entry.name = std::move(shaderName);
    entry.relativePath = std::move(relativePath);
    entry.kind = VansManagedShaderKind::RayTracing;
    entry.pushConstantSize = pushConstantSize;
    return entry;
}

void VansShaderManager::RegisterGraphicsShader(const std::string& shaderName, VansShaderEntry entry)
{
    RegisterShader(MakeGraphicsShaderEntry(shaderName, std::move(entry)));
}

void VansShaderManager::RegisterComputeShader(const std::string& shaderName, const std::string& relativePath, int pushConstantSize)
{
    RegisterShader(MakeComputeShaderEntry(shaderName, relativePath, pushConstantSize));
}

void VansShaderManager::RegisterComputeShaderFile(
	const std::string& shaderName,
	const std::string& relativePath,
	const std::string& computeFile,
	int pushConstantSize)
{
	RegisterShader(MakeComputeShaderEntry(shaderName, relativePath, pushConstantSize, computeFile));
}

void VansShaderManager::RegisterRayTracingShader(const std::string& shaderName, const std::string& relativePath, int pushConstantSize)
{
    RegisterShader(MakeRayTracingShaderEntry(shaderName, relativePath, pushConstantSize));
}

const VansShaderEntry* VansShaderManager::FindShaderEntry(const std::string& shaderName) const
{
    auto it = m_Shaders.find(shaderName);
    return it == m_Shaders.end() ? nullptr : &it->second.entry;
}

const VansPipelineProgramDesc* VansShaderManager::FindPipelineDesc(const std::string& shaderName) const
{
    auto it = m_Shaders.find(shaderName);
    return it == m_Shaders.end() ? nullptr : &it->second.pipelineDesc;
}

VansShader* VansShaderManager::FindShader(const std::string& shaderName) const
{
    auto it = m_Shaders.find(shaderName);
    return it == m_Shaders.end() || !it->second.shader ? nullptr : it->second.shader.get();
}

VansGraphicsShader* VansShaderManager::FindGraphicsShader(const std::string& shaderName) const
{
    return dynamic_cast<VansGraphicsShader*>(FindShader(shaderName));
}

bool VansShaderManager::MatchesRegisteredVertexProgram(const VansShader& shader,
    std::initializer_list<const char*> referenceNames) const
{
    const auto vertex = shader.m_ShaderModuleDataMap.find(VK_SHADER_STAGE_VERTEX_BIT);
    if (vertex == shader.m_ShaderModuleDataMap.end() || vertex->second.m_ShaderSPIRVCode.empty())
        return false;

    for (const char* name : referenceNames)
    {
        const auto* referenceShader = FindGraphicsShader(name);
        if (!referenceShader) continue;
        if (referenceShader == &shader) return true;
        const auto reference = referenceShader->m_ShaderModuleDataMap.find(VK_SHADER_STAGE_VERTEX_BIT);
        if (reference != referenceShader->m_ShaderModuleDataMap.end() &&
            reference->second.m_ShaderSPIRVCode == vertex->second.m_ShaderSPIRVCode)
            return true;
    }
    return false;
}

VansComputeShader* VansShaderManager::FindComputeShader(const std::string& shaderName) const
{
    return dynamic_cast<VansComputeShader*>(FindShader(shaderName));
}

VansRayTracingShader* VansShaderManager::FindRayTracingShader(const std::string& shaderName) const
{
    return dynamic_cast<VansRayTracingShader*>(FindShader(shaderName));
}

void VansShaderManager::RegisterMaterialPasses(VansMaterialType type, std::unordered_map<std::string, std::string> passMap)
{
    for (const auto& [passName, shaderName] : passMap)
    {
        auto shaderIt = m_Shaders.find(shaderName);
        if (shaderIt == m_Shaders.end())
            continue;

        auto& passes = shaderIt->second.entry.materialPasses;
        if (std::find(passes.begin(), passes.end(), passName) == passes.end())
            passes.emplace_back(passName);

        auto& descPasses = shaderIt->second.pipelineDesc.materialPasses;
        if (std::find(descPasses.begin(), descPasses.end(), passName) == descPasses.end())
            descPasses.emplace_back(passName);
    }

    m_MaterialPasses[static_cast<int>(type)] = std::move(passMap);
}

const std::unordered_map<std::string, std::string>& VansShaderManager::GetMaterialPassMap(VansMaterialType type) const
{
    auto it = m_MaterialPasses.find(static_cast<int>(type));
    return it == m_MaterialPasses.end() ? s_EmptyPassMap : it->second;
}

bool VansShaderManager::LoadAll(const std::string& pathPrefix,
	const std::filesystem::path& defaultArtifactRoot, VkDevice& device)
{
    bool allLoaded = true;
    for (auto& pair : m_Shaders)
    {
        if (pair.second.shader)
            continue;
        if (LoadShaderRecord(pair.second, pathPrefix, defaultArtifactRoot, device))
            ++m_SourceRegistryRevision;
        else
            allLoaded = false;
    }
    return allLoaded;
}

bool VansShaderManager::InstallProjectShaderPrograms(const std::vector<VansShaderEntry>& programs,
    VkDevice& device, bool loadModules, std::string& error, std::vector<std::string>* addedNames)
{
    std::vector<VansShaderRecord> pending;
    for (const auto& entry : programs)
    {
        const auto existing = m_Shaders.find(entry.name);
        if (existing != m_Shaders.end() && (existing->second.shader || !loadModules))
            continue;

        VansShaderRecord candidate;
        candidate.entry = entry;
        candidate.projectOwned = true;
        if (loadModules)
        {
            if (!LoadShaderRecord(candidate, "", {}, device))
            {
                error = "Project shader '" + entry.name + "' could not load: " + candidate.lastError;
                return false;
            }
        }
        else
            candidate.pipelineDesc = BuildPipelineDesc(candidate.entry, candidate.entry.relativePath);
        pending.push_back(std::move(candidate));
    }

    if (!pending.empty())
    {
        for (auto& record : pending)
        {
            auto name = record.entry.name;
            if (m_Shaders.insert_or_assign(name, std::move(record)).second && addedNames)
                addedNames->push_back(std::move(name));
        }
        ++m_SourceRegistryRevision;
    }
    return true;
}

const VansShaderEntry* VansShaderManager::FindProjectShaderEntryByAsset(const std::string& assetGuid) const
{
    if (assetGuid.empty())
        return nullptr;
    for (const auto& [name, record] : m_Shaders)
    {
        if (record.projectOwned && record.entry.assetGuid == assetGuid)
            return &record.entry;
    }
    return nullptr;
}

bool VansShaderManager::PrepareProjectShaderReplacements(const std::vector<VansShaderEntry>& programs,
    VkDevice& device, std::vector<VansPreparedProjectShaderReplacement>& replacements, std::string& error)
{
    error.clear();
    std::vector<VansPreparedProjectShaderReplacement> staged;
    staged.reserve(programs.size());
    for (const auto& entry : programs)
    {
        const auto* previous = FindProjectShaderEntryByAsset(entry.assetGuid);
        if (!previous)
        {
            error = "Project shader '" + entry.name + "' has no registered asset to replace";
            return false;
        }
        VansPreparedProjectShaderReplacement replacement;
        replacement.previousName = previous->name;
        replacement.candidate.entry = entry;
        replacement.candidate.projectOwned = true;
        if (!LoadShaderRecord(replacement.candidate, "", {}, device, &replacement.artifact))
        {
            error = "Project shader '" + entry.name + "' could not prepare its new configuration: " +
                replacement.candidate.lastError;
            return false;
        }
        if (entry.kind == VansManagedShaderKind::Graphics &&
            !ValidateGraphicsAttachmentBlends(replacement.candidate.pipelineDesc.graphicsState, error))
        {
            error = "Project shader '" + entry.name + "': " + error;
            return false;
        }
        staged.emplace_back(std::move(replacement));
    }
    replacements = std::move(staged);
    return true;
}

void VansShaderManager::CommitProjectShaderReplacementsAtIdle(
    std::vector<VansPreparedProjectShaderReplacement>& replacements)
{
    if (replacements.empty())
        return;
    for (auto& replacement : replacements)
    {
        auto name = replacement.candidate.entry.name;
        if (replacement.previousName != name)
            m_Shaders.erase(replacement.previousName);
        m_Shaders.insert_or_assign(name, std::move(replacement.candidate));
        if (!Vans::VansShaderArtifactCache::IsCookedOnlyMode() &&
            !Vans::VansShaderArtifactCache::Get().CommitActive(replacement.artifact))
            VANS_LOG_WARN("[ShaderArtifact] Failed to commit active artifact for '" << name << "'");
        VANS_LOG("[VansShaderManager] Published project shader configuration '" << name << "'");
    }
    ++m_SourceRegistryRevision;
    replacements.clear();
}

bool VansShaderManager::LoadShaderRecord(VansShaderRecord& record, const std::string& pathPrefix,
	const std::filesystem::path& defaultArtifactRoot, VkDevice& device,
    Vans::VansShaderArtifactSelection* deferredArtifact)
{
    const std::string fullPath = pathPrefix + record.entry.relativePath;
    record.pipelineDesc = BuildPipelineDesc(record.entry, fullPath);

    std::unique_ptr<VansShader> shader;
    switch (record.entry.kind)
    {
    case VansManagedShaderKind::Graphics:
        shader = std::make_unique<VansGraphicsShader>();
        break;
    case VansManagedShaderKind::Compute:
        shader = std::make_unique<VansComputeShader>();
        break;
    case VansManagedShaderKind::RayTracing:
        shader = std::make_unique<VansRayTracingShader>();
        break;
    }

	// Establish the stable program id before artifact lookup. Direct subsystem
	// shaders still fall back to their folder identity, while managed shaders and
	// Editor hot reload now address the same artifact namespace.
	shader->SetName(record.entry.name);
	shader->SetPipelineProgramDesc(record.pipelineDesc);
	shader->SetArtifactRoot(record.entry.artifactRoot.empty()
		? defaultArtifactRoot : record.entry.artifactRoot);

    bool loaded = false;
    if (record.entry.kind == VansManagedShaderKind::RayTracing)
        loaded = shader->InitRayTracingShader(device, fullPath, record.entry.explicitStageFiles, deferredArtifact);
    else
        loaded = shader->InitShader(device, fullPath, record.entry.explicitStageFiles, deferredArtifact);

    if (!loaded)
    {
        record.status = VansShaderStatus::Broken;
        record.lastError = "initial compile/load failed: " + fullPath;
        VANS_LOG_ERROR("[VansShaderManager] " << record.lastError);
        return false;
    }

    shader->SetName(record.entry.name);
    shader->SetPipelineProgramDesc(record.pipelineDesc);
	record.pipelineDesc.shaderBinaryHash = shader->GetShaderBinaryHash();
    if (record.entry.pushConstantSize > 0)
        shader->SetPushConstant(record.entry.pushConstantSize);
    if (auto* graphics = dynamic_cast<VansGraphicsShader*>(shader.get()))
        ApplyGraphicsState(*graphics, record.pipelineDesc);

    record.shader = std::move(shader);
    record.status = VansShaderStatus::Valid;
    record.lastError.clear();
    return true;
}

VansPipelineProgramDesc VansShaderManager::BuildPipelineDesc(
    const VansShaderEntry& entry,
    const std::string& fullPath) const
{
    VansPipelineProgramDesc desc{};
    desc.name = entry.name;
    desc.shaderPath = fullPath;
    desc.pushConstantSize = entry.pushConstantSize;
    desc.materialPasses = entry.materialPasses;

    switch (entry.kind)
    {
    case VansManagedShaderKind::Graphics:
        desc.kind = VansPipelineProgramKind::Graphics;
        break;
    case VansManagedShaderKind::Compute:
        desc.kind = VansPipelineProgramKind::Compute;
        break;
    case VansManagedShaderKind::RayTracing:
        desc.kind = VansPipelineProgramKind::RayTracing;
        break;
    }

    desc.graphicsState.depthTest = entry.depthTest;
    desc.graphicsState.depthWrite = entry.depthWrite;
    desc.graphicsState.depthCompareOp = entry.depthCompareOp;
    desc.graphicsState.cullMode = entry.cullMode;
    desc.graphicsState.colorAttachmentCount = entry.colorAttachmentCount;
    desc.graphicsState.colorAttachmentBlends = entry.colorAttachmentBlends;
    desc.graphicsState.polygonMode = entry.polygonMode;
    desc.graphicsState.frontFace = entry.frontFace;
    desc.graphicsState.primitiveTopology = entry.primitiveTopology;
    desc.graphicsState.patchControlPoints = entry.patchControlPoints;
    desc.graphicsState.enableAlphaBlend = entry.enableAlphaBlend;
    desc.graphicsState.enableDecalBlend = entry.enableDecalBlend;
    desc.graphicsState.enableAdditiveBlend = entry.enableAdditiveBlend;
    desc.graphicsState.additiveBlendAttachmentMask = entry.additiveBlendAttachmentMask;
    desc.graphicsState.enablePremultipliedAlphaBlend = entry.enablePremultipliedAlphaBlend;
    desc.stages = VansPipelineDescriptorBuilder::BuildStageFiles(
        fullPath,
        desc.kind,
        entry.explicitStageFiles);

    return desc;
}

void VansShaderManager::ApplyGraphicsState(VansGraphicsShader& shader, const VansPipelineProgramDesc& desc) const
{
    shader.ApplyGraphicsStateDesc(desc.graphicsState);
}

bool VansShaderManager::ConfigureGraphicsShader(
    VansGraphicsShader& shader,
    const std::string& shaderName,
    const std::string& fullPath) const
{
    const VansShaderEntry* entry = FindShaderEntry(shaderName);
    if (entry == nullptr || entry->kind != VansManagedShaderKind::Graphics)
    {
        VANS_LOG_ERROR("[VansShaderManager] Missing graphics shader registration for '" << shaderName << "'");
        return false;
    }

    return ConfigureGraphicsShader(shader, *entry, fullPath);
}

bool VansShaderManager::ConfigureGraphicsShader(
    VansGraphicsShader& shader,
    const VansShaderEntry& entry,
    const std::string& fullPath) const
{
    if (entry.kind != VansManagedShaderKind::Graphics)
    {
        VANS_LOG_ERROR("[VansShaderManager] Shader entry '" << entry.name << "' is not a graphics shader");
        return false;
    }

    VansPipelineProgramDesc desc = BuildPipelineDesc(entry, fullPath);
    std::string blendError;
    if (!ValidateGraphicsAttachmentBlends(desc.graphicsState, blendError))
    {
        VANS_LOG_ERROR("[VansShaderManager] " << entry.name << ": " << blendError);
        return false;
    }
    shader.SetName(entry.name);
    shader.SetPipelineProgramDesc(desc);
    if (entry.pushConstantSize > 0)
        shader.SetPushConstant(entry.pushConstantSize);
    ApplyGraphicsState(shader, desc);
    return true;
}

bool VansShaderManager::ApplyCompiledShaderCandidate(
    const std::string& shaderName,
    const std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>>& stageSpirv,
    std::string& error)
{
    auto it = m_Shaders.find(shaderName);
    if (it == m_Shaders.end() || !it->second.shader)
    {
        error = "shader program is not loaded: " + shaderName;
        return false;
    }

    VansShaderRecord& record = it->second;
    const bool preserveMaterialPassInterface = record.projectOwned &&
        record.entry.kind == VansManagedShaderKind::Graphics && !record.entry.materialPasses.empty();
    if (!record.shader->ReplaceShaderModulesFromSPIRV(stageSpirv, preserveMaterialPassInterface, error))
    {
        record.status = VansShaderStatus::Fallback;
        record.lastError = error;
        return false;
    }
	record.pipelineDesc.shaderBinaryHash = record.shader->GetShaderBinaryHash();

    if (auto* graphics = dynamic_cast<VansGraphicsShader*>(record.shader.get()))
        graphics->TriggerReCreateGraphicsPipeline();
    else if (auto* compute = dynamic_cast<VansComputeShader*>(record.shader.get()))
        compute->TriggerReCreateComputePipeline();
    else if (auto* rayTracing = dynamic_cast<VansRayTracingShader*>(record.shader.get()))
        rayTracing->TriggerReCreateRayTracingPipeline();

    record.status = VansShaderStatus::Valid;
    record.lastError.clear();
    error.clear();
    return true;
}

void VansShaderManager::ForEachShader(const std::function<void(const VansShaderRecord&)>& fn) const
{
    for (const auto& pair : m_Shaders)
        fn(pair.second);
}

std::vector<VansShader*> VansShaderManager::GetLoadedShaderAssets() const
{
    std::vector<VansShader*> result;
    result.reserve(m_Shaders.size());
    for (const auto& pair : m_Shaders)
    {
        if (pair.second.shader)
            result.push_back(pair.second.shader.get());
    }
    return result;
}

void VansShaderManager::ReleaseLoadedShaderAssets()
{
    bool changed = false;
    for (auto& pair : m_Shaders)
    {
        VansShaderRecord& record = pair.second;
        changed = changed || record.shader != nullptr;
        record.shader.reset();
        record.status = VansShaderStatus::Unloaded;
        record.lastError.clear();
    }
    if (changed) ++m_SourceRegistryRevision;
}

bool VansShaderManager::HasProjectShaderPrograms() const
{
    return std::any_of(m_Shaders.begin(), m_Shaders.end(),
        [](const auto& pair) { return pair.second.projectOwned; });
}

void VansShaderManager::ReleaseProjectShaderProgramsAtIdle()
{
    VANS_ASSERT_MAIN_THREAD();
    const auto countBefore = m_Shaders.size();
    for (auto shader = m_Shaders.begin(); shader != m_Shaders.end();)
    {
        if (shader->second.projectOwned)
            shader = m_Shaders.erase(shader);
        else
            ++shader;
    }
    if (m_Shaders.size() != countBefore)
        ++m_SourceRegistryRevision;
}

void VansShaderManager::Clear()
{
	const Vans::VansShaderArtifactCacheStats stats = Vans::VansShaderArtifactCache::Get().GetStats();
	VANS_LOG("[ShaderArtifact] Session stats: hits=" << stats.hits
		<< " misses=" << stats.misses
		<< " compiles=" << stats.compiles
		<< " failures=" << stats.compileFailures);
    const bool changed = !m_Shaders.empty();
    m_Shaders.clear();
    m_MaterialPasses.clear();
    if (changed) ++m_SourceRegistryRevision;
}

void VansShaderManager::RemoveUnpublishedShaderAtIdle(const std::string& shaderName)
{
    VANS_ASSERT_RENDER_THREAD();
    if (m_Shaders.erase(shaderName) != 0) ++m_SourceRegistryRevision;
}
}
