#pragma once
#include "VansEditorIcon.h"
#include "imgui.h"

namespace VansGraphics
{
// 仅绘制，不拥有资源、命令或领域状态。
void DrawEditorIcon(VansEditorIcon icon, ImVec2 origin, float size, ImDrawList* drawList = nullptr);
}
