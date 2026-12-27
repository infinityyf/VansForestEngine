// A pixel owns its packet. The producer appends pixel IDs to the bins and
// publishes a group base exactly once per 64 entries. No shader polls a peer.
[[vk::binding(59,0)]] RWByteAddressBuffer ptWork;
#ifdef PT_RAY_RESUME
static uint ptResumeAddress;
#endif

uint PTQueueAddress(uint pixel) { return PT_QUEUE_HEADER_BYTES + pixel*PT_QUEUE_PACKET_BYTES; }
uint PTQueueCount(uint bin) { return 16u + bin*4u; }
uint PTQueueIndex(uint slot)
{
    return PTQueueAddress(frame.extent.x*frame.extent.y) + slot*4u;
}
uint PTQueueGroup(uint group)
{
    uint pixels = frame.extent.x*frame.extent.y;
    return PTQueueIndex(PT_QUEUE_INDEX_COUNT(pixels) + group);
}

uint PTQueueBin(float3 direction, bool reflected)
{
    return (reflected ? 8u : 0u) | (direction.x < 0 ? 1u : 0u) |
        (direction.y < 0 ? 2u : 0u) | (direction.z < 0 ? 4u : 0u);
}

void PTAppendRay(uint pixel, uint bin)
{
    uint quota = PT_QUEUE_QUOTA(frame.extent.x*frame.extent.y);
    uint rank;
    ptWork.InterlockedAdd(PTQueueCount(bin),1u,rank);
    if (rank >= quota)
    {
        bin = PT_QUEUE_BINS;
        ptWork.InterlockedAdd(PTQueueCount(bin),1u,rank);
    }
    uint index = bin*quota + rank;
    if (rank%PT_QUEUE_GROUP_WIDTH == 0u)
    {
        uint group;
        ptWork.InterlockedAdd(4u,1u,group);
        ptWork.Store(PTQueueGroup(group),index);
    }
    ptWork.Store(PTQueueIndex(index),pixel);
}

bool PTResumePixel(uint group, uint lane, out uint pixel)
{
    uint quota = PT_QUEUE_QUOTA(frame.extent.x*frame.extent.y);
    uint base = ptWork.Load(PTQueueGroup(group));
    uint bin = min(base/quota,PT_QUEUE_BINS);
    uint count = ptWork.Load(PTQueueCount(bin));
    if (bin < PT_QUEUE_BINS) count = min(count,quota);
    uint index = base+lane;
    pixel = 0;
    if (index-bin*quota >= count) return false;
    pixel = ptWork.Load(PTQueueIndex(index));
    return true;
}
