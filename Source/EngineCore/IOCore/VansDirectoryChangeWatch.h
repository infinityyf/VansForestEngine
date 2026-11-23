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

// A non-recursive directory membership notification. Read and rearm it on
// the owning thread. A directory page can enumerate after the watch is armed.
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

