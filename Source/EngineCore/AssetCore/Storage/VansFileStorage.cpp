#include "VansFileStorage.h"

#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansFileFingerprint.h"

#include <chrono>
#include <atomic>
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace Vans
{
namespace
{
thread_local std::vector<VansIOContext> g_IOContextStack;
std::mutex g_IOAuditMutex;
std::vector<VansIOEvent> g_IOEvents;
std::atomic<bool> g_IOCaptureEnabled{false};
bool g_IOCaptureOverflow=false;
constexpr std::size_t MaximumIOAuditEvents=16384;

std::filesystem::path MakeTemporaryPath(const std::filesystem::path& target)
{
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    auto path = target;
    path += ".tmp." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(nonce);
    return path;
}

bool WriteNewTemporaryFile(const std::filesystem::path& path, const std::string& bytes,
    bool& created, std::string& error)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        error = "Cannot create exclusive temporary file: " +
            std::error_code(static_cast<int>(GetLastError()), std::system_category()).message();
        return false;
    }

    created = true;
    DWORD failure = ERROR_SUCCESS;
    for (std::size_t offset = 0; offset < bytes.size();)
    {
        const auto count = static_cast<DWORD>((std::min)(bytes.size() - offset, std::size_t{1} << 30u));
        DWORD written = 0;
        if (!WriteFile(file, bytes.data() + offset, count, &written, nullptr))
        {
            failure = GetLastError();
            break;
        }
        if (written != count)
        {
            failure = ERROR_WRITE_FAULT;
            break;
        }
        offset += written;
    }
    if (failure == ERROR_SUCCESS && !FlushFileBuffers(file))
        failure = GetLastError();
    CloseHandle(file);
    if (failure == ERROR_SUCCESS)
        return true;
    error = "Cannot write temporary file: " +
        std::error_code(static_cast<int>(failure), std::system_category()).message();
    return false;
}
}

void VansIOAudit::Reset()
{
    std::lock_guard<std::mutex> lock(g_IOAuditMutex);
    g_IOEvents.clear();
    g_IOCaptureOverflow=false;
    g_IOCaptureEnabled.store(true,std::memory_order_release);
}

std::vector<VansIOEvent> VansIOAudit::Snapshot()
{
    std::lock_guard<std::mutex> lock(g_IOAuditMutex);
    if(g_IOCaptureOverflow) throw std::runtime_error("I/O audit capture exceeded its bounded event capacity");
    return g_IOEvents;
}

VansIOContext VansIOAudit::CurrentContext()
{
    return g_IOContextStack.empty() ? VansIOContext{} : g_IOContextStack.back();
}

void VansIOAudit::PushContext(VansIOContext context)
{
    g_IOContextStack.push_back(std::move(context));
}

void VansIOAudit::PopContext()
{
    if (!g_IOContextStack.empty())
        g_IOContextStack.pop_back();
}

void VansIOAudit::Record(
    VansIOOperation operation,
    const std::filesystem::path& path,
    bool success)
{
    if(!g_IOCaptureEnabled.load(std::memory_order_acquire)) return;
    Record(CurrentContext(), operation, path, success);
}

void VansIOAudit::Record(const VansIOContext& context, VansIOOperation operation,
    const std::filesystem::path& path, bool success)
{
    if (!g_IOCaptureEnabled.load(std::memory_order_acquire))
        return;
    VansIOEvent event;
    event.domain = context.domain;
    event.operation = operation;
    event.path = path;
    event.callerTag = context.callerTag;
    event.success = success;
    std::lock_guard<std::mutex> lock(g_IOAuditMutex);
    if(g_IOEvents.size()==MaximumIOAuditEvents) { g_IOCaptureOverflow=true; return; }
    g_IOEvents.push_back(std::move(event));
}

VansScopedIOContext::VansScopedIOContext(
    VansIODomain domain,
    std::string callerTag,
    bool allowAuthoringWrite)
{
    VansIOAudit::PushContext({ domain, std::move(callerTag), allowAuthoringWrite });
}

VansScopedIOContext::~VansScopedIOContext()
{
    VansIOAudit::PopContext();
}

bool VansFileStorage::ReadAllBytes(
    const std::filesystem::path& path,
    std::string& bytes,
    std::string& error,
    std::uint64_t maxBytes,
    VansFileReadSnapshot* snapshot)
{
    if (snapshot)
        *snapshot = {};
    VansReadFileLease file;
    if (const auto open = VansOpenRead(path, file))
    {
        if (snapshot && open.code == VansIOErrorCode::NotFound)
            snapshot->state = VansFileReadSnapshot::State::Missing;
        bytes.clear();
        error = open.Message();
        VansIOAudit::Record(VansIOOperation::Read, path, false);
        return false;
    }
    return ReadAllBytes(file, path, bytes, error, maxBytes, snapshot);
}

bool VansFileStorage::ReadAllBytes(
    const VansReadFileLease& file,
    const std::filesystem::path& path,
    std::string& bytes,
    std::string& error,
    std::uint64_t maxBytes,
    VansFileReadSnapshot* snapshot)
{
    const auto result = VansReadAll(file, bytes, maxBytes);
    error = result.Message();
    VansIOAudit::Record(VansIOOperation::Read, path, !result);
    if (snapshot)
    {
        *snapshot = {};
        if (!result)
        {
            const auto metadata = file.Metadata();
            snapshot->state = VansFileReadSnapshot::State::Present;
            snapshot->fingerprint = {metadata.size, FileWriteTimeTicks(metadata),
                ComputeMemoryFnv1a64(bytes.data(), bytes.size()), metadata};
        }
    }
    return !result;
}

bool VansFileStorage::ReadByteRange(
    const VansReadFileLease& file,
    const std::filesystem::path& path,
    std::uint64_t offset,
    void* destination,
    std::size_t size,
    std::string& error)
{
    const auto result = VansReadAt(file, offset, destination, size);
    error = result.Message();
    VansIOAudit::Record(VansIOOperation::ReadRange, path, !result);
    return !result;
}

bool VansFileStorage::StageWriteBytes(
    const std::filesystem::path& path,
    const std::string& bytes,
    VansStagedFile& stage,
    std::string& error)
{
    stage = {};
    error.clear();

    const VansIOContext context = VansIOAudit::CurrentContext();
    if (VansIsReadOnlyContent(path))
    {
        error = "Cannot write into mounted content: " + path.generic_u8string();
        VansIOAudit::Record(VansIOOperation::StageWrite, path, false);
        return false;
    }
    if (context.domain == VansIODomain::Authoring && !context.allowAuthoringWrite)
    {
        error = "Authoring write is not allowed in I/O context '" +
            context.callerTag + "'";
        VansIOAudit::Record(VansIOOperation::StageWrite, path, false);
        return false;
    }

    std::error_code ec;
    const std::filesystem::path parentPath = path.parent_path();
    if (!parentPath.empty())
        std::filesystem::create_directories(parentPath, ec);
    if (ec)
    {
        error = ec.message();
        VansIOAudit::Record(VansIOOperation::StageWrite, path, false);
        return false;
    }

    stage.targetPath = path;
    stage.temporaryPath = MakeTemporaryPath(path);
    bool created = false;
    try
    {
        if (!WriteNewTemporaryFile(stage.temporaryPath, bytes, created, error))
            throw std::runtime_error(error);

        std::string verification;
        if (VansReadAll(stage.temporaryPath, verification, bytes.size()) || verification != bytes)
            throw std::runtime_error("Temporary file verification failed");
        VansIOAudit::Record(VansIOOperation::StageWrite, path, true);
        return true;
    }
    catch (const std::exception& exception)
    {
        std::error_code ignored;
        if (created)
            std::filesystem::remove(stage.temporaryPath, ignored);
        stage = {};
        error = exception.what();
        VansIOAudit::Record(VansIOOperation::StageWrite, path, false);
        return false;
    }
}

bool VansFileStorage::WriteAtomicBytes(
    const std::filesystem::path& path,
    const std::string& bytes,
    std::string& error)
{
    VansStagedFile stage;
    if (!StageWriteBytes(path, bytes, stage, error))
        return false;

    VansStagedFileTransaction transaction;
    transaction.Add(std::move(stage));
    return transaction.Publish(error);
}
}
