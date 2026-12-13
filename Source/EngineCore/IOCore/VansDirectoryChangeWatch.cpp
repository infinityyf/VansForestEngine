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
	const auto root = directory.root_path().wstring();
	// 远程通知不保证送达，保留 owner 既有的扫描检测。
	if (root.rfind(L"\\\\", 0) == 0 || GetDriveTypeW(root.c_str()) == DRIVE_REMOTE) return false;
	const auto notification = FindFirstChangeNotificationW(directory.c_str(), TRUE,
		FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SECURITY |
		FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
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

