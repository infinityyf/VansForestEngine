#include "VansEditorShaderHotReloadController.h"

#include "../../AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../../EventCore/VansEventBus.h"
#include "../../RenderCore/VansShaderPrograms.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <cwctype>

namespace Vans
{
	namespace
	{
		constexpr auto kShaderDebounce = std::chrono::milliseconds(250);

		std::filesystem::path NormalizePath(const std::filesystem::path& path)
		{
			std::error_code ec;
			std::filesystem::path result = std::filesystem::weakly_canonical(path, ec);
			if (ec)
			{
				ec.clear();
				result = std::filesystem::absolute(path, ec);
			}
			return result.lexically_normal();
		}

		std::wstring LocalPathKey(const std::filesystem::path& path)
		{
			std::wstring key = NormalizePath(path).wstring();
#if defined(_WIN32)
			std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return std::towlower(c); });
#endif
			return key;
		}

		template<typename T>
		void AppendUniquePaths(std::vector<std::filesystem::path>& destination, const T& source)
		{
			std::unordered_set<std::wstring> existing;
			for (const auto& path : destination)
				existing.emplace(LocalPathKey(path));
			for (const auto& path : source)
			{
				if (existing.emplace(LocalPathKey(path)).second)
					destination.push_back(path);
			}
		}
	}

	VansEditorShaderHotReloadController::~VansEditorShaderHotReloadController()
	{
		Shutdown();
	}

	void VansEditorShaderHotReloadController::Initialize(EditorAPI::IShaderEditorAPI& engineAPI)
	{
		if (m_Initialized)
			return;

		m_Initialized = true;
		m_EventConnections.Add(VansEventBus::Get().Subscribe<VansAssetFileChangedEvent>(
			[this](const VansAssetFileChangedEvent& event)
			{
				HandleFileChangedEvent(event);
			},
			VansEventLane::Editor,
			0));
		RefreshProgramRegistry(engineAPI);
		m_FileWatcher.Start();
		VANS_LOG("[ShaderHotReload] Editor shader watcher initialized for " << m_Programs.size() << " programs");
	}

	void VansEditorShaderHotReloadController::Shutdown()
	{
		if (!m_Initialized)
			return;

		m_FileWatcher.Stop();
		m_EventConnections.DisconnectAll();
		m_FileWatcher.ClearWatches();
		m_Programs.clear();
		m_FileDependents.clear();
		m_PendingFiles.clear();
		m_HasRegistryRevision = false;
		m_Initialized = false;
	}

	std::wstring VansEditorShaderHotReloadController::PathKey(const std::filesystem::path& path)
	{
		return LocalPathKey(path);
	}

	std::filesystem::path VansEditorShaderHotReloadController::FindShaderRoot(
		const std::filesystem::path& sourcePath)
	{
		std::filesystem::path current;
		for (const auto& component : NormalizePath(sourcePath))
		{
			current /= component;
			std::wstring name = component.wstring();
#if defined(_WIN32)
			std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return std::towlower(c); });
#endif
			if (name == L"shaders")
				return current;
		}
		return NormalizePath(sourcePath).parent_path();
	}

	void VansEditorShaderHotReloadController::RefreshProgramRegistry(EditorAPI::IShaderEditorAPI& engineAPI)
	{
		const auto revision = engineAPI.GetShaderProgramSourceRevision();
		if (m_HasRegistryRevision && revision == m_RegistryRevision)
			return;

		const auto snapshots = engineAPI.QueryShaderProgramSources();
		m_RegistryRevision = revision;
		m_HasRegistryRevision = true;
		m_Programs.clear();
		m_FileDependents.clear();
		m_PendingFiles.clear();
		m_FileWatcher.ClearWatches();

		for (const auto& snapshot : snapshots)
		{
			if (snapshot.programId.empty() || snapshot.stages.empty())
				continue;

			ProgramState state;
			state.request.programId = snapshot.programId;
            state.request.definitionPath = snapshot.definitionPath;
            state.request.publishedLayout = snapshot.publishedLayout;
			state.request.sourceFolder = NormalizePath(snapshot.sourceFolder);
			state.request.artifactRoot = NormalizePath(snapshot.artifactRoot);
			const std::filesystem::path shaderRoot = FindShaderRoot(state.request.sourceFolder);
			VansGraphics::AddShaderIncludeRoots(state.request,shaderRoot);
			for (const auto& stage : snapshot.stages)
			{
				VansShaderStageCompileSource source;
				source.stage = stage.stage;
				source.sourcePath = NormalizePath(stage.sourcePath);
				source.entryPoint = stage.entryPoint;
				state.request.stages.emplace_back(std::move(source));
			}

			const VansShaderDependencyScanResult dependencies = m_Compiler.ScanDependencies(state.request);
			state.resolvedDependencies = dependencies.resolvedDependencies;
			state.unresolvedDependencies = dependencies.unresolvedDependencies;
			m_Programs.emplace(snapshot.programId, std::move(state));
		}

		RebuildDependencyIndex();
		for (const auto& [programId, program] : m_Programs)
		{
			(void)programId;
			AddDependencyWatches(program);
		}

		VANS_LOG("[ShaderHotReload] Program registry refreshed: " << m_Programs.size() << " programs");
	}

	void VansEditorShaderHotReloadController::RebuildDependencyIndex()
	{
		m_FileDependents.clear();
		for (const auto& [programId, program] : m_Programs)
		{
			for (const auto& stage : program.request.stages)
				m_FileDependents[PathKey(stage.sourcePath)].insert(programId);
			for (const auto& dependency : program.resolvedDependencies)
				m_FileDependents[PathKey(dependency)].insert(programId);
			for (const auto& dependency : program.unresolvedDependencies)
				m_FileDependents[PathKey(dependency)].insert(programId);
		}
	}

	void VansEditorShaderHotReloadController::AddDependencyWatches(const ProgramState& program)
	{
		m_FileWatcher.WatchTree(program.request.sourceFolder);
		for (const auto& root : program.request.includeRoots)
			m_FileWatcher.WatchTree(root);
		for (const auto& dependency : program.resolvedDependencies)
			m_FileWatcher.WatchTree(dependency.parent_path());
		for (const auto& dependency : program.unresolvedDependencies)
			m_FileWatcher.WatchTree(dependency.parent_path());
	}

	void VansEditorShaderHotReloadController::TickAndApply(EditorAPI::IShaderEditorAPI& engineAPI)
	{
		if (!m_Initialized)
			Initialize(engineAPI);

		RefreshProgramRegistry(engineAPI);

		const auto now = std::chrono::steady_clock::now();
		std::unordered_set<std::string> affectedPrograms;
		for (auto it = m_PendingFiles.begin(); it != m_PendingFiles.end();)
		{
			if (now - it->second.lastObserved < kShaderDebounce)
			{
				++it;
				continue;
			}

			const auto dependentIt = m_FileDependents.find(it->first);
			if (dependentIt != m_FileDependents.end())
				affectedPrograms.insert(dependentIt->second.begin(), dependentIt->second.end());
			it = m_PendingFiles.erase(it);
		}

		std::vector<std::string> orderedPrograms(affectedPrograms.begin(), affectedPrograms.end());
		std::sort(orderedPrograms.begin(), orderedPrograms.end());
        if (!orderedPrograms.empty()) BuildPrograms(orderedPrograms, engineAPI);
	}

	void VansEditorShaderHotReloadController::HandleFileChangedEvent(const VansAssetFileChangedEvent& event)
	{
		const VansFileChange& change = event.change;
		if (!VansShaderCompiler::IsShaderSourceExtension(change.path))
			return;

		const std::wstring key = PathKey(change.path);
		PendingFile& pending = m_PendingFiles[key];
		pending.path = change.path;
		pending.lastObserved = change.observedAt;
	}

    void VansEditorShaderHotReloadController::BuildPrograms(const std::vector<std::string>& programs,
        EditorAPI::IShaderEditorAPI& engineAPI)
    {
        std::vector<VansShaderArtifactPrepareResult> prepared;
        std::vector<EditorAPI::ShaderCandidatePackage> candidates;
        for (const auto& id : programs)
        {
            auto& program = m_Programs.at(id);
            program.request.sourceRevision = ++program.sourceRevision;
            auto& result = prepared.emplace_back(VansShaderArtifactCache::Get().Prepare(program.request, false));
            auto& compiled = result.compileResult;
            if (!result.success || !compiled.success)
            {
                for (const auto& diagnostic : compiled.diagnostics)
                    VANS_LOG_ERROR("[ShaderHotReload] " << id << ": " << diagnostic);
                continue;
            }
            auto& candidate = candidates.emplace_back();
            candidate.programId = id;
            for (auto& stage : compiled.stages)
                candidate.stages.push_back({std::move(stage.stage), std::move(stage.entryPoint), std::move(stage.spirv)});
        }

        std::string error;
        const bool applied = candidates.size() == programs.size() &&
            engineAPI.ApplyShaderUpdatesAtRenderSafePoint(std::move(candidates), error);
        if (!applied)
            VANS_LOG_ERROR("[ShaderHotReload] Kept all " << programs.size() << " active programs. " << error);
        for (size_t index = 0; index < programs.size(); ++index)
        {
            const auto& id = programs[index];
            auto& program = m_Programs.at(id);
            auto& dependencies = prepared[index].compileResult.dependencies;
            if (applied)
            {
                if (!VansShaderArtifactCache::Get().CommitActive(prepared[index]))
                    VANS_LOG_WARN("[ShaderHotReload] Could not update active artifact for '" << id << "'");
                program.resolvedDependencies = std::move(dependencies.resolvedDependencies);
                program.unresolvedDependencies = std::move(dependencies.unresolvedDependencies);
                VANS_LOG("[ShaderHotReload] Applied '" << id << "' revision " << program.sourceRevision);
            }
            else
            {
                AppendUniquePaths(program.resolvedDependencies, dependencies.resolvedDependencies);
                AppendUniquePaths(program.unresolvedDependencies, dependencies.unresolvedDependencies);
            }
            AddDependencyWatches(program);
        }
        RebuildDependencyIndex();
    }
}
