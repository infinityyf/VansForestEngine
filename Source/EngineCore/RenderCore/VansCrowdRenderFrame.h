#pragma once

#include <glm/glm.hpp>
#include <cstdint>

namespace VansGraphics
{
// A stable slot for each agent for the lifetime of the population.
struct VansCrowdRenderInstance
{
    glm::mat4 model{1.0f};
    glm::vec4 sphere{0.0f};
    glm::uvec4 frames{0u};
    glm::vec4 weights{0.0f}; // XYZ hold interpolation weights. W marks an active crowd slot.
    std::uint32_t materialSet = 0;
};
}
