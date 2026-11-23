#pragma once

#include <string>

namespace VansGraphics
{
class VansScene;
}

namespace Vans
{
class VansAssetObjectRepository;
struct VansSceneProjectContext;

class VansSceneGameplayComposition
{
public:
	static bool InitializeActionRuntime(VansGraphics::VansScene& scene,
		const VansSceneProjectContext& project, std::string& error);
	static bool ConfigureTimelineRuntime(VansGraphics::VansScene& scene,
		const VansAssetObjectRepository& repository, std::string& error);
};
}
