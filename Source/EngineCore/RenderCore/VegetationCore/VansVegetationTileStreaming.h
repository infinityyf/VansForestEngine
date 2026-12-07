#pragma once
#include "../../PcgCore/VansPcgBatchPlan.h"
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
// 植被集合私有的数据准备服务；不接触 GPU、相机对象或其他渲染功能。
class VansVegetationTileStreaming
{
public:
    using Source=std::shared_ptr<const Vans::VansPcgBatchSource>;
    struct Limits
    {
        std::size_t memoryBackingBytes=8*1024*1024;
        std::size_t writeBatchBytes=4*1024*1024;
        std::size_t readBufferBytes=64*1024*1024;
        std::size_t prefetchBytes=16*1024*1024;
        std::size_t decodeBytesPerFrame=512*1024;
        std::size_t requests=64;
    };
    struct Diagnostics
    {
        std::uint64_t storedBytes=0,readBytes=0,barrierReadBytes=0,requests=0,completed=0,cancelled=0,failures=0;
        std::size_t memoryBackingBytes=0,prefetchBytes=0,pendingReads=0,pendingWrites=0;
    };
    VansVegetationTileStreaming();
    explicit VansVegetationTileStreaming(Limits limits);
    ~VansVegetationTileStreaming();
    void Track(const Source& source);
    bool Pump(std::string& error);
    void Prefetch(const std::vector<Source>& sources);
    // 初次视图／切镜在发布前准备完整输入，连续移动只有非阻塞查询。
    std::shared_ptr<const Vans::VansPcgPointPage::Points> Ready(const Source& source,bool barrier);
    Diagnostics Snapshot() const;
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
