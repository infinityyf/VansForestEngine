#include "VansLog.h"
#include "VansLogEvents.h"
#include "../EventCore/VansEventBus.h"

#include <ctime>
#include <algorithm>
#include <iostream>
#include "VansUserPaths.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <share.h>
#endif

// -----------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------
static std::string GetTimestamp(bool includeDate = false)
{
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &now) != 0)
#else
    if (!localtime_r(&now, &local))
#endif
        return {};
    char stamp[20];
    const char* format = includeDate ? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S";
    return std::string(stamp, std::strftime(stamp, sizeof(stamp), format, &local));
}

static const char* LevelTag(VansLogLevel level)
{
    switch (level)
    {
    case VansLogLevel::Info:    return "[INFO]";
    case VansLogLevel::Warning: return "[WARN]";
    case VansLogLevel::Error:   return "[ERROR]";
    default:                    return "[???]";
    }
}

// -----------------------------------------------------------------------
// VansLog implementation
// -----------------------------------------------------------------------

void VansLog::SetUserKey(std::string key)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_UserKey == key) return;
    m_UserKey = std::move(key);
    m_File.reset();
    m_Initialized = false;
}

std::filesystem::path VansLog::DiagnosticsDirectory()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_UserKey.empty() ? std::filesystem::path{} : Vans::LocalUserPath(m_UserKey + "/Diagnostics");
}

void VansLog::OpenLog()
{
    m_Initialized = true;
    m_File.reset();
    if (m_UserKey.empty()) return;
    const auto file = Vans::LocalUserPath(m_UserKey + "/Logs/ForestEngine.log");
    if (file.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    if (error) return;
    if (std::filesystem::exists(file, error))
    {
        const auto old = Vans::LocalUserPath(m_UserKey + "/Logs/ForestEngine.previous.log");
        if (old.empty() || !std::filesystem::is_regular_file(file, error)) return;
        std::filesystem::rename(file, old, error);
        if (error) return;
    }

#ifdef _WIN32
    // Driver helpers can outlive the runtime. Keep log sharing but never pass
    // the file handle to a child process, including after log rotation.
    m_File.reset(_wfsopen(file.c_str(), L"wbN", _SH_DENYNO));
#else
    m_File.reset(std::fopen(file.c_str(), "wb"));
#endif
    if (!m_File) return;
    const std::string header = "\xEF\xBB\xBF\nForestEngine Log  " + GetTimestamp(true) + "\n\n";
    if (std::fwrite(header.data(), 1, header.size(), m_File.get()) != header.size())
    {
        m_File.reset();
        return;
    }
    m_Bytes = header.size();
}

static bool Sensitive(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : char(c);
    });
    for (const char* marker : {"authorization", "bearer ", "password", "token=", "token:", "\"token\"",
         "secret", "cookie:", "api_key", "api-key", "http://", "https://", "ws://", "wss://", "\\users\\", "/users/"})
        if (text.find(marker) != std::string::npos) return true;
    return false;
}

void VansLog::Log(VansLogLevel level, const std::string& msg)
{
    Log(VansLogChannel::Engine, level, msg);
}

void VansLog::Log(VansLogChannel channel, VansLogLevel level, const std::string& msg)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (!m_Initialized)
    {
#ifdef _WIN32
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);
#endif
        OpenLog();
    }

    const auto timestamp = GetTimestamp();
    static const std::string hidden = "[private data omitted]";
    const auto& message = m_UserKey != "Tools" && Sensitive(msg) ? hidden : msg;
    const auto line = "[" + timestamp + "] " + LevelTag(level) + " " + message;
    // Two bounded files. A failed rotation disables file I/O for this session only.
    constexpr size_t limit = 4 * 1024 * 1024;
    if (m_File && line.size() < limit - 128)
    {
        if (m_Bytes + line.size() + 1 > limit) OpenLog();
        if (m_File)
        {
            auto* file = m_File.get();
            if (std::fwrite(line.data(), 1, line.size(), file) != line.size() ||
                std::fputc('\n', file) == EOF || std::fflush(file) != 0)
                m_File.reset();
            else
                m_Bytes += line.size() + 1;
        }
    }

    // Also print to stdout for debug
    std::cout << line << std::endl;

    Vans::VansEventBus::Get().Enqueue(
        Vans::VansLogEvent{ channel, level, message, timestamp },
        Vans::VansEventLane::Diagnostics);
}
