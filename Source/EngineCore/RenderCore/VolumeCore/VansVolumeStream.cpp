#include "VansVolumeStream.h"
#include "../../../../EngineAssets/Shaders/Smoke/VolumeBindings.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace VansGraphics
{
using namespace Vans;
namespace
{
using Clock=std::chrono::steady_clock;
using Clip=VansSparseVolumeClip;
constexpr size_t MaxDecodeBytes=192u<<20;
constexpr uint32_t NotWanted=UINT32_MAX;

// Each 4^3 region owns 5^3 RG samples including the positive trilinear border.
// An emissive voxel with zero density still contributes to view rays.
uint32_t BrickOccupancy(const uint8_t* brick)
{
    uint32_t mask=0;
    for (uint32_t child=0;child<8;++child)
    {
        const auto x=4*(child&1u), y=4*((child>>1)&1u), z=4*(child>>2);
        const auto* start=brick+2*((z*9+y)*9+x);
        bool active=false;
        for (unsigned k=0;k<5 && !active;++k)
        for (unsigned j=0;j<5 && !active;++j)
        {
            const auto* row=start+2*(k*81+j*9);
            uint64_t interior;
            uint16_t edge;
            std::memcpy(&interior,row,sizeof(interior));
            std::memcpy(&edge,row+sizeof(interior),sizeof(edge));
            active=(interior | edge)!=0;
        }
        if (active) mask|=1u<<child;
    }
    return mask;
}

struct Load
{
    std::shared_ptr<const Clip> clip;
    uint32_t frame=0,first=0,count=0;
    bool coarse=false;
    uint64_t touched=0;
    uint32_t priority=NotWanted;
    std::shared_ptr<VansVolumePayload> payload;
    std::vector<uint8_t> raw;
    std::vector<uint8_t> sent;
    std::atomic_uint32_t completed{0};
    std::atomic_bool ready{false},failed{false};
    std::atomic_uint64_t decodeUs{0};
    bool reported=false;

    bool Allocate(const std::shared_ptr<std::atomic_size_t>& budget)
    {
        const auto& f=clip->Frame(frame);
        first=f.first+(coarse?0:1);
        count=coarse?1:f.blocks-1;
        const size_t sourceBytes=coarse ? 0 : f.tableBytes+size_t(f.bricks)*Clip::BrickBytes;
        const auto& h=clip->Header();
        glm::uvec3 dims(h.extent[0]/4u,h.extent[1]/4u,h.extent[2]/4u);
        if (!coarse)
        {
            uint32_t side=1;
            while (side*side*side<f.bricks) ++side;
            dims=9u*glm::uvec3(side,side,std::max(1u,(f.bricks+side*side-1)/(side*side)));
        }
        const size_t bytes=size_t(dims.x)*dims.y*dims.z*2;
        if (coarse && bytes!=clip->Block(first).unpacked)
        {
            VANS_LOG_WARN("[SVT] Invalid fallback dimensions, allocated=" << bytes
                << ", expected=" << clip->Block(first).unpacked);
            failed=true;
            return false;
        }
        const auto cost=sourceBytes+bytes+(coarse?0:f.tableBytes);
        if (budget->load()+cost>MaxDecodeBytes) return false;
        payload=std::make_shared<VansVolumePayload>();
        payload->budget=budget;
        payload->reserved=cost;
        budget->fetch_add(cost);
        payload->dimensions=dims;
        payload->texels.resize(bytes);
        raw.resize(sourceBytes);
        sent.assign(count,0);
        return true;
    }

    // Called exactly once by the final decode worker, after all disjoint writes.
    bool Pack()
    {
        if (coarse) return true;
        if (!clip->ValidatePages(frame,raw.data(),raw.size())) return false;
        const auto& f=clip->Frame(frame);
        payload->pages.resize(f.tableBytes/4);
        std::memcpy(payload->pages.data(),raw.data(),f.tableBytes);
        const auto d=payload->dimensions;
        const auto nx=d.x/9,ny=d.y/9;
        const auto* src=raw.data()+f.tableBytes;
        // ValidatePages guarantees that nonempty ordinals follow the payload
        // order. Publish the pool coordinates while scattering the same bricks.
        // The trailing occupancy words and the on-disk page table stay intact.
        const auto& h=clip->Header();
        const auto pageCount=(h.extent[0]/Clip::BrickEdge)*(h.extent[1]/Clip::BrickEdge)*
            (h.extent[2]/Clip::BrickEdge);
        for (uint32_t i=0;i<pageCount;++i)
        {
            auto& page=payload->pages[i];
            if (page==UINT32_MAX) { page=0; continue; }
            const auto bx=page%nx, by=(page/nx)%ny, bz=page/(nx*ny);
            page=bx | (by<<VOLUME_PAGE_AXIS_BITS) | (bz<<(2*VOLUME_PAGE_AXIS_BITS)) |
                (BrickOccupancy(src)<<16);
            const auto base=9*((bz*d.y+by)*d.x+bx);
            for (unsigned z=0;z<9;++z)
            for (unsigned y=0;y<9;++y,src+=18)
                std::memcpy(payload->texels.data()+2*(base+(z*d.y+y)*d.x),src,18);
        }
        const auto released=raw.size();
        std::vector<uint8_t>().swap(raw);
        payload->reserved-=released;
        payload->budget->fetch_sub(released);
        return true;
    }

    void Decode(uint32_t part,VansReadBufferLease buffer) noexcept
    {
        VANS_PROFILE_SCOPE("Volume::Decode",ProfileCategory::IO);
        const auto start=Clock::now();
        bool last=false;
        try
        {
            const auto& f=clip->Frame(frame);
            const size_t offset=part ? f.tableBytes+size_t(part)*Clip::BricksPerBlock*Clip::BrickBytes : 0;
            auto& dst=coarse?payload->texels:raw;
            if (!Clip::Decode(clip->Block(first+part),buffer.Data(),buffer.Size(),
                dst.data()+offset,dst.size()-offset))
            {
                VANS_LOG_WARN("[SVT] Decode failed frame=" << frame << " block=" << (first+part)
                    << " bytes=" << buffer.Size() << " capacity=" << dst.size()-offset);
                failed=true;
                return;
            }
            last=completed.fetch_add(1,std::memory_order_acq_rel)+1==count;
            if (last && !Pack()) { failed=true;return; }
        }
        catch (...) { failed=true;return; }
        decodeUs.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count());
        if (last) ready.store(true,std::memory_order_release);
    }
};

struct Pending
{
    VansIORequestId request;
    std::shared_ptr<Load> load;
    uint32_t part;
    Clock::time_point sent;
};
}

struct VansVolumeStream::State
{
    VansAsyncIO& io;
    VansIOChannel channel;
    std::shared_ptr<const VansContentLocator> source;
    std::shared_ptr<std::atomic_size_t> budget;
    VansReadFileLease file;
    VansSparseVolumeHeader header{};
    size_t tableSize=0;
    std::shared_ptr<Clip> clip;
    VansIORequestId opening{};
    std::vector<Pending> pending;
    std::unordered_map<uint32_t,std::shared_ptr<Load>> cache;
    uint64_t epoch=0;
    const char* error=nullptr;

    State(VansAsyncIO& service,const VansIOQuota& quota,std::shared_ptr<const VansContentLocator> locator,
        std::shared_ptr<std::atomic_size_t> memory):
        io(service),channel(io.CreateChannel(quota)),source(std::move(locator)),budget(std::move(memory)) {}
    ~State(){ io.AbandonChannel(channel); }

    bool Check(VansIOError e,VansVolumeStreamStats& stats)
    {
        if (!e) return true;
        if (e.code==VansIOErrorCode::WouldBlock) ++stats.throttled;
        else error="SVT range I/O failed";
        return false;
    }

    bool Read(uint64_t offset,size_t size,VansIOPriority priority,VansIORequestId& id,VansVolumeStreamStats& stats)
    {
        VansReadBufferLease buffer;
        if (!Check(io.AllocateBuffer(channel,size,buffer),stats) ||
            !Check(io.ReadAtAsync(channel,file,offset,size,buffer,id,priority),stats)) return false;
        stats.requestedBytes+=size;
        return true;
    }

    void Consume(VansIOCompletion& result,VansVolumeStreamStats& stats)
    {
        stats.readBytes+=result.bytesRead;
        ++stats.reads;
        if (result.id.sequence==opening.sequence)
        {
            opening={};
            if (!Check(result.error,stats)) return;
            if (!file)
            {
                file=std::move(result.file);
                if (!file || file.Size()<sizeof(header)) error="missing SVT header";
            }
            else if (!tableSize)
            {
                if (result.bytesRead!=sizeof(header)) {error="truncated SVT header";return;}
                std::memcpy(&header,result.buffer.Data(),sizeof(header));
                tableSize=Clip::DirectoryBytes(header);
                if (!tableSize || tableSize>file.Size()-sizeof(header)) error="invalid SVT header";
            }
            else
            {
                auto directory=std::make_shared<Clip>();
                if (!directory->Parse(header,result.buffer.Data(),result.bytesRead,file.Size()))
                    error="invalid SVT directory";
                else clip=std::move(directory);
            }
            return;
        }
        const auto it=std::find_if(pending.begin(),pending.end(),
            [&](const auto& p){return result.id.sequence==p.request.sequence;});
        if (it==pending.end()) return; // stale generation or canceled seek
        auto load=it->load;
        const auto part=it->part;
        stats.waitUs+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-it->sent).count();
        pending.erase(it);
        if (result.error.code==VansIOErrorCode::WouldBlock)
        { load->sent[part]=0; return; }
        if (result.error || result.bytesRead!=clip->Block(load->first+part).bytes)
        {
            VANS_LOG_WARN("[SVT] Read failed frame=" << load->frame << " block=" << (load->first+part)
                << " bytes=" << result.bytesRead << " error=" << int(result.error.code));
            load->failed=true;
            return;
        }
        auto buffer=std::make_shared<VansReadBufferLease>(std::move(result.buffer));
        auto& jobs=VansJobSystem::Get();
        if (!jobs.IsRunning()) { error="SVT requires the runtime job service"; return; }
        jobs.QueueJob([load,part,buffer]{load->Decode(part,std::move(*buffer));});
    }

    std::shared_ptr<const VansVolumePayload> Want(uint32_t frame,bool coarse,uint32_t priority)
    {
        auto& load=cache[frame*2+uint32_t(coarse)];
        if (!load)
        {
            load=std::make_shared<Load>();
            load->clip=clip;
            load->coarse=coarse;
            load->frame=frame;
        }
        load->touched=epoch;
        load->priority=std::min(load->priority,priority);
        return load->ready.load(std::memory_order_acquire) ? load->payload : nullptr;
    }

    void Tick(VansVolumeStreamStats& stats)
    {
        for (auto& entry:cache)
        {
            auto& load=*entry.second;
            load.priority=NotWanted;
            stats.decodeUs+=load.decodeUs.exchange(0);
            if (load.failed && !load.reported)
            {
                ++stats.corrupt;
                load.reported=true;
                VANS_LOG_WARN("[SVT] Invalid frame " << load.frame << ", coarse=" << load.coarse);
            }
        }
        for (auto& c:io.PollCompletions(channel,16)) Consume(c,stats);
        if (clip || error || opening.sequence) return;
        if (!file) Check(io.OpenReadAsync(channel,*source,opening,VansIOPriority::High),stats);
        else if (!tableSize) Read(0,sizeof(header),VansIOPriority::High,opening,stats);
        else Read(sizeof(header),tableSize,VansIOPriority::High,opening,stats);
    }
};
VansVolumeStream::VansVolumeStream(VansAsyncIO& io,const VansIOQuota& quota,
    std::shared_ptr<const VansContentLocator> source,std::shared_ptr<std::atomic_size_t> budget)
    :m_State(std::make_unique<State>(io,quota,std::move(source),std::move(budget))) {}
VansVolumeStream::~VansVolumeStream()=default;
const char* VansVolumeStream::Error() const {return m_State->error;}

void VansVolumeStream::Begin(uint64_t epoch,VansVolumeStreamStats& stats)
{
    auto& s=*m_State;
    s.epoch=epoch;
    if (s.error) return;
    s.Tick(stats);
    if (s.error) VANS_LOG_WARN("[SVT] " << s.error);
}

glm::uvec3 VansVolumeStream::Extent() const
{
    const auto& h=m_State->header;
    return m_State->clip ? glm::uvec3(h.extent[0],h.extent[1],h.extent[2]) : glm::uvec3(0);
}

VansVolumePair VansVolumeStream::Request(const VansVolumeFrame& instance,bool coarseOnly)
{
    auto& s=*m_State;
    if (!s.clip || s.error || !std::isfinite(instance.timeSeconds)) return {};
    const auto& cfg=instance.settings;
    const auto& h=s.header;
    int first=std::clamp(cfg.firstFrame,0,int(h.frames)-1);
    int last=cfg.lastFrame<0?int(h.frames)-1:std::clamp(cfg.lastFrame,first,int(h.frames)-1);
    const int count=last-first+1;
    const auto index=[&](int i) {return uint32_t(first+(cfg.loop ? (i%count+count)%count : std::clamp(i,0,count-1)));};
    double cursor=instance.timeSeconds*h.fps;
    cursor=cfg.loop ? std::fmod(cursor,count) : std::clamp(cursor,0.,double(count-1));
    const int i=int(std::floor(cursor));
    VansVolumePair pair;
    pair.extent=Extent();
    pair.fraction=float(cursor-i);
    pair.frame=index(i);
    pair.next=pair.fraction>0 ? index(i+1) : pair.frame;
    pair.coarse=true;
    pair.a=s.Want(pair.frame,true,0);
    pair.b=s.Want(pair.next,true,0);
    const bool fine=!cfg.nearMedia && !coarseOnly;
    if (fine)
    {
        auto a=s.Want(pair.frame,false,1),b=s.Want(pair.next,false,1);
        if (a && b)
        {
            pair.a=std::move(a);
            pair.b=std::move(b);
            pair.coarse=false;
            // Bounds must include the interpolation footprint on both sides.
            const auto& left=s.clip->Frame(pair.frame);
            const auto& right=s.clip->Frame(pair.next);
            for (int k=0;k<3;++k)
            {
                const float lower=float(std::min(left.minimum[k],right.minimum[k]))-.5f;
                const float upper=float(std::max(left.end[k],right.end[k]))+.5f;
                pair.lower[k]=std::max(-.5f,lower/h.extent[k]-.5f);
                pair.upper[k]=std::min(.5f,upper/h.extent[k]-.5f);
            }
        }
    }
    if (cfg.playing && cfg.playbackRate!=0)
        for (int step=1;step<=3;++step)
        {
            const auto future=index(i+(cfg.playbackRate>0?step:-step));
            s.Want(future,true,2+step);
            if (fine) s.Want(future,false,5+step);
        }
    return pair;
}

void VansVolumeStream::Submit(const std::vector<VansVolumeStream*>& active,VansVolumeStreamStats& stats)
{
    struct Demand { State* stream; Load* load; };
    std::vector<Demand> queue;
    for (auto* stream:active)
    {
        auto& s=*stream->m_State;
        if (!s.clip || s.error) continue;
        for (auto it=s.pending.begin();it!=s.pending.end();)
        {
            if (it->load->priority!=NotWanted) { ++it;continue; }
            s.io.Cancel(it->request);
            it=s.pending.erase(it);
            ++stats.canceled;
        }
        for (auto it=s.cache.begin();it!=s.cache.end();)
        {
            auto& load=*it->second;
            if (load.priority==NotWanted && (!load.ready || load.touched+3<s.epoch || s.budget->load()>MaxDecodeBytes/2))
            { it=s.cache.erase(it);continue; }
            if (!load.failed && !load.ready && load.priority!=NotWanted) queue.push_back({&s,&load});
            ++it;
        }
    }
    std::stable_sort(queue.begin(),queue.end(),[](const auto& left,const auto& right){
        auto* a=left.load;
        auto* b=right.load;
        if (a->priority!=b->priority) return a->priority<b->priority;
        return a->frame<b->frame;
    });
    for (const auto& demand:queue)
    {
        auto& s=*demand.stream;
        auto* load=demand.load;
        if (!load->payload && !load->Allocate(s.budget)) { ++stats.throttled;continue; }
        for (uint32_t j=0;j<load->count;++j)
        {
            if (load->sent[j]) continue;
            const auto& block=s.clip->Block(load->first+j);
            VansIORequestId request{};
            if (!s.Read(block.offset,block.bytes,load->priority<=1 ? VansIOPriority::High : VansIOPriority::Normal,
                        request,stats)) return;
            s.pending.push_back({request,s.cache.at(load->frame*2+uint32_t(load->coarse)),j,Clock::now()});
            load->sent[j]=1;
        }
    }
}
}
