#pragma once

#include "../../TimelineRuntime/VansTimelineApplierRegistry.h"

namespace VansGraphics
{
class VansPostProcessCompositor;
}
namespace Vans
{
class VansAssetObjectRepository;
class VansTimelineTrackExtensionRegistry;
class VansRuntimeWorld;
}
namespace VansGraphics
{
bool VansRegisterPostProcessTimelineExtensions(
	Vans::VansTimelineTrackExtensionRegistry& registry,
	std::string& error);
bool VansRegisterPostProcessTimelineIntegration(
	VansPostProcessCompositor& compositor,
	const Vans::VansRuntimeWorld& world,
	const Vans::VansAssetObjectRepository& repository,
	Vans::VansTimelineApplierRegistry& registry,
	std::string& error);
}
