#include "VansPipelineCacheService.h"

#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansUserPaths.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <unordered_map>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace VansGraphics
{
	namespace
	{
		constexpr std::array<char, 8> kCacheMagic = { 'F', 'E', 'P', 'I', 'P', 'E', 'S', '\0' };
		constexpr uint64_t kMaxPayloadSize = 256ull * 1024ull * 1024ull;
		constexpr uint64_t kFlushCreateThreshold = 8;
		constexpr auto kFlushDebounce = std::chrono::seconds(2);
		constexpr auto kFailedFlushRetryDelay = std::chrono::seconds(30);

		std::mutex g_ServiceRegistryMutex;
		std::unordered_map<VkDevice, VansPipelineCacheService*> g_ServiceRegistry;

		uint32_t CurrentBuildConfiguration()
		{
#if defined(_DEBUG)
			return 1;
#else
			return 2;
#endif
		}

		std::shared_ptr<void> OpenRegular(const std::filesystem::path& path, DWORD access, DWORD share, DWORD creation)
		{
			const HANDLE file = CreateFileW(path.c_str(), access, share, nullptr, creation,
				FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return {};
			std::shared_ptr<void> handle(file, CloseHandle);
			BY_HANDLE_FILE_INFORMATION info{};
			if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 ||
				(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
				return {};
			return handle;
		}

		std::pair<uint32_t, uint64_t> FileId(HANDLE file)
		{
			BY_HANDLE_FILE_INFORMATION info{};
			if (!file || !GetFileInformationByHandle(file, &info))
				return {};
			return {info.dwVolumeSerialNumber, (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow};
		}

		bool SafeDirectory(const std::filesystem::path& path)
		{
			for (auto part = path; !part.empty() && part != part.root_path(); part = part.parent_path())
			{
				const auto flags = GetFileAttributesW(part.c_str());
				if (flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT))
					return false;
			}
			return true;
		}
	}

	VansPipelineCacheService::ScopedAccess::ScopedAccess(VansPipelineCacheService* owner)
		: m_Owner(owner)
		, m_Lock(owner ? std::shared_lock<std::shared_mutex>(owner->m_Mutex) : std::shared_lock<std::shared_mutex>())
	{
	}

	VkPipelineCache VansPipelineCacheService::ScopedAccess::GetHandle() const
	{
		return m_Lock.owns_lock() ? m_Owner->m_Cache : VK_NULL_HANDLE;
	}

	void VansPipelineCacheService::ScopedAccess::NotifyPipelineCreated(VansPipelineCachePipelineKind kind)
	{
		if (GetHandle())
			m_Owner->MarkPipelineCreatedLocked(kind);
	}

	VansPipelineCacheService::~VansPipelineCacheService()
	{
		Shutdown();
	}

	bool VansPipelineCacheService::Initialize(VkPhysicalDevice physicalDevice, VkDevice device)
	{
		if (m_Initialized)
			return true;
		if (physicalDevice == VK_NULL_HANDLE || device == VK_NULL_HANDLE)
			return false;

		m_Device = device;

		VkPhysicalDeviceProperties properties{};
		VansGraphics::vkGetPhysicalDeviceProperties(physicalDevice, &properties);
		m_Identity.vendorId = properties.vendorID;
		m_Identity.deviceId = properties.deviceID;
		m_Identity.driverVersion = properties.driverVersion;
		std::memcpy(m_Identity.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE);
		m_Identity.buildConfiguration = CurrentBuildConfiguration();
		std::memcpy(m_Identity.magic, kCacheMagic.data(), kCacheMagic.size());
		SelectPathLocked();

		std::string bytes;
		auto payload = ReadCacheFile(bytes, m_LastDiskPayloadHash);
		if (!payload.empty() && !CreateCacheLocked(payload, m_Cache))
		{
			VANS_LOG_WARN("[PipelineCache] Driver rejected cached data; retrying with an empty cache");
			m_LastDiskPayloadHash = 0;
			payload = {};
		}
		if (payload.empty() && !CreateCacheLocked({}, m_Cache))
		{
			VANS_LOG_ERROR("[PipelineCache] Failed to create Vulkan pipeline cache");
			m_UserLease.reset();
			m_Device = VK_NULL_HANDLE;
			return false;
		}
		m_Initialized = true;
		RegisterDevice(device, this);
		if (payload.empty())
			VANS_LOG("[PipelineCache] Starting with an empty cache: " << m_CacheFilePath.u8string());
		else
			VANS_LOG("[PipelineCache] Loaded " << payload.size() << " bytes from " << m_CacheFilePath.u8string());
		return true;
	}

	void VansPipelineCacheService::Shutdown(bool deviceLost)
	{
		if (!m_Initialized)
			return;

		UnregisterDevice(m_Device, this);
		std::lock_guard lock(m_Mutex);
		if (!deviceLost)
			FlushLocked(VansPipelineCacheFlushReason::Shutdown);
		VANS_LOG("[PipelineCache] Session creates: graphics=" << m_GraphicsPipelineCreates
			<< " compute=" << m_ComputePipelineCreates
			<< " rayTracing=" << m_RayTracingPipelineCreates
			<< " total=" << m_TotalPipelineCreates);

		VansGraphics::vkDestroyPipelineCache(m_Device, m_Cache, nullptr);
		m_UserLease.reset();
		m_Cache = VK_NULL_HANDLE;
		m_Initialized = m_Dirty = false;
		m_Device = VK_NULL_HANDLE;
		m_CacheFilePath.clear();
		m_GraphicsPipelineCreates = m_ComputePipelineCreates = m_RayTracingPipelineCreates = 0;
		m_TotalPipelineCreates = m_CreatesSinceFlush = 0;
	}

	VansPipelineCacheService::ScopedAccess VansPipelineCacheService::Acquire()
	{
		return ScopedAccess(this);
	}

	VansPipelineCacheService::ScopedAccess VansPipelineCacheService::AcquireForDevice(VkDevice device)
	{
		std::lock_guard lock(g_ServiceRegistryMutex);
		const auto it = g_ServiceRegistry.find(device);
		return ScopedAccess(it == g_ServiceRegistry.end() ? nullptr : it->second);
	}

	void VansPipelineCacheService::TickPersistence()
	{
		bool shouldFlush = false;
		{
			std::lock_guard lock(m_Mutex);
			if (m_Initialized && m_Dirty)
			{
				const auto now = std::chrono::steady_clock::now();
				shouldFlush = now >= m_NextPeriodicFlushAttempt &&
					(m_CreatesSinceFlush >= kFlushCreateThreshold ||
						(now - m_LastMutation) >= kFlushDebounce);
			}
		}
		if (shouldFlush)
		{
			VANS_PROFILE_SCOPE("Vulkan::PipelineCachePeriodicFlush", Vans::ProfileCategory::VulkanSubmit);
			Flush(VansPipelineCacheFlushReason::Periodic);
		}
	}

	bool VansPipelineCacheService::Flush(VansPipelineCacheFlushReason reason)
	{
		std::lock_guard lock(m_Mutex);
		const bool succeeded = FlushLocked(reason);
		if (succeeded)
			m_NextPeriodicFlushAttempt = {};
		else if (reason == VansPipelineCacheFlushReason::Periodic)
			m_NextPeriodicFlushAttempt = std::chrono::steady_clock::now() + kFailedFlushRetryDelay;
		return succeeded;
	}

	void VansPipelineCacheService::RefreshPersistencePath()
	{
		std::lock_guard lock(m_Mutex);
		if (!m_Initialized)
			return;

		SelectPathLocked();
	}

	std::filesystem::path VansPipelineCacheService::CacheIdentity::RelativePath() const
	{
		std::ostringstream folder;
		folder << std::hex << vendorId << '-' << deviceId << '-' << driverVersion << '-' << std::setfill('0');
		for (uint8_t byte : pipelineCacheUUID)
			folder << std::setw(2) << unsigned(byte);
		return std::filesystem::path(folder.str()) / (buildConfiguration == 1 ? "debug.bin" : "release.bin");
	}

	bool VansPipelineCacheService::CacheIdentity::ReadOwned(void* file, const std::filesystem::path& path)
	{
		DWORD read = 0;
		return file && ReadFile(file, this, sizeof(*this), &read, nullptr) && read == sizeof(*this) &&
			std::memcmp(magic, kCacheMagic.data(), kCacheMagic.size()) == 0 &&
			(buildConfiguration == 1 || buildConfiguration == 2) &&
			path.parent_path().parent_path() / RelativePath() == path;
	}

	void VansPipelineCacheService::SelectPathLocked()
	{
		std::filesystem::path root;
		const auto& project = Vans::VansProjectManager::Get();
		const auto overrideRoot = _wgetenv(L"FORESTENGINE_PIPELINE_CACHE_DIR");
		const bool managed = !(overrideRoot && *overrideRoot) && project.IsProjectLoaded() &&
			Vans::VansIsReadOnlyContent(project.GetProjectRootPath());
		if (managed)
			root = Vans::LocalUserPath(project.GetConfig().UserKey() + "/Cache/Vulkan");
		else if (overrideRoot && *overrideRoot)
			root = overrideRoot;
		else
		{
			const auto& base = project.IsProjectLoaded() ? project.GetProjectRootPath() : project.GetPathResolver().GetEngineRoot();
			root = std::filesystem::path(base) / "Library" / "PipelineCache" / "Vulkan";
		}
		const auto next = root.empty() ? root : root / m_Identity.RelativePath();
		if (m_Initialized && next == m_CacheFilePath && managed == bool(m_UserLease))
			return;
		if (m_Dirty && !FlushLocked(VansPipelineCacheFlushReason::Manual))
			VANS_LOG_WARN("[PipelineCache] Failed to flush previous persistence path before switching");

		m_UserLease.reset();
		m_CacheFilePath = next;
		m_LastDiskPayloadHash = 0;
		m_DiskFileId = {};
		m_NextPeriodicFlushAttempt = {};
		std::error_code ec;
		if (!root.empty())
			std::filesystem::create_directories(next.parent_path(), ec);
		m_WriteEnabled = !root.empty() && !ec;
		if (managed && m_WriteEnabled && SafeDirectory(next.parent_path()))
			m_UserLease = OpenRegular(next.wstring() + L".lock", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_ALWAYS);
		if (managed && !m_UserLease)
			m_WriteEnabled = false;
		if (!m_WriteEnabled)
			VANS_LOG_WARN("[PipelineCache] Cache directory unavailable or unsafe: " << root.u8string());
		else if (m_Initialized && !MergeDiskCacheLocked())
			VANS_LOG_WARN("[PipelineCache] Failed to merge cache at the new persistence path");
	}

	bool VansPipelineCacheService::CreateCacheLocked(std::string_view initialData, VkPipelineCache& outCache)
	{
		VkPipelineCacheCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
		createInfo.initialDataSize = initialData.size();
		createInfo.pInitialData = initialData.empty() ? nullptr : initialData.data();
		return VansGraphics::vkCreatePipelineCache(m_Device, &createInfo, nullptr, &outCache) == VK_SUCCESS;
	}

	bool VansPipelineCacheService::QueryCacheDataSizeLocked(VkPipelineCache cache,
		size_t& outSize, std::string* failure) const
	{
		outSize = 0;
		if (cache == VK_NULL_HANDLE || m_Device == VK_NULL_HANDLE)
		{
			if (failure) *failure = "cache or device is unavailable";
			return false;
		}
		const VkResult result = VansGraphics::vkGetPipelineCacheData(m_Device, cache, &outSize, nullptr);
		if (result == VK_SUCCESS && outSize != 0 && outSize <= kMaxPayloadSize)
			return true;
		if (failure)
			*failure = "size query result=" + std::to_string(result) +
				" bytes=" + std::to_string(outSize) + " limit=" + std::to_string(kMaxPayloadSize);
		return false;
	}

	bool VansPipelineCacheService::ReadCacheDataLocked(std::string& bytes, std::string& failure) const
	{
		for (uint32_t attempt = 0; attempt < 3; ++attempt)
		{
			size_t size = 0;
			if (!QueryCacheDataSizeLocked(m_Cache, size, &failure))
				return false;
			bytes.resize(sizeof(CacheIdentity) + size);
			const VkResult result = VansGraphics::vkGetPipelineCacheData(m_Device, m_Cache, &size,
				bytes.data() + sizeof(CacheIdentity));
			if (result == VK_SUCCESS)
			{
				bytes.resize(sizeof(CacheIdentity) + size);
				return true;
			}
			failure = "data query result=" + std::to_string(result) + " bytes=" + std::to_string(size);
			if (result != VK_INCOMPLETE)
				break;
		}
		return false;
	}

	std::string_view VansPipelineCacheService::ReadCacheFile(std::string& bytes, uint64_t& hash)
	{
		hash = 0;
		if (!m_WriteEnabled || (GetFileAttributesW(m_CacheFilePath.c_str()) == INVALID_FILE_ATTRIBUTES &&
			GetLastError() == ERROR_FILE_NOT_FOUND))
			return {};
		auto file = OpenRegular(m_CacheFilePath, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
		CacheIdentity header{};
		const auto id = FileId(file.get());
		if (!header.ReadOwned(file.get(), m_CacheFilePath))
		{
			// A truncated file is repairable only if this session already verified the same file.
			if (id.second && id == m_DiskFileId)
				return {};
			m_WriteEnabled = false;
			VANS_LOG_WARN("[PipelineCache] Unrecognized or locked cache file; leaving it untouched");
			return {};
		}
		std::string error;
		if (Vans::VansFileStorage::ReadAllBytes(m_CacheFilePath, bytes, error, sizeof(header) + kMaxPayloadSize) &&
			bytes.size() >= sizeof(header) && bytes.size() - sizeof(header) == header.payloadSize)
		{
			auto payload = std::string_view(bytes).substr(sizeof(header));
			if (ValidateVulkanPayload(payload) && Vans::ComputeMemoryFnv1a64(payload.data(), payload.size()) == header.payloadHash)
			{
				hash = header.payloadHash;
				m_DiskFileId = id;
				return payload;
			}
		}
		VANS_LOG_WARN("[PipelineCache] Cache payload validation failed: " << error);
		return {};
	}

	bool VansPipelineCacheService::ValidateVulkanPayload(std::string_view payload) const
	{
		VkPipelineCacheHeaderVersionOne vk{};
		if (payload.size() < sizeof(vk))
			return false;
		std::memcpy(&vk, payload.data(), sizeof(vk));
		return vk.headerSize >= sizeof(vk) && vk.headerSize <= payload.size() &&
			vk.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
			vk.vendorID == m_Identity.vendorId && vk.deviceID == m_Identity.deviceId &&
			std::memcmp(vk.pipelineCacheUUID, m_Identity.pipelineCacheUUID, VK_UUID_SIZE) == 0;
	}

	bool VansPipelineCacheService::MergeDiskCacheLocked()
	{
		std::string bytes;
		uint64_t diskHash = 0;
		auto payload = ReadCacheFile(bytes, diskHash);
		if (payload.empty() || diskHash == m_LastDiskPayloadHash)
		{
			// 文件被移除或损坏时必须重新保存，不能命中上一次磁盘快照。
			m_LastDiskPayloadHash = diskHash;
			return true;
		}
		VkPipelineCache diskCache = VK_NULL_HANDLE;
		if (!CreateCacheLocked(payload, diskCache))
			return false;

		const VkResult result = VansGraphics::vkMergePipelineCaches(m_Device, m_Cache, 1, &diskCache);
		VansGraphics::vkDestroyPipelineCache(m_Device, diskCache, nullptr);
		if (result != VK_SUCCESS)
			return false;
		m_LastDiskPayloadHash = diskHash;
		return true;
	}

	// The writer holds the project lock. A separate shared lease protects each live device/build.
	bool VansPipelineCacheService::ReserveUserSpaceLocked(uint64_t bytes) const
	{
		constexpr uint64_t budget = 2 * (kMaxPayloadSize + sizeof(CacheIdentity));
		const auto root = m_CacheFilePath.parent_path().parent_path();
		FILETIME now{};
		GetSystemTimeAsFileTime(&now);
		const auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
		const auto cutoff = ticks(now) - 90ull * 24 * 60 * 60 * 10000000;
		std::error_code ec;
		for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
		{
			const auto& folder = it->path();
			if (!SafeDirectory(folder) || !(GetFileAttributesW(folder.c_str()) & FILE_ATTRIBUTE_DIRECTORY))
				continue;
			for (const auto name : {L"release.bin", L"debug.bin"})
			{
				const auto path = folder / name;
				if (path == m_CacheFilePath)
					continue;
				const auto flags = GetFileAttributesW(path.c_str());
				if (flags == INVALID_FILE_ATTRIBUTES || (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
					continue;

				auto lease = OpenRegular(path.wstring() + L".lock", GENERIC_READ, 0, OPEN_EXISTING);
				LARGE_INTEGER lockSize{};
				const bool inactive = lease && GetFileSizeEx(lease.get(), &lockSize) && !lockSize.QuadPart;
				auto file = inactive ? OpenRegular(path, GENERIC_READ | DELETE, 0, OPEN_EXISTING) : nullptr;
				const bool exclusive = bool(file);
				if (!file)
					file = OpenRegular(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
				if (!file)
					return false;
				CacheIdentity header{};
				if (!header.ReadOwned(file.get(), path))
					continue;
				BY_HANDLE_FILE_INFORMATION info{};
				if (!GetFileInformationByHandle(file.get(), &info))
					return false;
				const auto size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
				const bool superseded = header.vendorId == m_Identity.vendorId && header.deviceId == m_Identity.deviceId &&
					header.driverVersion != m_Identity.driverVersion;
				const bool valid = header.payloadSize >= sizeof(VkPipelineCacheHeaderVersionOne) &&
					header.payloadSize <= kMaxPayloadSize && size == sizeof(header) + header.payloadSize;
				const bool evict = superseded || !valid || bytes + size > budget || ticks(info.ftLastWriteTime) < cutoff;
				FILE_DISPOSITION_INFO remove{TRUE};
				if (!exclusive || !evict || !SetFileInformationByHandle(file.get(), FileDispositionInfo, &remove, sizeof(remove)))
					bytes += size;
			}
		}
		return !ec && bytes <= budget;
	}
	bool VansPipelineCacheService::FlushLocked(VansPipelineCacheFlushReason reason)
	{
		if (!m_Initialized || m_Cache == VK_NULL_HANDLE)
			return false;
		if (!m_Dirty)
			return true;
		if (!m_WriteEnabled)
			return false;

		std::string readFailure;
		if (reason == VansPipelineCacheFlushReason::Periodic)
		{
			// An oversized live cache cannot be persisted. Avoid reading and hashing
			// the full disk snapshot before rejecting the periodic attempt.
			size_t size = 0;
			if (!QueryCacheDataSizeLocked(m_Cache, size, &readFailure))
			{
				VANS_LOG_WARN("[PipelineCache] Cannot persist driver cache: " << readFailure);
				return false;
			}
		}

		const auto folder = m_CacheFilePath.parent_path();
		if (m_UserLease && !SafeDirectory(folder))
			return false;
		const auto lockPath = m_UserLease ? folder.parent_path() / ".write.lock" :
			std::filesystem::path(m_CacheFilePath.wstring() + L".lock");
		auto fileLock = OpenRegular(lockPath, GENERIC_READ | GENERIC_WRITE, 0, OPEN_ALWAYS);
		if (!fileLock)
		{
			VANS_LOG_WARN("[PipelineCache] Another process is writing the cache; skipping this flush");
			return false;
		}
		if (!MergeDiskCacheLocked())
			VANS_LOG_WARN("[PipelineCache] Failed to merge a newer on-disk cache; saving local data");
		if (!m_WriteEnabled)
			return false;

		std::string bytes;
		if (!ReadCacheDataLocked(bytes, readFailure))
		{
			VANS_LOG_WARN("[PipelineCache] Cannot persist driver cache: " << readFailure);
			return false;
		}
		auto payload = std::string_view(bytes).substr(sizeof(CacheIdentity));
		if (!ValidateVulkanPayload(payload))
		{
			VANS_LOG_WARN("[PipelineCache] Cannot persist driver cache: Vulkan payload header validation failed (bytes="
				<< payload.size() << ")");
			return false;
		}

		auto header = m_Identity;
		header.payloadSize = payload.size();
		header.payloadHash = Vans::ComputeMemoryFnv1a64(payload.data(), payload.size());
		// 新 VkPipeline 对象不代表驱动缓存有新内容；已有相同快照无需反复完整写盘。
		if (m_UserLease && !ReserveUserSpaceLocked(bytes.size()))
		{
			VANS_LOG_WARN("[PipelineCache] User cache budget unavailable; retaining live data in memory");
			return false;
		}
		if (header.payloadHash != m_LastDiskPayloadHash)
		{
			std::memcpy(bytes.data(), &header, sizeof(header));
			std::string writeError;
			if (!Vans::VansFileStorage::WriteAtomicBytes(m_CacheFilePath, bytes, writeError))
			{
				VANS_LOG_WARN("[PipelineCache] Atomic cache replacement failed: " << writeError);
				return false;
			}
			m_LastDiskPayloadHash = header.payloadHash;
			auto written = OpenRegular(m_CacheFilePath, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
			CacheIdentity saved{};
			m_DiskFileId = saved.ReadOwned(written.get(), m_CacheFilePath) && saved.payloadHash == header.payloadHash
				? FileId(written.get()) : decltype(m_DiskFileId){};
			VANS_LOG("[PipelineCache] Flushed " << payload.size() << " bytes ("
				<< FlushReasonName(reason) << ") to " << m_CacheFilePath.u8string());
		}
		m_Dirty = false;
		m_CreatesSinceFlush = 0;
		return true;
	}

	void VansPipelineCacheService::MarkPipelineCreatedLocked(VansPipelineCachePipelineKind kind)
	{
		std::lock_guard lock(m_StatsMutex);
		m_Dirty = true;
		++m_TotalPipelineCreates;
		++m_CreatesSinceFlush;
		switch (kind)
		{
		case VansPipelineCachePipelineKind::Graphics: ++m_GraphicsPipelineCreates; break;
		case VansPipelineCachePipelineKind::Compute: ++m_ComputePipelineCreates; break;
		case VansPipelineCachePipelineKind::RayTracing: ++m_RayTracingPipelineCreates; break;
		}
		m_LastMutation = std::chrono::steady_clock::now();
	}

	const char* VansPipelineCacheService::FlushReasonName(VansPipelineCacheFlushReason reason)
	{
		switch (reason)
		{
		case VansPipelineCacheFlushReason::Periodic: return "periodic";
		case VansPipelineCacheFlushReason::Shutdown: return "shutdown";
		case VansPipelineCacheFlushReason::Manual: return "manual";
		}
		return "unknown";
	}

	void VansPipelineCacheService::RegisterDevice(VkDevice device, VansPipelineCacheService* service)
	{
		std::lock_guard<std::mutex> lock(g_ServiceRegistryMutex);
		g_ServiceRegistry[device] = service;
	}

	void VansPipelineCacheService::UnregisterDevice(VkDevice device, VansPipelineCacheService* service)
	{
		std::lock_guard<std::mutex> lock(g_ServiceRegistryMutex);
		auto it = g_ServiceRegistry.find(device);
		if (it != g_ServiceRegistry.end() && it->second == service)
			g_ServiceRegistry.erase(it);
	}
}
