#pragma once

#include "../VansScene.h"

namespace VansGraphics
{
	class VansVKDevice;

	class VansSceneRenderPreparationExecutor
	{
	public:
		static bool PrepareAfterSceneContentLoaded(VansScene& scene, VansVKDevice& device);
	};
}
