#pragma once

#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include "vulkan/vulkan.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <memory>
#include <string_view>
#include <utility>

namespace VansGraphics
{
	enum class VansPipelineCacheFlushReason
	{
		Periodic,
		Shutdown,
		Manual
	};

	enum class VansPipelineCachePipelineKind
	{
		Graphics,
		Compute,
		RayTracing
	};

	// Owns the process-local Vulkan pipeline cache for one VkDevice and persists
	// its opaque driver payload between runs. Pipeline objects borrow the handle;
	// they never own or destroy it.
	class VansPipelineCacheService
	{
	public:
		class ScopedAccess
		{
		public:
			ScopedAccess() = default;
			ScopedAccess(ScopedAccess&&) noexcept = default;
			ScopedAccess& operator=(ScopedAccess&&) noexcept = default;
			ScopedAccess(const ScopedAccess&) = delete;
			ScopedAccess& operator=(const ScopedAccess&) = delete;

			VkPipelineCache GetHandle() const;
			void NotifyPipelineCreated(VansPipelineCachePipelineKind kind);

		private:
			friend class VansPipelineCacheService;
			explicit ScopedAccess(VansPipelineCacheService* owner);

			VansPipelineCacheService* m_Owner = nullptr;
			std::shared_lock<std::shared_mutex> m_Lock;
		};

		VansPipelineCacheService() = default;
		~VansPipelineCacheService();
		VansPipelineCacheService(const VansPipelineCacheService&) = delete;
		VansPipelineCacheService& operator=(const VansPipelineCacheService&) = delete;

		bool Initialize(VkPhysicalDevice physicalDevice, VkDevice device);
		void Shutdown(bool deviceLost = false);

		ScopedAccess Acquire();
		static ScopedAccess AcquireForDevice(VkDevice device);

		void TickPersistence();
		bool Flush(VansPipelineCacheFlushReason reason);
		void RefreshPersistencePath();

		bool IsInitialized() const { return m_Initialized; }
		const std::filesystem::path& GetCacheFilePath() const { return m_CacheFilePath; }

	private:
		struct CacheIdentity
		{
			char magic[8] = {};
			uint64_t payloadSize = 0;
			uint64_t payloadHash = 0;
			uint32_t vendorId = 0;
			uint32_t deviceId = 0;
			uint32_t driverVersion = 0;
			uint32_t buildConfiguration = 0;
			uint8_t pipelineCacheUUID[VK_UUID_SIZE] = {};
			std::filesystem::path RelativePath() const;
			bool ReadOwned(void* file, const std::filesystem::path& path);
		};
		static_assert(sizeof(CacheIdentity) == 56, "Pipeline cache file header layout changed");

		bool CreateCacheLocked(std::string_view initialData, VkPipelineCache& outCache);
		bool QueryCacheDataSizeLocked(VkPipelineCache cache, size_t& outSize, std::string* failure) const;
		bool ReadCacheDataLocked(std::string& bytes, std::string& failure) const;
		std::string_view ReadCacheFile(std::string& bytes, uint64_t& hash);
		bool ValidateVulkanPayload(std::string_view payload) const;
		bool MergeDiskCacheLocked();
		void SelectPathLocked();
		bool ReserveUserSpaceLocked(uint64_t bytes) const;
		bool FlushLocked(VansPipelineCacheFlushReason reason);
		void MarkPipelineCreatedLocked(VansPipelineCachePipelineKind kind);

		static const char* FlushReasonName(VansPipelineCacheFlushReason reason);
		static void RegisterDevice(VkDevice device, VansPipelineCacheService* service);
		static void UnregisterDevice(VkDevice device, VansPipelineCacheService* service);

		// VkPipelineCache uses Vulkan's internal synchronization. Serialize snapshots and destruction.
		std::shared_mutex m_Mutex;
		std::mutex m_StatsMutex;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkPipelineCache m_Cache = VK_NULL_HANDLE;
		std::shared_ptr<void> m_UserLease;
		CacheIdentity m_Identity{};
		std::filesystem::path m_CacheFilePath;
		std::chrono::steady_clock::time_point m_LastMutation{};
		std::chrono::steady_clock::time_point m_NextPeriodicFlushAttempt{};
		uint64_t m_TotalPipelineCreates = 0;
		uint64_t m_GraphicsPipelineCreates = 0;
		uint64_t m_ComputePipelineCreates = 0;
		uint64_t m_RayTracingPipelineCreates = 0;
		uint64_t m_CreatesSinceFlush = 0;
		uint64_t m_LastDiskPayloadHash = 0;
		std::pair<uint32_t, uint64_t> m_DiskFileId{};
		bool m_Dirty = false;
		bool m_WriteEnabled = true;
		bool m_Initialized = false;
	};
}
