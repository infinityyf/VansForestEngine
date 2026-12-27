#pragma once

#include <algorithm>
#include <cstdint>

namespace VansGraphics
{
// 与 PathTracing/Grass.comp 的推送常量同布局。一个线程最多写一个顶点和一个索引。
struct VansPathGrassRange
{
    std::uint32_t vertexCount, indexCount, stride, blades, subBlades, flags;
    std::uint32_t Vertices() const { return blades * vertexCount; }
    std::uint32_t Indices() const { return blades * indexCount; }
    std::uint32_t Groups() const { return (std::max(Vertices(), Indices()) + 63u) / 64u; }
};
static_assert(sizeof(VansPathGrassRange) == 24);

// 两个帧槽共读同一份草 BLAS。首次成功提交之后停止构建，等该提交所在槽退休才回收 scratch。
class VansPathGrassBuild final
{
public:
    bool Ready() const { return m_Ready; }
    void Resolve(std::uint32_t slot, bool submitted, bool executed)
    {
        if (!m_Ready && submitted && executed)
        {
            m_Ready = true;
            m_ScratchSlot = slot;
        }
    }
    bool RetireScratch(std::uint32_t retiredSlot)
    {
        if (m_ScratchSlot == UINT32_MAX || m_ScratchSlot != retiredSlot) return false;
        m_ScratchSlot = UINT32_MAX;
        return true;
    }
private:
    bool m_Ready = false;
    std::uint32_t m_ScratchSlot = UINT32_MAX;
};
}
