#pragma once

#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include <string>

// Forward-declare VMA opaque handles so this header does NOT pull in
// vk_mem_alloc.h (which is large and only needed in cpp files).
struct VmaAllocator_T;
struct VmaAllocation_T;
typedef struct VmaAllocator_T*  VmaAllocator;
typedef struct VmaAllocation_T* VmaAllocation;

namespace VansGraphics
{
	class VansVKDevice;
	struct VansGpuMemorySnapshot;
	struct VansVKHeapBudget
	{
		VkDeviceSize budget = 0;
		VkDeviceSize usage = 0;
		VkDeviceSize blockBytes = 0;
		VkDeviceSize allocationBytes = 0;
	};

	// Resource usage intent. Translated to VMA flags inside the cpp.
	enum class VansMemoryUsage
	{
		GpuOnly,            // DEVICE_LOCAL only (vertex/index/SSBO/RT/depth ...)
		CpuToGpu,           // staging upload (HOST_VISIBLE, sequential write)
		GpuToCpu,           // readback (HOST_VISIBLE, random access)
		CpuOnly,            // host-only
		PersistentUpload    // HOST_VISIBLE + persistently mapped (per-frame UBO)
	};

	// Facade around AMD Vulkan Memory Allocator.
	// Owns the single VmaAllocator instance and is the only place that
	// includes vk_mem_alloc.h in the engine.
	class VansVKMemoryAllocator
	{
	public:
		static constexpr VkDeviceSize StreamingHeapReserveBytes = 128ull * 1024 * 1024;
		static VansVKMemoryAllocator& Get();

		// Lifecycle ----------------------------------------------------
		bool Initialize(VansVKDevice& device, uint32_t apiVersion, bool memoryBudgetEnabled, uint32_t blockMiB);
		void Shutdown();
		void BeginFrame();
		VansVKHeapBudget QueryLargestDeviceLocalHeap() const;
		bool IsInitialized() const { return m_Allocator != nullptr; }

		// Buffer -------------------------------------------------------
		// On success, fills outBuffer + outAllocation. If needPersistentMap
		// is true and allocation is host-visible, outPersistentPtr (when
		// non-null) receives the persistently mapped pointer.
		bool CreateBuffer(
			const VkBufferCreateInfo& bufferInfo,
			VansMemoryUsage usage,
			bool needPersistentMap,
			VkBuffer&       outBuffer,
			VmaAllocation&  outAllocation,
			void**          outPersistentPtr);

		void DestroyBuffer(VkBuffer& buffer, VmaAllocation& allocation);

		// Image --------------------------------------------------------
		bool CreateImage(
			const VkImageCreateInfo& imageInfo,
			VansMemoryUsage usage,
			bool preferDedicated,
			VkImage&       outImage,
			VmaAllocation& outAllocation,
			VkDeviceSize allocationLimit = VK_WHOLE_SIZE,
			VkDeviceSize* requiredAllocationBytes = nullptr,
			VkDeviceSize heapReserveBytes = 0,
			bool* budgetDenied = nullptr);

		void DestroyImage(VkImage& image, VmaAllocation& allocation);

		// Mapping ------------------------------------------------------
		// One-shot copy from host data into the allocation. Internally
		// flushes if memory is non-coherent. Safe to call on persistently
		// mapped allocations as well.
		bool WriteToAllocation(
			VmaAllocation allocation,
			VkDeviceSize  offset,
			VkDeviceSize  size,
			const void*   hostData);

		// Map / unmap on demand. Returns nullptr on failure.
		void* MapAllocation(VmaAllocation allocation);
		void  UnmapAllocation(VmaAllocation allocation);
		void  FlushAllocation(VmaAllocation allocation, VkDeviceSize offset, VkDeviceSize size);
		VkResult InvalidateAllocation(VmaAllocation allocation, VkDeviceSize offset, VkDeviceSize size);

		// Returns persistently mapped pointer (only valid for allocations
		// created with PersistentUpload + needPersistentMap == true).
		void* GetPersistentMappedPtr(VmaAllocation allocation) const;

		// Diagnostics --------------------------------------------------
		VkDeviceSize GetAllocationSize(VmaAllocation allocation) const;
		bool GetAllocationMemoryProperties(VmaAllocation allocation,
			uint32_t& memoryTypeIndex, VkMemoryPropertyFlags& properties) const;
		VansGpuMemorySnapshot QueryMemorySnapshot() const;
        std::string BuildDetailedAllocationMap() const;
        void RecordAllocationOrigin(VmaAllocation allocation, const char* origin);
        void SetAllocationDiagnosticName(VmaAllocation allocation,const char* name,bool overwrite = true);
		void LogMemoryStats() const;

		VmaAllocator GetNative() const { return m_Allocator; }

	private:
		VansVKMemoryAllocator() = default;
		~VansVKMemoryAllocator() = default;
		VansVKMemoryAllocator(const VansVKMemoryAllocator&) = delete;
		VansVKMemoryAllocator& operator=(const VansVKMemoryAllocator&) = delete;

	private:
		VmaAllocator  m_Allocator = nullptr;
		VansVKDevice* m_Device    = nullptr;
		uint32_t m_FrameIndex = 0;
	};
}
