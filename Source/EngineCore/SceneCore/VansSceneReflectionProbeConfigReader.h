#pragma once

#include "VansSceneReflectionProbeConfig.h"
#include "../AssetCore/Serialization/VansSerializedValue.h"

namespace Vans
{
class VansSceneReflectionProbeConfigReader
{
public:
    static bool Read(const VansSerializedValue& sceneRoot, VansSceneReflectionProbeConfig& config, std::string& error);
    static bool Validate(const VansSceneReflectionProbeConfig& config, std::string& error);
    static VansSerializedValue Write(const VansSceneReflectionProbeConfig& config);
};
}
