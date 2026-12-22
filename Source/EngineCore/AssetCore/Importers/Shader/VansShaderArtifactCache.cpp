#include "VansShaderArtifactCache.h"
#include "VansShaderSpirvReader.h"
#include "VansShaderScratchDirectory.h"

#include "../../Storage/VansFileStorage.h"
#include "../../Storage/VansJsonFileStorage.h"
#include "../../Serialization/VansJsonDocumentCodec.h"
#include "../../../IOCore/VansReadFile.h"
#include "../../../Util/VansLog.h"
#include "../../../Util/VansFileFingerprint.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <unordered_set>
#include <unordered_map>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace Vans
{
	namespace
	{
		using json = nlohmann::json;
		constexpr std::uint64_t kMaxStageBytes = 64ull * 1024ull * 1024ull;
		constexpr std::uint64_t kMaxShaderManifestBytes = 16ull * 1024ull * 1024ull;
		std::mutex g_ArtifactWriteMutex;
		VansDirectoryMount g_CookedMount;
        struct CookedProgram
        {
            std::string key;
            std::uint64_t hash;
        };
        std::unordered_map<std::string, CookedProgram> g_CookedPrograms;

		std::filesystem::path NormalizePath(const std::filesystem::path& path)
		{
			std::error_code ec;
			std::filesystem::path normalized = std::filesystem::weakly_canonical(path, ec);
			if (ec)
			{
				ec.clear();
				normalized = std::filesystem::absolute(path, ec);
			}
			return normalized.lexically_normal();
		}

		std::string Lower(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
			{
				return static_cast<char>(std::tolower(c));
			});
			return value;
		}

		std::string SanitizeName(std::string value)
		{
			for (char& c : value)
			{
				const unsigned char byte = static_cast<unsigned char>(c);
				if (!std::isalnum(byte) && c != '_' && c != '-')
					c = '_';
			}
			return value.empty() ? "Shader" : value;
		}

		std::uint64_t HashBytes(const void* data, std::size_t size, std::uint64_t seed = VANS_FNV1A64_OFFSET_BASIS)
		{
			const auto hash = ContinueMemoryFnv1a64(seed, data, size);
			return hash == 0 ? 1 : hash;
		}

		void HashAppend(std::uint64_t& hash, const std::string& text)
		{
			hash = HashBytes(text.data(), text.size(), hash);
			const char separator = '\0';
			hash = HashBytes(&separator, 1, hash);
		}

		std::string HashToHex(std::uint64_t hash)
		{
			std::ostringstream stream;
			stream << std::hex << std::setw(16) << std::setfill('0') << hash;
			return stream.str();
		}

		bool ReadSpirv(const VansDirectoryMount& mount, const std::filesystem::path& entry,
			std::vector<std::uint32_t>& words)
		{
			VansReadFileLease file;
			const auto path = mount.Root() / entry;
			if (mount.OpenRead(entry, file))
			{
				VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
				return false;
			}
			std::string error;
			return VansReadSpirvWords(file, path, words, error, kMaxStageBytes);
		}

		bool WriteBinary(const std::filesystem::path& path, const void* data, std::size_t size)
		{
			std::string error;
			return VansFileStorage::WriteAtomicBytes(
				path,
				std::string(reinterpret_cast<const char*>(data), size),
				error);
		}

		bool ReadJsonFile(const VansDirectoryMount& mount, const std::filesystem::path& entry, json& root)
		{
			VansReadFileLease file;
			const auto path = mount.Root() / entry;
			if (mount.OpenRead(entry, file))
			{
				VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
				return false;
			}
			std::string bytes;
			std::string error;
			return VansFileStorage::ReadAllBytes(file, path, bytes, error, kMaxShaderManifestBytes) &&
				VansJsonDocumentCodec::Parse(bytes, root, error);
		}

		std::string ProgramDirectoryName(const std::string& programId)
		{
			return SanitizeName(programId) + "-" + HashToHex(HashBytes(programId.data(), programId.size()));
		}

		std::filesystem::path ProgramRoot(const std::filesystem::path& root, const std::string& programId)
		{
			return root / "Programs" / ProgramDirectoryName(programId);
		}

		bool IsArtifactPathComponent(const std::string& text)
		{
			return !text.empty() && text != "." && text != ".." &&
				text.find_first_of("/\\:") == std::string::npos;
		}

		std::uint64_t ComputeBinaryHash(const std::vector<VansCompiledShaderStage>& stages)
		{
			std::uint64_t hash = 14695981039346656037ull;
			for (const auto& stage : stages)
			{
				HashAppend(hash, stage.stage);
				HashAppend(hash, stage.entryPoint);
				if (!stage.spirv.empty())
					hash = HashBytes(stage.spirv.data(), stage.spirv.size() * sizeof(std::uint32_t), hash);
			}
			return hash == 0 ? 1 : hash;
		}

		struct FrozenShaderObject
		{
			json manifest;
			std::vector<VansCompiledShaderStage> stages;
		};

		bool ReadShaderObject(const VansDirectoryMount& mount, const std::string& programId,
			const std::string& artifactKey, FrozenShaderObject& out)
		{
			if (!mount || !IsArtifactPathComponent(artifactKey))
				return false;
			const auto object = ProgramRoot({}, programId) / "Objects" / artifactKey;
			FrozenShaderObject candidate;
			auto& manifest = candidate.manifest;
			if (!ReadJsonFile(mount, object / "manifest.json", manifest))
				return false;
			try
			{
				if (manifest.size() != 5 || !manifest.at("compiler").is_string() ||
					manifest.value("programId", std::string{}) != programId ||
					manifest.value("artifactKey", std::string{}) != artifactKey ||
					!manifest.contains("stages") || !manifest["stages"].is_array() || manifest["stages"].empty() ||
					!manifest.contains("dependencies") || !manifest["dependencies"].is_array())
					return false;
				std::unordered_set<std::string> stages, files;
				for (const auto& item : manifest["stages"])
				{
					VansCompiledShaderStage stage;
					stage.stage = item.value("stage", std::string{});
					stage.entryPoint = item.value("entryPoint", std::string{});
					const auto file = item.value("file", std::string{});
					if (stage.stage.empty() || stage.entryPoint.empty() || !stages.insert(stage.stage).second ||
						!IsArtifactPathComponent(file) || !files.insert(Lower(file)).second ||
						!ReadSpirv(mount, object / file, stage.spirv) ||
						stage.spirv.size() != item.value("wordCount", 0ull) ||
						HashBytes(stage.spirv.data(), stage.spirv.size() * sizeof(std::uint32_t)) != item.value("hash", 0ull))
						return false;
					candidate.stages.push_back(std::move(stage));
				}
				for (const auto& dependency : manifest["dependencies"])
					if (!dependency.is_string()) return false;
			}
			catch (const json::exception&)
			{
				return false;
			}
			out = std::move(candidate);
			return true;
		}

		bool ReadActivePointer(const VansDirectoryMount& mount, const std::string& programId,
			std::string& artifactKey, std::uint64_t& binaryHash)
		{
			json active;
			if (!mount || !ReadJsonFile(mount, ProgramRoot({}, programId) / "active.json", active))
				return false;
			try
			{
				artifactKey = active.value("artifactKey", std::string{});
				binaryHash = active.value("binaryHash", 0ull);
				return active.size() == 3 &&
					active.value("programId", std::string{}) == programId &&
					IsArtifactPathComponent(artifactKey) && binaryHash != 0;
			}
			catch (const json::exception&)
			{
				return false;
			}
		}

		bool PublishShaderObject(const std::filesystem::path& root, const std::string& programId,
			const std::string& artifactKey, const json& manifest,
			const std::vector<VansCompiledShaderStage>& stages, std::string& error)
		{
			const auto objects = ProgramRoot(root, programId) / "Objects";
			const auto target = objects / artifactKey;
			const auto verifyExisting = [&]()
			{
				VansDirectoryMount mount;
				FrozenShaderObject existing;
				if (VansMountDirectory(root, mount) ||
					!ReadShaderObject(mount, programId, artifactKey, existing) ||
					existing.manifest != manifest || existing.stages.size() != stages.size() ||
					!std::equal(existing.stages.begin(), existing.stages.end(), stages.begin(),
						[](const auto& a, const auto& b) { return a.spirv == b.spirv; }))
				{
					error = "Immutable shader object differs from the compiled input key: " + target.u8string();
					return false;
				}
				return true;
			};

			std::error_code ec;
			if (std::filesystem::exists(target, ec)) return verifyExisting();
			if (ec)
			{
				error = "Cannot inspect shader object: " + ec.message();
				return false;
			}
			std::filesystem::create_directories(objects, ec);
			if (ec)
			{
				error = "Cannot create shader object directory: " + ec.message();
				return false;
			}
			// The cache root keeps the private path short even inside a package
			// staging directory. File and directory publication stay on one volume.
			const VansShaderScratchDirectory temporary(root, ec);
			if (ec)
			{
				error = "Cannot stage shader object: " + ec.message();
				return false;
			}
			for (std::size_t i = 0; i < stages.size(); ++i)
			{
				const auto file = manifest["stages"][i]["file"].get<std::string>();
				const auto& spirv = stages[i].spirv;
				if (!WriteBinary(temporary.Path() / file, spirv.data(), spirv.size() * sizeof(std::uint32_t)))
				{
					error = "Cannot stage shader object file '" + file + "'";
					return false;
				}
			}
			if (!VansJsonFileStorage::WriteAtomic(temporary.Path() / "manifest.json", manifest, error))
			{
				error = "Cannot stage shader object manifest: " + error;
				return false;
			}
			if (MoveFileExW(temporary.Path().c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
			const auto systemError = GetLastError();
			// A writer that published the same key while this one staged may be reused
			// only after checking the entire published object against this result.
			if (std::filesystem::exists(target, ec)) return verifyExisting();
			error = "Cannot publish shader object '" + target.u8string() + "' (Win32 " +
				std::to_string(systemError) + ")";
			return false;
		}

#if defined(_WIN32)
		class ScopedFileLock
		{
		public:
			explicit ScopedFileLock(const std::filesystem::path& path)
			{
				m_Handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
					OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			}
			~ScopedFileLock()
			{
				if (m_Handle != INVALID_HANDLE_VALUE)
					CloseHandle(m_Handle);
			}
			bool IsLocked() const { return m_Handle != INVALID_HANDLE_VALUE; }
		private:
			HANDLE m_Handle = INVALID_HANDLE_VALUE;
		};
#endif
	}

	VansShaderArtifactCache& VansShaderArtifactCache::Get()
	{
		static VansShaderArtifactCache cache;
		return cache;
	}

	VansShaderArtifactPrepareResult VansShaderArtifactCache::Prepare(
		const VansShaderCompileRequest& request,
		bool allowFallbackToActive)
	{
		VansShaderArtifactPrepareResult prepared;
		if (!request.artifactRoot.empty())
			prepared.artifactRoot = NormalizePath(request.artifactRoot);
		prepared.compileResult.programId = request.programId;
		prepared.compileResult.sourceRevision = request.sourceRevision;
		if (prepared.artifactRoot.empty())
		{
			prepared.compileResult.diagnostics.emplace_back(
				"Shader artifact root is not configured for '" + request.programId + "'");
			return prepared;
		}
		VansDirectoryMount artifactMount;
		VansMountDirectory(prepared.artifactRoot, artifactMount);
		const auto snapshot = m_Compiler.CaptureInputs(request);
		const auto& artifactKey = snapshot.Fingerprint();
#ifdef FOREST_SHIPPING
		constexpr bool forceRecompile = false;
#else
		const bool forceRecompile = std::getenv("FORESTENGINE_SHADER_FORCE_RECOMPILE") != nullptr;
#endif

		if (!artifactKey.empty() && !forceRecompile &&
			TryLoadArtifact(request, prepared.artifactRoot, artifactMount, artifactKey, prepared))
		{
			prepared.compileResult.dependencies = snapshot.Dependencies();
			prepared.cacheHit = true;
			m_Hits.fetch_add(1, std::memory_order_relaxed);
			VANS_LOG("[ShaderArtifact] Hit '" << request.programId << "' " << artifactKey);
			return prepared;
		}

		m_Misses.fetch_add(1, std::memory_order_relaxed);
		prepared.compileResult = m_Compiler.Compile(snapshot);
		if (prepared.compileResult.success)
		{
			m_Compiles.fetch_add(1, std::memory_order_relaxed);
			std::string error;
			if (PersistImmutableArtifact(request, prepared.artifactRoot, artifactKey,
				snapshot.CompilerFingerprint(), prepared.compileResult, error))
			{
				prepared.artifactKey = artifactKey;
				prepared.binaryHash = ComputeBinaryHash(prepared.compileResult.stages);
				prepared.success = true;
				prepared.compiled = true;
				VANS_LOG("[ShaderArtifact] Compiled '" << request.programId << "' " << artifactKey);
				return prepared;
			}
			prepared.compileResult.success = false;
			prepared.compileResult.diagnostics.push_back(std::move(error));
		}
		m_CompileFailures.fetch_add(1, std::memory_order_relaxed);

		if (allowFallbackToActive)
		{
			const auto failureDiagnostics = prepared.compileResult.diagnostics;
			VansShaderArtifactPrepareResult fallback;
			if (TryLoadActive(request, prepared.artifactRoot, artifactMount, fallback))
			{
				fallback.fallbackActive = true;
				fallback.compileResult.diagnostics.insert(
					fallback.compileResult.diagnostics.end(), failureDiagnostics.begin(), failureDiagnostics.end());
				m_Hits.fetch_add(1, std::memory_order_relaxed);
				VANS_LOG_WARN("[ShaderArtifact] Using last-known-good artifact for '" << request.programId << "'");
				return fallback;
			}
		}

		return prepared;
	}

	VansShaderArtifactPrepareResult VansShaderArtifactCache::LoadCooked(const VansShaderCompileRequest& request)
	{
		VansShaderArtifactPrepareResult cooked;
        const auto found = g_CookedPrograms.find(request.programId);
        if (found != g_CookedPrograms.end() &&
            TryLoadArtifact(request, g_CookedMount.Root(), g_CookedMount, found->second.key, cooked) &&
            cooked.binaryHash == found->second.hash)
		{
			cooked.cacheHit = true;
			m_Hits.fetch_add(1, std::memory_order_relaxed);
			VANS_LOG("[ShaderArtifact] Cooked hit '" << request.programId << "'");
			return cooked;
		}
		cooked = {};
		cooked.artifactRoot = g_CookedMount.Root();
		cooked.compileResult.diagnostics.emplace_back(
			"Required cooked shader artifact is missing for '" + request.programId + "'");
		m_Misses.fetch_add(1, std::memory_order_relaxed);
		return cooked;
	}

	bool VansShaderArtifactCache::PrepareForCook(const VansShaderCompileRequest& request,
		VansShaderArtifactSelection& selection, std::string& error,
		std::vector<std::filesystem::path>* sourceInputs)
	{
		auto prepared = Prepare(request, false);
		if (!prepared.success)
		{
			error = "Failed to cook shader program '" + request.programId + "'";
			if (!prepared.compileResult.diagnostics.empty())
				error += ": " + prepared.compileResult.diagnostics.front();
			return false;
		}
		selection = prepared.Selection();
		if (sourceInputs)
		{
			*sourceInputs = std::move(prepared.compileResult.dependencies.resolvedDependencies);
			sourceInputs->reserve(sourceInputs->size() + request.stages.size());
			for (const auto& stage : request.stages)
				sourceInputs->push_back(stage.sourcePath);
		}
		return true;
	}

	bool VansShaderArtifactCache::TryLoadArtifact(
		const VansShaderCompileRequest& request,
		const std::filesystem::path& root,
		const VansDirectoryMount& mount,
		const std::string& artifactKey,
		VansShaderArtifactPrepareResult& outResult) const
	{
		FrozenShaderObject object;
		if (!ReadShaderObject(mount, request.programId, artifactKey, object))
			return false;

		VansShaderCompileResult loaded;
		loaded.programId = request.programId;
		loaded.sourceRevision = request.sourceRevision;
		loaded.stages = std::move(object.stages);
		for (const auto& dependency : object.manifest["dependencies"])
			loaded.dependencies.resolvedDependencies.emplace_back(
				std::filesystem::u8path(dependency.get<std::string>()));

		loaded.success = true;
		outResult.compileResult = std::move(loaded);
		outResult.artifactRoot = root;
		outResult.artifactKey = artifactKey;
		outResult.binaryHash = ComputeBinaryHash(outResult.compileResult.stages);
		outResult.success = true;
		return true;
	}

	bool VansShaderArtifactCache::TryLoadActive(
		const VansShaderCompileRequest& request,
		const std::filesystem::path& root,
		const VansDirectoryMount& mount,
		VansShaderArtifactPrepareResult& outResult) const
	{
		std::string artifactKey;
		std::uint64_t binaryHash = 0;
		VansShaderArtifactPrepareResult candidate;
		if (!ReadActivePointer(mount, request.programId, artifactKey, binaryHash) ||
			!TryLoadArtifact(request, root, mount, artifactKey, candidate) ||
			candidate.binaryHash != binaryHash)
			return false;
		outResult = std::move(candidate);
		return true;
	}

	bool VansShaderArtifactCache::PersistImmutableArtifact(
		const VansShaderCompileRequest& request,
		const std::filesystem::path& root,
		const std::string& artifactKey,
		const std::string& compilerFingerprint,
		const VansShaderCompileResult& compileResult,
		std::string& error) const
	{
		json manifest;
		manifest["programId"] = request.programId;
		manifest["artifactKey"] = artifactKey;
		manifest["compiler"] = compilerFingerprint;
		manifest["stages"] = json::array();
		for (std::size_t index = 0; index < compileResult.stages.size(); ++index)
		{
			const auto& stage = compileResult.stages[index];
			if (stage.spirv.empty() || stage.spirv.size() > kMaxStageBytes / sizeof(std::uint32_t))
			{
				error = "Compiled shader stage size is invalid";
				return false;
			}
			manifest["stages"].push_back({
				{ "stage", stage.stage }, { "entryPoint", stage.entryPoint },
				{ "file", std::to_string(index) + "-" + SanitizeName(stage.stage) + ".spv" },
				{ "wordCount", stage.spirv.size() },
				{ "hash", HashBytes(stage.spirv.data(), stage.spirv.size() * sizeof(std::uint32_t)) }
			});
		}
		manifest["dependencies"] = json::array();
		for (const auto& dependency : compileResult.dependencies.resolvedDependencies)
			manifest["dependencies"].push_back(dependency.generic_u8string());
		return PublishShaderObject(root, request.programId, artifactKey, manifest, compileResult.stages, error);
	}

	bool VansShaderArtifactCache::CommitActive(const VansShaderArtifactPrepareResult& prepared)
	{
		return prepared.success && CommitActive(prepared.Selection());
	}

	bool VansShaderArtifactCache::CommitActive(const VansShaderArtifactSelection& selection)
	{
		if (selection.programId.empty() || !IsArtifactPathComponent(selection.artifactKey) || !selection.binaryHash)
			return false;
		std::lock_guard<std::mutex> processLock(g_ArtifactWriteMutex);
		const std::filesystem::path programRoot = ProgramRoot(selection.artifactRoot, selection.programId);
		std::error_code ec;
		std::filesystem::create_directories(programRoot, ec);
		if (ec)
			return false;
#if defined(_WIN32)
		ScopedFileLock fileLock(programRoot / ".write.lock");
		if (!fileLock.IsLocked())
			return false;
#endif
		VansDirectoryMount mount;
		std::string key;
		uint64_t hash = 0;
		if (!VansMountDirectory(selection.artifactRoot, mount) &&
			ReadActivePointer(mount, selection.programId, key, hash) &&
			key == selection.artifactKey && hash == selection.binaryHash)
			return true;
		json active = {
			{ "programId", selection.programId },
			{ "artifactKey", selection.artifactKey },
			{ "binaryHash", selection.binaryHash }
		};
		std::string error;
		return VansJsonFileStorage::WriteAtomic(programRoot / "active.json", active, error);
	}

	bool VansShaderArtifactCache::ExportCookedArtifacts(
		const std::vector<VansShaderArtifactSelection>& programs,
		const std::filesystem::path& destinationRoot,
		std::string& error) const
	{
		error.clear();
		if (programs.empty() || destinationRoot.empty())
		{
			error = "No loaded shader programs or cooked destination was provided";
			return false;
		}

		const auto output = NormalizePath(destinationRoot);
		std::unordered_set<std::string> programIds;
		for (const auto& selection : programs)
		{
			if (selection.programId.empty() || selection.artifactRoot.empty() ||
				!IsArtifactPathComponent(selection.artifactKey) || selection.binaryHash == 0 ||
				!programIds.insert(selection.programId).second)
			{
				error = "Invalid or duplicate cooked shader selection for '" + selection.programId + "'";
				return false;
			}
			std::error_code ec;
			if (NormalizePath(selection.artifactRoot) == output ||
				std::filesystem::equivalent(selection.artifactRoot, output, ec))
			{
				error = "Cooked shader destination is the authoring cache";
				return false;
			}
		}

		json cookedManifest;
		cookedManifest["programs"] = json::array();
		std::error_code ec;
		std::filesystem::create_directories(output, ec);
		if (ec)
		{
			error = "Cannot create cooked shader destination: " + ec.message();
			return false;
		}

		for (const auto& program : programs)
		{
			VansDirectoryMount sourceMount;
			FrozenShaderObject object;
			if (VansMountDirectory(program.artifactRoot, sourceMount) ||
				!ReadShaderObject(sourceMount, program.programId, program.artifactKey, object) ||
				ComputeBinaryHash(object.stages) != program.binaryHash)
			{
				error = "Missing or invalid selected shader object for '" + program.programId + "'";
				return false;
			}
			// The compiler location and include graph are editor inputs, never runtime dependencies.
            const auto tool = object.manifest.at("compiler").get<std::string>();
            object.manifest["compiler"] = HashToHex(HashBytes(tool.data(), tool.size()));
            object.manifest["dependencies"] = json::array();
            if (!PublishShaderObject(output, program.programId, program.artifactKey,
				object.manifest, object.stages, error))
				return false;
			cookedManifest["programs"].push_back({
				{ "programId", program.programId }, { "artifactKey", program.artifactKey },
				{ "binaryHash", program.binaryHash }
			});
		}

		if (!VansJsonFileStorage::WriteAtomic(output / "cooked-shader-manifest.json", cookedManifest, error))
		{
			error = "Failed publishing cooked shader root manifest: " + error;
			return false;
		}
		return true;
	}

	VansShaderArtifactCacheStats VansShaderArtifactCache::GetStats() const
	{
		return {
			m_Hits.load(std::memory_order_relaxed),
			m_Misses.load(std::memory_order_relaxed),
			m_Compiles.load(std::memory_order_relaxed),
			m_CompileFailures.load(std::memory_order_relaxed)
		};
	}

	bool VansShaderArtifactCache::IsCookedOnlyMode()
	{
		return static_cast<bool>(g_CookedMount);
	}

    bool VansShaderArtifactCache::ConfigureCookedRuntime(const std::filesystem::path& artifactRoot)
    {
        VansDirectoryMount mount;
        json manifest;
        if (VansMountDirectory(artifactRoot, mount) ||
            !ReadJsonFile(mount, "cooked-shader-manifest.json", manifest))
            return false;
        decltype(g_CookedPrograms) programs;
        try
        {
            if (manifest.size() != 1 || !manifest.at("programs").is_array() ||
                manifest.at("programs").empty())
                return false;
            for (const auto& item : manifest.at("programs"))
            {
                const auto id = item.at("programId").get<std::string>();
                CookedProgram entry{item.at("artifactKey").get<std::string>(), item.at("binaryHash").get<std::uint64_t>()};
                if (id.empty() || !IsArtifactPathComponent(entry.key) || !entry.hash ||
                    !programs.emplace(id, std::move(entry)).second)
                    return false;
            }
        }
        catch (const json::exception&) { return false; }
        g_CookedMount = std::move(mount);
        g_CookedPrograms = std::move(programs);
        return true;
    }

	void VansShaderArtifactCache::ResetRuntimeConfiguration()
	{
		g_CookedMount.StopAccepting();
		g_CookedMount = {};
		g_CookedPrograms.clear();
	}
}
