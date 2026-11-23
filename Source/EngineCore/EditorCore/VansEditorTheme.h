#pragma once

#include <cstdint>
#include "imgui.h"

namespace VansGraphics
{
struct VansEditorConfiguration;
struct VansEditorStyleConfiguration;

enum class VansEditorColor : std::uint8_t
{
	Surface0, Surface1, Surface2, Surface3, Surface4, Line, ControlBorder,
	Accent, AccentHover, AccentPressed, AccentSoft,
	Text, Secondary, Muted, Disabled, Error, Warning, Success, Info, OnAccent
};

enum class VansEditorFont : std::uint8_t { Body, Emphasis, Heading, Caption, Monospace };

enum class VansEditorToolbarAction : std::uint8_t
{
	Play,
	Pause,
	Stop
};

class VansEditorTheme final
{
public:
	static void Apply(const VansEditorConfiguration& configuration, float contentScale);
	// 当前 UI pass 写入 sRGB swapchain，主题色须以线性值交给 ImGui 顶点。
	static ImVec4 FromSRGB(unsigned rgb, float alpha = 1.0f);
	static ImVec4 FromSRGB(const ImVec4& rgba);
	static ImVec4 Color(VansEditorColor color);
	static ImU32 ColorU32(VansEditorColor color, float alpha = 1.0f);
	static ImFont* Font(VansEditorFont role);
	static const VansEditorStyleConfiguration& Metrics();
	static float ContentScale();
	static void PushToolbarActionColors(VansEditorToolbarAction action);
	static void PopToolbarActionColors();
};

class VansEditorFontScope final
{
public:
	explicit VansEditorFontScope(VansEditorFont role) { ImGui::PushFont(VansEditorTheme::Font(role)); }
	~VansEditorFontScope() { ImGui::PopFont(); }
	VansEditorFontScope(const VansEditorFontScope&) = delete;
	VansEditorFontScope& operator=(const VansEditorFontScope&) = delete;
};
}
