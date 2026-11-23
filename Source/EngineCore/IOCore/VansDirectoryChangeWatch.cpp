#include "VansDirectoryChangeWatch.h"

#if defined(_WIN32)
#include <Windows.h>
#endif

namespace Vans
{
VansDirectoryChangeWatch::~VansDirectoryChangeWatch()
{
	Stop();
}

void VansDirectoryChangeWatch::Stop()
{
#if defined(_WIN32)
	if (m_Notification)
		FindCloseChangeNotification(m_Notification);
#endif
	m_Notification = nullptr;
}

bool VansDirectoryChangeWatch::Start(const std::filesystem::path& directory)
{
	Stop();
#if defined(_WIN32)
	const auto notification = FindFirstChangeNotificationW(directory.c_str(), FALSE,
		FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SECURITY);
	if (notification != INVALID_HANDLE_VALUE)
		m_Notification = notification;
#else
	(void)directory;
#endif
	return m_Notification != nullptr;
}

VansDirectoryChange VansDirectoryChangeWatch::Poll()
{
#if defined(_WIN32)
	if (m_Notification)
	{
		const DWORD state = WaitForSingleObject(m_Notification, 0);
		if (state == WAIT_TIMEOUT)
			return VansDirectoryChange::Unchanged;
		if (state == WAIT_OBJECT_0 && FindNextChangeNotification(m_Notification))
			return VansDirectoryChange::Changed;
		Stop();
	}
#endif
	return VansDirectoryChange::Unavailable;
}
}

