#pragma once
#include "../../ParticleCore/VansParticleEmitter.h"
#include "../../ParticleCore/VansParticleInstanceData.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/packing.hpp>

namespace VansGraphics
{
// Geometry motion handles position/size/rotation. Only inputs actually used by
// the native texture/tint calculation request additional history rejection.
inline bool VansParticleSurfaceInputsChanged(const VansParticleRendererConfig& config,
    const VansParticleInstanceData& previous,const VansParticleInstanceData& current)
{
    if(previous.m_Color!=current.m_Color) return true;
    const float frames=float(config.m_SpriteColumns)*float(config.m_SpriteRows);
    if(config.m_SpriteSheetEnabled && frames>1.0f)
    {
        if(config.m_LightingMode==VansParticleLightingMode::SpriteCard)
        {
            const auto sample=[frames](float frame)
            {
                const float first=std::clamp(std::floor(frame),0.0f,frames-1.0f);
                const float next=std::clamp(std::floor(frame)+1.0f,0.0f,frames-1.0f);
                return glm::vec3(first,next,first==next ? 0.0f : frame-std::floor(frame));
            };
            if(sample(previous.m_FrameIndex)!=sample(current.m_FrameIndex)) return true;
        }
        else
        {
            const auto sample=[frames](float frame) { return int(frame-frames*std::floor(frame/frames)); };
            if(sample(previous.m_FrameIndex)!=sample(current.m_FrameIndex)) return true;
        }
    }
    if(config.m_LightingMode==VansParticleLightingMode::SpriteCard && config.m_Card.breakup!=VansParticleCardBreakup::None)
    {
        const auto before=glm::unpackHalf2x16(previous.m_Padding.y),after=glm::unpackHalf2x16(current.m_Padding.y);
        if(before.x!=after.x) return true;
        if(config.m_Card.breakup==VansParticleCardBreakup::Zoom && (before.x!=0.0f || after.x!=0.0f))
        {
            const float a=before.y*config.m_Card.breakupZoomScale,b=after.y*config.m_Card.breakupZoomScale;
            if(a-std::floor(a)!=b-std::floor(b)) return true;
        }
    }
    return false;
}
}
