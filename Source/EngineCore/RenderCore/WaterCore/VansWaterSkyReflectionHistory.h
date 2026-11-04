#pragma once

#include "../VansRenderRuntimeConfig.h"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace VansGraphics
{
    // 仅 Water 私有捕获的提交历史；不缓存全局环境或推进其他系统的时钟。
    class VansWaterSkyReflectionHistory final
    {
    public:
        static constexpr std::uint64_t RefreshInterval = 8;
        static constexpr float OriginRefreshDistance = 16.0f;

        bool Prepare(std::uint32_t slot, const glm::vec3& origin)
        {
            // 重复录制不能把尚未提交的输出当作有效缓存。
            Resolve(false);
            const auto& state = m_Slots.at(slot);
            const glm::vec3 delta = origin - state.origin;
            m_Update = !state.valid || m_AcceptedFrames - state.updatedAt >= RefreshInterval ||
                glm::dot(delta, delta) >= OriginRefreshDistance * OriginRefreshDistance;
            m_Prepared = true;
            m_RecordedSlot = slot;
            m_RecordedOrigin = origin;
            return m_Update;
        }

        void Resolve(bool accepted)
        {
            if (!m_Prepared)
            {
                // 水体暂时不执行时仍推进已提交帧时钟，重新启用后不复用过期天空。
                if (accepted) ++m_AcceptedFrames;
                return;
            }
            auto& state = m_Slots[m_RecordedSlot];
            if (m_Update)
            {
                state.valid = accepted;
                if (accepted)
                {
                    state.origin = m_RecordedOrigin;
                    state.updatedAt = m_AcceptedFrames;
                }
            }
            if (accepted) ++m_AcceptedFrames;
            m_Prepared = false;
        }

    private:
        struct Slot
        {
            glm::vec3 origin{0.0f};
            std::uint64_t updatedAt = 0;
            bool valid = false;
        };
        std::array<Slot, VansCommandRecordingConfig::MaximumFramesInFlight> m_Slots{};
        glm::vec3 m_RecordedOrigin{0.0f};
        std::uint64_t m_AcceptedFrames = 0;
        std::uint32_t m_RecordedSlot = 0;
        bool m_Prepared = false;
        bool m_Update = false;
    };
}
