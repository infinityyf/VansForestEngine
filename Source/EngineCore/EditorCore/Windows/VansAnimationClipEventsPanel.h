#pragma once
#include "../../EngineAPILayer/Public/AnimationClipEventAuthoring.h"

namespace VansGraphics
{
enum class VansAnimationClipEventsAction { None, Save, Close };

// Editor 呈现层：编辑调用方的现有 DTO，返回既有命令；不持有文档或执行保存。
VansAnimationClipEventsAction DrawAnimationClipEventsPanel(
	Vans::EditorAPI::AnimationClipEventDocument& document, bool& dirty,
	const char* displayName, const std::string& error);
}
