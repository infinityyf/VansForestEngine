#pragma once
#include "VansVolumeFrame.h"
#include "../../IOCore/VansAsyncIO.h"
#include "../../AssetCore/VansSparseVolume.h"
#include <atomic>
#include <memory>
#include <vector>

namespace VansGraphics
{
struct VansVolumeStreamStats
{
    uint64_t readBytes=0, requestedBytes=0, decodeUs=0, waitUs=0;
    uint32_t reads=0, canceled=0, corrupt=0, throttled=0;
};

struct VansVolumePayload
{
    std::vector<uint32_t> pages;
    std::vector<uint8_t> texels;
    glm::uvec3 dimensions{};
    std::shared_ptr<std::atomic_size_t> budget;
    size_t reserved=0;
    ~VansVolumePayload() { if (budget) budget->fetch_sub(reserved); }
};

struct VansVolumePair
{
    std::shared_ptr<const VansVolumePayload> a,b;
    glm::uvec3 extent{};
    glm::vec3 lower{-.5f}, upper{.5f};
    uint32_t frame=0,next=0;
    float fraction=0;
    bool coarse=false;
    explicit operator bool() const { return a && b; }
};

// One immutable asset version, many independent playback cursors. Render thread
// submits ranges and polls, workers only see owned byte ranges and decode state.
class VansVolumeStream
{
public:
    VansVolumeStream(Vans::VansAsyncIO& io,const Vans::VansIOQuota& quota,
        std::shared_ptr<const Vans::VansContentLocator> source,std::shared_ptr<std::atomic_size_t> budget);
    ~VansVolumeStream();
    void Begin(uint64_t epoch,VansVolumeStreamStats& stats);
    glm::uvec3 Extent() const;
    VansVolumePair Request(const VansVolumeFrame& instance,bool coarseOnly);
    // All active clips share the same I/O quota. Service display requests
    // for every clip before allowing speculative reads.
    static void Submit(const std::vector<VansVolumeStream*>& active,VansVolumeStreamStats& stats);
    const char* Error() const;
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
