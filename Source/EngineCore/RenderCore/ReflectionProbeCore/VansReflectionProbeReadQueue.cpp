#include "VansReflectionProbeReadQueue.h"
#include "VansReflectionProbePartitionStorage.h"

#include <algorithm>
#include <deque>
#include <map>
#include <optional>

namespace VansGraphics
{
    namespace
    {
        using Vans::VansAssetGuid;
        using Vans::VansIOErrorCode;
        using Vans::VansIOPriority;
        using ReadStatus = VansReflectionProbeReadStatus;

        struct FileRead
        {
            Vans::VansIORequestId pending;
            Vans::VansReadFileLease file;
            size_t bytes = 0;
        };

        struct CubeRequest
        {
            uint64_t id;
            VansAssetGuid probe;
            VansIOPriority priority;
            FileRead read;
        };

        struct Partition
        {
            Vans::VansIOChannel channel;
            size_t outstanding = 0;
            bool closed = false;
            FileRead manifestRead;
            VansReflectionProbePartitionManifest manifest;
            std::map<VansAssetGuid, Vans::VansSceneReflectionProbeDescConfig> configured;
            std::vector<CubeRequest> requests;
            std::optional<ReadStatus> failure;
            std::string error;
        };

        bool Matches(const FileRead& read, const Vans::VansIOCompletion& completion)
        {
            return read.pending.sequence == completion.id.sequence && read.pending.service == completion.id.service;
        }

        ReadStatus FileFailure(VansIOErrorCode code)
        {
            if (code == VansIOErrorCode::NotFound) return ReadStatus::Missing;
            if (code == VansIOErrorCode::UnexpectedEof || code == VansIOErrorCode::InvalidRange ||
                code == VansIOErrorCode::InvalidPath || code == VansIOErrorCode::TooLarge)
                return ReadStatus::Corrupt;
            return ReadStatus::IOError;
        }
    }

    struct VansReflectionProbeReadQueue::State
    {
        Vans::VansAsyncIO& io;
        Vans::VansIOQuota quota;
        Vans::VansDirectoryMount mount;
        VansAssetGuid scene;
        std::map<VansAssetGuid, Partition> partitions;
        std::deque<VansReflectionProbeReadResult> ready;
        size_t admitted = 0;
        bool closed = false;

        State(Vans::VansAsyncIO& service, Vans::VansDirectoryMount source, VansAssetGuid sceneId)
            : io(service), quota(io.CreateQuota({MaximumRequests, MaximumOpenFiles, MaximumReadBytes})),
              mount(std::move(source)), scene(sceneId) {}

        void StopRead(FileRead& read)
        {
            if (read.pending.sequence) io.Cancel(read.pending);
            read = {};
        }

        void Fail(Partition& partition, VansAssetGuid id, ReadStatus status, std::string reason)
        {
            partition.failure = status;
            partition.error = std::move(reason);
            StopRead(partition.manifestRead);
            for (auto& result : ready)
            {
                if (result.partition != id) continue;
                result.status = status;
                result.error = partition.error;
                result.cube = {};
                result.buffer = {};
            }
            for (auto& request : partition.requests)
            {
                StopRead(request.read);
                VansReflectionProbeReadResult result;
                result.request = request.id;
                result.partition = id;
                result.probe = request.probe;
                result.status = status;
                result.error = partition.error;
                ready.push_back(std::move(result));
            }
            partition.requests.clear();
            partition.manifest = {};
        }

        // 文件长度取自正在读取的同一文件 lease。打开和分配的饱和可在下一次内容 tick 重试。
        Vans::VansIOError AdvanceFile(Partition& partition, VansAssetGuid id, VansAssetGuid probe,
            FileRead& read, size_t maximum, VansIOPriority priority)
        {
            if (read.pending.sequence) return {};
            Vans::VansIOError error;
            if (!read.file)
            {
                Vans::VansContentLocator locator;
                error = VansReflectionProbePartitionStorage::Locate(mount, scene, id, probe, locator);
                if (!error) error = io.OpenReadAsync(partition.channel, locator, read.pending, priority);
            }
            else
            {
                const uint64_t fileSize = read.file.Size();
                if (fileSize == 0 || fileSize > maximum || (probe.IsValid() && fileSize != maximum))
                    return {VansIOErrorCode::InvalidRange};
                read.bytes = static_cast<size_t>(fileSize);
                Vans::VansReadBufferLease buffer;
                error = io.AllocateBuffer(partition.channel, read.bytes, buffer);
                if (!error) error = io.ReadAtAsync(partition.channel, read.file, 0, read.bytes,
                    buffer, read.pending, priority);
                if (!error) read.file = {};
            }
            if (!error) ++partition.outstanding;
            if (error.code == VansIOErrorCode::WouldBlock) return {};
            return error;
        }

        bool ConsumeFile(Partition& partition, VansAssetGuid id, FileRead& read,
            Vans::VansIOCompletion& completion)
        {
            read.pending = {};
            if (completion.error.code == VansIOErrorCode::WouldBlock) return false;
            if (completion.error)
            {
                Fail(partition, id, FileFailure(completion.error.code), completion.error.Message());
                return false;
            }
            if (!completion.buffer && completion.file)
            {
                read.file = std::move(completion.file);
                return false;
            }
            if (!completion.buffer || read.bytes != completion.bytesRead || read.bytes != completion.buffer.Size())
            {
                Fail(partition, id, ReadStatus::Corrupt, "Reflection read returned an incomplete byte range");
                return false;
            }
            completion.file = {};
            return true;
        }

        void ConsumeManifest(Partition& partition, VansAssetGuid id, Vans::VansIOCompletion& completion)
        {
            if (!ConsumeFile(partition, id, partition.manifestRead, completion)) return;
            std::string reason;
            const std::string_view bytes(completion.buffer.Data(), completion.bytesRead);
            if (!VansReflectionProbePartitionManifest::Decode(bytes, scene, id, partition.manifest, reason))
            {
                Fail(partition, id, ReadStatus::Corrupt, std::move(reason));
                return;
            }
            for (const auto& item : partition.configured)
            {
                if (partition.manifest.FindMatchingCapture(item.second)) continue;
                Fail(partition, id, ReadStatus::ConfigMismatch, "Capture mismatch for " + item.first.ToString());
                return;
            }
        }

        void ConsumeCube(Partition& partition, VansAssetGuid id,
            std::vector<CubeRequest>::iterator request, Vans::VansIOCompletion& completion)
        {
            if (!ConsumeFile(partition, id, request->read, completion)) return;
            const auto* entry = partition.manifest.FindMatchingCapture(partition.configured.at(request->probe));
            std::string reason;
            VansReflectionProbeCacheView cube;
            const std::string_view bytes(completion.buffer.Data(), completion.bytesRead);
            if (!VansReflectionProbePartitionManifest::InspectCube(*entry, bytes, cube, reason))
            {
                Fail(partition, id, ReadStatus::Corrupt, request->probe.ToString() + ": " + reason);
                return;
            }
            VansReflectionProbeReadResult result;
            result.request = request->id;
            result.partition = id;
            result.probe = request->probe;
            result.status = ReadStatus::Ready;
            result.buffer = std::move(completion.buffer);
            result.cube = std::move(cube);
            ready.push_back(std::move(result));
            partition.requests.erase(request);
        }

        void Harvest(Partition& partition, VansAssetGuid id)
        {
            if (!partition.outstanding) return;
            for (auto& completion : io.PollCompletions(partition.channel, MaximumRequests))
            {
                --partition.outstanding;
                if (partition.closed || partition.failure) continue;
                if (Matches(partition.manifestRead, completion))
                {
                    ConsumeManifest(partition, id, completion);
                    continue;
                }
                const auto request = std::find_if(partition.requests.begin(), partition.requests.end(),
                    [&](const CubeRequest& item) { return Matches(item.read, completion); });
                if (request != partition.requests.end()) ConsumeCube(partition, id, request, completion);
            }
        }

        void Issue(Partition& partition, VansAssetGuid id)
        {
            if (partition.requests.empty()) return;
            if (!partition.manifest.partitionGuid.IsValid())
            {
                const auto priority = std::any_of(partition.requests.begin(), partition.requests.end(),
                    [](const CubeRequest& item) { return item.priority == VansIOPriority::High; })
                    ? VansIOPriority::High : VansIOPriority::Normal;
                const auto error = AdvanceFile(partition, id, {}, partition.manifestRead,
                    VansReflectionProbePartitionManifest::MaxBytes, priority);
                if (error) Fail(partition, id, FileFailure(error.code), "Reflection manifest: " + error.Message());
                return;
            }
            for (auto& request : partition.requests)
            {
                const auto* entry = partition.manifest.FindMatchingCapture(partition.configured.at(request.probe));
                const auto error = AdvanceFile(partition, id, request.probe, request.read,
                    static_cast<size_t>(entry->bytes), request.priority);
                if (!error) continue;
                Fail(partition, id, FileFailure(error.code), request.probe.ToString() + ": " + error.Message());
                return;
            }
        }
    };

    VansReflectionProbeReadQueue::VansReflectionProbeReadQueue(Vans::VansAsyncIO& io,
        Vans::VansDirectoryMount mount, Vans::VansSceneReflectionProbeConfig config)
        : m_State(std::make_unique<State>(io, std::move(mount), config.sceneGuid))
    {
        for (auto& source : config.partitions)
        {
            if (!source.enabled) continue;
            auto& partition = m_State->partitions[source.id];
            for (auto& probe : source.probes)
                if (probe.enabled) partition.configured.emplace(probe.id, std::move(probe));
        }
    }

    VansReflectionProbeReadQueue::~VansReflectionProbeReadQueue()
    {
        for (const auto& item : m_State->partitions)
            if (item.second.channel) m_State->io.AbandonChannel(item.second.channel);
    }

    bool VansReflectionProbeReadQueue::Request(uint64_t request, VansAssetGuid id, VansAssetGuid probe,
        VansIOPriority priority)
    {
        auto& state = *m_State;
        if (!request || state.closed || !state.quota || state.admitted >= MaximumRequests) return false;
        const auto found = state.partitions.find(id);
        if (found == state.partitions.end()) return false;
        auto& partition = found->second;
        if (partition.closed || !partition.configured.count(probe)) return false;
        const auto hasRequest = [&](const CubeRequest& pending) { return pending.id == request; };
        for (const auto& item : state.partitions)
            if (std::any_of(item.second.requests.begin(), item.second.requests.end(), hasRequest)) return false;
        if (std::any_of(state.ready.begin(), state.ready.end(),
            [&](const auto& result) { return result.request == request; })) return false;

        if (partition.failure)
        {
            VansReflectionProbeReadResult result;
            result.request = request;
            result.partition = id;
            result.probe = probe;
            result.status = *partition.failure;
            result.error = partition.error;
            state.ready.push_back(std::move(result));
        }
        else
        {
            if (!partition.channel) partition.channel = state.io.CreateChannel(state.quota);
            if (!partition.channel) return false;
            partition.requests.push_back({request, probe, priority, {}});
        }
        ++state.admitted;
        return true;
    }

    void VansReflectionProbeReadQueue::Cancel(uint64_t request)
    {
        auto& state = *m_State;
        const auto ready = std::find_if(state.ready.begin(), state.ready.end(),
            [&](const auto& result) { return result.request == request; });
        if (ready != state.ready.end())
        {
            state.ready.erase(ready);
            --state.admitted;
            return;
        }
        for (auto& item : state.partitions)
        {
            auto& partition = item.second;
            auto& requests = partition.requests;
            const auto pending = std::find_if(requests.begin(), requests.end(),
                [&](const CubeRequest& value) { return value.id == request; });
            if (pending == requests.end()) continue;
            state.StopRead(pending->read);
            requests.erase(pending);
            --state.admitted;
            if (requests.empty()) state.StopRead(partition.manifestRead);
            return;
        }
    }

    void VansReflectionProbeReadQueue::Pump()
    {
        auto& state = *m_State;
        for (auto& item : state.partitions) state.Harvest(item.second, item.first);
        for (auto& item : state.partitions) state.Issue(item.second, item.first);
    }

    bool VansReflectionProbeReadQueue::HasPendingWork() const
    {
        const auto& state = *m_State;
        return std::any_of(state.partitions.begin(), state.partitions.end(), [](const auto& item)
        {
            return item.second.outstanding || !item.second.requests.empty();
        });
    }

    bool VansReflectionProbeReadQueue::TryPop(VansReflectionProbeReadResult& result)
    {
        auto& state = *m_State;
        if (state.ready.empty()) return false;
        result = std::move(state.ready.front());
        state.ready.pop_front();
        --state.admitted;
        return true;
    }

    void VansReflectionProbeReadQueue::ClosePartition(VansAssetGuid id)
    {
        auto& state = *m_State;
        const auto found = state.partitions.find(id);
        if (found == state.partitions.end() || found->second.closed) return;
        auto& partition = found->second;
        partition.closed = true;
        if (partition.channel) state.io.CloseChannel(partition.channel);
        partition.manifestRead = {};
        state.admitted -= partition.requests.size();
        partition.requests.clear();
        const auto end = std::remove_if(state.ready.begin(), state.ready.end(),
            [&](const auto& result) { return result.partition == id; });
        state.admitted -= static_cast<size_t>(std::distance(end, state.ready.end()));
        state.ready.erase(end, state.ready.end());
    }

    bool VansReflectionProbeReadQueue::IsPartitionDrained(VansAssetGuid id) const
    {
        const auto found = m_State->partitions.find(id);
        return found != m_State->partitions.end() && found->second.closed &&
            (!found->second.channel || m_State->io.IsChannelDrained(found->second.channel));
    }

    bool VansReflectionProbeReadQueue::ReopenPartition(VansAssetGuid id)
    {
        if (m_State->closed || !IsPartitionDrained(id)) return false;
        auto& partition = m_State->partitions.at(id);
        partition.channel = {};
        partition.manifest = {};
        partition.failure.reset();
        partition.error.clear();
        partition.closed = false;
        return true;
    }

    void VansReflectionProbeReadQueue::Close()
    {
        m_State->closed = true;
        for (const auto& item : m_State->partitions) ClosePartition(item.first);
    }
}
