#pragma once
#include "../VansRenderProxyHandle.h"
#include "../../Util/VansFileFingerprint.h"
#include <GLM/glm.hpp>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace VansGraphics
{
    // Render-consume 所有：刚体网格也可能由动画挂点/脚本移动，不能仅按无蒙皮判为静态。
    // 每个代理槽保留一条观察，generation 或场景变化时重置；容量跟随代理分配器的槽高水位。
    class VansShadowCasterStability final
    {
    public:
        void ResetForScene(std::uint64_t epoch)
        {
            if (m_Epoch==epoch) return;
            m_Slots.clear();m_Epoch=epoch;
        }
        bool Preview(VansRenderProxyHandle handle,const glm::mat4& frozenModel) const
        {
            if (!handle.IsValid()) return false;
            if (handle.index>=m_Slots.size() || m_Slots[handle.index].generation!=handle.generation)
                return true;
            const auto& slot=m_Slots[handle.index];
            return !slot.dynamic && std::memcmp(&slot.model,&frozenModel,sizeof(glm::mat4))==0;
        }
        bool Observe(VansRenderProxyHandle handle,const glm::mat4& frozenModel)
        {
            if (!handle.IsValid()) return false;
            if (handle.index>=m_Slots.size()) m_Slots.resize(std::size_t(handle.index)+1);
            auto& slot=m_Slots[handle.index];
            if (slot.generation!=handle.generation)
            {
                slot={};slot.generation=handle.generation;slot.model=frozenModel;
                return true;
            }
            if (!slot.dynamic && std::memcmp(&slot.model,&frozenModel,sizeof(glm::mat4))!=0)
                slot.dynamic=true;
            // 一旦运动就在本代场景中沿用每帧绘制；返回旧姿态也不反复重建整级静态深度。
            return !slot.dynamic;
        }
        // The distant cache can readmit an edited/static object after it settles.
        // Observe() deliberately remains conservative for the existing realtime CSM cache.
        std::optional<std::uint64_t> ObserveSettled(VansRenderProxyHandle handle,const glm::mat4& frozenModel)
        {
            if (!handle.IsValid()) return std::nullopt;
            if (handle.index>=m_Slots.size()) m_Slots.resize(std::size_t(handle.index)+1);
            auto& slot=m_Slots[handle.index];
            if (slot.generation!=handle.generation)
            {
                slot={};slot.generation=handle.generation;slot.model=frozenModel;
            }
            else if (std::memcmp(&slot.model,&frozenModel,sizeof(glm::mat4))!=0)
            {
                slot.dynamic=true;slot.model=frozenModel;slot.settledSamples=0;
                slot.poseFingerprint.reset();
                return std::nullopt;
            }
            if (slot.dynamic)
            {
                constexpr std::uint32_t settledObservations=16u;
                if (slot.settledSamples<settledObservations) ++slot.settledSamples;
                if (slot.settledSamples<settledObservations) return std::nullopt;
            }
            // 已稳定的矩阵只计算一次内容指纹。运动期间等到重新准入再计算。
            if (!slot.poseFingerprint)
                slot.poseFingerprint=Vans::ComputeMemoryFnv1a64(&slot.model,sizeof(slot.model));
            return slot.poseFingerprint;
        }
    private:
        struct Slot
        {
            glm::mat4 model{1.0f};
            std::uint32_t generation=0;
            bool dynamic=false;
            std::uint32_t settledSamples=0;
            std::optional<std::uint64_t> poseFingerprint;
        };
        std::vector<Slot> m_Slots;
        std::uint64_t m_Epoch=0;
    };
}
