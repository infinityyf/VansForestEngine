#pragma once
#include "VansGIFixedWorldSettings.h"
#include <array>
#include <cstdint>
#include <tuple>
#include <limits>
#include <algorithm>
#include <glm/glm.hpp>

namespace VansGraphics
{
    // 身份只依赖固定世界格点和布局版本，不包含相机位置、物理 slot 或 atlas UV。
    struct VansGIWorldProbeKey
    {
        uint64_t sceneEpoch = 0;
        uint32_t level = 0;
        std::array<int64_t, 3> cell{};
        bool operator<(const VansGIWorldProbeKey& right) const
        { return std::tie(sceneEpoch, level, cell) < std::tie(right.sceneEpoch, right.level, right.cell); }
        bool operator==(const VansGIWorldProbeKey& right) const
        { return sceneEpoch == right.sceneEpoch && level == right.level && cell == right.cell; }

        glm::dvec3 Position(double minimumSpacing) const
        {
            const double spacing = std::ldexp(minimumSpacing, static_cast<int>(level));
            return glm::dvec3(double(cell[0]), double(cell[1]), double(cell[2])) * spacing;
        }

        static bool FromPosition(uint64_t epoch, glm::dvec3 position, double spacing,
            const VansGIFixedWorldSettings& settings, VansGIWorldProbeKey& output)
        {
            if (!epoch || !settings.IsValid() || !std::isfinite(spacing) || spacing <= 0) return false;
            const double exponent = std::log2(spacing / settings.minProbeSpacing);
            if (!std::isfinite(exponent) || std::abs(exponent - std::round(exponent)) > 1e-6 ||
                exponent < 0 || exponent >= settings.levelCount) return false;
            VansGIWorldProbeKey key;
            key.sceneEpoch = epoch; key.level = static_cast<uint32_t>(std::round(exponent));
            for (int axis = 0; axis < 3; ++axis)
            {
                const double coordinate = position[axis] / spacing;
                if (!std::isfinite(coordinate) || std::abs(coordinate) >= 9007199254740992.0 ||
                    std::abs(coordinate - std::round(coordinate)) > std::min(0.25,std::max(1e-5,std::abs(coordinate)*1.5e-7))) return false;
                key.cell[axis] = static_cast<int64_t>(std::round(coordinate));
            }
            output = key; return true;
        }

        static int64_t ParentCell(int64_t cell)
        { return cell / 2 - (cell < 0 && cell % 2 != 0 ? 1 : 0); }
    };
}
