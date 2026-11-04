#pragma once
#include "../AssetCore/Serialization/VansSerializedValue.h"

namespace Vans
{
template <typename WindSettings>
VansSerializedValue WriteSceneWindSettings(const WindSettings& settings)
{
    return VansSerializedValue::Object({
        {"directionX", VansSerializedValue::Float(settings.directionX)},
        {"directionZ", VansSerializedValue::Float(settings.directionZ)},
        {"speedMetersPerSecond", VansSerializedValue::Float(settings.speedMetersPerSecond)},
        {"turbulenceIntensity", VansSerializedValue::Float(settings.turbulenceIntensity)},
        {"turbulenceLengthMeters", VansSerializedValue::Float(settings.turbulenceLengthMeters)}
    });
}
}
