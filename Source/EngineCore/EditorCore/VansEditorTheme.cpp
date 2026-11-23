#include "VansEditorTheme.h"
#include "VansEditorConfiguration.h"
#include "VansEditorWorkspaces.h"

#include "../AssetCore/Storage/VansFileStorage.h"
#include "../Util/VansLog.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <Windows.h>

#include <array>
#include <filesystem>
#include <cmath>
#include <limits>
#include <string_view>
#include <utility>

namespace
{
VansGraphics::VansEditorStyleConfiguration g_EditorMetrics;
float g_EditorContentScale = 1.0f;

const char* WindowDisplayName(const char* name)
{
	const std::string_view key(name);
	for (const auto& descriptor : VansGraphics::VansEditorWindowCatalog::All())
		if (descriptor.windowName == key) return descriptor.menuLabel.data();
	static constexpr std::pair<std::string_view, const char*> fixedWindows[] = {
		{"Hierarchy", u8"场景层级"}, {"Inspector", u8"属性"}, {"Scene", u8"场景"},
		{"Project", u8"资源浏览器"}, {"Asset Folders", u8"资源目录"},
		{VansGraphics::VansEditorWorkspaces::DiagnosticToolsWindow, u8"诊断工具"},
		{VansGraphics::VansEditorWorkspaces::DiagnosticResourcesWindow, u8"资源属性"},
		{"Clip Events", u8"动画事件 / Clip Events"},
		{"UnsavedChanges", u8"未保存的修改"},
		{"Create Animator", u8"创建动画控制器"}, {"Create Timeline", u8"创建 Timeline"},
		{"Edit Graph Node Property", u8"编辑图节点属性"}, {"Edit Structured Value", u8"编辑结构化值"},
		{"Unsaved GAF Asset", u8"未保存的 GAF 资源"},
		{"PCG Properties", u8"PCG 属性"}, {"PCG Workbench", u8"PCG 工作区"},
		{"Timeline Editor", u8"Timeline"}, {"Timeline Properties", u8"Timeline 属性"},
		{"Scene Animation Preview", u8"场景动画预览"}
	};
	for (const auto& entry : fixedWindows)
		if (entry.first == key) return entry.second;
	return name;
}

// 原生键盘导航继续画自己的焦点；鼠标编辑也需要焦点轮廓，不能靠常态输入框代替。
void DrawEditingFocus(ImGuiContext* context, ImGuiContextHook*)
{
	if (!context->NavDisableHighlight || !context->NavIdIsAlive || context->ActiveId == 0 ||
		context->ActiveId != context->NavId || context->ActiveIdWindow != context->NavWindow)
		return;
	ImGuiWindow* window = context->NavWindow;
	if (!window || window->Hidden || window->SkipItems) return;
	ImRect rectangle = ImGui::WindowRectRelToAbs(window, window->NavRectRel[context->NavLayer]);
	if (rectangle.IsInverted() || !rectangle.Overlaps(window->ClipRect)) return;
	window->DrawList->PushClipRect(window->ClipRect.Min, window->ClipRect.Max, true);
	window->DrawList->AddRect(rectangle.Min, rectangle.Max,
		ImGui::GetColorU32(VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Accent)),
		0.0f, 0, 2.0f * g_EditorContentScale);
	window->DrawList->PopClipRect();
}

std::filesystem::path ResolveSystemFont(std::string_view candidate)
{
	const auto configured = std::filesystem::u8path(candidate);
	if (configured.is_absolute())
		return configured;
	std::array<wchar_t, MAX_PATH> windowsDirectory{};
	const UINT length = GetWindowsDirectoryW(
		windowsDirectory.data(), static_cast<UINT>(windowsDirectory.size()));
	if (length == 0 || length >= windowsDirectory.size())
		return configured;
	return std::filesystem::path(std::wstring(windowsDirectory.data(), length)) / "Fonts" / configured;
}

ImFont* LoadFont(ImFontAtlas& atlas, const std::filesystem::path& path, float size,
	ImFontConfig config = {}, const ImWchar* glyphs = nullptr)
{
	std::string bytes;
	std::string error;
	if (!Vans::VansFileStorage::ReadAllBytes(path, bytes, error, std::numeric_limits<int>::max()) ||
		bytes.size() <= 100)
		return nullptr;
	// ImGui 把调用方提供的字节复制到 atlas，后续构建不再访问临时缓冲。
	config.FontDataOwnedByAtlas = false;
	ImFormatString(config.Name, IM_ARRAYSIZE(config.Name), "%s, %.0fpx",
		path.filename().u8string().c_str(), size);
	return atlas.AddFontFromMemoryTTF(bytes.data(), static_cast<int>(bytes.size()), size, &config, glyphs);
}
}

void VansGraphics::VansEditorTheme::Apply(const VansEditorConfiguration& configuration, float contentScale)
{
	IM_ASSERT(std::isfinite(contentScale) && contentScale > 0.0f);
	ImGuiIO& io = ImGui::GetIO();

	// 每个字体角色都合并中文；字体句柄由当前 ImGui atlas 持有。
	Vans::VansScopedIOContext ioContext(Vans::VansIODomain::SourceResource, "Editor.LoadThemeFonts");
	const auto loadRole = [&](const std::vector<std::string>& candidates, float size)
	{
		size *= contentScale;
		ImFont* font = nullptr;
		for (const std::string& candidate : candidates)
		{
			font = LoadFont(*io.Fonts, ResolveSystemFont(candidate), size);
			if (font) break;
		}
		if (!font) { ImFontConfig fallback; fallback.SizePixels = size; font = io.Fonts->AddFontDefault(&fallback); }
		ImFontConfig chinese;
		chinese.MergeMode = true;
		chinese.PixelSnapH = true;
		chinese.OversampleH = 1;
		chinese.OversampleV = 1;
		bool merged = false;
		for (const std::string& candidate : configuration.fonts.fallbackCandidates)
		{
			if (LoadFont(*io.Fonts, ResolveSystemFont(candidate), size, chinese,
				io.Fonts->GetGlyphRangesChineseFull())) { merged = true; break; }
		}
		if (!merged) VANS_LOG_WARN("[ImGui] Chinese fallback is unavailable for a configured font role");
		return font;
	};
	io.FontDefault = loadRole(configuration.fonts.primaryCandidates, configuration.fonts.sizePixels);
	loadRole(configuration.fonts.emphasisCandidates, configuration.fonts.sizePixels);
	loadRole(configuration.fonts.emphasisCandidates, configuration.fonts.headingSizePixels);
	loadRole(configuration.fonts.primaryCandidates, configuration.fonts.captionSizePixels);
	loadRole(configuration.fonts.monospaceCandidates, configuration.fonts.monospaceSizePixels);
	g_EditorContentScale = contentScale;
	ImGuiContext* context = ImGui::GetCurrentContext();
	context->WindowDisplayNameFn = WindowDisplayName;
	const ImGuiID owner = ImHashStr("ForestEditorEditingFocus");
	for (const auto& hook : context->Hooks)
		if (hook.Owner == owner) ImGui::RemoveContextHook(context, hook.HookId);
	ImGuiContextHook focus;
	focus.Type = ImGuiContextHookType_EndFramePre;
	focus.Owner = owner;
	focus.Callback = DrawEditingFocus;
	ImGui::AddContextHook(context, &focus);
	g_EditorMetrics = configuration.style;
	for (float* value : {&g_EditorMetrics.rowHeight, &g_EditorMetrics.headerHeight, &g_EditorMetrics.toolbarHeight,
		&g_EditorMetrics.labelMinimum, &g_EditorMetrics.labelMaximum, &g_EditorMetrics.stackedPropertyWidth,
		&g_EditorMetrics.assetTileWidth, &g_EditorMetrics.assetTileHeight, &g_EditorMetrics.assetIconSize,
		&g_EditorMetrics.animationPreviewSize[0], &g_EditorMetrics.animationPreviewSize[1],
		&g_EditorMetrics.documentWindowSize[0], &g_EditorMetrics.documentWindowSize[1],
		&g_EditorMetrics.documentMinimumSize[0], &g_EditorMetrics.documentMinimumSize[1],
		&g_EditorMetrics.dialogWindowSize[0], &g_EditorMetrics.dialogWindowSize[1],
		&g_EditorMetrics.dialogMinimumSize[0], &g_EditorMetrics.dialogMinimumSize[1],
		&g_EditorMetrics.bindingListWidth, &g_EditorMetrics.bindingColumnsMinimum,
		&g_EditorMetrics.startupContentWidth, &g_EditorMetrics.startupColumnsMinimum,
		&g_EditorMetrics.startupPanelHeight}) *value *= contentScale;

	io.Fonts->Build();

	ImGui::StyleColorsDark();
	ImGuiStyle& style = ImGui::GetStyle();
	const VansEditorStyleConfiguration& configuredStyle = configuration.style;

	style.WindowRounding = configuredStyle.windowRounding;
	style.ChildRounding = configuredStyle.childRounding;
	style.FrameRounding = configuredStyle.frameRounding;
	style.PopupRounding = configuredStyle.popupRounding;
	style.ScrollbarRounding = configuredStyle.scrollbarRounding;
	style.GrabRounding = configuredStyle.grabRounding;
	style.TabRounding = configuredStyle.tabRounding;

	style.WindowPadding = ImVec2(configuredStyle.windowPadding[0], configuredStyle.windowPadding[1]);
	style.FramePadding = ImVec2(configuredStyle.framePadding[0], configuredStyle.framePadding[1]);
	style.ItemSpacing = ImVec2(configuredStyle.itemSpacing[0], configuredStyle.itemSpacing[1]);
	style.ItemInnerSpacing = ImVec2(configuredStyle.itemInnerSpacing[0], configuredStyle.itemInnerSpacing[1]);
	style.IndentSpacing = configuredStyle.indentSpacing;
	style.ScrollbarSize = configuredStyle.scrollbarSize;
	style.GrabMinSize = configuredStyle.grabMinSize;

	style.WindowBorderSize = configuredStyle.windowBorderSize;
	style.ChildBorderSize = configuredStyle.childBorderSize;
	style.FrameBorderSize = configuredStyle.frameBorderSize;
	style.PopupBorderSize = configuredStyle.popupBorderSize;
	style.TabBorderSize = configuredStyle.tabBorderSize;

	style.WindowTitleAlign = ImVec2(configuredStyle.windowTitleAlign[0], configuredStyle.windowTitleAlign[1]);

	ImGui::GetStyle().ScaleAllSizes(contentScale);
	ImVec4* c = style.Colors;
	c[ImGuiCol_WindowBg] = Color(VansEditorColor::Surface1);
	c[ImGuiCol_ChildBg] = Color(VansEditorColor::Surface1);
	c[ImGuiCol_PopupBg] = Color(VansEditorColor::Surface2);
	c[ImGuiCol_MenuBarBg] = Color(VansEditorColor::Surface0);
	c[ImGuiCol_Border] = Color(VansEditorColor::ControlBorder);
	c[ImGuiCol_BorderShadow] = FromSRGB(0x101010);
	c[ImGuiCol_FrameBg] = Color(VansEditorColor::Surface3);
	c[ImGuiCol_FrameBgHovered] = FromSRGB(0x202020);
	c[ImGuiCol_FrameBgActive] = FromSRGB(0x181818);
	c[ImGuiCol_TitleBg] = Color(VansEditorColor::Surface0);
	c[ImGuiCol_TitleBgActive] = Color(VansEditorColor::Surface2);
	c[ImGuiCol_TitleBgCollapsed] = Color(VansEditorColor::Surface0);
	c[ImGuiCol_Tab] = Color(VansEditorColor::Surface1);
	c[ImGuiCol_TabHovered] = Color(VansEditorColor::Surface4);
	c[ImGuiCol_TabActive] = Color(VansEditorColor::Surface2);
	c[ImGuiCol_TabUnfocused] = Color(VansEditorColor::Surface0);
	c[ImGuiCol_TabUnfocusedActive] = Color(VansEditorColor::Surface2);
	c[ImGuiCol_Button] = Color(VansEditorColor::Surface2);
	c[ImGuiCol_ButtonHovered] = Color(VansEditorColor::Surface4);
	c[ImGuiCol_ButtonActive] = FromSRGB(0x363636);
	c[ImGuiCol_Header] = Color(VansEditorColor::AccentSoft);
	c[ImGuiCol_HeaderHovered] = Color(VansEditorColor::Surface4);
	c[ImGuiCol_HeaderActive] = Color(VansEditorColor::AccentSoft);
	c[ImGuiCol_ScrollbarBg] = FromSRGB(0x1C1C1C);
	c[ImGuiCol_ScrollbarGrab] = FromSRGB(0x686868);
	c[ImGuiCol_ScrollbarGrabHovered] = FromSRGB(0x818181);
	c[ImGuiCol_ScrollbarGrabActive] = FromSRGB(0x999999);
	c[ImGuiCol_SliderGrab] = Color(VansEditorColor::Accent);
	c[ImGuiCol_SliderGrabActive] = Color(VansEditorColor::AccentHover);
	c[ImGuiCol_CheckMark] = Color(VansEditorColor::Text);
	c[ImGuiCol_Separator] = Color(VansEditorColor::Line);
	c[ImGuiCol_SeparatorHovered] = Color(VansEditorColor::AccentHover);
	c[ImGuiCol_SeparatorActive] = Color(VansEditorColor::Accent);
	c[ImGuiCol_ResizeGrip] = Color(VansEditorColor::Line);
	c[ImGuiCol_ResizeGripHovered] = Color(VansEditorColor::AccentHover);
	c[ImGuiCol_ResizeGripActive] = Color(VansEditorColor::Accent);
	c[ImGuiCol_DockingPreview] = Color(VansEditorColor::AccentSoft);
	c[ImGuiCol_DockingEmptyBg] = Color(VansEditorColor::Surface0);
	c[ImGuiCol_Text] = Color(VansEditorColor::Text);
	c[ImGuiCol_TextDisabled] = Color(VansEditorColor::Muted);
	c[ImGuiCol_TextSelectedBg] = Color(VansEditorColor::AccentSoft);
	c[ImGuiCol_NavHighlight] = Color(VansEditorColor::Accent);
	c[ImGuiCol_DragDropTarget] = Color(VansEditorColor::Accent);
	c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.58f);
	c[ImGuiCol_TableHeaderBg] = Color(VansEditorColor::Surface2);
	c[ImGuiCol_TableBorderStrong] = Color(VansEditorColor::Line);
	c[ImGuiCol_TableBorderLight] = Color(VansEditorColor::Line);
	c[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
	c[ImGuiCol_TableRowBgAlt] = ImVec4(1.00f, 1.00f, 1.00f, 0.02f);
	style.TabBarOverlineSize = 0.0f;
}

void VansGraphics::VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction action)
{
	ImVec4 base;
	ImVec4 hovered;
	ImVec4 active;
	const auto semantic = action == VansEditorToolbarAction::Play ? VansEditorColor::Success
		: action == VansEditorToolbarAction::Pause ? VansEditorColor::Warning : VansEditorColor::Error;
	base = Color(VansEditorColor::Surface3);
	hovered = Color(VansEditorColor::Surface4);
	active = Color(VansEditorColor::AccentSoft);
	ImGui::PushStyleColor(ImGuiCol_Text, Color(semantic));

	ImGui::PushStyleColor(ImGuiCol_Button, base);
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
}

void VansGraphics::VansEditorTheme::PopToolbarActionColors()
{
	ImGui::PopStyleColor(4);
}

namespace VansGraphics
{
ImVec4 VansEditorTheme::FromSRGB(unsigned rgb, float alpha)
{
	return FromSRGB(ImVec4(((rgb>>16)&255)/255.0f,((rgb>>8)&255)/255.0f,(rgb&255)/255.0f,alpha));
}
ImVec4 VansEditorTheme::FromSRGB(const ImVec4& rgba)
{
	const auto linear = [](float srgb)
	{
		return srgb <= 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
	};
	return ImVec4(linear(rgba.x),linear(rgba.y),linear(rgba.z),rgba.w);
}
ImU32 VansEditorTheme::ColorU32(VansEditorColor role,float alpha)
{
	auto color=Color(role);color.w*=alpha;
	return ImGui::GetColorU32(color);
}
ImVec4 VansEditorTheme::Color(VansEditorColor color)
{
	const auto hex = [](unsigned value, float alpha = 1.0f)
	{ return FromSRGB(value, alpha); };
	switch (color)
	{
	case VansEditorColor::Surface0: return hex(0x454545);
	case VansEditorColor::Surface1: return hex(0x292929);
	case VansEditorColor::Surface2: return hex(0x454545);
	case VansEditorColor::Surface3: return hex(0x141414);
	case VansEditorColor::Surface4: return hex(0x565656);
	case VansEditorColor::Line: return hex(0x454545);
	case VansEditorColor::ControlBorder: return hex(0x626262);
	case VansEditorColor::Accent: return hex(0x90B5E2);
	case VansEditorColor::AccentHover: return hex(0xABC8EA);
	case VansEditorColor::AccentPressed: return hex(0x638FC9);
	case VansEditorColor::AccentSoft: return hex(0x34548B);
	case VansEditorColor::Text: return hex(0xEFEFEF);
	case VansEditorColor::Secondary: return hex(0xD0D0D0);
	case VansEditorColor::Muted: return hex(0xA4A4A4);
	case VansEditorColor::Disabled: return hex(0x787878);
	case VansEditorColor::Error: return hex(0xF06670);
	case VansEditorColor::Warning: return hex(0xE3B341);
	case VansEditorColor::Success: return hex(0x57AB5A);
	case VansEditorColor::Info: return hex(0x539BF5);
	case VansEditorColor::OnAccent: return hex(0x0E0F12);
	}
	return hex(0xE8EAEE);
}
ImFont* VansEditorTheme::Font(VansEditorFont role)
{
	auto& fonts = ImGui::GetIO().Fonts->Fonts;
	const int index = static_cast<int>(role);
	return index < fonts.Size ? fonts[index] : ImGui::GetFont();
}
const VansEditorStyleConfiguration& VansEditorTheme::Metrics() { return g_EditorMetrics; }
float VansEditorTheme::ContentScale() { return g_EditorContentScale; }
}
