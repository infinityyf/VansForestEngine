#pragma once

#include "VansGILightingChangeTracker.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIClipmapLayout.h"
#include <cstdint>
#include <stdexcept>

namespace VansGraphics
{
    struct alignas(16) VansSSGIHistoryParameters
    {
        glm::vec4 screenSize{0.0f};
        // x 为上一成功帧表面有效性，yz 为 previous-current jitter UV；w 为光照响应范围类型。
        glm::vec4 frameParams{0.0f};
        // xyz 为局部范围；w 为本次光源变化的时域响应权重。
        glm::vec4 lightingMinimum{0.0f};
        // w 为4+接受帧采样相位；低两位仍供Raw四相位覆盖，完整周期供方向补测。
        // 历史有效性只由frameParams.x表示。
        glm::vec4 lightingMaximum{0.0f};
        // x 为最终像素历史的最小更新权重；方向历史存在时避免叠加长时域。
        glm::vec4 temporalPolicy{0.0f};
    };
    static_assert(sizeof(VansSSGIHistoryParameters) == 80);

    struct alignas(16) VansSSGIHistoryFrameInput
    {
        VansSSGIHistoryParameters frame;
        glm::uvec4 control{0u};
    };
    static_assert(sizeof(VansSSGIHistoryFrameInput) == 96);

    // CPU 持有接受槽和新照明事件；持续时间、作用域和历史权重在 GPU 推进。
    class VansSSGIHistory
    {
    public:
        void Reset() { *this = {}; }
        void Invalidate() { m_HistoryValid = false; }
        uint32_t WriteIndex() const { return m_WriteIndex; }
        bool HasHistory() const { return m_HistoryValid; }

        void NotifyLighting(const VansGILightingChanges& changes, float gatherReach)
        {
            if (!changes.Any()) return;
            m_Weight = glm::max(m_Weight,glm::clamp(changes.changeAmount,0.125f,1.0f));
            if (changes.global)
            {
                m_Pending.global = true;
                m_Pending.local.reset();
            }
            else if (!m_Pending.global)
            {
                const glm::vec3 extent(gatherReach);
                const VansGILightingBounds added{changes.local->minimum - extent, changes.local->maximum + extent};
                if (!m_Pending.local) m_Pending.local = added;
                else
                {
                    m_Pending.local->minimum = glm::min(m_Pending.local->minimum, added.minimum);
                    m_Pending.local->maximum = glm::max(m_Pending.local->maximum, added.maximum);
                }
            }
        }

        void SetProbeLightingInput(bool pending) { m_NewProbeLightingInput = pending; }

        VansSSGIHistoryFrameInput PrepareFrame(uint32_t width, uint32_t height, glm::vec2 jitterDelta,
            uint32_t acceptedProbeSlot = 0u)
        {
            if (m_Recorded) throw std::logic_error("SSGI history reused before resolving its recorded frame");
            m_Recorded = true;
            VansSSGIHistoryFrameInput input;
            auto& result = input.frame;
            const float w = float(width ? width : 1u), h = float(height ? height : 1u);
            result.screenSize = glm::vec4(w, h, 1.0f / w, 1.0f / h);
            result.frameParams = glm::vec4(m_HistoryValid ? 1.0f : 0.0f, jitterDelta,
                m_Pending.global ? 1.0f : m_Pending.local ? 2.0f : 0.0f);
            if (m_Pending.local)
            {
                result.lightingMinimum = glm::vec4(m_Pending.local->minimum, 0.0f);
                result.lightingMaximum = glm::vec4(m_Pending.local->maximum, 0.0f);
            }
            result.lightingMinimum.w = m_Weight;
            result.lightingMaximum.w=float(4u+m_SamplingPhase);
            input.control = glm::uvec4(m_NewProbeLightingInput ? 1u : 0u, m_ResponseReady ? 1u : 0u,
                acceptedProbeSlot, 0u);
            return input;
        }

        void ResolveRecordedFrame(bool submitted, bool sceneGraphExecuted = false)
        {
            if (!m_Recorded)
            {
                // 每帧开始的空取消不改变历史；真正执行过的图可能覆盖了出射辐射。
                if (sceneGraphExecuted) Invalidate();
                return;
            }
            if (!submitted)
            {
                m_Recorded = false;
                Invalidate();
                return;
            }
            m_Recorded = false;
            m_WriteIndex ^= 1u;
            m_SamplingPhase = (m_SamplingPhase + 1u) % SSGI_CLIPMAP_SAMPLING_PERIOD;
            m_Pending = {};
            m_Weight = 0.0f;
            m_ResponseReady = true;
            m_HistoryValid = true;
        }

    private:
        uint32_t m_WriteIndex = 0u, m_SamplingPhase = 0u;
        bool m_HistoryValid = false, m_Recorded = false, m_ResponseReady = false;
        bool m_NewProbeLightingInput = false;
        float m_Weight = 0.0f;
        VansGILightingChanges m_Pending;
    };
}
