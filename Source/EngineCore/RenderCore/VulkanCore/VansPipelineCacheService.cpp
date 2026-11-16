#include "VansPipelineCacheService.h"

#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <sstream>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace VansGraphics
{
	namespace
	{
		constexpr std::array<char, 8> kCacheMagic = { 'F', 'E', 'P', 'C', 'C', '0', '1', '\0' };
		constexpr uint32_t kCacheSchemaVersion = 1;
		constexpr uint32_t kPipelineAbiVersion = 1;
		constexpr uint64_t kMaxPayloadSize = 256ull * 1024ull * 1024ull;
		constexpr uint64_t kFlushCreateThreshold = 8;
		constexpr auto kFlushDebounce = std::chrono::seconds(2);
		constexpr auto kFailedFlushRetryDelay = std::chrono::seconds(30);

		struct CacheFileHeader
		{
			char magic[8] = {};
			uint32_t schemaVersion = 0;
			uint32_t headerSize = 0;
			uint64_t payloadSize = 0;
			uint64_t payloadHash = 0;
			uint32_t vendorId = 0;
			uint32_t deviceId = 0;
			uint32_t driverVersion = 0;
			uint32_t pipelineAbiVersion = 0;
			uint32_t buildConfiguration = 0;
			uint8_t pipelineCacheUUID[VK_UUID_SIZE] = {};
			uint8_t reserved[12] = {};
		};
		static_assert(sizeof(CacheFileHeader) == 80, "Pipeline cache file header layout changed");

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

		std::string UUIDToString(const uint8_t* uuid)
		{
			std::ostringstream stream;
			stream << std::hex << std::setfill('0');
			for (uint32_t i = 0; i < VK_UUID_SIZE; ++i)
				stream << std::setw(2) << static_cast<uint32_t>(uuid[i]);
			return stream.str();
		}

#if defined(_WIN32)
		class ScopedFileLock
		{
		public:
			explicit ScopedFileLock(const std::filesystem::path& path)
			{
				m_Handle = CreateFileW(
					path.c_str(),
					GENERIC_READ | GENERIC_WRITE,
					0,
					nullptr,
					OPEN_ALWAYS,
					FILE_ATTRIBUTE_NORMAL,
					nullptr);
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

	VansPipelineCacheService::ScopedAccess::ScopedAccess(VansPipelineCacheService* owner)
		: m_Owner(owner)
		, m_Lock(owner ? std::unique_lock<std::mutex>(owner->m_Mutex) : std::unique_lock<std::mutex>())
	{
	}

	VkPipelineCache VansPipelineCacheService::ScopedAccess::GetHandle() const
	{
		return m_Owner ? m_Owner->m_Cache : VK_NULL_HANDLE;
	}

	void VansPipelineCacheService::ScopedAccess::NotifyPipelineCreated(VansPipelineCachePipelineKind kind)
	{
		if (m_Owner)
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

		m_PhysicalDevice = physicalDevice;
		m_Device = device;
		m_NextPeriodicFlushAttempt = {};

		VkPhysicalDeviceProperties properties{};
		VansGraphics::vkGetPhysicalDeviceProperties(physicalDevice, &properties);
		m_Identity.vendorId = properties.vendorID;
		m_Identity.deviceId = properties.deviceID;
		m_Identity.driverVersion = properties.driverVersion;
		std::memcpy(m_Identity.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE);
		m_CacheFilePath = ResolveCacheFilePath(m_Identity);

		std::error_code ec;
		std::filesystem::create_directories(m_CacheFilePath.parent_path(), ec);
		if (ec)
		{
			m_WriteEnabled = false;
			VANS_LOG_WARN("[PipelineCache] Cache directory is not writable: " << m_CacheFilePath.parent_path().string());
		}

		std::vector<uint8_t> initialData;
		uint64_t initialPayloadHash = 0;
		const bool cacheFileExists = std::filesystem::is_regular_file(m_CacheFilePath, ec) && !ec;
		const bool loaded = cacheFileExists && ReadCacheFile(initialData, initialPayloadHash, true);
		if (cacheFileExists && !loaded)
			QuarantineInvalidCacheFile();

		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (!CreateCacheLocked(initialData, m_Cache))
			{
				if (!initialData.empty())
				{
					VANS_LOG_WARN("[PipelineCache] Driver rejected cached data; retrying with an empty cache");
					QuarantineInvalidCacheFile();
					initialData.clear();
				}
				if (!CreateCacheLocked(initialData, m_Cache))
				{
					VANS_LOG_ERROR("[PipelineCache] Failed to create Vulkan pipeline cache");
					m_Device = VK_NULL_HANDLE;
					m_PhysicalDevice = VK_NULL_HANDLE;
					return false;
				}
			}
			m_LastDiskPayloadHash = initialData.empty() ? 0 : initialPayloadHash;
			m_Initialized = true;
		}

		RegisterDevice(device, this);
		if (loaded)
		{
			VANS_LOG("[PipelineCache] Loaded " << initialData.size() << " bytes from " << m_CacheFilePath.string());
		}
		else
		{
			VANS_LOG("[PipelineCache] Starting with an empty cache: " << m_CacheFilePath.string());
		}
		return true;
	}

	void VansPipelineCacheService::Shutdown()
	{
		if (!m_Initialized)
			return;

		UnregisterDevice(m_Device, this);
		Flush(VansPipelineCacheFlushReason::Shutdown);
		VANS_LOG("[PipelineCache] Session creates: graphics=" << m_GraphicsPipelineCreates
			<< " compute=" << m_ComputePipelineCreates
			<< " rayTracing=" << m_RayTracingPipelineCreates
			<< " total=" << m_TotalPipelineCreates);

		std::lock_guard<std::mutex> lock(m_Mutex);
		MergeAndDestroyChildCachesLocked();
		if (m_Cache != VK_NULL_HANDLE && m_Device != VK_NULL_HANDLE)
		{
			VansGraphics::vkDestroyPipelineCache(m_Device, m_Cache, nullptr);
			m_Cache = VK_NULL_HANDLE;
		}
		m_Initialized = false;
		m_Device = VK_NULL_HANDLE;
		m_PhysicalDevice = VK_NULL_HANDLE;
	}

	VansPipelineCacheService::ScopedAccess VansPipelineCacheService::Acquire()
	{
		return ScopedAccess(m_Initialized ? this : nullptr);
	}

	VansPipelineCacheService::ScopedAccess VansPipelineCacheService::AcquireForDevice(VkDevice device)
	{
		VansPipelineCacheService* service = nullptr;
		{
			std::lock_guard<std::mutex> lock(g_ServiceRegistryMutex);
			auto it = g_ServiceRegistry.find(device);
			if (it != g_ServiceRegistry.end())
				service = it->second;
		}
		return ScopedAccess(service);
	}

	VkPipelineCache VansPipelineCacheService::GetOrCreateChildCache(const std::string& name)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (!m_Initialized || name.empty())
			return VK_NULL_HANDLE;

		auto existing = m_ChildCaches.find(name);
		if (existing != m_ChildCaches.end())
			return existing->second;

		std::vector<uint8_t> seedData;
		ReadCacheDataLocked(m_Cache, seedData);
		VkPipelineCache child = VK_NULL_HANDLE;
		if (!CreateCacheLocked(seedData, child))
		{
			seedData.clear();
			if (!CreateCacheLocked(seedData, child))
				return VK_NULL_HANDLE;
		}

		m_ChildCaches.emplace(name, child);
		VANS_LOG("[PipelineCache] Created isolated child cache '" << name << "'");
		return child;
	}

	void VansPipelineCacheService::TickPersistence()
	{
		bool shouldFlush = false;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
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
		std::lock_guard<std::mutex> lock(m_Mutex);
		const bool succeeded = FlushLocked(reason);
		if (succeeded)
			m_NextPeriodicFlushAttempt = {};
		else if (reason == VansPipelineCacheFlushReason::Periodic)
			m_NextPeriodicFlushAttempt = std::chrono::steady_clock::now() + kFailedFlushRetryDelay;
		return succeeded;
	}

	void VansPipelineCacheService::RefreshPersistencePath()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (!m_Initialized)
			return;

		const std::filesystem::path nextPath = ResolveCacheFilePath(m_Identity);
		if (nextPath == m_CacheFilePath)
			return;

		const std::filesystem::path previousPath = m_CacheFilePath;
		if (m_Dirty && !FlushLocked(VansPipelineCacheFlushReason::Manual))
		{
			VANS_LOG_WARN("[PipelineCache] Failed to flush previous persistence path before switching: "
				<< previousPath.string());
		}

		m_CacheFilePath = nextPath;
		m_LastDiskPayloadHash = 0;
		m_NextPeriodicFlushAttempt = {};
		m_WriteEnabled = true;

		std::error_code ec;
		std::filesystem::create_directories(m_CacheFilePath.parent_path(), ec);
		if (ec)
		{
			m_WriteEnabled = false;
			VANS_LOG_WARN("[PipelineCache] Cache directory is not writable: "
				<< m_CacheFilePath.parent_path().string());
		}
		else if (!MergeDiskCacheLocked())
		{
			VANS_LOG_WARN("[PipelineCache] Failed to merge cache at the new persistence path");
		}

		VANS_LOG("[PipelineCache] Persistence path switched from " << previousPath.string()
			<< " to " << m_CacheFilePath.string());
	}

	bool VansPipelineCacheService::CreateCacheLocked(const std::vector<uint8_t>& initialData, VkPipelineCache& outCache)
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

	bool VansPipelineCacheService::ReadCacheDataLocked(VkPipelineCache cache,
		std::vector<uint8_t>& outData, std::string* failure) const
	{
		outData.clear();
		VkResult lastResult = VK_SUCCESS;
		size_t lastSize = 0;
		for (uint32_t attempt = 0; attempt < 3; ++attempt)
		{
			size_t dataSize = 0;
			if (!QueryCacheDataSizeLocked(cache, dataSize, failure))
			{
				outData.clear();
				return false;
			}

			outData.resize(dataSize);
			const VkResult result = VansGraphics::vkGetPipelineCacheData(m_Device, cache, &dataSize, outData.data());
			if (result == VK_SUCCESS)
			{
				outData.resize(dataSize);
				return true;
			}
			lastResult = result;
			lastSize = dataSize;
			if (result != VK_INCOMPLETE)
				break;
		}
		outData.clear();
		if (failure)
			*failure = "data query result=" + std::to_string(lastResult) +
				" bytes=" + std::to_string(lastSize);
		return false;
	}

	bool VansPipelineCacheService::ReadCacheFile(std::vector<uint8_t>& outPayload, uint64_t& outPayloadHash, bool logFailures) const
	{
		outPayload.clear();
		outPayloadHash = 0;
		std::string bytes;
		std::string readError;
		constexpr auto maxFileBytes = sizeof(CacheFileHeader) + static_cast<size_t>(kMaxPayloadSize);
		if (!Vans::VansFileStorage::ReadAllBytes(m_CacheFilePath, bytes, readError, maxFileBytes))
		{
			if (logFailures) VANS_LOG_WARN("[PipelineCache] " << readError);
			return false;
		}

		if (bytes.size() < sizeof(CacheFileHeader))
		{
			if (logFailures) VANS_LOG_WARN("[PipelineCache] Invalid cache file size");
			return false;
		}

		CacheFileHeader header{};
		std::memcpy(&header, bytes.data(), sizeof(header));

		const bool headerValid =
			std::memcmp(header.magic, kCacheMagic.data(), kCacheMagic.size()) == 0 &&
			header.schemaVersion == kCacheSchemaVersion &&
			header.headerSize == sizeof(CacheFileHeader) &&
			header.payloadSize > 0 && header.payloadSize <= kMaxPayloadSize &&
			header.vendorId == m_Identity.vendorId &&
			header.deviceId == m_Identity.deviceId &&
			header.driverVersion == m_Identity.driverVersion &&
			header.pipelineAbiVersion == kPipelineAbiVersion &&
			header.buildConfiguration == CurrentBuildConfiguration() &&
			std::memcmp(header.pipelineCacheUUID, m_Identity.pipelineCacheUUID, VK_UUID_SIZE) == 0 &&
			static_cast<uint64_t>(bytes.size()) == sizeof(CacheFileHeader) + header.payloadSize;
		if (!headerValid)
		{
			if (logFailures) VANS_LOG_WARN("[PipelineCache] Cache identity/header validation failed");
			return false;
		}

		const auto payloadBegin = bytes.begin() + static_cast<std::ptrdiff_t>(sizeof(CacheFileHeader));
		outPayload.assign(payloadBegin, bytes.end());

		if (HashBytes(outPayload.data(), outPayload.size()) != header.payloadHash || !ValidateVulkanPayload(outPayload))
		{
			if (logFailures) VANS_LOG_WARN("[PipelineCache] Cache payload validation failed");
			outPayload.clear();
			return false;
		}
		outPayloadHash = header.payloadHash;
		return true;
	}

	bool VansPipelineCacheService::ValidateVulkanPayload(const std::vector<uint8_t>& payload) const
	{
		constexpr size_t kHeaderSize = sizeof(uint32_t) * 4 + VK_UUID_SIZE;
		if (payload.size() < kHeaderSize)
			return false;

		uint32_t headerLength = 0;
		uint32_t headerVersion = 0;
		uint32_t vendorId = 0;
		uint32_t deviceId = 0;
		std::memcpy(&headerLength, payload.data() + 0, sizeof(uint32_t));
		std::memcpy(&headerVersion, payload.data() + 4, sizeof(uint32_t));
		std::memcpy(&vendorId, payload.data() + 8, sizeof(uint32_t));
		std::memcpy(&deviceId, payload.data() + 12, sizeof(uint32_t));
		return headerLength >= kHeaderSize && headerLength <= payload.size() &&
			headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
			vendorId == m_Identity.vendorId && deviceId == m_Identity.deviceId &&
			std::memcmp(payload.data() + 16, m_Identity.pipelineCacheUUID, VK_UUID_SIZE) == 0;
	}

	bool VansPipelineCacheService::MergeDiskCacheLocked()
	{
		std::vector<uint8_t> diskData;
		uint64_t diskHash = 0;
		if (!ReadCacheFile(diskData, diskHash, false))
		{
			// 文件被移除或损坏时必须重新保存，不能命中上一次磁盘快照。
			m_LastDiskPayloadHash = 0;
			return true;
		}

		if (diskHash == m_LastDiskPayloadHash)
			return true;

		VkPipelineCache diskCache = VK_NULL_HANDLE;
		if (!CreateCacheLocked(diskData, diskCache))
			return false;

		const VkResult result = VansGraphics::vkMergePipelineCaches(m_Device, m_Cache, 1, &diskCache);
		VansGraphics::vkDestroyPipelineCache(m_Device, diskCache, nullptr);
		if (result != VK_SUCCESS)
			return false;
		m_LastDiskPayloadHash = diskHash;
		return true;
	}

	bool VansPipelineCacheService::MergeChildCachesIntoMainLocked(bool destroyChildren)
	{
		if (m_ChildCaches.empty() || m_Device == VK_NULL_HANDLE)
			return false;

		std::vector<VkPipelineCache> children;
		children.reserve(m_ChildCaches.size());
		for (const auto& pair : m_ChildCaches)
		{
			if (pair.second != VK_NULL_HANDLE)
				children.push_back(pair.second);
		}

		bool merged = false;
		if (!children.empty() && m_Cache != VK_NULL_HANDLE)
		{
			const VkResult result = VansGraphics::vkMergePipelineCaches(
				m_Device, m_Cache, static_cast<uint32_t>(children.size()), children.data());
			if (result == VK_SUCCESS)
			{
				m_Dirty = true;
				VANS_LOG("[PipelineCache] Merged " << children.size() << " child caches");
				merged = true;
			}
			else
				VANS_LOG_WARN("[PipelineCache] Failed to merge child caches. VkResult=" << result);
		}

		if (destroyChildren)
		{
			for (VkPipelineCache child : children)
				VansGraphics::vkDestroyPipelineCache(m_Device, child, nullptr);
			m_ChildCaches.clear();
		}
		return merged;
	}

	void VansPipelineCacheService::MergeAndDestroyChildCachesLocked()
	{
		MergeChildCachesIntoMainLocked(true);
	}

	bool VansPipelineCacheService::FlushLocked(VansPipelineCacheFlushReason reason)
	{
		if (!m_Initialized || m_Cache == VK_NULL_HANDLE)
			return false;
		if (reason == VansPipelineCacheFlushReason::Shutdown)
			MergeAndDestroyChildCachesLocked();
		// Child caches can still be owned by render-thread integrations during
		// periodic/manual persistence. Merging them repeatedly is both externally
		// unsynchronized and replays the same cache into the main cache. Their
		// contribution is merged exactly once at the coordinated shutdown boundary.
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

		std::error_code ec;
		std::filesystem::create_directories(m_CacheFilePath.parent_path(), ec);
		if (ec)
			return false;

#if defined(_WIN32)
		ScopedFileLock fileLock(m_CacheFilePath.wstring() + L".lock");
		if (!fileLock.IsLocked())
		{
			VANS_LOG_WARN("[PipelineCache] Another process is writing the cache; skipping this flush");
			return false;
		}
#endif

		if (!MergeDiskCacheLocked())
			VANS_LOG_WARN("[PipelineCache] Failed to merge a newer on-disk cache; saving local data");

		std::vector<uint8_t> payload;
		if (!ReadCacheDataLocked(m_Cache, payload, &readFailure))
		{
			VANS_LOG_WARN("[PipelineCache] Cannot persist driver cache: " << readFailure);
			return false;
		}
		if (!ValidateVulkanPayload(payload))
		{
			VANS_LOG_WARN("[PipelineCache] Cannot persist driver cache: Vulkan payload header validation failed (bytes="
				<< payload.size() << ")");
			return false;
		}

		CacheFileHeader header{};
		std::memcpy(header.magic, kCacheMagic.data(), kCacheMagic.size());
		header.schemaVersion = kCacheSchemaVersion;
		header.headerSize = sizeof(CacheFileHeader);
		header.payloadSize = payload.size();
		header.payloadHash = HashBytes(payload.data(), payload.size());
		// 新 VkPipeline 对象不代表驱动缓存有新内容；已有相同快照无需反复完整写盘。
		if (header.payloadHash == m_LastDiskPayloadHash)
		{
			m_Dirty = false;
			m_CreatesSinceFlush = 0;
			return true;
		}
		header.vendorId = m_Identity.vendorId;
		header.deviceId = m_Identity.deviceId;
		header.driverVersion = m_Identity.driverVersion;
		header.pipelineAbiVersion = kPipelineAbiVersion;
		header.buildConfiguration = CurrentBuildConfiguration();
		std::memcpy(header.pipelineCacheUUID, m_Identity.pipelineCacheUUID, VK_UUID_SIZE);

		std::string bytes;
		bytes.reserve(sizeof(header) + payload.size());
		bytes.append(reinterpret_cast<const char*>(&header), sizeof(header));
		bytes.append(reinterpret_cast<const char*>(payload.data()), payload.size());
		std::string writeError;
		if (!Vans::VansFileStorage::WriteAtomicBytes(m_CacheFilePath, bytes, writeError))
		{
			VANS_LOG_WARN("[PipelineCache] Atomic cache replacement failed: " << writeError);
			return false;
		}

		m_LastDiskPayloadHash = header.payloadHash;
		m_Dirty = false;
		m_CreatesSinceFlush = 0;
		VANS_LOG("[PipelineCache] Flushed " << payload.size() << " bytes ("
			<< FlushReasonName(reason) << ") to " << m_CacheFilePath.string());
		return true;
	}

	void VansPipelineCacheService::MarkPipelineCreatedLocked(VansPipelineCachePipelineKind kind)
	{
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

	void VansPipelineCacheService::QuarantineInvalidCacheFile() const
	{
		std::error_code ec;
		if (!std::filesystem::is_regular_file(m_CacheFilePath, ec) || ec)
			return;
		const auto timestamp = std::chrono::system_clock::now().time_since_epoch().count();
		const std::filesystem::path quarantinePath =
			m_CacheFilePath.string() + ".invalid-" + std::to_string(timestamp);
		std::filesystem::rename(m_CacheFilePath, quarantinePath, ec);
		if (!ec)
			VANS_LOG_WARN("[PipelineCache] Quarantined invalid cache as " << quarantinePath.string());
	}

	std::filesystem::path VansPipelineCacheService::ResolveCacheFilePath(const CacheIdentity& identity)
	{
		std::filesystem::path root;
		if (const char* overrideRoot = std::getenv("FORESTENGINE_PIPELINE_CACHE_DIR"))
		{
			root = overrideRoot;
		}
		else if (Vans::VansProjectManager::Get().IsProjectLoaded())
		{
			root = std::filesystem::path(Vans::VansProjectManager::Get().GetProjectRootPath()) /
				"Library" / "PipelineCache" / "Vulkan";
		}
		else
		{
			root = std::filesystem::path(Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot()) /
				"Library" / "PipelineCache" / "Vulkan";
		}

		std::ostringstream deviceFolder;
		deviceFolder << std::hex << identity.vendorId << '-' << identity.deviceId << '-'
			<< identity.driverVersion << '-' << UUIDToString(identity.pipelineCacheUUID);
#if defined(_DEBUG)
		const char* configuration = "debug";
#else
		const char* configuration = "release";
#endif
		return root / deviceFolder.str() /
			(std::string(configuration) + "-abi" + std::to_string(kPipelineAbiVersion) + ".bin");
	}

	uint64_t VansPipelineCacheService::HashBytes(const uint8_t* data, size_t size)
	{
		uint64_t hash = 14695981039346656037ull;
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= data[i];
			hash *= 1099511628211ull;
		}
		return hash;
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
