#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "VansProjectSelector.h"
#include "../../EngineAPILayer/Public/IProjectEditorAPI.h"
#include "../../Util/VansLog.h"

#include "imgui.h"

#include <filesystem>
#include <algorithm>

#ifdef _WIN32
#include <Windows.h>
#include <ShlObj.h>
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")
#endif

namespace fs = std::filesystem;

namespace
{
bool ProjectConfigExists(const std::string& path)
{
	std::error_code error;
	return fs::is_regular_file(fs::u8path(path) / "ForestProject.json", error);
}
}

namespace Vans {

void VansProjectSelector::ReportOpenFailure(const std::string& message)
{
	m_StatusMessage = u8"项目操作失败：" + (message.empty() ? std::string(u8"请查看日志中的详细原因。") : message);
	m_StatusIsError = true;
}

void VansProjectSelector::RefreshRecentProjects(EditorAPI::IProjectEditorAPI& projectAPI)
{
	m_RecentProjects = projectAPI.GetRecentProjects();
	// 刷新后按路径恢复选择，避免删除前面的条目后误开另一个项目。
	m_SelectedRecentIndex = -1;
	for (size_t i = 0; i < m_RecentProjects.size(); ++i)
		if (m_RecentProjects[i].path == m_SelectedPath)
			m_SelectedRecentIndex = static_cast<int>(i);
	m_RecentProjectsLoaded = true;
	m_LastRecentRefresh = std::chrono::steady_clock::now();
}

// -----------------------------------------------------------------------
// Main full-screen overlay – called each frame while no project is loaded
// -----------------------------------------------------------------------
ProjectSelectorResult VansProjectSelector::Render(EditorAPI::IProjectEditorAPI& projectAPI)
{
	m_Result = ProjectSelectorResult::None;
	if (!m_RecentProjectsLoaded ||
		std::chrono::steady_clock::now() - m_LastRecentRefresh >= std::chrono::seconds(1))
		RefreshRecentProjects(projectAPI);

	// Full viewport overlay
	ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->Pos);
	ImGui::SetNextWindowSize(viewport->Size);

	ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
		ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoCollapse |
		ImGuiWindowFlags_NoBringToFrontOnFocus |
		ImGuiWindowFlags_NoNavFocus;

	ImGui::Begin("##ProjectSelector", nullptr, flags);

	const float scale = VansGraphics::VansEditorTheme::ContentScale();
	const auto& metrics = VansGraphics::VansEditorTheme::Metrics();
	const float windowW = ImGui::GetWindowWidth();
	const float contentWidth = std::min(metrics.startupContentWidth, ImGui::GetContentRegionAvail().x);
	const float contentX = (windowW - contentWidth) * 0.5f;
	const bool stacked = contentWidth < metrics.startupColumnsMinimum;
	const float gap = ImGui::GetStyle().ItemSpacing.x * 2.0f;
	const float recentWidth = stacked ? contentWidth : (contentWidth - gap) * 0.42f;
	const float actionWidth = stacked ? contentWidth : contentWidth - gap - recentWidth;
	ImGui::SetCursorPos(ImVec2(contentX, std::max(24.0f * scale, ImGui::GetWindowHeight() * 0.09f)));
	ImGui::BeginGroup();
	VansGraphics::VansEditorWidgets::ObjectHeading("ForestEngine", u8"选择项目开始工作");
	ImGui::EndGroup();
	VansGraphics::VansEditorWidgets::TaskSpacing();
	const float panelHeight = std::max(240.0f * scale,
		std::min(metrics.startupPanelHeight, ImGui::GetContentRegionAvail().y - 80.0f * scale));

	// Left: Recent Projects
	ImGui::SetCursorPosX(contentX);
	ImGui::BeginChild("##RecentPanel", ImVec2(recentWidth, stacked ? 180.0f * scale : panelHeight));
	RenderRecentProjectsList();
	ImGui::EndChild();

	if (!stacked) ImGui::SameLine(contentX + recentWidth + gap);
	else ImGui::SetCursorPosX(contentX);

	// Right: Open / Create tabs
	ImGui::BeginChild("##ActionPanel", ImVec2(actionWidth, panelHeight));
	{
		// Tab bar
		if (ImGui::BeginTabBar("##ProjectTabs"))
		{
			if (ImGui::BeginTabItem("Open Project"))
			{
				RenderOpenProjectPanel();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Create Project"))
			{
				RenderCreateProjectPanel();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}
	ImGui::EndChild();

	// ── Status message ─────────────────────────────────────────
	if (!m_StatusMessage.empty())
	{
		ImGui::Spacing();
		ImGui::SetCursorPosX(contentX);
		ImVec4 color = m_StatusIsError
			? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error)
			: VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success);
		ImGui::PushStyleColor(ImGuiCol_Text, color);
		ImGui::PushTextWrapPos(contentX + contentWidth);
		ImGui::TextWrapped("%s", m_StatusMessage.c_str());
		ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
	}

	// ── Bottom bar ─────────────────────────────────────────────
	ImGui::Spacing();
	ImGui::SetCursorPosX(contentX);
	if (VansGraphics::VansEditorWidgets::HistoryButton("Quit", u8"退出"))
	{
		m_Result = ProjectSelectorResult::Cancelled;
	}

	ImGui::End();

	return m_Result;
}

// -----------------------------------------------------------------------
// Recent projects list (left panel)
// -----------------------------------------------------------------------
void VansProjectSelector::RenderRecentProjectsList()
{
	VansGraphics::VansEditorWidgets::PanelHeader(u8"最近项目", VansGraphics::VansEditorIcon::Folder);

	if (m_RecentProjects.empty())
	{
		ImGui::TextDisabled(u8"暂无最近项目。");
		ImGui::TextDisabled(u8"打开或创建项目以开始工作。");
		return;
	}

	for (size_t i = 0; i < m_RecentProjects.size(); ++i)
	{
		auto& entry = m_RecentProjects[i];
		ImGui::PushID(static_cast<int>(i));

		// Check if project still exists
		std::string configPath = entry.path;
		std::replace(configPath.begin(), configPath.end(), '\\', '/');
		if (!configPath.empty() && configPath.back() != '/')
			configPath += '/';

		bool isSelected = (m_SelectedRecentIndex == static_cast<int>(i));
		const float scale = VansGraphics::VansEditorTheme::ContentScale();
		const float padding = 6.0f * scale;
		const float textWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - padding * 2.0f);
		const float nameHeight = ImGui::CalcTextSize(entry.name.c_str(), nullptr, false, textWidth).y;
		float pathHeight = 0.0f;
		float dateHeight = 0.0f;
		{
			VansGraphics::VansEditorFontScope font(VansGraphics::VansEditorFont::Caption);
			pathHeight = ImGui::CalcTextSize(entry.path.c_str(), nullptr, false, textWidth).y;
			dateHeight = ImGui::GetTextLineHeight();
		}
		const float rowHeight = nameHeight + pathHeight + dateHeight + padding * 2.0f;

		// Selectable row — single click selects, double click opens
		if (ImGui::Selectable(("##entry" + std::to_string(i)).c_str(), isSelected,
			ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, rowHeight)))
		{
			if (ProjectConfigExists(configPath))
			{
				m_SelectedRecentIndex = static_cast<int>(i);
				m_SelectedPath = entry.path;
				m_StatusMessage.clear();

				if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
				{
					m_Result = ProjectSelectorResult::OpenExisting;
				}
			}
			else
			{
				m_RecentProjectsLoaded = false;
				m_SelectedRecentIndex = -1;
				m_StatusMessage = u8"项目目录已不存在：" + entry.path;
				m_StatusIsError = true;
			}
		}

		// 三行内容按实际文字高度布局，长路径不穿过相邻表单或下一条项目。
		const ImVec2 itemMin = ImGui::GetItemRectMin();
		const ImVec2 after = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(ImVec2(itemMin.x + padding, itemMin.y + padding));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
		ImGui::TextWrapped("%s", entry.name.c_str());
		{
			VansGraphics::VansEditorFontScope font(VansGraphics::VansEditorFont::Caption);
			ImGui::PushStyleColor(ImGuiCol_Text, VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Secondary));
			ImGui::SetCursorScreenPos(ImVec2(itemMin.x + padding, itemMin.y + padding + nameHeight));
			ImGui::TextWrapped("%s", entry.path.c_str());
			ImGui::SetCursorScreenPos(ImVec2(itemMin.x + padding, itemMin.y + padding + nameHeight + pathHeight));
			ImGui::TextUnformatted(entry.lastOpened.c_str());
			ImGui::PopStyleColor();
		}
		ImGui::PopTextWrapPos();
		ImGui::SetCursorScreenPos(after);

		ImGui::PopID();
	}

	// Open selected button
	VansGraphics::VansEditorWidgets::TaskSpacing();

	bool hasSelection = m_SelectedRecentIndex >= 0 && m_SelectedRecentIndex < static_cast<int>(m_RecentProjects.size());
	if (!hasSelection) ImGui::BeginDisabled();
	if (VansGraphics::VansEditorWidgets::HistoryButton("Open Selected", u8"打开选中项目"))
	{
		auto& entry = m_RecentProjects[m_SelectedRecentIndex];
		std::string path = entry.path;
		std::replace(path.begin(), path.end(), '\\', '/');
		if (!path.empty() && path.back() != '/')
			path += '/';

		if (ProjectConfigExists(path))
		{
			m_SelectedPath = path;
			m_Result = ProjectSelectorResult::OpenExisting;
		}
		else
		{
			m_RecentProjectsLoaded = false;
			m_SelectedRecentIndex = -1;
			m_StatusMessage = u8"项目目录已不存在。";
			m_StatusIsError = true;
		}
	}
	if (!hasSelection) ImGui::EndDisabled();
}

// -----------------------------------------------------------------------
// Open existing project panel (right panel, tab 0)
// -----------------------------------------------------------------------
void VansProjectSelector::RenderOpenProjectPanel()
{
	VansGraphics::VansEditorWidgets::PanelHeader(u8"打开现有项目", VansGraphics::VansEditorIcon::Folder);
	const float browseWidth = ImGui::CalcTextSize(u8"浏览…").x + ImGui::GetStyle().FramePadding.x * 2.0f;
	ImGui::TextWrapped(u8"选择包含 ForestProject.json 的项目目录。");
	ImGui::Spacing();

	ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - browseWidth - ImGui::GetStyle().ItemSpacing.x));
	if (ImGui::InputText("##BrowsePath", m_BufBrowsePath, sizeof(m_BufBrowsePath)))
		m_StatusMessage.clear();
	ImGui::SameLine();
	if (VansGraphics::VansEditorWidgets::HistoryButton("Browse...##Open", u8"浏览…"))
	{
		std::string path;
		OpenFolderBrowseDialog(path);
		if (!path.empty())
		{
#ifdef _WIN32
			strncpy_s(m_BufBrowsePath, path.c_str(), sizeof(m_BufBrowsePath) - 1);
#else
			strncpy(m_BufBrowsePath, path.c_str(), sizeof(m_BufBrowsePath) - 1);
#endif
			m_StatusMessage.clear();
		}
	}

	VansGraphics::VansEditorWidgets::TaskSpacing();

	bool canOpen = (strlen(m_BufBrowsePath) > 0);
	if (!canOpen) ImGui::BeginDisabled();
	if (VansGraphics::VansEditorWidgets::HistoryButton("Open Project", u8"打开项目"))
	{
		std::string path(m_BufBrowsePath);
		std::replace(path.begin(), path.end(), '\\', '/');
		if (!path.empty() && path.back() != '/')
			path += '/';

		if (ProjectConfigExists(path))
		{
			m_SelectedPath = path;
			m_Result = ProjectSelectorResult::OpenExisting;
		}
		else
		{
			m_StatusMessage = u8"没有找到 ForestProject.json：" + path;
			m_StatusIsError = true;
		}
	}
	if (!canOpen) ImGui::EndDisabled();
}

// -----------------------------------------------------------------------
// Create project panel (right panel, tab 1)
// -----------------------------------------------------------------------
void VansProjectSelector::RenderCreateProjectPanel()
{
	VansGraphics::VansEditorWidgets::PanelHeader(u8"创建项目", VansGraphics::VansEditorIcon::Document);
	const float browseWidth = ImGui::CalcTextSize(u8"浏览…").x + ImGui::GetStyle().FramePadding.x * 2.0f;
	ImGui::Text(u8"项目名称");
	ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
	if (ImGui::InputText("##NewName", m_BufNewName, sizeof(m_BufNewName)))
		m_StatusMessage.clear();

	ImGui::Spacing();
	ImGui::Text(u8"项目位置");
	ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - browseWidth - ImGui::GetStyle().ItemSpacing.x));
	if (ImGui::InputText("##NewLocation", m_BufNewLocation, sizeof(m_BufNewLocation)))
		m_StatusMessage.clear();
	ImGui::SameLine();
	if (VansGraphics::VansEditorWidgets::HistoryButton("Browse...##Create", u8"浏览…"))
	{
		std::string path;
		OpenFolderBrowseDialog(path);
		if (!path.empty())
		{
#ifdef _WIN32
			strncpy_s(m_BufNewLocation, path.c_str(), sizeof(m_BufNewLocation) - 1);
#else
			strncpy(m_BufNewLocation, path.c_str(), sizeof(m_BufNewLocation) - 1);
#endif
			m_StatusMessage.clear();
		}
	}

	// Preview the full path
	std::string name(m_BufNewName);
	std::string location(m_BufNewLocation);
	if (!name.empty() && !location.empty())
	{
		std::replace(location.begin(), location.end(), '\\', '/');
		if (!location.empty() && location.back() != '/')
			location += '/';
		std::string fullPath = location + name;
		ImGui::Spacing();
		ImGui::TextDisabled(u8"将创建于：");
		ImGui::TextWrapped("%s", fullPath.c_str());
	}

	VansGraphics::VansEditorWidgets::TaskSpacing();

	bool canCreate = (strlen(m_BufNewName) > 0) && (strlen(m_BufNewLocation) > 0);
	if (!canCreate) ImGui::BeginDisabled();
	if (VansGraphics::VansEditorWidgets::HistoryButton("Create Project", u8"创建项目"))
	{
		std::string loc(m_BufNewLocation);
		std::replace(loc.begin(), loc.end(), '\\', '/');
		if (!loc.empty() && loc.back() != '/')
			loc += '/';

		m_SelectedPath = loc + std::string(m_BufNewName) + "/";
		m_NewProjectName = std::string(m_BufNewName);
		m_Result = ProjectSelectorResult::CreateNew;
	}
	if (!canCreate) ImGui::EndDisabled();
}

// -----------------------------------------------------------------------
// Native folder browser (Win32 IFileDialog)
// -----------------------------------------------------------------------
void VansProjectSelector::OpenFolderBrowseDialog(std::string& outPath)
{
	outPath.clear();

#ifdef _WIN32
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	IFileDialog* pDialog = nullptr;
	HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL,
		IID_IFileDialog, (void**)&pDialog);
	if (SUCCEEDED(hr))
	{
		DWORD options = 0;
		pDialog->GetOptions(&options);
		pDialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST);
		pDialog->SetTitle(L"选择项目目录");

		hr = pDialog->Show(NULL);
		if (SUCCEEDED(hr))
		{
			IShellItem* pItem = nullptr;
			hr = pDialog->GetResult(&pItem);
			if (SUCCEEDED(hr))
			{
				PWSTR wPath = nullptr;
				pItem->GetDisplayName(SIGDN_FILESYSPATH, &wPath);
				if (wPath)
				{
					int size = WideCharToMultiByte(CP_UTF8, 0, wPath, -1, NULL, 0, NULL, NULL);
					if (size > 0)
					{
						std::string result(size - 1, '\0');
						WideCharToMultiByte(CP_UTF8, 0, wPath, -1, &result[0], size, NULL, NULL);
						outPath = result;
					}
					CoTaskMemFree(wPath);
				}
				pItem->Release();
			}
		}
		pDialog->Release();
	}

	CoUninitialize();
#else
	VANS_LOG_WARN("[ProjectSelector] Folder browser not implemented on this platform");
#endif
}

} // namespace Vans
