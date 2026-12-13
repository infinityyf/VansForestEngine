#pragma once

#include <filesystem>

namespace Vans
{
enum class VansDirectoryChange
{
	Unchanged,
	Changed,
	Unavailable
};

// Read and rearm on the owning thread, before enumerating the changed directory.
class VansDirectoryChangeWatch final
{
public:
	VansDirectoryChangeWatch() = default;
	~VansDirectoryChangeWatch();

	VansDirectoryChangeWatch(const VansDirectoryChangeWatch&) = delete;
	VansDirectoryChangeWatch& operator=(const VansDirectoryChangeWatch&) = delete;

	bool Start(const std::filesystem::path& directory);
	VansDirectoryChange Poll();

private:
	void Stop();
	void* m_Notification = nullptr;
};
}

