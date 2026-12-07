#pragma once

#include "VansShaderCompiler.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Vans
{
	class VansDirectoryMount;

	struct VansShaderArtifactSelection
	{
		std::string programId;
		std::filesystem::path artifactRoot;
		std::string artifactKey;
		std::uint64_t binaryHash = 0;
	};

	struct VansShaderArtifactPrepareResult
	{
		VansShaderCompileResult compileResult;
		std::filesystem::path artifactRoot;
		std::string artifactKey;
		std::uint64_t binaryHash = 0;
		bool success = false;
		bool cacheHit = false;
		bool compiled = false;
		bool fallbackActive = false;

		VansShaderArtifactSelection Selection() const
		{
			return {compileResult.programId, artifactRoot, artifactKey, binaryHash};
		}
	};

	struct VansShaderArtifactCacheStats
	{
		std::uint64_t hits = 0;
		std::uint64_t misses = 0;
		std::uint64_t compiles = 0;
		std::uint64_t compileFailures = 0;
	};


	// Portable source-to-SPIR-V artifact cache. Artifacts are immutable and
	// content addressed. The active pointer is only committed after the caller
	// has successfully created/applied the corresponding Vulkan shader modules.
	class VansShaderArtifactCache
	{
	public:
		static VansShaderArtifactCache& Get();

		VansShaderArtifactPrepareResult Prepare(
			const VansShaderCompileRequest& request,
			bool allowFallbackToActive = true);

		VansShaderArtifactPrepareResult LoadCooked(const VansShaderCompileRequest& request);
		bool PrepareForCook(const VansShaderCompileRequest& request,
			VansShaderArtifactSelection& selection, std::string& error,
			std::vector<std::filesystem::path>* sourceInputs = nullptr);
		bool CommitActive(const VansShaderArtifactPrepareResult& prepared);
		bool CommitActive(const VansShaderArtifactSelection& selection);
		bool ExportCookedArtifacts(
			const std::vector<VansShaderArtifactSelection>& programs,
			const std::filesystem::path& destinationRoot,
			std::string& error) const;

		VansShaderArtifactCacheStats GetStats() const;
		static void ConfigureCookedRuntime(const std::filesystem::path& artifactRoot);
		static void ResetRuntimeConfiguration();
		static bool IsCookedOnlyMode();

	private:
		VansShaderArtifactCache() = default;

		bool TryLoadArtifact(
			const VansShaderCompileRequest& request,
			const std::filesystem::path& root,
			const VansDirectoryMount& mount,
			const std::string& artifactKey,
			VansShaderArtifactPrepareResult& outResult) const;
		bool TryLoadActive(
			const VansShaderCompileRequest& request,
			const std::filesystem::path& root,
			const VansDirectoryMount& mount,
			VansShaderArtifactPrepareResult& outResult) const;
		bool PersistImmutableArtifact(
			const VansShaderCompileRequest& request,
			const std::filesystem::path& root,
			const std::string& artifactKey,
			const std::string& compilerFingerprint,
			const VansShaderCompileResult& compileResult,
			std::string& error) const;

		VansShaderCompiler m_Compiler;
		std::atomic<std::uint64_t> m_Hits{ 0 };
		std::atomic<std::uint64_t> m_Misses{ 0 };
		std::atomic<std::uint64_t> m_Compiles{ 0 };
		std::atomic<std::uint64_t> m_CompileFailures{ 0 };
	};
}
