#pragma once

#include "VansRenderPassCatalog.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <string>
#include <vector>

namespace VansGraphics::Detail
{
	inline bool IsIsolatedDeferredDebugOutput(
		const VansRenderSceneFrameSnapshot& snapshot)
	{
		return snapshot.reflectionProbeIsolatedDebugOutput || (snapshot.gi.prepared &&
			snapshot.gi.settings.probeOnlyDeferredOutput);
	}

	inline bool EnsureKnownFramePassName(const char* passName)
	{
		if (VansRenderPassCatalog::IsKnownPassName(passName))
		{
			return true;
		}

		static std::vector<std::string> loggedUnknownPassNames;
		const std::string safePassName = passName != nullptr ? passName : "<null>";
		if (std::find(loggedUnknownPassNames.begin(), loggedUnknownPassNames.end(), safePassName) == loggedUnknownPassNames.end())
		{
			loggedUnknownPassNames.emplace_back(safePassName);
			VANS_LOG_ERROR("FramePlan execution references unknown render pass id: " << safePassName);
		}
		return false;
	}

	inline bool IsFramePassEnabled(const VansRenderFramePlan& framePlan, const char* passName)
	{
		if (!EnsureKnownFramePassName(passName))
		{
			return false;
		}
		return framePlan.FindPass(passName) != nullptr;
	}
}
