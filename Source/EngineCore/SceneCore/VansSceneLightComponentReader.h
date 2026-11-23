#pragma once

#include "VansSceneLightComponentConfig.h"

namespace Vans
{
struct VansSerializedValue;

class VansSceneLightComponentReader
{
public:
	static bool ReadDirectionalLight(const VansSerializedValue& lightNode,
		VansSceneDirectionalLightComponentConfig& outConfig, std::string& outError);
	static VansScenePointLightComponentConfig ReadPointLight(const VansSerializedValue& lightNode);
	static VansSceneSpotLightComponentConfig ReadSpotLight(const VansSerializedValue& lightNode);
	static bool ReadRectLight(const VansSerializedValue& lightNode,
		VansSceneRectLightComponentConfig& outConfig, std::string& outError);
};
}
