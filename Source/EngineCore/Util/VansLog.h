#pragma once
// -----------------------------------------------------------------------
// VansLog  –  Lightweight engine-wide logging utility.
//
//   VANS_LOG("loaded mesh: " << name);
//   VANS_LOG_WARN("texture missing: " << path);
//   VANS_LOG_ERROR("shader compile failed: " << err);
//
// * Thread-safe
// * File output is local to the user and product. Console and events survive file errors.
// * Broadcasts entries to registered sinks such as the editor console.
// -----------------------------------------------------------------------

#include <string>
#include <cstdio>
#include <memory>
#include <filesystem>
#include <mutex>
#include <sstream>

enum class VansLogLevel
{
    Info,
    Warning,
    Error
};

enum class VansLogChannel
{
    Engine,
    Script
};

class VansLog
{
public:
    static VansLog& Get()
    {
        static VansLog instance;
        return instance;
    }

    void SetUserKey(std::string key);
    std::filesystem::path DiagnosticsDirectory();

    /// Core logging function.
    void Log(VansLogLevel level, const std::string& msg);
    void Log(VansLogChannel channel, VansLogLevel level, const std::string& msg);

private:
    VansLog() = default;
    std::string m_UserKey = "Tools";

    void OpenLog();
    size_t m_Bytes = 0;

    std::mutex  m_Mutex;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> m_File{nullptr, &std::fclose};
    bool m_Initialized = false;
};

// -----------------------------------------------------------------------
// Convenience macros  – support << streaming syntax
// -----------------------------------------------------------------------
#define VANS_LOG_TO(channel, level, ...)                         \
    do {                                                        \
        std::ostringstream _vans_oss;                           \
        _vans_oss << __VA_ARGS__;                               \
        VansLog::Get().Log(channel, level, _vans_oss.str());    \
    } while (0)

#define VANS_LOG(msg) VANS_LOG_TO(VansLogChannel::Engine, VansLogLevel::Info, msg)
#define VANS_LOG_WARN(msg) VANS_LOG_TO(VansLogChannel::Engine, VansLogLevel::Warning, msg)
#define VANS_LOG_ERROR(msg) VANS_LOG_TO(VansLogChannel::Engine, VansLogLevel::Error, msg)
#define VANS_LOG_SCRIPT(msg) VANS_LOG_TO(VansLogChannel::Script, VansLogLevel::Info, msg)
