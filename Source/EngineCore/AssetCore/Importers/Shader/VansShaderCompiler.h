#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Vans
{
	struct VansShaderStageCompileSource
	{
		std::string stage;
		std::filesystem::path sourcePath;
		std::string entryPoint = "main";
	};

	struct VansShaderCompileRequest
	{
		std::string programId;
		std::filesystem::path sourceFolder;
		std::vector<VansShaderStageCompileSource> stages;
		std::vector<std::filesystem::path> includeRoots;
		std::filesystem::path artifactRoot;
		std::uint64_t sourceRevision = 0;
		std::vector<std::string> featureDefines;
        std::filesystem::path definitionPath;
        std::string publishedLayout;
	};

	struct VansCompiledShaderStage
	{
		std::string stage;
		std::string entryPoint = "main";
		std::vector<std::uint32_t> spirv;
	};

	struct VansShaderDependencyScanResult
	{
		std::vector<std::filesystem::path> resolvedDependencies;
		std::vector<std::filesystem::path> unresolvedDependencies;
		std::vector<std::string> diagnostics;
	};

	struct VansShaderCompileResult
	{
		std::string programId;
		std::uint64_t sourceRevision = 0;
		bool success = false;
		std::vector<VansCompiledShaderStage> stages;
		VansShaderDependencyScanResult dependencies;
		std::vector<std::string> diagnostics;
	};

	struct VansShaderCompilerExecutable;

	class VansShaderSourceSnapshot
	{
	public:
		const std::string& Fingerprint() const { return m_Fingerprint; }
		const std::string& CompilerFingerprint() const { return m_CompilerFingerprint; }
		const VansShaderDependencyScanResult& Dependencies() const { return m_Dependencies; }

	private:
		friend class VansShaderCompiler;
		struct Include
		{
			std::size_t begin = 0;
			std::size_t length = 0;
			std::size_t fileIndex = 0;
		};
		struct File
		{
			std::filesystem::path path;
			std::string bytes;
			std::vector<Include> includes;
		};
		struct Stage
		{
			std::string name;
			std::string entryPoint;
			std::size_t fileIndex = 0;
		};
		std::string m_ProgramId;
		std::uint64_t m_SourceRevision = 0;
		std::filesystem::path m_ArtifactRoot;
		std::vector<File> m_Files;
		std::vector<Stage> m_Stages;
		VansShaderDependencyScanResult m_Dependencies;
		std::shared_ptr<const VansShaderCompilerExecutable> m_Executable;
		std::string m_CompilerFingerprint;
		std::wstring m_Options;
		std::string m_Fingerprint;
		bool m_Hlsl = false;
	};

	// Source-to-SPIR-V tooling service. It owns no Vulkan objects and never
	// watches the filesystem; Editor code decides when it is invoked.
	class VansShaderCompiler
	{
	public:
		// 固定 ASCII 选项，编译命令与缓存指纹共用。
		static constexpr std::wstring_view SpirvArgument = L"-V";
		static constexpr std::wstring_view TargetArguments = L"--target-env vulkan1.2 -Os";

		VansShaderDependencyScanResult ScanDependencies(const VansShaderCompileRequest& request) const;
		VansShaderSourceSnapshot CaptureInputs(const VansShaderCompileRequest& request) const;
		VansShaderCompileResult Compile(const VansShaderSourceSnapshot& snapshot) const;

		static bool ResolveProgramStages(const std::filesystem::path& folder,
			const std::vector<std::filesystem::path>& explicitFiles,
			std::vector<VansShaderStageCompileSource>& stages, std::string& error);
		static bool IsShaderSourceExtension(const std::filesystem::path& path);
	private:
		VansShaderSourceSnapshot CaptureSources(const VansShaderCompileRequest& request) const;
	};
}
