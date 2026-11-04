#include "VansClothSettings.h"

#include <cmath>
#include <limits>

namespace VansEngine
{
const std::array<VansClothScalarField, 15>& VansClothScalarFields()
{
    using Settings = VansClothSettings;
    static const std::array<VansClothScalarField, 15> fields{{
        {"simulation", "massPerArea", &Settings::massPerArea, 0, (std::numeric_limits<float>::max)(), true},
        {"simulation", "stretchStiffness", &Settings::stretchStiffness, 0, 1, false},
        {"simulation", "shearStiffness", &Settings::shearStiffness, 0, 1, false},
        {"simulation", "bendStiffness", &Settings::bendStiffness, 0, 1, false},
        {"simulation", "damping", &Settings::damping, 0, 1, false},
        {"simulation", "gravityScale", &Settings::gravityScale, 0, (std::numeric_limits<float>::max)(), false},
        {"simulation", "convergenceFrequencyHz", &Settings::convergenceFrequencyHz, 480, 7680, false},
        {"collision", "thickness", &Settings::thickness, 0, (std::numeric_limits<float>::max)(), true},
        {"collision", "friction", &Settings::friction, 0, 1, false},
        {"collision", "selfCollisionDistance", &Settings::selfCollisionDistance, 0, (std::numeric_limits<float>::max)(), false},
        {"collision", "selfCollisionStiffness", &Settings::selfCollisionStiffness, 0, 1, false},
        {"wind", "dragCoefficient", &Settings::dragCoefficient, 0, 1, false},
        {"wind", "liftCoefficient", &Settings::liftCoefficient, 0, 1, false},
        {"reset", "teleportDistance", &Settings::teleportDistance, 0, (std::numeric_limits<float>::max)(), true},
        {"reset", "teleportAngleDegrees", &Settings::teleportAngleDegrees, 0, 180, true}
    }};
    return fields;
}

bool operator==(const VansClothSettings& a,const VansClothSettings& b)
{
    for(const auto& field:VansClothScalarFields()) if(a.*field.member!=b.*field.member)return false;
    return true;
}
bool operator!=(const VansClothSettings& a,const VansClothSettings& b){return !(a==b);}

bool VansValidateClothSettings(const VansClothSettings& settings, std::string& error)
{
    error.clear();
    for (const auto& field : VansClothScalarFields())
    {
        const float value = settings.*field.member;
        if (!std::isfinite(value) || value > field.maximum || value < field.minimum ||
            (field.minimumExclusive && value == field.minimum))
        {
            error = std::string("Cloth/") + field.section + "/" + field.name + " is outside its finite range";
            return false;
        }
    }
    return true;
}
}
