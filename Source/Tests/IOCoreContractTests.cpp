#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include "../EngineCore/AssetCore/VansDerivedArtifactLayout.h"
#include "../EngineCore/IOCore/VansAsyncIO.h"
#include "../EngineCore/SceneCore/VansSceneResourceLoadContext.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <Windows.h>
#include <winioctl.h>
#endif

namespace
{
using namespace Vans;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

template<typename Predicate>
void WaitUntil(Predicate ready)
{
    const auto timeout = std::chrono::steady_clock::now() + 5s;
    while (!ready())
    {
        Require(std::chrono::steady_clock::now() < timeout, "Timed out waiting for file I/O");
        std::this_thread::sleep_for(1ms);
    }
}

VansIOCompletion WaitFor(VansAsyncIO& io, const VansIOChannel& channel, VansIORequestId id)
{
    std::vector<VansIOCompletion> result;
    WaitUntil([&]
    {
        result = io.PollCompletions(channel, 1);
        return !result.empty();
    });
    Require(result.front().id.service == id.service && result.front().id.sequence == id.sequence,
        "Completion id mismatch");
    return std::move(result.front());
}

struct ScratchDirectory
{
    fs::path path = fs::temp_directory_path() / ("ForestIOCore-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScratchDirectory() { Require(fs::create_directory(path), "Cannot create I/O fixture directory"); }
    ~ScratchDirectory()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void MakeSparseFile(const fs::path& path, std::uint64_t offset)
{
#ifdef _WIN32
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(file != INVALID_HANDLE_VALUE, "Cannot create sparse fixture");
    DWORD written = 0;
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    const bool ok = DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &written, nullptr) &&
        SetFilePointerEx(file, position, nullptr, FILE_BEGIN) &&
        WriteFile(file, "L", 1, &written, nullptr) && written == 1;
    CloseHandle(file);
    Require(ok, "Cannot write sparse fixture");
#else
    std::ofstream file(path, std::ios::binary);
    file.seekp(static_cast<std::streamoff>(offset));
    file.put('L');
    Require(static_cast<bool>(file), "Cannot write sparse fixture");
#endif
}

void CheckSyncAndPublish(const fs::path& path, const std::string& original, VansReadFileLease& oldFile)
{
    std::string error;
    Require(VansFileStorage::WriteAtomicBytes(path, original, error), "Cannot publish fixture");
    Require(!VansOpenRead(path, oldFile), "Cannot open original fixture");
    Require(oldFile.Size() == original.size(), "Open-object size differs");
    Require(!VansReadAt(oldFile, oldFile.Size(), nullptr, 0), "Zero byte read at EOF failed");
    Require(VansReadAt(oldFile, UINT64_MAX, nullptr, 0).code == VansIOErrorCode::InvalidRange,
        "Overflowing offset accepted");
    Require(VansReadAt(oldFile, 0, nullptr, 1).code == VansIOErrorCode::InvalidRange,
        "Null destination accepted");
    std::string bytes = "stale";
    Require(VansReadAll(oldFile, bytes, 10).code == VansIOErrorCode::TooLarge && bytes.empty(),
        "Whole-file budget or error output violated");

    auto readRange = [&](std::size_t offset)
    {
        std::string slice(32 * 1024, '\0');
        for (int repetition = 0; repetition < 64; ++repetition)
        {
            if (VansReadAt(oldFile, offset, slice.data(), slice.size()) ||
                original.compare(offset, slice.size(), slice) != 0)
                return false;
        }
        return true;
    };
    auto first = std::async(std::launch::async, readRange, 17);
    auto second = std::async(std::launch::async, readRange, 52537);
    Require(VansFileStorage::WriteAtomicBytes(path, "new generation", error),
        "Staged publication failed with live readers");
    Require(first.get() && second.get(), "Concurrent range read crossed file generation");
    VansReadFileLease newFile;
    Require(!VansOpenRead(path, newFile) && !VansReadAll(newFile, bytes) && bytes == "new generation",
        "Replacement failed to expose new generation");
    Require(newFile.Metadata().inode != oldFile.Metadata().inode, "Opened identities did not change");
    Require(!VansReadAll(oldFile, bytes) && bytes == original, "Replacement invalidated old lease");
}

void CheckAsync(VansReadFileLease oldFile, const std::string& original, const fs::path& root,
    const fs::path& entry, const VansReadFileLease& shortFile, const VansReadFileLease& sparse,
    std::uint64_t sparseOffset)
{
    VansAsyncIO io({2, 1, 2, 2, 8 * 1024 * 1024});
    {
        const auto quota = io.CreateQuota({1, 1, 16});
        const auto a = io.CreateChannel(quota);
        const auto b = io.CreateChannel(quota);
        VansReadBufferLease source, destination;
        VansIORequestId request;
        Require(a && b && !io.AllocateBuffer(a, 12, source) &&
            !io.ReadAtAsync(a, oldFile, 0, 12, source, request), "Cannot submit a shared-quota read");
        VansIORequestId rejected;
        Require(!io.AllocateBuffer(b, 4, destination) &&
            io.ReadAtAsync(b, oldFile, 0, 4, destination, rejected).code == VansIOErrorCode::WouldBlock,
            "A second channel escaped the outstanding request quota");
        destination = {};
        auto held = WaitFor(io, a, request);
        io.CloseChannel(a);
        Require(!held.error && held.bytesRead == 12 && !io.IsChannelDrained(a) &&
            io.AllocateBuffer(b, 5, destination).code == VansIOErrorCode::WouldBlock &&
            io.AllocateBuffer(b, 17, destination).code == VansIOErrorCode::TooLarge,
            "Shared quota escaped through another channel or a harvested lease");
        held.buffer = {};
        Require(io.IsChannelDrained(a) && !io.AllocateBuffer(b, 16, destination),
            "The next channel could not reuse the released quota");
        destination = {};

        const auto c = io.CreateChannel(quota);
        Require(c && !io.OpenReadAsync(b, root / entry, request), "Cannot open a shared-quota file");
        auto opened = WaitFor(io, b, request);
        Require(!opened.error && opened.file &&
            io.OpenReadAsync(c, root / entry, rejected).code == VansIOErrorCode::WouldBlock,
            "A harvested file lease escaped the shared file quota");
        io.CloseChannel(b);
        Require(!io.IsChannelDrained(b), "The channel drained with a live file lease");
        opened.file = {};
        WaitUntil([&] { return io.IsChannelDrained(b); });
        Require(!io.OpenReadAsync(c, root / entry, request),
            "The next channel could not reuse the closed file's quota");
        io.AbandonChannel(c);
        WaitUntil([&] { return io.IsChannelDrained(c); });
        const auto d = io.CreateChannel(quota);
        Require(d && !io.OpenReadAsync(d, root / entry, request), "Abandon leaked shared quota");
        io.AbandonChannel(d);
        WaitUntil([&] { return io.IsChannelDrained(d); });
    }
    const auto first = io.CreateChannel();
    const auto second = io.CreateChannel();
    VansDirectoryMount mount;
    Require(!VansMountDirectory(root, mount), "Cannot create content mount");
    VansContentLocator locator;
    Require(mount.Locate("../outside", locator).code == VansIOErrorCode::InvalidPath,
        "Parent traversal accepted");
    Require(mount.Locate("file:stream", locator).code == VansIOErrorCode::InvalidPath,
        "Alternate stream path accepted");
    Require(!mount.Locate(entry, locator), "Cannot normalize content entry");

    VansIORequestId openId;
    Require(!io.OpenReadAsync(first, locator, openId), "Cannot enqueue mounted open");
    mount.StopAccepting();
    VansIORequestId rejected;
    Require(io.OpenReadAsync(second, locator, rejected).code == VansIOErrorCode::ShuttingDown,
        "Stopped mount accepted a new open");
    auto opened = WaitFor(io, first, openId);
    std::string bytes;
    Require(!opened.error && !VansReadAll(opened.file, bytes) && bytes == "new generation",
        "Accepted open did not survive closing the mount");

    VansDirectoryMount newMount;
    Require(!VansMountDirectory(root, newMount) && !newMount.Locate(entry, locator) &&
        !io.OpenReadAsync(first, locator, openId), "New mount could not open its entry");
    auto newOpened = WaitFor(io, first, openId);
    Require(!newOpened.error && newOpened.file.Size() == opened.file.Size(), "New mount did not publish");
    Require(io.OpenReadAsync(first, locator, rejected).code == VansIOErrorCode::WouldBlock,
        "Open handle budget exceeded");
    opened.file = {};
    newOpened.file = {};
    WaitUntil([&] { return io.Stats().openFiles == 0; });

    VansReadBufferLease buffer, other;
    Require(!io.AllocateBuffer(first, original.size(), buffer) && !io.AllocateBuffer(first, 8, other),
        "Cannot allocate async buffers");
    VansIORequestId readId;
    VansIOAudit::Reset();
    VansIOContext submitted;
    {
        VansScopedIOContext context(VansIODomain::Derived, "IOCore.Contract.Submit");
        submitted = VansIOAudit::CurrentContext();
        Require(!io.ReadAtAsync(first, oldFile, 0, original.size(), buffer, readId) && !buffer,
            "Accepted read did not acquire destination");
    }
    VansReadBufferLease parallelBuffer;
    VansIORequestId parallelId;
    constexpr std::size_t parallelOffset = 91317;
    Require(!io.AllocateBuffer(second, 32768, parallelBuffer) &&
        !io.ReadAtAsync(second, oldFile, parallelOffset, parallelBuffer.Size(),
            parallelBuffer, parallelId, VansIOPriority::High), "Cannot submit concurrent async range");
    auto parallel = WaitFor(io, second, parallelId);
    Require(!parallel.error && parallel.bytesRead == 32768 &&
        original.compare(parallelOffset, parallel.bytesRead, parallel.buffer.Data(), parallel.bytesRead) == 0,
        "Concurrent async range did not preserve the offset");
    parallel = {};
    WaitUntil([&] { return io.Stats().completed == 1; });
    Require(io.ReadAtAsync(first, oldFile, 0, 8, other, rejected).code == VansIOErrorCode::WouldBlock && other,
        "Unconsumed completion did not reserve its request slot");
    Require(!io.Cancel(readId), "Cancel replaced committed success");
    auto finished = WaitFor(io, first, readId);
    Require(!finished.error && finished.bytesRead == original.size() &&
        original.compare(0, original.size(), finished.buffer.Data(), finished.bytesRead) == 0,
        "Async and sync range bytes differ");
    {
        VansScopedIOContext context(VansIODomain::UserPreference, "IOCore.Contract.Poll");
        VansIOAudit::Record(submitted, VansIOOperation::ReadRange, root / entry, !finished.error);
    }
    const auto audit = VansIOAudit::Snapshot();
    Require(audit.size() == 1 && audit.front().success && audit.front().path == root / entry &&
        audit.front().domain == VansIODomain::Derived && audit.front().callerTag == "IOCore.Contract.Submit",
        "Async completion audit lost the submitter's context");
    Require(io.Stats().bufferBytes == original.size() + other.Size(), "Polled buffer lost its budget");
    finished = {};
    Require(io.Stats().bufferBytes == other.Size(), "Released buffer kept its budget");

    Require(!io.ReadAtAsync(first, shortFile, 0, other.Size(), other, readId), "Short read was rejected at submit");
    auto shortRead = WaitFor(io, first, readId);
    Require(shortRead.error.code == VansIOErrorCode::UnexpectedEof && shortRead.bytesRead == 2 &&
        io.Stats().shortReads != 0, "Async short read did not report early EOF");

    Require(!io.OpenReadAsync(second, root / "absent", openId),
        "Missing file should report a terminal result");
    Require(WaitFor(io, second, openId).error.code == VansIOErrorCode::NotFound,
        "Async open did not map missing file");
    Require(!io.AllocateBuffer(second, 1, buffer) &&
        !io.ReadAtAsync(second, sparse, sparseOffset, 1, buffer, readId), "Cannot submit 64-bit async offset");
    auto sparseRead = WaitFor(io, second, readId);
    Require(!sparseRead.error && sparseRead.bytesRead == 1 && sparseRead.buffer.Data()[0] == 'L',
        "Async 64-bit read offset failed");
    sparseRead = {};

    bool cancelled = false;
    for (int attempt = 0; attempt < 16 && !cancelled; ++attempt)
    {
        Require(!io.AllocateBuffer(first, original.size(), buffer), "Cannot allocate cancellation fixture buffer");
        Require(!io.ReadAtAsync(first, oldFile, 0, original.size(), buffer, readId),
            "Cannot submit cancellation fixture");
        cancelled = io.Cancel(readId);
        auto cancelResult = WaitFor(io, first, readId);
        Require(cancelResult.buffer && cancelResult.file &&
            (cancelled ? cancelResult.error.code == VansIOErrorCode::Cancelled : !cancelResult.error),
            "Cancellation race did not produce the accepted terminal result");
    }
    oldFile = {};
    Require(cancelled && io.Stats().cancellations > 0, "No accepted cancellation was observed");
    Require(io.PollCompletions(first, 2).empty(), "Cancellation published duplicate terminal results");

    other = std::move(shortRead.buffer);
    Require(!io.OpenReadAsync(first, locator, openId), "Cannot enqueue drain fixture");
    auto heldOpen = WaitFor(io, first, openId);
    Require(!heldOpen.error && heldOpen.file, "Cannot retain drain fixture file");
    Require(!io.IsChannelDrained(first), "Accepting channel reported drained");
    io.CloseChannel(first);
    Require(io.ReadAtAsync(first, shortFile, 0, 8, other, rejected).code == VansIOErrorCode::ShuttingDown,
        "Closed channel accepted a new read");
    Require(!io.IsChannelDrained(first), "Closed channel ignored outstanding leases");
    other = {};
    Require(!io.IsChannelDrained(first), "Closed channel ignored retained file");
    heldOpen = {};
    WaitUntil([&] { return io.IsChannelDrained(first); });

    const auto completedConsumer = io.CreateChannel();
    const auto pendingConsumer = io.CreateChannel();
    Require(!io.OpenReadAsync(completedConsumer, locator, openId), "Cannot enqueue abandoned completion");
    WaitUntil([&] { return io.Stats().completed == 1; });
    Require(!io.AllocateBuffer(pendingConsumer, 8, buffer) &&
        !io.ReadAtAsync(pendingConsumer, shortFile, 0, buffer.Size(), buffer, readId),
        "Cannot enqueue abandoned read");
    io.AbandonChannel(completedConsumer);
    io.AbandonChannel(pendingConsumer);
    WaitUntil([&] { return io.IsChannelDrained(completedConsumer) && io.IsChannelDrained(pendingConsumer); });
    Require(io.PollCompletions(completedConsumer, 2).empty() && io.PollCompletions(pendingConsumer, 2).empty() &&
        io.Stats().completed == 0 && io.Stats().openFiles == 0 && io.Stats().bufferBytes == 0,
        "Abandoned consumer kept a completion, request slot, or lease");

    Require(!io.AllocateBuffer(second, 8, other) &&
        !io.ReadAtAsync(second, shortFile, 0, 8, other, readId), "Cannot enqueue before shutdown");
    io.Shutdown();
    const auto drained = WaitFor(io, second, readId);
    Require(drained.error.code == VansIOErrorCode::Cancelled || drained.error.code == VansIOErrorCode::UnexpectedEof,
        "Shutdown did not return a terminal state");
    Require(io.Stats().inFlight == 0 && io.Stats().queued == 0, "Shutdown left I/O in flight");
    VansAsyncIO replacement;
    Require(!replacement.Cancel(readId), "Old request id was accepted by another service");
}
void CheckReflectionArtifactLocator(const fs::path& root)
{
    const auto scene = VansAssetGuid::FromStableName("IOCore.Contract", "scene");
    const auto partition = VansAssetGuid::FromStableName("IOCore.Contract", "partition");
    const auto probe = VansAssetGuid::FromStableName("IOCore.Contract", "probe");
    const auto project = root / "project";
    const auto package = root / "package";
    const auto location = VansDerivedArtifactLayout::ReflectionProbeAuthoringAssetSet(project / "Assets", scene, partition);
    Require(location.artifactClass == VansDerivedArtifactClass::AuthoringAssetSet &&
        location.path == project / "Assets" / "Generated" / "ReflectionProbes" / scene.ToString() / partition.ToString(),
        "Reflection partition must resolve to the authoring asset tree");
    fs::create_directories(location.path);
    fs::create_directories(package);
    const std::string manifest = "editor manifest";
    std::string error;
    Require(VansFileStorage::WriteAtomicBytes(location.path / VansDerivedArtifactLayout::ReflectionProbeManifestName,
        manifest, error), "Cannot write reflection manifest fixture");
    Require(VansFileStorage::WriteAtomicBytes(location.path / VansDerivedArtifactLayout::ReflectionProbeCubeName(probe),
        "editor cube", error), "Cannot write reflection cube fixture");

    VansDirectoryMount packageMount;
    Require(!VansMountDirectory(package, packageMount), "Cannot create package mount");
    const auto editor = VansSceneResourceLoadContext::ForEditor(project, root, {});
    const auto runtime = VansSceneResourceLoadContext::ForPackagedRuntime(packageMount, project, {});
    VansContentLocator locator;
    Require(editor.LocateReflectionProbeArtifact(scene, {}, std::nullopt, locator).code == VansIOErrorCode::InvalidPath,
        "Invalid reflection partition identity produced a locator");

    VansAsyncIO io;
    const auto channel = io.CreateChannel();
    VansIORequestId id;
    Require(!editor.LocateReflectionProbeArtifact(scene, partition, std::nullopt, locator) &&
        !io.OpenReadAsync(channel, locator, id), "Cannot enqueue editor manifest open");
    auto opened = WaitFor(io, channel, id);
    VansReadBufferLease buffer;
    Require(!opened.error && opened.file.Size() == manifest.size() &&
        !io.AllocateBuffer(channel, manifest.size(), buffer) &&
        !io.ReadAtAsync(channel, opened.file, 0, manifest.size(), buffer, id), "Cannot enqueue editor manifest read");
    const auto read = WaitFor(io, channel, id);
    Require(!read.error && std::string_view(read.buffer.Data(), read.bytesRead) == manifest,
        "Editor manifest resolved outside its project mount");
    Require(!editor.LocateReflectionProbeArtifact(scene, partition, probe, locator) &&
        !io.OpenReadAsync(channel, locator, id) && !WaitFor(io, channel, id).error,
        "Cannot open GUID-derived cube file");
    Require(!runtime.LocateReflectionProbeArtifact(scene, partition, probe, locator) &&
        !io.OpenReadAsync(channel, locator, id) && WaitFor(io, channel, id).error.code == VansIOErrorCode::NotFound,
        "Packaged reflection locator escaped its package mount");
}
}

bool RunIOCoreContractTests()
{
    try
    {
        ScratchDirectory scratch;
        const fs::path entry = fs::u8path(u8"纹理.vtex");
        std::string original(3 * 1024 * 1024 + 3, '\0');
        for (std::size_t i = 0; i < original.size(); ++i)
            original[i] = static_cast<char>((i * 113 + i / 911) % 251);
        VansReadFileLease oldFile;
        CheckSyncAndPublish(scratch.path / entry, original, oldFile);

        const fs::path shortPath = scratch.path / "truncated";
        std::string error;
        Require(VansFileStorage::WriteAtomicBytes(shortPath, "12345678", error), "Cannot create short read fixture");
        VansReadFileLease shortFile;
        Require(!VansOpenRead(shortPath, shortFile), "Cannot open short read fixture");
        fs::resize_file(shortPath, 2);
        std::array<char, 8> shortBytes{};
        Require(VansReadAt(shortFile, 0, shortBytes.data(), shortBytes.size()).code == VansIOErrorCode::UnexpectedEof,
            "Sync short read did not report early EOF");

        const fs::path emptyPath = scratch.path / "empty";
        Require(VansFileStorage::WriteAtomicBytes(emptyPath, "", error), "Cannot publish empty file");
        std::string bytes = "stale";
        Require(!VansReadAll(emptyPath, bytes, 0) && bytes.empty(), "Empty file read failed");

        const fs::path sparsePath = scratch.path / "sparse";
        constexpr std::uint64_t offset = (UINT64_C(1) << 32) + 513;
        MakeSparseFile(sparsePath, offset);
        VansReadFileLease sparse;
        char marker = 0;
        Require(!VansOpenRead(sparsePath, sparse) && sparse.Size() == offset + 1 &&
            !VansReadAt(sparse, offset, &marker, 1) && marker == 'L', "64-bit read offset failed");
        CheckAsync(std::move(oldFile), original, scratch.path, entry, shortFile, sparse, offset);
        CheckReflectionArtifactLocator(scratch.path);
        std::cout << "IOCore contract passed (including shared buffer quota)\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "IOCore contract failed: " << error.what() << '\n';
        return false;
    }
}
