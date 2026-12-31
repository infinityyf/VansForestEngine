#include "VansParticleLights.h"
#include "../VansRenderSceneSnapshot.h"
#include "../BRDFData/VansGIWorldLightIndex.h"

namespace VansGraphics
{
void VansAppendParticleLights(VansRenderSceneFrameSnapshot& snapshot)
{
    auto& lighting=snapshot.light;
    if (!lighting.prepared || lighting.pointLights.size()>=VANS_MAX_POINT_LIGHTS) return;
    // Authored scene lights always keep their slots. No registration, shadow allocation,
    // scene transform, light-manager mutation, or frame-to-frame references.
    const auto before=lighting.pointLights.size();
    const auto end=std::min<size_t>(before+32,VANS_MAX_POINT_LIGHTS);
    for (const auto& frame:snapshot.particles)
    {
        if (!frame.data) continue;
        for (const auto& source:frame.data->lights)
        {
            if (lighting.pointLights.size()>=end) break;
            VansPointLight point{};
            point.m_Position=source.position;
            point.m_Radius=source.radius;
            point.m_Color=source.color;
            point.m_Intensity=source.intensity;
            point.m_ShadowMetaIndex=VANS_INVALID_SHADOW_INDEX;
            point.m_IESProfileIndex=-1;
            lighting.pointLights.push_back(point);
        }
        if (lighting.pointLights.size()>=end) break;
    }
    if (before==lighting.pointLights.size()) return;
    // Rebuild the read-only spatial index with the existing owner code. Never
    // publish more lights to the packed list than to its world-space index.
    WorldLightIndex::Publication publication;
    publication.Prepare({uint32_t(lighting.pointLights.size()),uint32_t(lighting.spotLights.size()),
        uint32_t(lighting.rectLights.size())});
    uint32_t i=0;
    for (const auto& p:lighting.pointLights) publication.Record(i++,p.m_Position,std::abs(p.m_Radius));
    i=WorldLightIndex::PointSlots;
    for (const auto& s:lighting.spotLights) publication.Record(i++,s.m_Position,std::abs(s.m_Radius));
    i=WorldLightIndex::PointSlots+WorldLightIndex::SpotSlots;
    for (const auto& r:lighting.rectLights) publication.Record(i++,r.m_Position,std::abs(r.m_Range));
    lighting.worldLightIndex=publication.Finish();
}
}
