#pragma once

#include "VansSceneVehicleComponentConfig.h"

namespace Vans
{
struct VansSerializedValue;

class VansSceneVehicleComponentReader
{
public:
	static std::optional<VansSceneVehicleComponentConfig> ReadAuthoringComponent(const VansSerializedValue& entity);

private:
	static VansSceneVehicleComponentConfig ReadVehicle(const VansSerializedValue& vehicleNode);
};
}
