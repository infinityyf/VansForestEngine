#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <cstring>
#include <memory>
#include "VansLightFrameTypes.h"
#include <cstddef>

namespace VansGraphics::WorldLightIndex
{
    constexpr std::uint32_t PointSlots=VANS_MAX_POINT_LIGHTS;
    constexpr std::uint32_t SpotSlots=VANS_MAX_SPOT_LIGHTS;
    constexpr std::uint32_t RectSlots=VANS_MAX_RECT_LIGHTS;
    constexpr std::uint32_t Limit=PointSlots+SpotSlots+RectSlots;
    constexpr std::uint32_t Cells=64, Words=Limit/32, Stride=24;
    static_assert(PointSlots%32==0 && SpotSlots%32==0 && RectSlots%32==0);
    static_assert(Words==22 && 1+Words<=Stride);

    struct Support
    {
        std::array<float,3> center;
        float radius;
        std::uint32_t slot;
    };

    // Layout matches vec4, vec4, and the fixed std430 packed mask array.
    struct alignas(16) Index
    {
        std::array<float,4> originAndEnabled{};
        std::array<float,4> scale{};
        std::array<std::uint32_t,3*Cells*Stride> masks{};

        static std::uint32_t Cell(float x,float origin,float factor)
        {
            const float relative=(x-origin)*factor;
            return static_cast<std::uint32_t>(std::clamp(relative,0.0f,float(Cells-1)));
        }

    };

    static_assert(sizeof(Index)==32+3*Cells*Stride*sizeof(std::uint32_t));

    namespace Detail
    {
    // 仅供下面两个 owner 入口填入刚默认构造的 Index；失败时它仍为全零。
    // 先验证全部支持范围，再写 header，避免非法后轴留下部分发布数据。
    inline void BuildInto(Index& index,const Support* supports,std::size_t count)
    {
        const float infinity=std::numeric_limits<float>::infinity();
        std::array<float,3> lower{infinity,infinity,infinity}, upper{-infinity,-infinity,-infinity};
        for(std::size_t i=0;i<count;++i)
        {
            const Support& support=supports[i];
            if(support.slot>=Limit || !std::isfinite(support.radius) || support.radius<0.0f)
                return;
            for(std::uint32_t axis=0;axis<3;++axis)
            {
                const float center=support.center[axis];
                if(!std::isfinite(center)) return;
                lower[axis]=std::min(lower[axis],std::nextafter(center-support.radius,-infinity));
                upper[axis]=std::max(upper[axis],std::nextafter(center+support.radius,infinity));
            }
        }
        if(count==0) return;
        std::array<float,3> factors;
        for(std::uint32_t axis=0;axis<3;++axis)
        {
            const float extent=upper[axis]-lower[axis];
            if(!std::isfinite(extent)) return;
            factors[axis]=float(Cells)/std::max(extent,1.0f);
        }
        for(std::uint32_t axis=0;axis<3;++axis)
        {
            index.originAndEnabled[axis]=lower[axis];
            index.scale[axis]=factors[axis];
        }
        for(std::size_t i=0;i<count;++i)
        {
            const Support& support=supports[i];
            const std::uint32_t word=support.slot/32, bit=1u<<(support.slot%32);
            for(std::uint32_t axis=0;axis<3;++axis)
            {
                const float left=std::nextafter(support.center[axis]-support.radius,-infinity);
                const float right=std::nextafter(support.center[axis]+support.radius,infinity);
                const int first=std::max(0,int(Index::Cell(left,lower[axis],index.scale[axis]))-1);
                const int last=std::min(int(Cells)-1,int(Index::Cell(right,lower[axis],index.scale[axis]))+1);
                for(int cell=first;cell<=last;++cell)
                {
                    const std::uint32_t row=(axis*Cells+std::uint32_t(cell))*Stride;
                    index.masks[row]|=1u<<word;
                    index.masks[row+word+1]|=bit;
                }
            }
        }
        index.originAndEnabled[3]=1.0f;
    }
    }

    inline Index Build(const Support* supports, std::size_t count)
    {
        Index index;
        Detail::BuildInto(index,supports,count);
        return index;
    }

    // The prepared slot number is the identity consumed by all lighting shaders.
    // Record the support while the light owner is already processing that slot.
    class Publication
    {
    public:
        void Prepare(std::array<std::uint32_t,3> counts)
        {
            m_Dirty|=counts!=m_Counts;
            m_Counts=counts;
        }

        void Record(std::uint32_t slot,const glm::vec3& position,float radius)
        {
            const std::array<float,4> support{position.x,position.y,position.z,radius};
            if (std::memcmp(support.data(), m_Supports[slot].data(), support.size()*sizeof(float)) == 0) return;
            m_Supports[slot]=support;
            m_Dirty=true;
        }

        std::shared_ptr<const Index> Finish()
        {
            if(!m_Dirty) return m_Current;
            std::array<Support,Limit> packed;
            const std::array<std::uint32_t,3> offsets{0u,PointSlots,PointSlots+SpotSlots};
            std::size_t used=0;
            for(std::size_t kind=0;kind<m_Counts.size();++kind)
            {
                for(std::uint32_t i=0;i<m_Counts[kind];++i)
                {
                    const std::uint32_t slot=offsets[kind]+i;
                    const auto& value=m_Supports[slot];
                    packed[used++]={{value[0],value[1],value[2]},value[3],slot};
                }
            }
            auto next=std::make_shared<Index>();
            Detail::BuildInto(*next,packed.data(),used);
            m_Current=std::move(next);
            m_Dirty=false;
            return m_Current;
        }
    private:
        std::array<std::uint32_t,3> m_Counts{};
        std::array<std::array<float,4>,Limit> m_Supports{};
        std::shared_ptr<const Index> m_Current;
        bool m_Dirty=false;
    };
}
