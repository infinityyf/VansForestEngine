#include "VansVegetationTileStreaming.h"
#include "../../IOCore/VansAsyncIO.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>
#include <atomic>
#include <deque>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
using Page=Vans::VansPcgPointPage;
using Source=VansVegetationTileStreaming::Source;
struct Directory
{
    std::filesystem::path path;
    ~Directory(){std::error_code ignored;std::filesystem::remove(path,ignored);}
};
struct File
{
    std::shared_ptr<Directory> directory;
    std::filesystem::path path;
    Vans::VansReadFileLease lease;
    ~File(){lease={};std::error_code ignored;std::filesystem::remove(path,ignored);}
};
struct StoredPage final:Page::Storage
{
    std::shared_ptr<File> file;
    std::uint64_t offset=0,hash=0;
    std::size_t count=0;
    std::size_t Bytes() const{return count*sizeof(Page::PackedPoint);}
    std::shared_ptr<const Page::Points> Decode(const void* data,std::size_t bytes) const
    {
        if(bytes!=Bytes() || Vans::ComputeMemoryFnv1a64(data,bytes)!=hash)
            throw std::runtime_error("Vegetation tile backing failed its extent/content check");
        auto points=std::make_shared<Page::Points>();points->reserve(count);
        const auto* packed=static_cast<const char*>(data);
        for(std::size_t i=0;i<count;++i)
        {Page::PackedPoint value;std::memcpy(&value,packed+i*sizeof(value),sizeof(value));Vans::VansPcgPoint point;point.id=value.id;point.position=value.position;point.scale=value.scale;point.rotation=value.rotation;points->push_back(point);}
        return points;
    }
    std::shared_ptr<const Page::Points> Read() const override
    {
        Vans::VansScopedIOContext io(Vans::VansIODomain::Derived,"Vegetation.TileCaptureRead");
        Page::PackedPoints bytes(count);
        std::string error;
        if(!Vans::VansFileStorage::ReadByteRange(file->lease,file->path,offset,bytes.data(),Bytes(),error))throw std::runtime_error(error);
        return Decode(bytes.data(),Bytes());
    }
};
struct Write
{
    struct Piece
    {
        std::weak_ptr<const Vans::VansPcgBatchSource> source;
        Page::PackedSnapshot snapshot;
        std::shared_ptr<StoredPage> stored;
    };
    std::vector<Piece> pieces;
    std::shared_ptr<Directory> directory;
    std::size_t bytes=0;
    std::string error;
    std::atomic<bool> done{false};
    void Run() noexcept
    {
        try
        {
            VANS_PROFILE_SCOPE("Vegetation::TileBackingWrite",Vans::ProfileCategory::RenderPrepare);
            Vans::VansScopedIOContext io(Vans::VansIODomain::Derived,"Vegetation.TileBacking");
            auto file=std::make_shared<File>();file->directory=directory;
            auto path=directory->path/(Vans::VansAssetGuid::New().ToString()+".grasspoints");
            std::string packed;packed.reserve(bytes);
            for(auto& piece:pieces)
            {
                auto stored=std::make_shared<StoredPage>();stored->file=file;stored->offset=packed.size();stored->count=piece.snapshot.count;
                for(const auto& chunk:piece.snapshot.chunks)
                    packed.append(reinterpret_cast<const char*>(chunk->data()),chunk->size()*sizeof(Page::PackedPoint));
                if(packed.size()-stored->offset!=stored->Bytes())throw std::runtime_error("Vegetation tile packed extent changed");
                stored->hash=piece.snapshot.hash;piece.stored=std::move(stored);
            }
            Vans::VansStagedFile stage;
            if(!Vans::VansFileStorage::StageWriteBytes(path,packed,stage,error))throw std::runtime_error(error);
            stage.requireAbsent=true;
            Vans::VansStagedFileTransaction transaction;
            transaction.Add(std::move(stage));
            if(!transaction.PreparePublish(error))throw std::runtime_error(error);
            if(const auto opened=Vans::VansOpenRead(path,file->lease))throw std::runtime_error(opened.Message());
            transaction.Commit();
            file->path=std::move(path);
        }
        catch(const std::exception& failure){error=failure.what();}
        catch(...){error="Unknown vegetation tile backing failure";}
        done.store(true,std::memory_order_release);
    }
};
struct Decode
{
    std::shared_ptr<const StoredPage> stored;
    Vans::VansReadBufferLease buffer;
    std::size_t bytes=0;
    std::shared_ptr<const Page::Points> points;
    std::string error;
    std::atomic<bool> done{false};
    void Run() noexcept
    {
        try
        {
            points=stored->Decode(buffer.Data(),bytes);
        }
        catch(const std::exception& failure){error=failure.what();}
        catch(...){error="Unknown vegetation tile decode failure";}
        done.store(true,std::memory_order_release);
    }
};
struct DecodeGroup
{
    std::vector<std::shared_ptr<Decode>> pages;
    std::atomic<bool> done{false};
    void Run() noexcept
    {
        VANS_PROFILE_SCOPE("Vegetation::TileDecode",Vans::ProfileCategory::RenderPrepare);
        for(const auto& page:pages)page->Run();
        done.store(true,std::memory_order_release);
    }
};
}
struct VansVegetationTileStreaming::State
{
    Limits limits;
    Diagnostics stats;
    std::shared_ptr<Directory> directory;
    std::deque<std::pair<std::weak_ptr<const Vans::VansPcgBatchSource>,std::size_t>> unstored;
    std::set<std::weak_ptr<const Vans::VansPcgBatchSource>,std::owner_less<std::weak_ptr<const Vans::VansPcgBatchSource>>> tracked;
    std::shared_ptr<Write> writing;
    std::unique_ptr<Vans::VansAsyncIO> io;
    Vans::VansIOChannel channel;
    struct Read
    {
        std::weak_ptr<const Vans::VansPcgBatchSource> source;
        std::shared_ptr<const StoredPage> stored;
        Vans::VansIORequestId id;
        const Vans::VansPcgBatchSource* key=nullptr;
        bool wanted=true;
    };
    struct ReadyPage
    {
        std::weak_ptr<const Vans::VansPcgBatchSource> source;
        std::shared_ptr<const Page::Points> points;
    };
    std::map<std::uint64_t,Read> reads;
    std::map<const Vans::VansPcgBatchSource*,std::uint64_t> pending;
    std::map<const Vans::VansPcgBatchSource*,ReadyPage> ready;
    std::deque<Vans::VansIOCompletion> completed;
    std::map<std::uint64_t,std::shared_ptr<Decode>> decoding;
    std::vector<std::shared_ptr<DecodeGroup>> decodeGroups;
    std::set<const Vans::VansPcgBatchSource*> wanted;
    std::deque<std::weak_ptr<const Vans::VansPcgBatchSource>> queued;
    std::string failure;
    explicit State(Limits value):limits(value)
    {
        if(!limits.writeBatchBytes || !limits.readBufferBytes || !limits.decodeBytesPerFrame || !limits.requests)
            throw std::invalid_argument("Vegetation streaming requires finite nonzero work limits");
    }
    bool Request(const Source& source,bool urgent=false)
    {
        Vans::VansScopedIOContext context(Vans::VansIODomain::Derived,"Vegetation.TilePrefetch");
        if(source->points.TryRead())return true;
        if(const auto existing=pending.find(source.get());existing!=pending.end())
        {
            const auto request=reads.find(existing->second);
            return request!=reads.end() && request->second.wanted && request->second.source.lock()==source;
        }
        const auto stored=std::dynamic_pointer_cast<const StoredPage>(source->points.GetStorage());
        if(!stored)return true;
        if(reads.size()>=limits.requests)return false;
        if(!io)
        {
            Vans::VansAsyncIOLimits budget;budget.requests=budget.requestsPerChannel=limits.requests;
            budget.bufferBytes=budget.bufferBytesPerChannel=limits.readBufferBytes;
            io=std::make_unique<Vans::VansAsyncIO>(budget);channel=io->CreateChannel();
        }
        Vans::VansReadBufferLease buffer;
        auto error=io->AllocateBuffer(channel,stored->Bytes(),buffer);
        Vans::VansIORequestId id;
        if(!error)error=io->ReadAtAsync(channel,stored->file->lease,stored->offset,stored->Bytes(),buffer,id,
            urgent?Vans::VansIOPriority::High:Vans::VansIOPriority::Normal);
        if(error)
        {
            if(error.code!=Vans::VansIOErrorCode::WouldBlock && error.code!=Vans::VansIOErrorCode::ShuttingDown)
            {++stats.failures;failure=error.Message();}
            return false;
        }
        reads.emplace(id.sequence,Read{source,stored,id,source.get(),true});pending[source.get()]=id.sequence;++stats.requests;
        return true;
    }
};
VansVegetationTileStreaming::VansVegetationTileStreaming():VansVegetationTileStreaming(Limits{}){}
VansVegetationTileStreaming::VansVegetationTileStreaming(Limits limits):m_State(std::make_unique<State>(limits)){}
VansVegetationTileStreaming::~VansVegetationTileStreaming()
{if(m_State->io){m_State->io->AbandonChannel(m_State->channel);m_State->io.reset();}}
void VansVegetationTileStreaming::Track(const Source& source)
{
    if(!source || source->points.empty() || source->points.GetStorage())return;
    if(!m_State->tracked.insert(source).second)return;
    const auto bytes=source->points.size()*sizeof(Page::PackedPoint);
    try{m_State->unstored.emplace_back(source,bytes);}catch(...){m_State->tracked.erase(source);throw;}
    m_State->stats.memoryBackingBytes+=bytes;
}
bool VansVegetationTileStreaming::Pump(std::string& error)
{
    auto& state=*m_State;
    if(state.writing && state.writing->done.load(std::memory_order_acquire))
    {
        if(!state.writing->error.empty())
        {++state.stats.failures;state.failure=state.writing->error;state.stats.memoryBackingBytes+=state.writing->bytes;}
        else for(const auto& piece:state.writing->pieces)
        {
            state.tracked.erase(piece.source);
            if(const auto source=piece.source.lock())
            {
                source->points.SetStorage(piece.stored);state.stats.storedBytes+=piece.stored->Bytes();
                if(state.wanted.count(source.get()) && !source->points.TryRead())state.queued.push_back(source);
            }
        }
        state.writing.reset();
    }
    if(!state.writing && state.stats.memoryBackingBytes>state.limits.memoryBackingBytes && state.failure.empty())
    {
        if(!Vans::VansJobSystem::Get().IsRunning())state.failure="Vegetation tile backing requires the runtime job service";
        else
        {
            if(!state.directory)
            {
                state.directory=std::make_shared<Directory>();
                state.directory->path=std::filesystem::temp_directory_path()/("ForestVegetation-"+Vans::VansAssetGuid::New().ToString());
                std::filesystem::create_directory(state.directory->path);
            }
            auto work=std::make_shared<Write>();work->directory=state.directory;
            while(!state.unstored.empty() && state.stats.memoryBackingBytes>state.limits.memoryBackingBytes && work->bytes<state.limits.writeBatchBytes)
            {
                const auto item=state.unstored.front();state.unstored.pop_front();state.stats.memoryBackingBytes-=item.second;
                const auto source=item.first.lock();if(!source || source->points.GetStorage()){state.tracked.erase(item.first);continue;}
                auto snapshot=source->points.SnapshotPacked();work->bytes+=item.second;
                work->pieces.push_back({source,std::move(snapshot),{}});
            }
            if(!work->pieces.empty())
            {state.writing=work;Vans::VansJobSystem::Get().QueueJob([work]{work->Run();});}
        }
    }
    if(state.io)
    {
        auto completions=state.io->PollCompletions(state.channel,state.limits.requests);
        for(auto& value:completions)state.completed.push_back(std::move(value));
    }
    // 先收割，再按字节聚合解码，避免把多个小 cell 串行成每帧两个任务。
    state.decodeGroups.erase(std::remove_if(state.decodeGroups.begin(),state.decodeGroups.end(),
        [](const auto& group){return group->done.load(std::memory_order_acquire);}),state.decodeGroups.end());
    std::size_t published=0;
    for(auto it=state.decoding.begin();it!=state.decoding.end() && published<state.limits.decodeBytesPerFrame;)
    {
        const auto& work=*it->second;
        if(!work.done.load(std::memory_order_acquire)){++it;continue;}
        const auto found=state.reads.find(it->first);
        if(found!=state.reads.end())
        {
            const auto source=found->second.source.lock();
            if(source && found->second.wanted)
            {
                if(!work.error.empty()){++state.stats.failures;state.failure=work.error;}
                else
                {
                    source->points.PublishRead(work.points);state.ready[source.get()]={source,work.points};
                    published+=work.bytes;++state.stats.completed;
                }
            }
            state.pending.erase(found->second.key);state.reads.erase(found);
        }
        it=state.decoding.erase(it);
    }
    while(!state.completed.empty() && state.decodeGroups.size()<2)
    {
        if(!Vans::VansJobSystem::Get().IsRunning())
        {state.failure="Vegetation tile decode requires the runtime job service";break;}
        auto group=std::make_shared<DecodeGroup>();std::size_t bytes=0;
        while(!state.completed.empty() && bytes<state.limits.decodeBytesPerFrame)
        {
            auto completion=std::move(state.completed.front());state.completed.pop_front();
            const auto found=state.reads.find(completion.id.sequence);if(found==state.reads.end())continue;
            const auto& request=found->second;const auto source=request.source.lock();
            state.stats.readBytes+=completion.bytesRead;
            if(!source || !request.wanted)
            {state.pending.erase(request.key);state.reads.erase(found);continue;}
            if(completion.error)
            {
                if(completion.error.code!=Vans::VansIOErrorCode::Cancelled){++state.stats.failures;state.failure=completion.error.Message();}
                state.pending.erase(request.key);state.reads.erase(found);continue;
            }
            auto work=std::make_shared<Decode>();work->stored=request.stored;work->bytes=completion.bytesRead;work->buffer=std::move(completion.buffer);
            bytes+=work->bytes;group->pages.push_back(work);state.decoding.emplace(completion.id.sequence,std::move(work));
        }
        if(!group->pages.empty())
        {state.decodeGroups.push_back(group);Vans::VansJobSystem::Get().QueueJob([group]{group->Run();});}
    }
    if(state.failure.empty())while(!state.queued.empty())
    {
        const auto source=state.queued.front().lock();
        if(source && !state.Request(source))break;
        state.queued.pop_front();
    }
    if(!state.failure.empty()){error=state.failure;return false;}error.clear();return true;
}
void VansVegetationTileStreaming::Prefetch(const std::vector<Source>& sources)
{
    auto& state=*m_State;state.wanted.clear();state.queued.clear();std::size_t bytes=0;
    for(const auto& source:sources)
    {
        const auto size=source->points.size()*sizeof(Vans::VansPcgPoint);
        if(bytes && size>state.limits.prefetchBytes-std::min(bytes,state.limits.prefetchBytes))continue;
        bytes+=size;state.wanted.insert(source.get());
        if(const auto points=source->points.TryRead())state.ready[source.get()]={source,points};
        else state.queued.push_back(source);
    }
    for(auto it=state.ready.begin();it!=state.ready.end();)
        if(!state.wanted.count(it->first) || it->second.source.expired())it=state.ready.erase(it);else ++it;
    for(auto& entry:state.reads)
        if((entry.second.source.expired() || !state.wanted.count(entry.second.key)) && entry.second.wanted)
        {entry.second.wanted=false;state.io->Cancel(entry.second.id);++state.stats.cancelled;}
    state.stats.prefetchBytes=bytes;
}
std::shared_ptr<const Page::Points> VansVegetationTileStreaming::Ready(const Source& source,bool barrier)
{
    if(auto points=source->points.TryRead())return points;
    if(!source->points.GetStorage())return source->points.Read();
    if(barrier)
    {
        auto points=source->points.Read();m_State->stats.barrierReadBytes+=source->points.size()*sizeof(Page::PackedPoint);return points;
    }
    m_State->Request(source,true);return {};
}
VansVegetationTileStreaming::Diagnostics VansVegetationTileStreaming::Snapshot() const
{
    auto stats=m_State->stats;stats.pendingReads=m_State->reads.size();stats.pendingWrites=m_State->writing?1:0;return stats;
}
}
