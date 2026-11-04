#include "VansTransparencyMath.h"

#include <cmath>

namespace VansGraphics
{
namespace
{
    bool NonnegativeFinite(const glm::dvec3& value)
    {
        for (int channel = 0; channel < 3; ++channel)
            if (!std::isfinite(value[channel]) || value[channel] < 0.0) return false;
        return true;
    }
}

    bool VansIsValidTransmission(const VansTransmissionOperator& value)
    {
        return NonnegativeFinite(value.radiance) && NonnegativeFinite(value.transmittance) &&
            glm::all(glm::lessThanEqual(value.transmittance, glm::dvec3(1.0)));
    }

    VansTransmissionOperator VansComposeTransmission(
        const VansTransmissionOperator& nearValue,
        const VansTransmissionOperator& farValue)
    {
        return {nearValue.radiance + nearValue.transmittance * farValue.radiance,
            nearValue.transmittance * farValue.transmittance};
    }

    glm::dvec3 VansApplyTransmission(const VansTransmissionOperator& transport,
        const glm::dvec3& backgroundRadiance)
    {
        return transport.radiance + transport.transmittance * backgroundRadiance;
    }

    VansTransmissionOperator VansCoveredTransmission(
        const VansTransmissionOperator& coveredValue, double coverage)
    {
        return {coverage * coveredValue.radiance,
            glm::dvec3(1.0 - coverage) + coverage * coveredValue.transmittance};
    }

    VansTransmissionOperator VansSurfaceInCameraSpace(
        const VansTransmissionOperator& surface,
        const VansTransmissionOperator& cameraToSurface, std::uint32_t kindAndFlags)
    {
        auto radiance = cameraToSurface.transmittance * surface.radiance;
        if ((kindAndFlags & VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY) == 0u)
            radiance += (glm::dvec3(1.0) - surface.transmittance) * cameraToSurface.radiance;
        return {radiance, surface.transmittance};
    }

    VansMediaSegmentResult VansExtractMediaSegment(
        const glm::dvec3& startScattering, const glm::dvec3& startOpticalDepth,
        const glm::dvec3& endScattering, const glm::dvec3& endOpticalDepth)
    {
        VansMediaSegmentResult result;
        if (!NonnegativeFinite(startScattering) || !NonnegativeFinite(startOpticalDepth) ||
            !NonnegativeFinite(endScattering) || !NonnegativeFinite(endOpticalDepth) ||
            glm::any(glm::lessThan(endScattering, startScattering)) ||
            glm::any(glm::lessThan(endOpticalDepth, startOpticalDepth))) return result;
        const glm::dvec3 prefixTransmittance = glm::exp(-startOpticalDepth);
        if (glm::any(glm::lessThanEqual(prefixTransmittance,
            glm::dvec3(VANS_TRANSPARENCY_MIN_PREFIX_TRANSMITTANCE))))
        {
            result.status = VansMediaSegmentStatus::RequiresLocalIntegration;
            return result;
        }
        result.transport = {(endScattering - startScattering) / prefixTransmittance,
            glm::exp(-(endOpticalDepth - startOpticalDepth))};
        if (VansIsValidTransmission(result.transport)) result.status = VansMediaSegmentStatus::Valid;
        return result;
    }

    std::optional<VansTransmissionOperator> VansIntegrateConstantMedium(
        const glm::dvec3& sourcePerMeter, const glm::dvec3& extinctionPerMeter,
        double lengthMeters)
    {
        if (!NonnegativeFinite(sourcePerMeter) || !NonnegativeFinite(extinctionPerMeter) ||
            !std::isfinite(lengthMeters) || lengthMeters < 0.0) return std::nullopt;
        VansTransmissionOperator result;
        for (int channel = 0; channel < 3; ++channel)
        {
            const double sigma = extinctionPerMeter[channel];
            const double tau = sigma * lengthMeters;
            if (!std::isfinite(tau)) return std::nullopt;
            result.transmittance[channel] = std::exp(-tau);
            const double integratedLength = sigma == 0.0 ? lengthMeters : -std::expm1(-tau) / sigma;
            result.radiance[channel] = sourcePerMeter[channel] * integratedLength;
        }
        if (!VansIsValidTransmission(result)) return std::nullopt;
        return result;
    }
}
