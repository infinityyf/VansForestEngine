#include "../EngineCore/RenderCore/VegetationCore/VansVegetationTileStreaming.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>

namespace
{
using Stream=VansGraphics::VansVegetationTileStreaming;
void Check(bool condition,const std::string& message){if(!condition)throw std::runtime_error(message);}
std::set<std::filesystem::path> Directories()
{
    std::set<std::filesystem::path> result;
    for(const auto& entry:std::filesystem::directory_iterator(std::filesystem::temp_directory_path()))
        if(entry.is_directory() && entry.path().filename().u8string().find("ForestVegetation-")==0)result.insert(entry.path());
    return result;
}
auto Source(float offset)
{
    auto source=std::make_shared<Vans::VansPcgBatchSource>();source->key={"region","layer","grass",0,0};
    Vans::VansPcgPointPage::Points points;
    for(unsigned i=0;i<128;++i)
    {Vans::VansPcgPoint point;point.id=100+i;point.position={offset+float(i)*.1f,2,-3};point.rotation={0,.6f,0,.8f};point.scale={2,3,4};points.push_back(point);}
    source->points.Reset(points);return source;
}
template<class Predicate> void Until(Stream& stream,Predicate done)
{
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    std::string error;
    do
    {
        Check(stream.Pump(error),error);
        if(done())return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }while(std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("Vegetation async data preparation timed out");
}
}
bool RunVegetationTileStreamingContractTests()
{
    const auto before=Directories();
    try
    {
        Vans::VansJobSystem::Get().Initialize(2);
        Vans::VansIOAudit::Reset();
        {
            auto first=Source(-4),second=Source(64);
            const auto original=first->points.Read();
            auto immutable=first->points;
            {
                Stream::Limits limits;limits.memoryBackingBytes=0;limits.requests=1;
                limits.writeBatchBytes=16384;limits.readBufferBytes=32768;limits.decodeBytesPerFrame=8192;
                Stream stream(limits);stream.Track(first);stream.Track(first);stream.Track(second);
                Until(stream,[&]{return first->points.GetStorage() && second->points.GetStorage();});
                Check(first->points.SnapshotPacked().chunks.empty() && second->points.SnapshotPacked().chunks.empty(),"Cold backing retained packed point arrays");
                Check(stream.Snapshot().storedBytes==2*128*48,"A source was spooled twice");
                Check(immutable.Read()->front().position==original->front().position,"Moving storage changed an immutable snapshot");
                // 第一页仍由 capture view 持有；第二页是真实冷读，正常帧不阻塞。
                Check(!stream.Ready(second,false),"Cold demand unexpectedly performed a blocking read");
                stream.Prefetch({});
                Until(stream,[&]{return stream.Snapshot().pendingReads==0;});
                Check(!second->points.TryRead(),"A cancelled request published decoded data");
                stream.Prefetch({second});
                Until(stream,[&]{return bool(second->points.TryRead());});
                auto data=stream.Ready(second,false);
                Check(data && data->size()==128 && data->front().position[0]==64 && data->front().scale==std::array<float,3>{2,3,4},"Async read lost ID or full TRS");
                for(unsigned i=0;i<data->size();++i)
                    Check((*data)[i].id==100+i && (*data)[i].position==std::array<float,3>{64+float(i)*.1f,2,-3} &&
                        (*data)[i].rotation==std::array<float,4>{0,.6f,0,.8f} && (*data)[i].scale==std::array<float,3>{2,3,4},"Async read changed a point record");
                second->points.SetResident(true);data.reset();stream.Prefetch({});
                Check(bool(second->points.TryRead()),"Prefetch release evicted a resident view");
                second->points.SetResident(false);Check(!second->points.TryRead(),"A cold decoded page leaked its strong cache");
                const auto requests=stream.Snapshot().requests;
                Check(!stream.Ready(second,false),"Cold reentry unexpectedly blocked");
                stream.Prefetch({});stream.Prefetch({second});
                Until(stream,[&]{return bool(second->points.TryRead());});
                Check(stream.Snapshot().requests>=requests+2,"Immediate reentry reused an already-cancelled request");
                stream.Prefetch({});Check(!second->points.TryRead(),"Reentry retained an unrequested decoded view");
                Check(!stream.Ready(second,false),"Reentry did not use async data preparation");
                auto replacement=Source(512);stream.Track(replacement);stream.Prefetch({replacement});
                Until(stream,[&]{return stream.Snapshot().pendingReads==0 && bool(replacement->points.GetStorage());});
                Check(replacement->points.Read()->front().position[0]==512 && second->points.Read()->front().position[0]==64,
                    "Late completion crossed immutable source identities");
                Check(stream.Snapshot().cancelled>=1 && stream.Snapshot().completed>=1 && stream.Snapshot().failures==0,"Read/cancel paths were not exercised");
            }
            Check(second->points.Read()->front().id==100,"Data owner shutdown invalidated an outstanding capture source");
            Check(immutable.Read()->front().position==original->front().position,"Capture data changed after owner shutdown");
        }
        {
            const auto directoriesBefore=Directories();
            auto corrupt=Source(1024),survivor=Source(2048);survivor->points.SetResident(true);
            Stream::Limits limits;limits.memoryBackingBytes=0;Stream stream(limits);stream.Track(corrupt);
            Until(stream,[&]{return bool(corrupt->points.GetStorage());});
            std::filesystem::path backing;
            for(const auto& path:Directories())if(!directoriesBefore.count(path))
                for(const auto& file:std::filesystem::directory_iterator(path))if(file.path().extension()==".grasspoints")backing=file.path();
            Check(!backing.empty(),"No owned backing file was created for checksum validation");
            {
                std::fstream bytes(backing,std::ios::in|std::ios::out|std::ios::binary);
                char value=0;bytes.get(value);bytes.seekp(0);bytes.put(value^1);bytes.flush();Check(bool(bytes),"Cannot corrupt owned test backing");
            }
            Check(!stream.Ready(corrupt,false),"Corrupt cold data was published synchronously");
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            bool accepted=true;std::string error;
            while(accepted && std::chrono::steady_clock::now()<deadline)
            {accepted=stream.Pump(error);if(accepted)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            Check(!accepted && error.find("content check")!=std::string::npos && stream.Snapshot().failures==1,
                "Damaged cold tile was not rejected before publication");
            Check(!corrupt->points.TryRead() && survivor->points.Read()->front().position[0]==2048,
                "A failed tile read changed an unrelated resident source");
        }
        Vans::VansJobSystem::Get().Shutdown();
        const auto io=Vans::VansIOAudit::Snapshot();Check(!io.empty(),"Tile I/O audit was empty");
        for(const auto& event:io)Check(event.domain==Vans::VansIODomain::Derived,"Vegetation streaming crossed the authoring I/O boundary");
        Check(Directories()==before,"Vegetation session backing files survived their final owners");
        std::cout<<"VEGETATION_TILE_STREAM_PASS asyncRead=1 cancellation=1 reentry=1 replacement=1 captureLifetime=1 checksum=1 derivedIOOnly=1 cleanup=1\n";
        return true;
    }
    catch(const std::exception& error)
    {
        Vans::VansJobSystem::Get().Shutdown();
        std::cerr<<"Vegetation tile stream: "<<error.what()<<'\n';return false;
    }
}
