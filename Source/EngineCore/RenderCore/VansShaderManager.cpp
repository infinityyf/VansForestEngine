#include "VansShaderManager.h"
#include "../AssetCore/VansShaderAuthoringAsset.h"
#include "../AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../Util/VansLog.h"
#include "../RuntimeCore/VansThreadContract.h"

#include <algorithm>

namespace VansGraphics
{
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
    it->second.entry = std::move(entry);
    ++m_SourceRegistryRevision;
}

VansShaderEntry MakeGraphicsShaderEntry(const std::string& shaderName, VansShaderEntry entry)
{
    entry.name = shaderName;
    entry.kind = Vans::VansShaderProgramKind::Graphics;
    return entry;
}

VansShaderEntry MakeComputeShaderEntry(std::string shaderName, std::string relativePath,
    int pushConstantSize, std::string computeFile)
{
    VansShaderEntry entry;
    entry.name = std::move(shaderName);
    entry.relativePath = std::move(relativePath);
    entry.kind = Vans::VansShaderProgramKind::Compute;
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
    entry.kind = Vans::VansShaderProgramKind::RayTracing;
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

VansShader* VansShaderManager::FindShader(const std::string& shaderName) const
{
    auto it = m_Shaders.find(shaderName);
    return it == m_Shaders.end() ? nullptr : it->second.shader.get();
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

const VansShaderEntry* VansShaderManager::FindKernel(const std::string& guid, const std::string& usage) const
{
    if (!usage.empty()) return FindProjectShaderEntry(guid, usage);
    const VansShaderEntry* result = nullptr;
    for (const auto& [key, record] : m_Shaders)
    {
        if (!record.projectOwned || record.entry.assetGuid != guid ||
            record.entry.kind != Vans::VansShaderProgramKind::Compute) continue;
        if (result) return nullptr;
        result = &record.entry;
    }
    return result;
}

VansComputeShader* VansShaderManager::FindComputeShader(const std::string& shaderName) const
{
    return dynamic_cast<VansComputeShader*>(FindShader(shaderName));
}

VansRayTracingShader* VansShaderManager::FindRayTracingShader(const std::string& shaderName) const
{
    return dynamic_cast<VansRayTracingShader*>(FindShader(shaderName));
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
    if (allLoaded)
    {
        m_BuiltInSourcePrefix = pathPrefix;
        m_BuiltInArtifactRoot = defaultArtifactRoot;
        RefreshGraphicsMaterialPassBindings();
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
    if(loadModules)RefreshGraphicsMaterialPassBindings();
    return true;
}

const VansShaderEntry* VansShaderManager::FindProjectShaderEntry(
    const std::string& assetGuid, const std::string& usage) const
{
    const auto found = m_Shaders.find(Vans::ShaderProgramId(assetGuid, usage));
    if (found == m_Shaders.end() || !found->second.projectOwned) return nullptr;
    const auto& entry = found->second.entry;
    return entry.assetGuid == assetGuid && entry.usage == usage ? &entry : nullptr;
}

bool VansShaderManager::PrepareProjectShaderReplacements(const std::vector<VansShaderEntry>& programs,
    VkDevice& device, std::vector<VansPreparedProjectShaderReplacement>& replacements, std::string& error)
{
    error.clear();
    std::vector<VansPreparedProjectShaderReplacement> staged;
    staged.reserve(programs.size());
    for (const auto& entry : programs)
    {
        const auto* previous = FindShaderEntry(entry.name);
        if (!previous || entry.assetGuid.empty() || previous->assetGuid != entry.assetGuid ||
            previous->usage != entry.usage || previous->kind != entry.kind)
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
        if (entry.kind == Vans::VansShaderProgramKind::Graphics &&
            !ValidateGraphicsAttachmentBlends(replacement.candidate.shader->GetPipelineProgramDesc().graphicsState, error))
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
    RefreshGraphicsMaterialPassBindings();
}

std::unique_ptr<VansGraphicsShader> VansShaderManager::LoadBuiltInGraphicsInstance(VansShaderEntry entry, VkDevice& device)
{
    if (entry.kind != Vans::VansShaderProgramKind::Graphics || m_BuiltInArtifactRoot.empty()) return {};
    VansShaderRecord record;
    record.entry = std::move(entry);
    if (!LoadShaderRecord(record, m_BuiltInSourcePrefix, m_BuiltInArtifactRoot, device)) return {};
    return std::unique_ptr<VansGraphicsShader>(static_cast<VansGraphicsShader*>(record.shader.release()));
}

std::unique_ptr<VansComputeShader> VansShaderManager::LoadBuiltInComputeInstance(VansShaderEntry entry, VkDevice& device)
{
    return LoadComputeInstance(std::move(entry), m_BuiltInSourcePrefix, m_BuiltInArtifactRoot, device);
}

std::unique_ptr<VansComputeShader> VansShaderManager::LoadComputeInstance(VansShaderEntry entry,
    const std::string& sourcePrefix, const std::filesystem::path& artifactRoot, VkDevice& device)
{
    if (entry.kind != Vans::VansShaderProgramKind::Compute || artifactRoot.empty())
        return {};

    VansShaderRecord record;
    record.entry = std::move(entry);
    if (!LoadShaderRecord(record, sourcePrefix, artifactRoot, device))
        return {};
    return std::unique_ptr<VansComputeShader>(static_cast<VansComputeShader*>(record.shader.release()));
}

bool VansShaderManager::LoadShaderRecord(VansShaderRecord& record, const std::string& pathPrefix,
	const std::filesystem::path& defaultArtifactRoot, VkDevice& device,
    Vans::VansShaderArtifactSelection* deferredArtifact)
{
    const std::string fullPath = pathPrefix + record.entry.relativePath;
    const auto desc = BuildPipelineDesc(record.entry, fullPath);

    std::unique_ptr<VansShader> shader;
    switch (record.entry.kind)
    {
    case Vans::VansShaderProgramKind::Graphics:
        shader = std::make_unique<VansGraphicsShader>();
        break;
    case Vans::VansShaderProgramKind::Compute:
        shader = std::make_unique<VansComputeShader>();
        break;
    case Vans::VansShaderProgramKind::RayTracing:
        shader = std::make_unique<VansRayTracingShader>();
        break;
    }

	// Establish the stable program id before artifact lookup. Direct subsystem
	// shaders still fall back to their folder identity, while managed shaders and
	// Editor hot reload now address the same artifact namespace.
	shader->SetName(record.entry.name);
    shader->SetDefinitionPath(record.entry.definitionPath);
	shader->SetPipelineProgramDesc(desc);
	shader->SetArtifactRoot(record.entry.artifactRoot.empty()
		? defaultArtifactRoot : record.entry.artifactRoot);

    bool loaded = false;
    if (record.entry.kind == Vans::VansShaderProgramKind::RayTracing)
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

    shader->SetPipelineProgramDesc(desc);
    if (record.entry.pushConstantSize > 0)
        shader->SetPushConstant(record.entry.pushConstantSize);
    if (auto* graphics = dynamic_cast<VansGraphicsShader*>(shader.get()))
    {
        graphics->ApplyGraphicsStateDesc(desc.graphicsState);
    }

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

    desc.kind = entry.kind;

    desc.graphicsState.depthTest = entry.depthTest;
    desc.graphicsState.depthWrite = entry.depthWrite;
    desc.graphicsState.depthCompareOp = entry.depthCompareOp;
    desc.graphicsState.cullMode = entry.cullMode;
    desc.graphicsState.colorAttachmentCount = entry.colorAttachmentCount;
    desc.graphicsState.colorAttachmentBlends = entry.colorAttachmentBlends;
    desc.graphicsState.colorWriteMask = entry.colorWriteMask;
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

bool VansShaderManager::ConfigureGraphicsShader(
    VansGraphicsShader& shader,
    const VansShaderEntry& entry,
    const std::string& fullPath) const
{
    if (entry.kind != Vans::VansShaderProgramKind::Graphics)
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
    shader.ApplyGraphicsStateDesc(desc.graphicsState);
    return true;
}

bool VansShaderManager::ApplyCompiledShaders(const VansShaderUpdate& update, std::string& error)
{
    if (update.empty()) { error = "empty shader update"; return false; }
    // 共享源文件可以同时改变多个用途。全部模块已创建并验证后才交换，失败只销毁候选。
    std::map<VansShaderRecord*, VansPreparedShaderModules> pending;
    for (const auto& [name, stages] : update)
    {
        const auto found = m_Shaders.find(name);
        if (found == m_Shaders.end() || !found->second.shader)
        { error = "shader program is not loaded: " + name; return false; }
        auto& record = found->second;
        if (!record.shader->PrepareShaderModules(stages, record.entry.kind == Vans::VansShaderProgramKind::Graphics,
            pending[&record], error))
        { error = name + ": " + error; return false; }
    }
    bool refresh = false;
    for (auto& [record, modules] : pending)
    {
        record->shader->PublishShaderModules(modules);
        if (auto* graphics = dynamic_cast<VansGraphicsShader*>(record->shader.get()))
        {
            graphics->TriggerReCreateGraphicsPipeline();
            graphics->NotifyMaterialContentsChanged();
            refresh = true;
        }
        else if (auto* compute = dynamic_cast<VansComputeShader*>(record->shader.get()))
            compute->TriggerReCreateComputePipeline();
        else if (auto* rayTracing = dynamic_cast<VansRayTracingShader*>(record->shader.get()))
            rayTracing->TriggerReCreateRayTracingPipeline();
        record->status = VansShaderStatus::Valid;
        record->lastError.clear();
    }
    if (refresh) RefreshGraphicsMaterialPassBindings();
    error.clear();
    return true;
}

void VansShaderManager::RefreshGraphicsMaterialPassBindings()
{
    // 资源事务已完成全部引用程序的发布；builtin 顶点程序变化也可能改变 alias 的位置证明。
    for(auto& entry:m_Shaders)
        if(entry.second.entry.kind==Vans::VansShaderProgramKind::Graphics && entry.second.shader)
            static_cast<VansGraphicsShader*>(entry.second.shader.get())->RefreshMaterialPassBinding();
}

void VansShaderManager::ForEachShader(const std::function<void(const VansShaderRecord&)>& fn) const
{
    for (const auto& pair : m_Shaders)
        fn(pair.second);
}

void VansShaderManager::ReleaseLoadedShaderAssets()
{
    m_BuiltInSourcePrefix.clear();
    m_BuiltInArtifactRoot.clear();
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
    m_BuiltInSourcePrefix.clear();
    m_BuiltInArtifactRoot.clear();
    if (changed) ++m_SourceRegistryRevision;
}

void VansShaderManager::RemoveUnpublishedShaderAtIdle(const std::string& shaderName)
{
    VANS_ASSERT_RENDER_THREAD();
    if (m_Shaders.erase(shaderName) != 0) ++m_SourceRegistryRevision;
}
}
