#pragma once

#include "../TimelineCore/VansTimelineTypes.h"

#include <string>

namespace Vans
{
struct VansRuntimeTimelineComponent
{
	std::string assetGuid;
	VansTimelineInstanceConfig instance;
};
}
