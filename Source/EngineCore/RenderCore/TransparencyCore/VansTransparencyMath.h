#pragma once

#include "VansTransparencyGPU.h"
#include <glm/glm.hpp>
#include <optional>

namespace VansGraphics
{
    // 表面 C/T 与介质 S/T 使用相同代数；数值参考采用 double，GPU 使用 float。
    struct VansTransmissionOperator
    {
        glm::dvec3 radiance{0.0};
        glm::dvec3 transmittance{1.0};
    };

    enum class VansMediaSegmentStatus
    {
        Valid = VANS_TRANSPARENCY_MEDIA_VALID,
        RequiresLocalIntegration = VANS_TRANSPARENCY_MEDIA_LOCAL_INTEGRATION,
        InvalidCumulativeInput = VANS_TRANSPARENCY_MEDIA_INVALID
    };

    struct VansMediaSegmentResult
    {
        VansMediaSegmentStatus status = VansMediaSegmentStatus::InvalidCumulativeInput;
        VansTransmissionOperator transport;
    };

    bool VansIsValidTransmission(const VansTransmissionOperator& value);
    VansTransmissionOperator VansComposeTransmission(
        const VansTransmissionOperator& nearValue,
        const VansTransmissionOperator& farValue);
    glm::dvec3 VansApplyTransmission(
        const VansTransmissionOperator& transport,
        const glm::dvec3& backgroundRadiance);
    VansTransmissionOperator VansCoveredTransmission(
        const VansTransmissionOperator& coveredValue, double coverage);
    VansTransmissionOperator VansSurfaceInCameraSpace(
        const VansTransmissionOperator& surface,
        const VansTransmissionOperator& cameraToSurface, std::uint32_t kindAndFlags);

    // 不可恢复的前缀明确返回状态；禁止用 epsilon 除法冒充有效区间。
    VansMediaSegmentResult VansExtractMediaSegment(
        const glm::dvec3& startScattering, const glm::dvec3& startOpticalDepth,
        const glm::dvec3& endScattering, const glm::dvec3& endOpticalDepth);
    std::optional<VansTransmissionOperator> VansIntegrateConstantMedium(
        const glm::dvec3& sourcePerMeter,
        const glm::dvec3& extinctionPerMeter,
        double lengthMeters);
}
