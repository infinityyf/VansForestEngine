#include "../../VansSurfaceTemplate.h"
#include "VansShaderCompiler.h"
#include "VansShaderSpirvReader.h"
#include "VansShaderScratchDirectory.h"
#include "../../../Util/VansFileFingerprint.h"

#include "../../Storage/VansFileStorage.h"
#include "../../Storage/VansShaderAuthoringAssetStorage.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>
#include <cstdlib>
#include <iomanip>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace Vans
{
	struct VansShaderCompilerExecutable
	{
		std::filesystem::path path;
		std::string fingerprint;
		HANDLE lease = INVALID_HANDLE_VALUE;
		~VansShaderCompilerExecutable()
		{
			if (lease != INVALID_HANDLE_VALUE) CloseHandle(lease);
		}
	};

	namespace
	{
		constexpr DWORD kCompileTimeoutMs = 60000;
		constexpr std::array<std::string_view, 11> ProgramStages = {
			"vert", "tesc", "tese", "geom", "frag", "comp", "rgen", "rahit", "rchit", "rmiss", "rint"
		};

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

		std::wstring PathKey(const std::filesystem::path& path)
		{
			std::wstring key = path.wstring();
#if defined(_WIN32)
			std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return std::towlower(c); });
#endif
			return key;
		}

		std::string LowerExtension(const std::filesystem::path& path)
		{
			std::string extension = path.extension().string();
			if (!extension.empty() && extension.front() == '.')
				extension.erase(extension.begin());
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
			{
				return static_cast<char>(std::tolower(c));
			});
			return extension;
		}

		bool IsSupportedStage(const std::string& stage)
		{
			return std::find(ProgramStages.begin(), ProgramStages.end(), stage) != ProgramStages.end();
		}

		std::string SourceStage(const std::filesystem::path& path)
		{
			return LowerExtension(path) == "hlsl" ? LowerExtension(path.stem()) : LowerExtension(path);
		}

		std::wstring HlslProfile(std::string_view stage)
		{
			const auto prefix = stage == "comp" ? L"cs" : stage == "vert" ? L"vs" :
				stage == "frag" ? L"ps" : stage == "geom" ? L"gs" :
				stage == "tesc" ? L"hs" : stage == "tese" ? L"ds" : L"lib";
			return std::wstring(prefix) + L"_6_6";
		}

		std::wstring QuoteArgument(const std::filesystem::path& path)
		{
			return L"\"" + path.wstring() + L"\"";
		}

		std::string ReadTextFile(const std::filesystem::path& path)
		{
			std::string content;
			std::string error;
			if (!VansFileStorage::ReadAllBytes(path, content, error))
				return {};
			return content;
		}

		bool RunCompilerProcess(
			const std::filesystem::path& executable,
			const std::filesystem::path& workingDirectory,
			const std::wstring& commandLine,
			const std::filesystem::path& logPath,
			DWORD& exitCode,
			std::string& diagnostic)
		{
			SECURITY_ATTRIBUTES security{};
			security.nLength = sizeof(security);
			security.bInheritHandle = TRUE;

			HANDLE logHandle = CreateFileW(
				logPath.c_str(),
				GENERIC_WRITE,
				FILE_SHARE_READ | FILE_SHARE_WRITE,
				&security,
				CREATE_ALWAYS,
				FILE_ATTRIBUTE_NORMAL,
				nullptr);
			if (logHandle == INVALID_HANDLE_VALUE)
			{
				diagnostic = "Failed to create shader compiler diagnostic file";
				return false;
			}

			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESTDHANDLES;
			startup.hStdOutput = logHandle;
			startup.hStdError = logHandle;
			startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

			PROCESS_INFORMATION process{};
			std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
			mutableCommand.push_back(L'\0');

			const BOOL created = CreateProcessW(
				executable.c_str(),
				mutableCommand.data(),
				nullptr,
				nullptr,
				TRUE,
				CREATE_NO_WINDOW,
				nullptr,
				workingDirectory.c_str(),
				&startup,
				&process);
			if (!created)
			{
				CloseHandle(logHandle);
				diagnostic = "Failed to start shader compiler (Win32 error " + std::to_string(GetLastError()) + ")";
				return false;
			}

			const DWORD waitResult = WaitForSingleObject(process.hProcess, kCompileTimeoutMs);
			if (waitResult == WAIT_TIMEOUT)
			{
				TerminateProcess(process.hProcess, ERROR_TIMEOUT);
				WaitForSingleObject(process.hProcess, INFINITE);
				diagnostic = "Shader compiler timed out";
			}

			exitCode = ERROR_GEN_FAILURE;
			GetExitCodeProcess(process.hProcess, &exitCode);
			CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
			CloseHandle(logHandle);

			const std::string processOutput = ReadTextFile(logPath);
			if (!processOutput.empty())
				diagnostic = processOutput;
			return waitResult == WAIT_OBJECT_0 && exitCode == 0;
		}

		bool ReadSpirv(const std::filesystem::path& path, std::vector<std::uint32_t>& words, std::string& error)
		{
			VansReadFileLease file;
			if (const auto openError = VansOpenRead(path, file))
			{
				VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
				error = "Cannot read compiler output: " + path.u8string() + " (" + openError.Message() + ")";
				return false;
			}
			return VansReadSpirvWords(file, path, words, error, UINT64_MAX);
		}

		std::filesystem::path ResolveInclude(
			const std::filesystem::path& includingFile,
			const std::string& includeText,
			const VansShaderCompileRequest& request,
			bool& found)
		{
			const auto includePath = std::filesystem::u8path(includeText);
			const auto local = includingFile.parent_path() / includePath;
			const auto exists = [](const std::filesystem::path& path)
			{
				std::error_code ec;
				return std::filesystem::is_regular_file(path, ec);
			};
			found = true;
			if (exists(local)) return NormalizePath(local);
			const auto source = request.sourceFolder / includePath;
			if (source != local && exists(source)) return NormalizePath(source);
			for (const auto& root : request.includeRoots)
			{
				const auto candidate = root / includePath;
				if (candidate != local && candidate != source && exists(candidate))
					return NormalizePath(candidate);
			}
			found = false;
			return NormalizePath(local);
		}

		struct IncludeToken
		{
			std::size_t begin;
			std::size_t length;
			std::string path;
		};

		bool ParseIncludes(std::string_view source, std::vector<IncludeToken>& includes)
		{
			// Form preprocessing lines before stripping comments. Keep original offsets
			// for rewriting only the include operand when materializing the snapshot.
			std::string text;
			std::vector<std::size_t> offsets;
			if (source.find("\\\n") != std::string_view::npos ||
				source.find("\\\r\n") != std::string_view::npos)
			{
				for (std::size_t i = 0; i < source.size(); ++i)
				{
					if (source.substr(i, 2) == "\\\n") { ++i; continue; }
					if (source.substr(i, 3) == "\\\r\n") { i += 2; continue; }
					offsets.push_back(i);
					text.push_back(source[i]);
				}
			}
			else text.assign(source);

			bool block = false;
			bool lineComment = false;
			char quote = 0;
			for (std::size_t i = 0; i < text.size(); ++i)
			{
				const char ch = text[i];
				if (ch == '\n' || ch == '\r') { lineComment = false; quote = 0; continue; }
				if (lineComment) { text[i] = ' '; continue; }
				const char next = i + 1 < text.size() ? text[i + 1] : '\0';
				if (block)
				{
					text[i] = ' ';
					if (ch == '*' && next == '/') { text[++i] = ' '; block = false; }
				}
				else if (quote)
				{
					if (ch == quote) quote = 0;
				}
				else if (ch == '"' || ch == '\'') quote = ch;
				else if (ch == '/' && (next == '/' || next == '*'))
				{
					block = next == '*';
					lineComment = next == '/';
					text[i] = text[i + 1] = ' ';
					++i;
				}
			}

			const auto white = [](char ch) { return std::isspace(static_cast<unsigned char>(ch)) != 0; };
			const auto identifier = [](char ch)
			{
				return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
			};
			const auto original = [&](std::size_t i) { return offsets.empty() ? i : offsets[i]; };
			std::size_t lineOffset = text.compare(0, 3, "\xef\xbb\xbf") == 0 ? 3 : 0;
			while (lineOffset < text.size())
			{
				const auto lineEnd = text.find('\n', lineOffset);
				auto line = std::string_view(text).substr(lineOffset, lineEnd == std::string::npos
					? text.size() - lineOffset : lineEnd - lineOffset);
				std::size_t i = 0;
				while (i < line.size() && white(line[i])) ++i;
				if (i < line.size() && line[i] == '#')
				{
					++i;
					while (i < line.size() && white(line[i])) ++i;
					const auto directive = i;
					while (i < line.size() && identifier(line[i])) ++i;
					if (line.substr(directive, i - directive) == "include")
					{
						while (i < line.size() && white(line[i])) ++i;
						if (i == line.size() || (line[i] != '"' && line[i] != '<')) return false;
						const auto end = line.find(line[i] == '"' ? '"' : '>', i + 1);
						if (end == std::string_view::npos || end == i + 1) return false;
						const auto begin = original(lineOffset + i);
						includes.push_back({begin, original(lineOffset + end) + 1 - begin,
							std::string(line.substr(i + 1, end - i - 1))});
					}
				}
				if (lineEnd == std::string::npos) break;
				lineOffset = lineEnd + 1;
			}
			return true;
		}

		std::shared_ptr<const VansShaderCompilerExecutable> BindCompiler(bool hlsl, std::string& diagnostic)
		{
			static std::mutex mutex;
			struct Binding
			{
				std::wstring environment;
				std::wstring vulkanSdk;
				std::filesystem::path path;
				VansFileFingerprint verified;
			};
			static std::array<Binding, 2> bindings;
			std::lock_guard<std::mutex> lock(mutex);
			auto& binding = bindings[hlsl ? 1 : 0];
			auto& lastPathEnvironment = binding.environment;
			auto& compilerPath = binding.path;
			auto& verified = binding.verified;
			const wchar_t* compilerName = hlsl ? L"dxc.exe" : L"glslangValidator.exe";
			const wchar_t* environment = _wgetenv(L"PATH");
			const std::wstring_view pathEnvironment = environment ? environment : L"";
			const wchar_t* sdk = hlsl ? _wgetenv(L"VULKAN_SDK") : nullptr;
			const std::wstring_view sdkRoot = sdk ? sdk : L"";
			if (compilerPath.empty() || pathEnvironment != lastPathEnvironment || sdkRoot != binding.vulkanSdk)
			{
				// The Windows SDK's DXC can advertise -spirv without a SPIR-V backend.
				// Prefer the Vulkan SDK for HLSL even inside a Visual Studio developer shell.
				std::filesystem::path candidate;
				if (!sdkRoot.empty())
				{
					const auto bundled = std::filesystem::path(sdkRoot) / L"Bin" / compilerName;
					std::error_code ec;
					if (bundled.is_absolute() && std::filesystem::is_regular_file(bundled, ec))
						candidate = bundled;
				}
				if (candidate.empty())
				{
					std::array<wchar_t, 32768> resolved{};
					const DWORD length = SearchPathW(nullptr, compilerName, nullptr,
						static_cast<DWORD>(resolved.size()), resolved.data(), nullptr);
					if (length == 0 || length >= resolved.size())
					{
						diagnostic = hlsl ? "Cannot resolve dxc.exe" : "Cannot resolve glslangValidator.exe";
						return {};
					}
					candidate = resolved.data();
				}
				compilerPath = NormalizePath(candidate);
				lastPathEnvironment.assign(pathEnvironment);
				binding.vulkanSdk.assign(sdkRoot);
				verified = {};
			}

			auto executable = std::make_shared<VansShaderCompilerExecutable>();
			executable->path = compilerPath;
			// Exclude replacement and writes while the key is in use and the stages run.
			executable->lease = CreateFileW(compilerPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (executable->lease == INVALID_HANDLE_VALUE)
			{
				diagnostic = "Cannot open shader compiler: " + compilerPath.u8string();
				compilerPath.clear();
				return {};
			}
			VansFileFingerprint fingerprint;
			if (!ComputeFileFingerprint(compilerPath, fingerprint, &diagnostic, &verified)) return {};
			verified = fingerprint;
			executable->fingerprint = compilerPath.generic_u8string() + "|" +
				std::to_string(fingerprint.contentHash);
			return executable;
		}

		std::string SnapshotFileName(std::size_t index)
		{
			return std::to_string(index) + ".glsl";
		}

		void HashField(std::uint64_t& hash, std::string_view value)
		{
			hash = ContinueUint64LittleEndianFnv1a64(hash, value.size());
			hash = ContinueMemoryFnv1a64(hash, value.data(), value.size());
		}

	}

	bool VansShaderCompiler::ResolveProgramStages(const std::filesystem::path& folder,
		const std::vector<std::filesystem::path>& explicitFiles,
		std::vector<VansShaderStageCompileSource>& stages, std::string& error)
	{
		namespace fs = std::filesystem;
		std::map<std::string, std::vector<fs::path>> candidates;
		if (explicitFiles.empty())
		{
			std::error_code ec;
			for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
			{
				if (!it->is_regular_file(ec)) continue;
				const auto stage = SourceStage(it->path());
				if (IsSupportedStage(stage)) candidates[stage].push_back(it->path());
			}
			if (ec)
			{
				error = "Cannot enumerate shader folder '" + folder.string() + "': " + ec.message();
				return false;
			}
		}
		else
		{
			for (const auto& file : explicitFiles)
			{
				const auto stage = SourceStage(file);
				if (!IsSupportedStage(stage))
				{
					error = "Unsupported explicit shader stage '" + file.string() + "'";
					return false;
				}
				candidates[stage].push_back(file.is_relative() ? folder / file : file);
			}
		}
		if (candidates.empty())
		{
			error = "No shader stages in '" + folder.string() + "'";
			return false;
		}

		std::vector<VansShaderStageCompileSource> resolved;
		const auto folderName = (folder.has_filename() ? folder : folder.parent_path()).filename().string();
		for (const auto stage : ProgramStages)
		{
			const auto it = candidates.find(std::string(stage));
			if (it == candidates.end()) continue;
			const auto& files = it->second;
			auto selected = files.begin();
			if (files.size() > 1)
			{
				const auto canonical = [&](const fs::path& file)
				{
					const auto stem = (LowerExtension(file) == "hlsl" ? file.stem().stem() : file.stem()).string();
					return std::equal(stem.begin(), stem.end(), folderName.begin(), folderName.end(),
						[](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
				};
				if (!explicitFiles.empty() || std::count_if(files.begin(), files.end(), canonical) != 1)
				{
					error = "Ambiguous " + std::string(stage) + " shader stage in '" + folder.string() +
						"'. Register one explicit source per stage.";
					return false;
				}
				selected = std::find_if(files.begin(), files.end(), canonical);
			}
			resolved.push_back({std::string(stage), *selected, "main"});
		}
		stages = std::move(resolved);
		error.clear();
		return true;
	}

	bool VansShaderCompiler::IsShaderSourceExtension(const std::filesystem::path& path)
	{
		const std::string extension = LowerExtension(path);
		return IsSupportedStage(extension) || extension == "vshader" || extension == "glsl" || extension == "hlsl" || extension == "hlsli";
	}


	VansShaderSourceSnapshot VansShaderCompiler::CaptureSources(const VansShaderCompileRequest& request) const
	{
		VansShaderSourceSnapshot snapshot;
		snapshot.m_ProgramId = request.programId;
		snapshot.m_SourceRevision = request.sourceRevision;
		snapshot.m_ArtifactRoot = request.artifactRoot;

		constexpr auto missing = (std::numeric_limits<std::size_t>::max)();
		constexpr std::uint64_t maxSourceBytes = 64ull * 1024 * 1024;
		std::unordered_map<std::wstring, std::size_t> visited;
		std::unordered_set<std::wstring> resolved;
		std::unordered_set<std::wstring> unresolved;
		auto& dependencies = snapshot.m_Dependencies;
		const auto recordMissing = [&](const std::filesystem::path& path)
		{
			if (unresolved.emplace(PathKey(path)).second)
				dependencies.unresolvedDependencies.push_back(path);
		};

		VansShaderAuthoringAsset definition;
        if (!request.definitionPath.empty())
        {
            std::string source, error;
            const auto path = NormalizePath(request.definitionPath);
            if (!VansFileStorage::ReadAllBytes(path, source, error, 4u << 20))
            {
                recordMissing(path);
                dependencies.diagnostics.emplace_back(path.u8string() + ": " + error);
                return snapshot;
            }
            dependencies.resolvedDependencies.push_back(path);
            if (!ParseShaderSource(source, definition, error) ||
                (std::find(request.featureDefines.begin(), request.featureDefines.end(), OrdinaryLightingTarget) !=
                    request.featureDefines.end() && !CompileOrdinaryLighting(definition, error)))
            {
                dependencies.diagnostics.emplace_back(path.u8string() + ": " + error);
                return snapshot;
            }
            if (!request.publishedLayout.empty() &&
                request.publishedLayout != VansShaderAuthoringAssetStorage::EncodeLayout(definition, true))
            {
                dependencies.diagnostics.emplace_back(path.u8string() +
                    ": shader declaration or required surface inputs changed. Reload the scene to rebind its materials.");
                return snapshot;
            }
        }

        const auto capture = [&](auto&& self, const std::filesystem::path& inputPath) -> std::size_t
		{
			const auto path = NormalizePath(inputPath);
			const auto key = PathKey(path);
			const auto existing = visited.find(key);
			if (existing != visited.end()) return existing->second;

			std::string bytes, error;
			if (!VansFileStorage::ReadAllBytes(path, bytes, error, maxSourceBytes) || bytes.empty())
			{
				recordMissing(path);
				visited.emplace(key, missing);
				return missing;
			}
			if (!request.definitionPath.empty() && !definition.surface.empty() &&
                bytes.find("// @ForestSurface") != std::string::npos && !ExpandSurfaceStage(definition, bytes, error))
            {
                dependencies.diagnostics.emplace_back(request.definitionPath.u8string() + ": " + error);
                return missing;
            }
            if (!request.definitionPath.empty() && path == NormalizePath(request.definitionPath) &&
                !definition.body.empty() && definition.programs.front().kind == VansShaderProgramKind::Compute)
                bytes = definition.body.find("#version") == std::string::npos ?
                    "#version 460\n" + definition.body : definition.body;
            const auto index = snapshot.m_Files.size();
			std::vector<IncludeToken> includes;
			if (!ParseIncludes(bytes, includes))
			{
				dependencies.diagnostics.push_back("Unsupported include directive in '" + path.u8string() + "'");
				visited.emplace(key, missing);
				return missing;
			}
			visited.emplace(key, index);
			snapshot.m_Files.push_back({path, std::move(bytes), {}});
			for (const auto& include : includes)
			{
				bool found = false;
				const auto dependency = ResolveInclude(path, include.path, request, found);
				if (!found) { recordMissing(dependency); continue; }
				if (resolved.emplace(PathKey(dependency)).second)
					dependencies.resolvedDependencies.push_back(dependency);
				const auto destination = self(self, dependency);
				if (destination != missing)
					snapshot.m_Files[index].includes.push_back({include.begin, include.length, destination});
			}
			return index;
		};

		for (const auto& source : request.stages)
		{
			const auto index = capture(capture, source.sourcePath);
			if (index != missing)
				snapshot.m_Stages.push_back({source.stage.empty() ? SourceStage(source.sourcePath) :
					source.stage, source.entryPoint, index});
		}
		return snapshot;
	}

	VansShaderDependencyScanResult VansShaderCompiler::ScanDependencies(const VansShaderCompileRequest& request) const
	{
		return std::move(CaptureSources(request).m_Dependencies);
	}

	VansShaderSourceSnapshot VansShaderCompiler::CaptureInputs(const VansShaderCompileRequest& request) const
	{
		auto snapshot = CaptureSources(request);
		if (snapshot.m_ProgramId.empty() || snapshot.m_Stages.empty() ||
			snapshot.m_Stages.size() != request.stages.size() ||
			!snapshot.m_Dependencies.unresolvedDependencies.empty() ||
			!snapshot.m_Dependencies.diagnostics.empty())
		{
			if (snapshot.m_Dependencies.diagnostics.empty())
				snapshot.m_Dependencies.diagnostics.emplace_back("Shader source/dependency set is incomplete");
			return snapshot;
		}
		std::unordered_set<std::string> stageNames;
		snapshot.m_Hlsl = LowerExtension(request.stages.front().sourcePath) == "hlsl";
		for (const auto& stage : snapshot.m_Stages)
		{
			if (!IsSupportedStage(stage.name) || !stageNames.insert(stage.name).second ||
				(LowerExtension(snapshot.m_Files[stage.fileIndex].path) == "hlsl") != snapshot.m_Hlsl ||
				stage.entryPoint.empty() ||
				!std::all_of(stage.entryPoint.begin(), stage.entryPoint.end(),
					[](unsigned char c) { return std::isalnum(c) || c == '_'; }))
			{
				snapshot.m_Dependencies.diagnostics.push_back("Invalid or duplicate stage/entry point in '" +
					snapshot.m_Files[stage.fileIndex].path.u8string() + "'");
				return snapshot;
			}
		}
		std::string error;
		snapshot.m_Executable = BindCompiler(snapshot.m_Hlsl, error);
		if (!snapshot.m_Executable)
		{
			snapshot.m_Dependencies.diagnostics.push_back(std::move(error));
			return snapshot;
		}
		auto& options = snapshot.m_Options;
		options = snapshot.m_Hlsl
			? L"-spirv -fspv-target-env=vulkan1.2 -fvk-use-dx-layout -enable-16bit-types -HV 2021 -O3"
			: std::wstring(SpirvArgument) + L" " + std::wstring(TargetArguments);
        if (!request.definitionPath.empty() && snapshot.m_Stages.size() == 1 &&
            snapshot.m_Stages.front().name == "comp")
            options += L" --auto-map-bindings";
        auto defines = request.featureDefines;
        std::sort(defines.begin(), defines.end());
        defines.erase(std::unique(defines.begin(), defines.end()), defines.end());
        for (const auto& define : defines)
		{
			if (define.empty() || std::isdigit(static_cast<unsigned char>(define.front())) ||
				!std::all_of(define.begin(), define.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; }))
			{
				snapshot.m_Dependencies.diagnostics.push_back("Invalid shader feature identifier");
				return snapshot;
			}
			options += L" -D" + std::wstring(define.begin(), define.end());
		}
		snapshot.m_CompilerFingerprint = snapshot.m_Executable->fingerprint + "|" +
			std::string(options.begin(), options.end());
		std::uint64_t hash = VANS_FNV1A64_OFFSET_BASIS;
		HashField(hash, snapshot.m_CompilerFingerprint);
		for (const auto& stage : snapshot.m_Stages)
		{
			HashField(hash, stage.name);
			HashField(hash, stage.entryPoint);
			hash = ContinueUint64LittleEndianFnv1a64(hash, stage.fileIndex);
		}
		hash = ContinueUint64LittleEndianFnv1a64(hash, snapshot.m_Stages.size());
		for (const auto& file : snapshot.m_Files)
		{
			HashField(hash, file.path.generic_u8string());
			HashField(hash, file.bytes);
			hash = ContinueUint64LittleEndianFnv1a64(hash, file.includes.size());
			for (const auto& include : file.includes)
			{
				hash = ContinueUint64LittleEndianFnv1a64(hash, include.begin);
				hash = ContinueUint64LittleEndianFnv1a64(hash, include.length);
				hash = ContinueUint64LittleEndianFnv1a64(hash, include.fileIndex);
			}
		}
		std::ostringstream key;
		key << std::hex << std::setw(16) << std::setfill('0') << hash;
		snapshot.m_Fingerprint = key.str();
		return snapshot;
	}

    namespace
    {
        // 同次导入、热更或 Cook 中复用阶段。持久化和发布仍只走程序产物缓存。
        class CompiledStages
        {
            static constexpr std::size_t Budget = 32u << 20;
            std::mutex mutex;
            std::unordered_map<std::uint64_t, VansCompiledShaderStage> entries;
            std::deque<std::uint64_t> order;
            std::size_t bytes = 0;
        public:
            bool Read(std::uint64_t key, VansCompiledShaderStage& output)
            {
                std::lock_guard lock(mutex);
                const auto it = entries.find(key);
                if (it == entries.end()) return false;
                output = it->second;
                return true;
            }

            void Store(std::uint64_t key, const VansCompiledShaderStage& stage)
            {
                const auto size = stage.spirv.size() * sizeof(std::uint32_t);
                if (size > Budget) return;
                std::lock_guard lock(mutex);
                if (entries.count(key)) return;
                while (bytes + size > Budget && !order.empty())
                {
                    const auto oldest = order.front();
                    bytes -= entries.at(oldest).spirv.size() * sizeof(std::uint32_t);
                    entries.erase(oldest);
                    order.pop_front();
                }
                order.push_back(key);
                entries.emplace(key, stage);
                bytes += size;
            }
        };
    }

	VansShaderCompileResult VansShaderCompiler::Compile(const VansShaderSourceSnapshot& snapshot) const
	{
		VansShaderCompileResult result;
		result.programId = snapshot.m_ProgramId;
		result.sourceRevision = snapshot.m_SourceRevision;
		result.dependencies = snapshot.m_Dependencies;
		if (snapshot.m_Fingerprint.empty() || !snapshot.m_Executable)
		{
			result.diagnostics = result.dependencies.diagnostics;
			return result;
		}

        static CompiledStages cache;
        std::vector<std::uint64_t> keys;
        std::vector<VansCompiledShaderStage> stages(snapshot.m_Stages.size());
        bool complete = true;
        for (const auto& stage : snapshot.m_Stages)
        {
            std::uint64_t hash = VANS_FNV1A64_OFFSET_BASIS;
            HashField(hash, snapshot.m_CompilerFingerprint);
            HashField(hash, stage.name);
            HashField(hash, stage.entryPoint);
            std::unordered_set<std::size_t> seen;
            const auto visit = [&](auto&& self, std::size_t index) -> void {
                const auto& file = snapshot.m_Files[index];
                HashField(hash, file.path.generic_u8string());
                if (!seen.insert(index).second) return;
                HashField(hash, file.bytes);
                hash = ContinueUint64LittleEndianFnv1a64(hash, file.includes.size());
                for (const auto& include : file.includes)
                    self(self, include.fileIndex);
            };
            visit(visit, stage.fileIndex);
            if (!cache.Read(hash, stages[keys.size()])) complete = false;
            keys.push_back(hash);
        }
        if (complete)
        {
            result.stages = std::move(stages);
            result.success = true;
            return result;
        }

		std::error_code ec;
		const auto root = snapshot.m_ArtifactRoot.empty()
			? std::filesystem::temp_directory_path(ec) / "ForestEngine" / "ShaderHotReload"
			: snapshot.m_ArtifactRoot;
		if (ec)
		{
			result.diagnostics.emplace_back("Cannot resolve the shader temporary root: " + ec.message());
			return result;
		}
		const VansShaderScratchDirectory temporary(root / ".tmp", ec);
		if (ec)
		{
			result.diagnostics.emplace_back("Cannot create shader temporary directory: " + ec.message());
			return result;
		}
		const auto& directory = temporary.Path();
		for (std::size_t index = 0; index < snapshot.m_Files.size(); ++index)
		{
			const auto& file = snapshot.m_Files[index];
			auto bytes = file.bytes;
			for (auto include = file.includes.rbegin(); include != file.includes.rend(); ++include)
				bytes.replace(include->begin, include->length, "\"" + SnapshotFileName(include->fileIndex) + "\"");
			std::string error;
			if (!VansFileStorage::WriteAtomicBytes(directory / SnapshotFileName(index), bytes, error))
			{
				result.diagnostics.push_back("Cannot materialize shader source '" + file.path.u8string() + "': " + error);
				return result;
			}
		}

		for (std::size_t index = 0; index < snapshot.m_Stages.size(); ++index)
		{
            if (!stages[index].spirv.empty()) continue;
			const auto& stage = snapshot.m_Stages[index];
			const auto& originalPath = snapshot.m_Files[stage.fileIndex].path;

			const auto outputPath = directory / (std::to_string(index) + ".spv");
			const auto logPath = directory / (std::to_string(index) + ".log");
			const std::wstring entry(stage.entryPoint.begin(), stage.entryPoint.end());
			std::wstring command = QuoteArgument(snapshot.m_Executable->path) + L" " + snapshot.m_Options;
			if (snapshot.m_Hlsl)
			{
				const auto profile = HlslProfile(stage.name);
				command += L" -T " + profile + (profile == L"lib_6_6" ? L" -exports " : L" -E ") + entry +
					L" -Fo " + QuoteArgument(outputPath);
			}
			else command += L" -S " + std::wstring(stage.name.begin(), stage.name.end()) +
				L" -o " + QuoteArgument(outputPath);
			command += L" " + QuoteArgument(directory / SnapshotFileName(stage.fileIndex));
			if (!snapshot.m_Hlsl && stage.entryPoint != "main")
			{
				command += L" --source-entrypoint " + entry + L" -e " + entry;
			}

			DWORD exitCode = ERROR_GEN_FAILURE;
			std::string diagnostic;
			if (!RunCompilerProcess(snapshot.m_Executable->path, directory, command, logPath, exitCode, diagnostic))
			{
				result.diagnostics.push_back("Shader compile failed for " + originalPath.u8string() +
					" (exit=" + std::to_string(exitCode) + ")\n" + diagnostic);
				break;
			}
			VansCompiledShaderStage compiled;
			compiled.stage = stage.name;
			compiled.entryPoint = stage.entryPoint;
			if (!ReadSpirv(outputPath, compiled.spirv, diagnostic))
			{
				result.diagnostics.push_back(std::move(diagnostic));
				break;
			}
            cache.Store(keys[index], compiled);
            stages[index] = std::move(compiled);
		}
		result.success = result.diagnostics.empty();
        if (result.success) result.stages = std::move(stages);
		return result;
	}
}
