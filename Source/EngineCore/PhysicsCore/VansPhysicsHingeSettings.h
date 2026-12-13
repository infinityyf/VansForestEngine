#pragma once
#include <glm/glm.hpp>
#include <cmath>
#include <string>

namespace VansEngine
{
    // 可选的世界固定铰链；未配置的刚体保持原有行为。
    struct VansPhysicsHingeSettings
    {
        glm::vec3 localAnchor{0};
        glm::vec3 localAxis{0,1,0};
        float lowerAngleDegrees = -95;
        float upperAngleDegrees = 95;
        float angularDamping = 1.5f;
        float maximumAngularSpeed = 2.5f;
        float characterPushForce = 120;

        bool Validate(std::string& error) const
        {
            const auto finite=[](const glm::vec3& v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);};
            if (!finite(localAnchor) || !finite(localAxis) || glm::dot(localAxis,localAxis)<1.e-8f ||
                !std::isfinite(lowerAngleDegrees) || !std::isfinite(upperAngleDegrees) ||
                lowerAngleDegrees < -179 || upperAngleDegrees > 179 ||
                lowerAngleDegrees > 0 || upperAngleDegrees < 0 || lowerAngleDegrees>=upperAngleDegrees ||
                !std::isfinite(angularDamping) || angularDamping<0 ||
                !std::isfinite(maximumAngularSpeed) || maximumAngularSpeed<=0 ||
                !std::isfinite(characterPushForce) || characterPushForce<0)
            { error="Physics.hinge requires finite anchor/axis, limits containing zero within +/-179 degrees, and nonnegative damping/push with positive angular speed"; return false; }
            error.clear(); return true;
        }
    };
}
