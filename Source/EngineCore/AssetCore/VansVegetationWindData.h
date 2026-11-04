#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace Vans
{
// The persisted GLB stream and GPU std430 stream have the same explicit layout.
// Matrices use column-major order; all geometry is model-space, Y-up, metres.
struct VansVegetationWindBone
{
    std::array<float,16> restLocal{}, inverseBind{};
    std::array<float,4> response{}; // frequency Hz, damping ratio, max angle rad, phase rad
    std::array<float,4> traits{};   // flexibility, exposure, role, level
    std::array<std::int32_t,4> hierarchy{}; // parent, role, level, stable chain seed
};
struct VansVegetationWindVertex
{
    std::array<float,4> mask{}; // edge, local phase, anchor-distance weight, cluster phase
    std::array<float,4> pivotLength{}, growthFrequency{}, rippleTilt{};
    std::array<float,4> motion{}; // twist radians, ripple metres, leaf mask, shape limit
    std::array<std::uint32_t,4> joints{};
    std::array<float,4> weights{}, anchorDistance{};
};
static_assert(sizeof(VansVegetationWindBone)==176);
static_assert(sizeof(VansVegetationWindVertex)==128);

struct VansVegetationWindData
{
    std::vector<VansVegetationWindBone> bones;
    std::vector<VansVegetationWindVertex> vertices;
    float maximumDisplacement = 0;
    bool Empty() const { return bones.empty(); }
};
}
