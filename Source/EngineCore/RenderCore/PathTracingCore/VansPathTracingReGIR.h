#pragma once
#include <cstdint>
#include <Rtxdi/ReGIR/ReGIRParameters.h>

namespace VansGraphics
{
struct PTReGIRGrid
{
    ReGIR_Parameters parameters{};
    std::uint32_t slots{};
    std::uint64_t ProposalBytes() const { return std::uint64_t(slots)*8; }

    PTReGIRGrid(float cellMeters, float radiusMeters, std::uint32_t lightsPerCell, std::uint32_t candidates);
};
}
