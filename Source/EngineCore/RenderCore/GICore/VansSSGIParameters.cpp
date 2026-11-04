#include "VansSSGIParameters.h"
#include <algorithm>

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
    float fadeStartRatio = 0.75f;
    for (const GIProbeRegionDesc* desc : BuildActiveGIRegionOrder(gi))
    {
        if (regionCount >= kGIMaximumRegionCount)
            continue;
        const GIResolvedRegion region = ResolveGIRegion(*desc);
        VansSSGIRegionParameters& destination = data.regions[regionCount++];
        destination.volumeMin = glm::vec4(region.volumeMin, 0.0f);
        destination.volumeSizeAndBias = glm::vec4(region.volumeSize, region.normalBias);
        destination.traceParams = glm::vec4(
            region.trace.maxDistance, 0.75f, region.volumeFadeDistance, 0.0f);
        destination.gridDimensionsAndPriority = glm::vec4(glm::vec3(region.gridDimensions), region.priority);
        maxTraceDistance = std::max(maxTraceDistance, region.trace.maxDistance);
        fadeStartRatio = std::min(fadeStartRatio, destination.traceParams.y);
    }
    data.regionInfo = glm::vec4(
        static_cast<float>(regionCount), maxTraceDistance, fadeStartRatio, 0.0f);
    data.deferredProbeDebug = glm::vec4(
        gi.probeOnlyDeferredOutput ? 1.0f : 0.0f,
        gi.probeOnlyDeferredExposure,
        0.0f,
        0.0f);
    return data;
}
