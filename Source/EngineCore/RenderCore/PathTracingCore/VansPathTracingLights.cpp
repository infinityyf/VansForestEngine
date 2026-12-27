#include "VansPathTracingLights.h"
#include "VansPathTracingReGIR.h"
#include <Rtxdi/ReGIR/ReGIR.h>
#include <Rtxdi/LightSampling/RISBufferSegmentAllocator.h>
#include <cmath>
#include <stdexcept>
#include "../VansRenderSceneSnapshot.h"
#include "../../Util/VansFileFingerprint.h"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstring>

namespace VansGraphics
{
PTReGIRGrid::PTReGIRGrid(float cellMeters, float radiusMeters, std::uint32_t lightsPerCell, std::uint32_t candidates)
{
    if (!(cellMeters >= .1f && cellMeters <= 32.f && radiusMeters >= 16.f && radiusMeters <= 8192.f) ||
        lightsPerCell < 8 || lightsPerCell > 512 || !candidates || candidates > 256)
        throw std::invalid_argument("Invalid ReGIR dimensions or candidate count");
    auto& common = parameters.commonParams;
    common.cellSize = cellMeters * .5f; // central cell diameter in metres
    common.lightsPerCell = lightsPerCell;
    common.numRegirBuildSamples = candidates;
    common.samplingJitter = 1.f;
    common.localLightPresamplingMode = REGIR_LOCAL_LIGHT_PRESAMPLING_MODE_UNIFORM;
    common.localLightSamplingFallbackMode = REGIR_LOCAL_LIGHT_FALLBACK_MODE_UNIFORM;
    rtxdi::ReGIRStaticParameters layout;
    layout.lightsPerCell = lightsPerCell;
    layout.onionParameters.onionCoverageLayers = 0;
    // Use the SDK's own shell scale, then add whole coverage layers to reach the requested radius.
    rtxdi::RISBufferSegmentAllocator probe;
    const auto outer = rtxdi::ReGIRContext(layout,probe).GetReGIROnionCalculatedParameters().regirOnionLayers.back();
    for (float r=outer.outerRadius*common.cellSize; r<radiusMeters; r*=outer.layerScale)
        ++layout.onionParameters.onionCoverageLayers;
    rtxdi::RISBufferSegmentAllocator allocation;
    const rtxdi::ReGIRContext context(layout,allocation);
    slots = context.GetReGIRLightSlotCount();
    const auto onion = context.GetReGIROnionCalculatedParameters();
    auto& gpu = parameters.onionParams;
    gpu.numLayerGroups = static_cast<std::uint32_t>(onion.regirOnionLayers.size());
    gpu.cubicRootFactor = onion.regirOnionCubicRootFactor;
    gpu.linearFactor = onion.regirOnionLinearFactor;
    std::copy(onion.regirOnionRings.begin(),onion.regirOnionRings.end(),gpu.rings);
    for (unsigned i=0; i<gpu.numLayerGroups; ++i)
    {
        gpu.layers[i] = onion.regirOnionLayers[i];
        gpu.layers[i].innerRadius *= common.cellSize;
        gpu.layers[i].outerRadius *= common.cellSize;
    }
}

void PTLightTable::Project(const VansRenderLightFrameData& source, const std::vector<VkDescriptorImageInfo>& cookies,
    const VansRenderPunctualShadowFrameInput* registrations)
{
    lights.clear();
    ids.clear();
    rectLayers = 0;
    std::array<std::uint32_t,LIGHT_COOKIE_COUNT> slots;
    if (registrations)
    {
        // Use the existing author identity even for lights with shadow casting disabled.
        slots.fill(0);
        for (const auto& light : registrations->lights)
            slots.at(VansLightCookieOffset(unsigned(light.type)+1) + light.gpuLightIndex) = light.stableLightId;
    }
    auto revision = Vans::VANS_FNV1A64_OFFSET_BASIS;
    const auto append = [&](PTLightGPU& light, std::size_t slot) {
        const auto& projection = source.cookies.data[slot];
        if (projection.options.x > 0.f)
        {
            const auto& view = cookies.at(slot);
            light.parameters.z = float(slot+1);
            revision = Vans::ContinueMemoryFnv1a64(revision,&projection,sizeof(projection));
            revision = Vans::ContinueMemoryFnv1a64(revision,&view.imageView,sizeof(view.imageView));
            revision = Vans::ContinueMemoryFnv1a64(revision,&view.sampler,sizeof(view.sampler));
        }
        if (registrations) ids.push_back(slots[slot]);
        lights.push_back(light);
    };
    lights.reserve(source.directionalLights.size() + source.pointLights.size() + source.spotLights.size() + source.rectLights.size());
    for (const auto& value : source.directionalLights)
    {
        if (value.m_Intensity <= 0.f) continue;
        PTLightGPU light{};
        light.positionType.w = 0.f;
        light.directionOuter = glm::vec4(value.m_Direction, 0.f);
        light.radianceRange = glm::vec4(value.m_Color * value.m_Intensity, 0.f);
        append(light,0);
    }
    localBegin = static_cast<std::uint32_t>(lights.size());
    for (const auto& value : source.pointLights)
    {
        if (value.m_Intensity <= 0.f || value.m_Radius <= 0.f) continue;
        PTLightGPU light{};
        light.parameters.w = value.m_IESProfileIndex+1.f;
        light.positionType = glm::vec4(value.m_Position, 1.f);
        light.radianceRange = glm::vec4(value.m_Color * value.m_Intensity, value.m_Radius);
        append(light,LIGHT_COOKIE_POINT_OFFSET + (&value-source.pointLights.data()));
    }
    for (const auto& value : source.spotLights)
    {
        if (value.m_Intensity <= 0.f || value.m_Radius <= 0.f) continue;
        PTLightGPU light{};
        light.positionType = glm::vec4(value.m_Position, 2.f);
        light.radianceRange = glm::vec4(value.m_Color * value.m_Intensity, value.m_Radius);
        light.directionOuter = glm::vec4(value.m_Direction, std::cos(value.m_OuterCutOff));
        light.parameters.x = std::cos(value.m_InnerCutOff);
        light.parameters.w = value.m_IESProfileIndex+1.f;
        if (value.m_IESProfileIndex >= 0.f) light.radianceRange *= glm::vec4(glm::vec3(value.m_IESIntensityScale),1.f);
        append(light,LIGHT_COOKIE_SPOT_OFFSET + (&value-source.spotLights.data()));
    }
    for (const auto& value : source.rectLights)
    {
        if (value.m_Intensity <= 0.f || value.m_Range <= 0.f) continue;
        static_assert(VANS_MAX_RECT_EMISSION_TEXTURES <= 32);
        if (value.m_TextureSlot >= 0.f) rectLayers |= 1u << static_cast<unsigned>(value.m_TextureSlot);
        PTLightGPU light{};
        light.positionType = glm::vec4(value.m_Position, 3.f);
        light.radianceRange = glm::vec4(value.m_Color * value.m_Intensity, value.m_Range);
        light.directionOuter = glm::vec4(value.m_Normal, value.m_TextureSlot+1.f);
        light.rightWidth = glm::vec4(value.m_Right, value.m_HalfWidth);
        light.upHeight = glm::vec4(value.m_Up, value.m_HalfHeight);
        light.parameters.x = value.m_TexLodBias;
        light.parameters.y = value.m_TwoSided;
        append(light,LIGHT_COOKIE_RECT_OFFSET + (&value-source.rectLights.data()));
    }
    cookieRevision = revision;
}

bool PTLightTable::SameSignal(const PTLightTable& other) const
{
    return cookieRevision == other.cookieRevision && lights.size() == other.lights.size() &&
        (lights.empty() || std::memcmp(lights.data(),other.lights.data(),lights.size()*sizeof(PTLightGPU)) == 0);
}

void PTLightTable::Remap(const PTLightTable& previous, std::vector<glm::ivec2>& map) const
{
    map.assign(std::max(lights.size(),previous.lights.size()),glm::ivec2(-1));
    // Some render profiles omit the shadow publication. A changed dense slot alone
    // cannot prove identity after swap-removal, so only reuse an unchanged table.
    const bool unchanged = ids == previous.ids && SameSignal(previous);
    if (unchanged)
    {
        for (std::size_t i=0; i<lights.size(); ++i) map[i] = glm::ivec2(int(i));
        return;
    }
    // Reverse MIS evaluates the old light with this frame's descriptors.
    // Swap-removal can move an identical cookie to a different slot, and a
    // detached emitter can leave the rect array unbound. Treat a changed
    // texture assignment as a removal and insertion in both directions.
    const auto linkLight = [&](std::uint32_t current, int old) {
        const auto& a = lights[current];
        const auto& b = previous.lights[old];
        if (a.positionType.w != b.positionType.w || a.parameters.z != b.parameters.z) return;
        if (a.positionType.w == 3.f && a.directionOuter.w != b.directionOuter.w) return;
        map[current].x = old;
        map[old].y = int(current);
    };
    if (localBegin && previous.localBegin) linkLight(0,0);
    std::array<std::pair<std::uint32_t,int>,LIGHT_COOKIE_COUNT> lookup;
    auto end = lookup.begin();
    for (auto i=previous.localBegin; i<previous.ids.size(); ++i)
        if (previous.ids[i]) *end++ = {previous.ids[i],int(i)};
    std::sort(lookup.begin(),end);
    for (auto i=localBegin; i<ids.size(); ++i)
    {
        const auto it = std::lower_bound(lookup.begin(),end,std::make_pair(ids[i],0));
        if (it == end || it->first != ids[i]) continue;
        linkLight(i,it->second);
    }
}
}
