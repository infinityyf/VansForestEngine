#include "VansSSGIParameters.h"
#include <algorithm>

float VansGraphics::ResolveSSGIScreenTraceDistance(float transportDistance)
{
    return std::clamp(transportDistance, 1.0f, 32.0f);
}

VansGraphics::VansSSGIParameters VansGraphics::BuildSSGIParameters(
    const VansGISettings& gi,
    uint32_t renderWidth,
    uint32_t renderHeight)
{
    const float width = static_cast<float>(std::max(renderWidth, 1u));
    const float height = static_cast<float>(std::max(renderHeight, 1u));
    VansSSGIParameters data{};
    data.screenSize = glm::vec4(width, height, 1.0f / width, 1.0f / height);
    uint32_t regionCount = 0u;
    float maxTraceDistance = 1.0f;
    const float fadeStartRatio = VansSSGIParameters::ScreenTraceFadeStartRatio;
    if(gi.mode==VansGIMode::FixedWorldDDGI)
    {
        // Runtime layout owns the full-scene bounds/grid. The UBO carries only
        // mode-owned query parameters; authored clipmap regions cannot affect it.
        regionCount=1u;auto& destination=data.regions[0];
        destination.volumeSizeAndBias=glm::vec4(0,0,0,gi.fixedWorld.normalBias);
        destination.traceParams=glm::vec4(gi.fixedWorld.trace.maxDistance,fadeStartRatio,0.f,0.f);
        destination.gridDimensionsAndPriority=glm::vec4(1,1,1,0);
        maxTraceDistance=gi.fixedWorld.trace.maxDistance;
    }
    else for (const GIProbeRegionDesc* desc : BuildActiveGIRegionOrder(gi))
    {
        if (regionCount >= kGIMaximumRegionCount)
            continue;
        const GIResolvedRegion region = ResolveGIRegion(*desc);
        VansSSGIRegionParameters& destination = data.regions[regionCount++];
        destination.volumeMin = glm::vec4(region.volumeMin, 0.0f);
        destination.volumeSizeAndBias = glm::vec4(region.volumeSize, region.normalBias);
        destination.traceParams = glm::vec4(
            region.trace.maxDistance, fadeStartRatio, region.volumeFadeDistance, 0.0f);
        destination.gridDimensionsAndPriority = glm::vec4(glm::vec3(region.gridDimensions), region.priority);
        maxTraceDistance = std::max(maxTraceDistance, region.trace.maxDistance);
    }
    data.regionInfo = glm::vec4(
        static_cast<float>(regionCount), ResolveSSGIScreenTraceDistance(maxTraceDistance), fadeStartRatio, 0.0f);
    data.deferredProbeDebug = glm::vec4(
        gi.probeOnlyDeferredOutput ? 1.0f : 0.0f,
        gi.probeOnlyDeferredExposure,
        0.0f,
        0.0f);
    data.directionalReconstruction=glm::vec4(gi.mode==VansGIMode::FixedWorldDDGI && !gi.fullAngularWorldFallbackReference?1.f:0.f,0,0,0);
    return data;
}
