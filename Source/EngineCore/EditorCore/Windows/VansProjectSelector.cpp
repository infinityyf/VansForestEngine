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
	const float gap = 32.0f * scale;
	const float recentWidth = stacked ? contentWidth : (contentWidth - gap) * 0.42f;
	const float actionWidth = stacked ? contentWidth : contentWidth - gap - recentWidth;
	ImGui::SetCursorPos(ImVec2(contentX, std::max(24.0f * scale, ImGui::GetWindowHeight() * 0.09f)));
	VansGraphics::VansEditorWidgets::ObjectHeading("ForestEngine", "Select a project to start working");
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
				ImGui::Spacing();
				RenderOpenProjectPanel();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Create Project"))
			{
				ImGui::Spacing();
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
	if (ImGui::Button("Quit", ImVec2(100 * scale, 30 * scale)))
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
	VansGraphics::VansEditorWidgets::GroupHeader("Recent Projects");

	if (m_RecentProjects.empty())
	{
		ImGui::TextDisabled("No recent projects found.");
		ImGui::TextDisabled("Open or create a project to get started.");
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
				m_StatusMessage = "Project folder no longer exists: " + entry.path;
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
	ImGui::Spacing();
	VansGraphics::VansEditorWidgets::TaskSpacing();

	bool hasSelection = m_SelectedRecentIndex >= 0 && m_SelectedRecentIndex < static_cast<int>(m_RecentProjects.size());
	if (!hasSelection) ImGui::BeginDisabled();
	if (ImGui::Button("Open Selected", ImVec2(180 * VansGraphics::VansEditorTheme::ContentScale(), 36 * VansGraphics::VansEditorTheme::ContentScale())))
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
			m_StatusMessage = "Project folder no longer exists.";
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
	const float scale = VansGraphics::VansEditorTheme::ContentScale();
	const float browseWidth = 90.0f * scale;
	ImGui::TextWrapped("Browse for an existing project folder containing ForestProject.json.");
	ImGui::Spacing();

	ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - browseWidth - ImGui::GetStyle().ItemSpacing.x));
	ImGui::InputText("##BrowsePath", m_BufBrowsePath, sizeof(m_BufBrowsePath));
	ImGui::SameLine();
	if (ImGui::Button("Browse...##Open", ImVec2(browseWidth, 0)))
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

	ImGui::Spacing();
	ImGui::Spacing();

	bool canOpen = (strlen(m_BufBrowsePath) > 0);
	if (!canOpen) ImGui::BeginDisabled();
	if (VansGraphics::VansEditorWidgets::PrimaryButton("Open Project", ImVec2(200 * scale, 40 * scale)))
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
			m_StatusMessage = "ForestProject.json not found in: " + path;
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
	const float scale = VansGraphics::VansEditorTheme::ContentScale();
	const float browseWidth = 90.0f * scale;
	ImGui::Text("Project Name:");
	ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
	ImGui::InputText("##NewName", m_BufNewName, sizeof(m_BufNewName));

	ImGui::Spacing();
	ImGui::Text("Location:");
	ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - browseWidth - ImGui::GetStyle().ItemSpacing.x));
	ImGui::InputText("##NewLocation", m_BufNewLocation, sizeof(m_BufNewLocation));
	ImGui::SameLine();
	if (ImGui::Button("Browse...##Create", ImVec2(browseWidth, 0)))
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
		ImGui::TextDisabled("Project will be created at:");
		ImGui::TextWrapped("%s", fullPath.c_str());
	}

	ImGui::Spacing();
	ImGui::Spacing();

	bool canCreate = (strlen(m_BufNewName) > 0) && (strlen(m_BufNewLocation) > 0);
	if (!canCreate) ImGui::BeginDisabled();
	if (VansGraphics::VansEditorWidgets::PrimaryButton("Create Project", ImVec2(200 * scale, 40 * scale)))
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
		pDialog->SetTitle(L"Select Project Folder");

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
