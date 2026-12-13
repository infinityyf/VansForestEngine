#pragma once

#include "VansUIRuntimeHandles.h"
#include "VansUIVariant.h"

#include <string>

namespace VansRuntime
{
	// UI 布局前的主线程表现采样，不携带玩法状态或相机所有权。
	struct VansUIPrepareEvent
	{
		double deltaSeconds = 0.0;
		double viewWidth = 0.0;
		double viewHeight = 0.0;
	};

	struct VansUIActionEvent
	{
		std::string name;
		VansUIVariantMap params;
		VansUIHandleId sourceScreen = kInvalidUIHandle;
		std::string sourceElement;
	};
}
