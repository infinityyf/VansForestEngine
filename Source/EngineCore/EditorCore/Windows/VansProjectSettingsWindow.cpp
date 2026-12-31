#include "../VansEditorTheme.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorWidgets.h"
#include "VansProjectSettingsWindow.h"
#include <type_traits>
#include "../VansEditorDebugViewState.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IGAFEditorAPI.h"
#include "../../EngineAPILayer/Public/IProjectEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneInteractionEditorAPI.h"

#include "../VansEditorWindow.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdarg>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace VansGraphics
{
namespace
{
	// 换行仅作用于说明文字，不能影响多分量控件内部隐藏的历史标签。
	void DrawDisabledText(const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabledV(format, args);
		ImGui::PopTextWrapPos();
		va_end(args);
	}

	template <std::size_t Size>
	void CopyToBuffer(std::array<char, Size>& buffer, const std::string& value)
	{
		buffer.fill('\0');
		std::strncpy(buffer.data(), value.c_str(), Size - 1);
	}

	const char* SeverityLabel(Vans::EditorAPI::ProjectConfigDiagnosticSeverity severity)
	{
		switch (severity)
		{
		case Vans::EditorAPI::ProjectConfigDiagnosticSeverity::Warning:
			return "Warning";
		case Vans::EditorAPI::ProjectConfigDiagnosticSeverity::Error:
			return "Error";
		case Vans::EditorAPI::ProjectConfigDiagnosticSeverity::Info:
		default:
			return "Info";
		}
	}

	void DrawEditResult(const Vans::EditorAPI::ProjectConfigEditResult& result)
	{
		if (result.message.empty())
			return;

		if (result.success)
			ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Success), "%s", result.message.c_str());
		else
			ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", result.message.c_str());
	}

	bool DrawStringList(const char* id, std::vector<std::string>& values, const char* newValue)
	{
		bool changed = false;
		ImGui::PushID(id);
		for (std::size_t index = 0; index < values.size();)
		{
			ImGui::PushID(static_cast<int>(index));
			char buffer[512]{};
			std::snprintf(buffer, sizeof(buffer), "%s", values[index].c_str());
			const float actionWidth = ImGui::CalcTextSize(u8"上移").x + ImGui::CalcTextSize(u8"删除").x
				+ ImGui::GetStyle().FramePadding.x * 4.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;
			ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - actionWidth));
			if (ImGui::InputText("##value", buffer, sizeof(buffer)))
			{
				values[index] = buffer;
				changed = true;
			}
			ImGui::SameLine();
			if (VansEditorWidgets::HistoryButton("Up", u8"上移") && index > 0)
			{
				std::swap(values[index], values[index - 1]);
				changed = true;
			}
			ImGui::SameLine();
			if (VansEditorWidgets::HistoryButton("X", u8"删除"))
			{
				values.erase(values.begin() + static_cast<std::ptrdiff_t>(index));
				changed = true;
				ImGui::PopID();
				continue;
			}
			ImGui::PopID();
			++index;
		}
		if (VansEditorWidgets::HistoryButton("+", u8"添加"))
		{
			values.emplace_back(newValue);
			changed = true;
		}
		ImGui::PopID();
		return changed;
	}
}

void VansProjectSettingsWindow::SyncTemplateBuffer()
{
	if (m_GAFConfiguration.templates.empty() ||
		m_GAFTemplateIndex >= m_GAFConfiguration.templates.size() ||
		m_GAFTemplateBuffer.empty()) return;
	auto& document = m_GAFConfiguration.templates[m_GAFTemplateIndex].document;
	document.kind = Vans::EditorAPI::GAFEditorValueKind::Json;
	document.canonicalJson = m_GAFTemplateBuffer.data();
}

void VansProjectSettingsWindow::SelectTemplate(std::size_t index)
{
	SyncTemplateBuffer();
	if (m_GAFConfiguration.templates.empty())
	{
		m_GAFTemplateIndex = 0;
		m_GAFTemplateBuffer.clear();
		return;
	}
	m_GAFTemplateIndex = (std::min)(index, m_GAFConfiguration.templates.size() - 1);
	const std::string& json = m_GAFConfiguration.templates[m_GAFTemplateIndex].document.canonicalJson;
	const std::size_t capacity = (std::max<std::size_t>)(262144, json.size() + 4096);
	m_GAFTemplateBuffer.assign(capacity, '\0');
	std::memcpy(m_GAFTemplateBuffer.data(), json.data(), (std::min)(json.size(), capacity - 1));
}

void VansProjectSettingsWindow::ReloadGAF(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI,
	const std::string& projectRoot)
{
	m_GAFProjectRoot = projectRoot;
	m_GAFConfiguration = editorAPI.GetGAFProjectConfiguration();
	m_GAFResult = {};
	m_GAFTemplateIndex = 0;
	m_GAFTemplateBuffer.clear();
	SelectTemplate(0);
}

void VansProjectSettingsWindow::DrawGAFSettings(
	Vans::EditorAPI::IGAFEditorAPI& editorAPI)
{
	if (!m_GAFConfiguration.available)
	{
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s",
			m_GAFConfiguration.message.c_str());
		if (VansEditorWidgets::HistoryButton("Reload", u8"重新加载")) ReloadGAF(editorAPI, m_GAFProjectRoot);
		return;
	}
	if (VansEditorWidgets::HistoryButton("Save GAF Configuration", u8"应用 GAF 配置"))
	{
		SyncTemplateBuffer();
		m_GAFResult = editorAPI.ApplyGAFProjectConfiguration(m_GAFConfiguration);
		if (m_GAFResult.success)
		{
			m_GAFConfiguration = m_GAFResult.configuration;
			m_GAFTemplateBuffer.clear();
			SelectTemplate((std::min)(m_GAFTemplateIndex,
				m_GAFConfiguration.templates.empty() ? std::size_t{ 0 } :
				m_GAFConfiguration.templates.size() - 1));
		}
	}
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"重新加载 GAF").x + ImGui::GetStyle().FramePadding.x * 2.0f);
	if (VansEditorWidgets::HistoryButton("Reload GAF Configuration", u8"重新加载 GAF")) ReloadGAF(editorAPI, m_GAFProjectRoot);
	if (!m_GAFResult.message.empty())
		ImGui::TextColored(m_GAFResult.success
			? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success)
			: VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error), "%s", m_GAFResult.message.c_str());
	DrawDisabledText("%s", m_GAFConfiguration.settingsDirectory.c_str());
	VansEditorWidgets::TaskSpacing();

	if (!ImGui::BeginTabBar("GAFProjectConfigurationTabs")) return;
	if (ImGui::BeginTabItem("Runtime"))
	{
		VansEditorWidgets::BooleanProperty("Deterministic Cook", u8"确定性 Cook", &m_GAFConfiguration.deterministicCook, true);
		VansEditorWidgets::BooleanProperty("Strip Editor Metadata", u8"剥离编辑器元数据", &m_GAFConfiguration.stripEditorMetadata, true);
		VansEditorWidgets::BooleanProperty("Treat Cook Warnings As Errors", u8"Cook 警告视为错误", &m_GAFConfiguration.treatCookWarningsAsErrors, true);
		char directory[512]{};
		std::snprintf(directory, sizeof(directory), "%s", m_GAFConfiguration.templateDirectory.c_str());

		if (VansEditorWidgets::PropertyRow(u8"模板目录", [&] { return ImGui::InputText("Template Directory", directory, sizeof(directory)); }))
			m_GAFConfiguration.templateDirectory = directory;
		VansEditorWidgets::PanelHeader(u8"运行预算 / Performance", VansEditorIcon::Profiler);
		const auto budget = [](const char* label, const char* caption, std::uint32_t& value)
		{
			const std::uint32_t step = 1;

			if (VansEditorWidgets::CompactPropertyRow(caption, [&] { return ImGui::InputScalar(label, ImGuiDataType_U32, &value, &step); }) && value == 0) value = 1;
		};
		budget("Active Actions Per Host", u8"每宿主活动 Action", m_GAFConfiguration.performance.maximumActiveActionsPerHost);
		budget("Tasks Per Action", u8"每 Action 任务数", m_GAFConfiguration.performance.maximumTasksPerAction);
		budget("Graph Transitions Per Tick", u8"每 Tick 图转换数", m_GAFConfiguration.performance.maximumGraphTransitionsPerTick);
		budget("Effects Per Host", u8"每宿主 Effect 数", m_GAFConfiguration.performance.maximumEffectsPerHost);
		budget("Cue History Per Host", u8"每宿主 Cue 历史数", m_GAFConfiguration.performance.maximumCueHistoryPerHost);

		if (VansEditorWidgets::CompactPropertyRow(u8"最小 Effect 周期 (s)", [&] { return ImGui::InputDouble("Minimum Effect Period Seconds",
			&m_GAFConfiguration.performance.minimumEffectPeriodSeconds,
			0.001, 0.01, "%.6f"); }) &&
			(!std::isfinite(m_GAFConfiguration.performance.minimumEffectPeriodSeconds) ||
				m_GAFConfiguration.performance.minimumEffectPeriodSeconds <= 0.0))
			m_GAFConfiguration.performance.minimumEffectPeriodSeconds =
				Vans::VansGAFPerformanceBudget::DefaultMinimumEffectPeriodSeconds;
		budget("Effect Pulses Per Tick", u8"每 Tick Effect 脉冲数",
			m_GAFConfiguration.performance.maximumEffectPulsesPerTick);
		budget("Payload Bytes", u8"载荷字节数", m_GAFConfiguration.performance.maximumPayloadBytes);
		VansEditorWidgets::PanelHeader(u8"默认 Tag 根", VansEditorIcon::Node);
		DrawStringList("TagRoots", m_GAFConfiguration.defaultTagRoots, "Gameplay");
		ImGui::EndTabItem();
	}
	if (ImGui::BeginTabItem("Registries"))
	{
		VansEditorWidgets::PanelHeader(u8"节点类型", VansEditorIcon::Node);
		DrawStringList("NodeTypes", m_GAFConfiguration.allowedNodeTypes, "Action.Graph.NewNode");
		VansEditorWidgets::PanelHeader(u8"模块", VansEditorIcon::Script);
		DrawStringList("Modules", m_GAFConfiguration.allowedModules, "Project.Module");
		VansEditorWidgets::PanelHeader(u8"能力", VansEditorIcon::Settings);
		DrawStringList("Capabilities", m_GAFConfiguration.allowedCapabilities, "Project.Capability");
		VansEditorWidgets::PanelHeader(u8"策略", VansEditorIcon::Settings);
		DrawStringList("Policies", m_GAFConfiguration.allowedPolicies, "Core.Policy");
		VansEditorWidgets::PanelHeader(u8"守卫条件", VansEditorIcon::Lock);
		DrawStringList("Guards", m_GAFConfiguration.allowedGuards, "Project.Guard");
		VansEditorWidgets::PanelHeader(u8"驱动器", VansEditorIcon::Settings);
		DrawStringList("Drivers", m_GAFConfiguration.allowedDrivers, "Project.Driver");
		VansEditorWidgets::PanelHeader(u8"信号", VansEditorIcon::Node);
		DrawStringList("Signals", m_GAFConfiguration.allowedSignals, "Project.Signal");
		VansEditorWidgets::PanelHeader(u8"值类型", VansEditorIcon::Document);
		DrawStringList("ValueTypes", m_GAFConfiguration.allowedValueTypes, "Project.Value");
		ImGui::EndTabItem();
	}
	if (ImGui::BeginTabItem("Validation"))
	{
		VansEditorWidgets::PanelHeader(u8"诊断级别覆盖", VansEditorIcon::Console);
		for (std::size_t index = 0; index < m_GAFConfiguration.severityOverrides.size();)
		{
			auto& entry = m_GAFConfiguration.severityOverrides[index];
			ImGui::PushID(static_cast<int>(index));
			char code[256]{};
			std::snprintf(code, sizeof(code), "%s", entry.name.c_str());
			const float removeWidth = ImGui::CalcTextSize(u8"删除").x + ImGui::GetStyle().FramePadding.x * 2.0f;
			const float severityWidth = ImGui::CalcTextSize("Warning").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
			ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - removeWidth - severityWidth - ImGui::GetStyle().ItemSpacing.x * 2.0f));
			if (ImGui::InputText("##code", code, sizeof(code))) entry.name = code;
			ImGui::SameLine();
			ImGui::SetNextItemWidth(severityWidth);
			if (ImGui::BeginCombo("##severity", entry.value.c_str()))
			{
				for (const char* severity : { "Info", "Warning", "Error", "Fatal" })
					if (ImGui::Selectable(severity, entry.value == severity)) entry.value = severity;
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			if (VansEditorWidgets::HistoryButton("X", u8"删除"))
			{
				m_GAFConfiguration.severityOverrides.erase(
					m_GAFConfiguration.severityOverrides.begin() + static_cast<std::ptrdiff_t>(index));
				ImGui::PopID();
				continue;
			}
			ImGui::PopID();
			++index;
		}
		if (VansEditorWidgets::HistoryButton("+##Severity", u8"添加级别覆盖"))
			m_GAFConfiguration.severityOverrides.push_back({ "GAF-NEW-RULE", "Warning" });
		VansEditorWidgets::PanelHeader(u8"阻止保存的诊断码", VansEditorIcon::Save);
		DrawStringList("SaveCodes", m_GAFConfiguration.saveBlockingCodes, "GAF-NEW-SAVE-RULE");
		VansEditorWidgets::PanelHeader(u8"阻止 Cook 的诊断码", VansEditorIcon::Settings);
		DrawStringList("CookCodes", m_GAFConfiguration.cookBlockingCodes, "GAF-NEW-COOK-RULE");
		VansEditorWidgets::PanelHeader(u8"阻止 CI 的诊断码", VansEditorIcon::Settings);
		DrawStringList("CICodes", m_GAFConfiguration.ciBlockingCodes, "GAF-NEW-CI-RULE");
		ImGui::EndTabItem();
	}
	if (ImGui::BeginTabItem("Templates"))
	{
		if (m_GAFConfiguration.templates.empty()) DrawDisabledText(u8"没有可用模板");
		else
		{
			const char* preview = m_GAFConfiguration.templates[m_GAFTemplateIndex].assetKind.c_str();
			if (VansEditorWidgets::VansPropertyCombo combo{"Template", preview, 0, u8"模板"})
			{
				for (std::size_t index = 0; index < m_GAFConfiguration.templates.size(); ++index)
					if (ImGui::Selectable(m_GAFConfiguration.templates[index].assetKind.c_str(),
						index == m_GAFTemplateIndex)) SelectTemplate(index);
			}
			ImGui::InputTextMultiline("##GAFTemplateJson", m_GAFTemplateBuffer.data(),
				m_GAFTemplateBuffer.size(), ImVec2(-1.0f, std::max(VansEditorTheme::Metrics().rowHeight * 8.0f, ImGui::GetContentRegionAvail().y)), ImGuiInputTextFlags_AllowTabInput);
		}
		ImGui::EndTabItem();
	}
	ImGui::EndTabBar();
}

void VansProjectSettingsWindow::ResetProjectDrafts()
{
	m_ProjectRoot.clear();
	m_DefaultScene.fill(0); m_AssetsRoot.fill(0); m_ArtifactRoot.fill(0);
	m_RenderSettings.fill(0); m_PhysicsSettings.fill(0); m_CollisionLayers.fill(0);
	m_PhysicsTiming = {}; m_LastEditResult = {};
	m_GAFProjectRoot.clear(); m_GAFConfiguration = {}; m_GAFResult = {};
	m_GAFTemplateIndex = 0; m_GAFTemplateBuffer.clear();
	m_UpscalerEditInitialized = false; m_UpscalerEditDirty = false; m_UpscalerEdit = {};
	m_UpscalerApplyMessage.clear(); m_UpscalerApplySucceeded = false;
	m_CommandRecordingApplyMessage.clear(); m_CommandRecordingApplySucceeded = false;
	m_TransparencyEditInitialized = false; m_TransparencyEdit = {};
	m_TransparencyProjectRoot.clear(); m_TransparencyApplyMessage.clear(); m_TransparencyApplySucceeded = false;
    m_PathTracingEdit = {}; m_PathTracingEditInitialized = false; m_PathTracingApplyMessage.clear();
	m_ProjectPassEditInitialized = false; m_ProjectPassProjectRoot.clear(); m_ProjectPassGuids.clear();
	m_NavigationInitialized = false; m_NavigationProjectRoot.clear();
	m_NavigationOriginal = {}; m_NavigationDraft = {}; m_NavigationValidation = {};
	m_NavigationApplyMessage.clear(); m_NavigationPreviewMap.clear(); m_NavigationPreviewMessage.clear();
	m_NavigationBakeOutput.fill(0); m_NavigationBakePreviewId = 0;
}

void VansProjectSettingsWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IGAFEditorAPI& gafAPI = editorAPI;
	Vans::EditorAPI::IProjectEditorAPI& projectAPI = editorAPI;
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI;
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::ProjectSettings))
		return;

	if (!ImGui::Begin("Project Settings", VansEditorWindow::WindowOpenState(VansEditorWindowId::ProjectSettings),
		ImGuiWindowFlags_AlwaysVerticalScrollbar))
	{
		ImGui::End();
		return;
	}

	const Vans::EditorAPI::ProjectConfigSnapshot snapshot =
		projectAPI.GetProjectConfigSnapshot();
	if (!snapshot.projectLoaded)
	{
		if (!m_ProjectRoot.empty()) ResetProjectDrafts();
		DrawDisabledText(u8"尚未加载项目");
		ImGui::End();
		return;
	}


	if (m_ProjectRoot != snapshot.projectRootPath)
	{
		ResetProjectDrafts();
		m_ProjectRoot = snapshot.projectRootPath;
		CopyToBuffer(m_DefaultScene, snapshot.defaultScene);
		CopyToBuffer(m_AssetsRoot, snapshot.assetsRoot);
		CopyToBuffer(m_ArtifactRoot, snapshot.importedArtifactRoot);
		CopyToBuffer(m_RenderSettings, snapshot.renderSettingsPath);
		CopyToBuffer(m_PhysicsSettings, snapshot.physicsSettingsPath);
		CopyToBuffer(m_CollisionLayers, snapshot.collisionLayerSettingsPath);
		m_PhysicsTiming = projectAPI.GetProjectPhysicsTiming();
		m_LastEditResult = {};
		ReloadGAF(gafAPI, snapshot.projectRootPath);
	}

	ImGui::BeginDisabled(!snapshot.dirty);
	if (VansEditorWidgets::HistoryButton("Save Project Documents", u8"保存项目文档"))
		m_LastEditResult = projectAPI.SaveProjectDocuments();
	ImGui::EndDisabled();
	ImGui::SameLine();
	DrawDisabledText(snapshot.dirty
		? u8"项目配置尚未保存"
		: u8"项目配置已保存");
	DrawEditResult(m_LastEditResult);
	VansEditorWidgets::TaskSpacing();

	if (ImGui::BeginTabBar("ProjectSettingsTabs"))
	{
		if (ImGui::BeginTabItem("General"))
		{
			VansEditorWidgets::PanelHeader(u8"项目 / Project", VansEditorIcon::Document);
			ImGui::TextWrapped(u8"名称：%s", snapshot.projectName.c_str());
			ImGui::TextWrapped(u8"目录：%s", snapshot.projectRootPath.c_str());
			ImGui::TextWrapped(u8"引擎：%s", snapshot.engineVersion.c_str());
			VansEditorWidgets::TaskSpacing();

			VansEditorWidgets::PropertyRow(u8"默认场景", [&] { return ImGui::InputText("Default Scene", m_DefaultScene.data(), m_DefaultScene.size()); });
			if (VansEditorWidgets::HistoryButton("Apply Default Scene", u8"应用默认场景"))
			{
				m_LastEditResult = projectAPI.SetProjectDefaultScene(m_DefaultScene.data());
			}
			DrawEditResult(m_LastEditResult);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Paths"))
		{
			VansEditorWidgets::PanelHeader(u8"项目路径 / Paths", VansEditorIcon::Folder);

			VansEditorWidgets::PropertyRow(u8"资源根目录", [&] { return ImGui::InputText("Assets Root", m_AssetsRoot.data(), m_AssetsRoot.size()); });

			VansEditorWidgets::PropertyRow(u8"导入产物目录", [&] { return ImGui::InputText("Artifact Root", m_ArtifactRoot.data(), m_ArtifactRoot.size()); });

			VansEditorWidgets::PropertyRow(u8"渲染配置", [&] { return ImGui::InputText("Render Settings", m_RenderSettings.data(), m_RenderSettings.size()); });

			VansEditorWidgets::PropertyRow(u8"物理配置", [&] { return ImGui::InputText("Physics Settings", m_PhysicsSettings.data(), m_PhysicsSettings.size()); });

			VansEditorWidgets::PropertyRow(u8"碰撞层配置", [&] { return ImGui::InputText("Collision Layers", m_CollisionLayers.data(), m_CollisionLayers.size()); });

			if (VansEditorWidgets::HistoryButton("Apply Paths", u8"应用路径"))
			{
				m_LastEditResult = projectAPI.SetProjectPathField(
					Vans::EditorAPI::ProjectPathField::AssetsRoot,
					m_AssetsRoot.data());
				if (m_LastEditResult.success)
					m_LastEditResult = projectAPI.SetProjectPathField(
						Vans::EditorAPI::ProjectPathField::ImportedArtifactRoot,
						m_ArtifactRoot.data());
				if (m_LastEditResult.success)
					m_LastEditResult = projectAPI.SetProjectPathField(
						Vans::EditorAPI::ProjectPathField::RenderSettings,
						m_RenderSettings.data());
				if (m_LastEditResult.success)
					m_LastEditResult = projectAPI.SetProjectPathField(
						Vans::EditorAPI::ProjectPathField::PhysicsSettings,
						m_PhysicsSettings.data());
				if (m_LastEditResult.success)
					m_LastEditResult = projectAPI.SetProjectPathField(
						Vans::EditorAPI::ProjectPathField::CollisionLayerSettings,
						m_CollisionLayers.data());
			}
			DrawEditResult(m_LastEditResult);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Rendering"))
		{
			VansEditorWidgets::PanelHeader(u8"上采样 / Upscaling", VansEditorIcon::Screen);
			const Vans::EditorAPI::UpscalerSettingsSnapshot liveUpscaler =
				renderAPI.GetUpscalerSettings();
			if (!m_UpscalerEditInitialized || !m_UpscalerEditDirty)
			{
				m_UpscalerEdit = liveUpscaler;
				m_UpscalerEditInitialized = true;
			}
			const std::vector<Vans::EditorAPI::UpscalerCapabilitiesSnapshot> capabilities =
				renderAPI.GetUpscalerCapabilities();
			const char* backendNames[] = { "Off", "FSR", "DLSS" };
			const char* qualityNames[] = {
				"Native AA", "Quality", "Balanced", "Performance", "Ultra Performance" };

			int backend = static_cast<int>(m_UpscalerEdit.desiredBackend);
			if (VansEditorWidgets::CompactPropertyRow(u8"上采样后端", [&] {
				return ImGui::Combo("Upscaler Backend", &backend, backendNames, IM_ARRAYSIZE(backendNames)); }))
			{
				m_UpscalerEdit.desiredBackend =
					static_cast<Vans::EditorAPI::UpscalerBackend>(backend);
				if (m_UpscalerEdit.desiredBackend == Vans::EditorAPI::UpscalerBackend::Off)
					m_UpscalerEdit.desiredQuality =
						Vans::EditorAPI::UpscaleQualityMode::NativeAA;
				m_UpscalerEditDirty = true;
			}
			int quality = static_cast<int>(m_UpscalerEdit.desiredQuality);
			ImGui::BeginDisabled(
				m_UpscalerEdit.desiredBackend == Vans::EditorAPI::UpscalerBackend::Off);
			if (VansEditorWidgets::CompactPropertyRow(u8"质量模式", [&] {
				return ImGui::Combo("Quality", &quality, qualityNames, IM_ARRAYSIZE(qualityNames)); }))
			{
				m_UpscalerEdit.desiredQuality =
					static_cast<Vans::EditorAPI::UpscaleQualityMode>(quality);
				m_UpscalerEditDirty = true;
			}
			ImGui::EndDisabled();

			const bool fsrSelected =
				m_UpscalerEdit.desiredBackend == Vans::EditorAPI::UpscalerBackend::FSR;
			ImGui::BeginDisabled(!fsrSelected);

			if (VansEditorWidgets::CompactPropertyRow(u8"FSR 锐化强度", [&] { return ImGui::SliderFloat(
				"FSR RCAS Sharpness",
				&m_UpscalerEdit.fsrSharpness,
				0.0f,
				1.0f,
				"%.2f"); }))
			{
				m_UpscalerEditDirty = true;
			}
			if (VansEditorWidgets::BooleanProperty("FSR SDK Debug View", u8"FSR 调试视图", &m_UpscalerEdit.fsrDebugView, true))
				m_UpscalerEditDirty = true;
			ImGui::EndDisabled();

			int outputResolution[2] = {
				static_cast<int>(m_UpscalerEdit.outputWidth),
				static_cast<int>(m_UpscalerEdit.outputHeight)
			};

			if (VansEditorWidgets::PropertyRow(u8"输出分辨率", [&] { return ImGui::InputInt2("Final Output Resolution", outputResolution); }))
			{
				m_UpscalerEdit.outputWidth = static_cast<std::uint32_t>(
					std::max(outputResolution[0], 0));
				m_UpscalerEdit.outputHeight = static_cast<std::uint32_t>(
					std::max(outputResolution[1], 0));
				m_UpscalerEditDirty = true;
			}
			VansEditorWidgets::SameLineIfFits(
				ImGui::CalcTextSize("4K").x + ImGui::GetStyle().FramePadding.x * 2);
			if (ImGui::Button("4K"))
			{
				m_UpscalerEdit.outputWidth = 3840u;
				m_UpscalerEdit.outputHeight = 2160u;
				m_UpscalerEditDirty = true;
			}
			DrawDisabledText(
				u8"质量模式根据输出分辨率计算内部渲染分辨率。");

			if (VansEditorWidgets::HistoryButton("Apply Upscaler Settings",u8"应用上采样设置"))
			{
				const Vans::EditorAPI::ApplyUpscalerSettingsResult apply =
					renderAPI.ApplyUpscalerSettings(m_UpscalerEdit);
				m_UpscalerApplySucceeded = apply.accepted;
				m_UpscalerApplyMessage = apply.message;
				if (apply.accepted)
					m_UpscalerEditDirty = false;
			}
			if (!m_UpscalerApplyMessage.empty())
			{
				ImGui::TextColored(
					m_UpscalerApplySucceeded
						? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success)
						: VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error),
					"%s",
					m_UpscalerApplyMessage.c_str());
			}

			DrawDisabledText(
				u8"请求：%s / %s",
				backendNames[static_cast<int>(liveUpscaler.desiredBackend)],
				qualityNames[static_cast<int>(liveUpscaler.desiredQuality)]);
			DrawDisabledText(
				u8"生效：%s / %s",
				backendNames[static_cast<int>(liveUpscaler.effectiveBackend)],
				qualityNames[static_cast<int>(liveUpscaler.effectiveQuality)]);
			if (!liveUpscaler.fallbackMessage.empty())
				ImGui::TextWrapped(u8"回退：%s", liveUpscaler.fallbackMessage.c_str());
			DrawDisabledText("%ux%u -> %ux%u  bias %.2f",
				liveUpscaler.renderWidth,
				liveUpscaler.renderHeight,
				liveUpscaler.outputWidth,
				liveUpscaler.outputHeight,
				liveUpscaler.mipBias);
			DrawDisabledText("Context: %s, jitter phases %d, dispatch ok/fail %llu/%llu, reset last/pending 0x%X/0x%X",
				liveUpscaler.contextReady ? "ready" : "not ready",
				liveUpscaler.jitterPhaseCount,
				static_cast<unsigned long long>(liveUpscaler.successfulDispatchCount),
				static_cast<unsigned long long>(liveUpscaler.failedDispatchCount),
				liveUpscaler.lastConsumedResetReasons,
				liveUpscaler.pendingResetReasons);
			DrawDisabledText("Auxiliary %llu, GPU %.2f MiB (aliasable %.2f MiB)",
				static_cast<unsigned long long>(liveUpscaler.auxiliaryDispatchCount),
				static_cast<double>(liveUpscaler.gpuMemoryUsageBytes) / (1024.0 * 1024.0),
				static_cast<double>(liveUpscaler.gpuMemoryAliasableBytes) / (1024.0 * 1024.0));
			DrawDisabledText("Codes: create %u, query %u, dispatch %u, reactive %u",
				liveUpscaler.backendCreateCode,
				liveUpscaler.backendQueryCode,
				liveUpscaler.backendDispatchCode,
				liveUpscaler.backendAuxiliaryCode);
			if (!liveUpscaler.lastError.empty())
				ImGui::TextWrapped("Last upscaler error: %s (code %u)",
					liveUpscaler.lastError.c_str(), liveUpscaler.backendDispatchCode);

			for (const auto& capability : capabilities)
			{
				if (capability.backend == m_UpscalerEdit.desiredBackend &&
					!capability.unavailableReason.empty())
				ImGui::TextWrapped("Availability: %s", capability.unavailableReason.c_str());
			}

			VansEditorWidgets::PanelHeader(u8"命令提交 / Command Recording", VansEditorIcon::Node);
			Vans::EditorAPI::CommandRecordingSettingsSnapshot commandRecording =
				renderAPI.GetCommandRecordingSettings();
			const auto applyCommandRecording = [this, &renderAPI](
				const Vans::EditorAPI::CommandRecordingSettingsSnapshot& settings)
			{
				const auto result = renderAPI.SetCommandRecordingSettings(settings);
				m_CommandRecordingApplySucceeded = result.accepted;
				m_CommandRecordingApplyMessage = result.message;
			};
			bool parallelRecording = commandRecording.parallelEnabled;
			if (VansEditorWidgets::BooleanProperty("Parallel Command Recording", u8"并行命令录制", &parallelRecording, true))
			{
				commandRecording.parallelEnabled = parallelRecording;
				applyCommandRecording(commandRecording);
			}
			int framesInFlight = static_cast<int>(commandRecording.framesInFlight);

			if (VansEditorWidgets::CompactPropertyRow(u8"在途帧数", [&] { return ImGui::SliderInt("Frames In Flight", &framesInFlight, 1, 2); }))
			{
				commandRecording.framesInFlight = static_cast<std::uint32_t>(framesInFlight);
				applyCommandRecording(commandRecording);
			}
			DrawDisabledText("实际 GPU 在途帧上限：%u", commandRecording.effectiveFramesInFlight);
			DrawDisabledText("本次配置已观测在途峰值：%u", commandRecording.observedSubmittedFramePeak);
			if (commandRecording.framesInFlight > commandRecording.effectiveFramesInFlight)
				DrawDisabledText("当前渲染路径仍按单帧复用 GPU 资源。");
			bool asyncCompute = commandRecording.asyncComputeRequested;
			if (VansEditorWidgets::BooleanProperty("Async Compute", u8"异步计算", &asyncCompute, true))
			{
				commandRecording.asyncComputeRequested = asyncCompute;
				applyCommandRecording(commandRecording);
			}
			if (!m_CommandRecordingApplyMessage.empty())
				ImGui::TextColored(
					m_CommandRecordingApplySucceeded
						? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success)
						: VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error),
					"%s", m_CommandRecordingApplyMessage.c_str());
			DrawDisabledText(
				commandRecording.asyncComputeEnabled
					? "独立 Compute Queue 已启用，GI 等计算任务将自动并行。"
					: (commandRecording.hasDedicatedAsyncComputeQueue
						? "设备支持独立 Compute Queue，当前未启用。"
						: (commandRecording.asyncComputeRequested
							? "设备没有独立 Compute Queue，已自动使用兼容渲染路径。"
							: "设备没有独立 Compute Queue。")));
			DrawDisabledText("共享 GPU 资源会在上一帧退役后复用。");
            VansEditorWidgets::PanelHeader(u8"路径追踪 / Path Tracing", VansEditorIcon::Sphere);
            const auto liveTracing = renderAPI.GetPathTracingSettings();
            if (!m_PathTracingEditInitialized)
            { m_PathTracingEdit = liveTracing.settings; m_PathTracingEditInitialized = true; }
            ImGui::BeginDisabled(!liveTracing.available);
            if (VansEditorWidgets::VansPropertyCombo combo{"Render Mode", RenderModeName(m_PathTracingEdit.mode), 0, u8"渲染模式", true})
            {
                for (const auto mode : {VansRenderMode::Raster, VansRenderMode::PathTracing, VansRenderMode::PathTracingReference})
                    if (ImGui::Selectable(RenderModeName(mode), mode == m_PathTracingEdit.mode)) m_PathTracingEdit.mode = mode;
            }
            const auto editTracing = [&](const char* name, const char* label, auto& value, auto low, auto high) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_enum_v<T>)
                {
                    if (VansEditorWidgets::VansPropertyCombo combo{name, PathDenoiserName(value), 0, label, true})
                        for (auto mode : {low, VansGraphics::VansPathDenoiser::NRDRelax, high})
                            if (ImGui::Selectable(PathDenoiserName(mode), mode==value)) value = mode;
                }
                else
                {
                    if (m_PathTracingEdit.mode == VansRenderMode::PathTracing && std::string_view(name) == "targetSamples") return;
                    VansEditorWidgets::CompactPropertyRow(label, [&] {
                        return ImGui::InputScalar(name, std::is_floating_point_v<T> ? ImGuiDataType_Float : ImGuiDataType_U32, &value);
                    });
                }
            };
            if (m_PathTracingEdit.mode != VansRenderMode::Raster)
                VisitPathTracingFields(m_PathTracingEdit, editTracing);
            if (m_PathTracingEdit.mode == VansRenderMode::PathTracing)
            {
                VisitRealtimeFields(m_PathTracingEdit.realtime, editTracing);
                auto& indirect = m_PathTracingEdit.realtime.indirect;
                if (VansEditorWidgets::VansPropertyCombo combo{"indirect",PathIndirectName(indirect),0,u8"间接光",true})
                    for (auto mode : {VansPathIndirect::PathTrace,VansPathIndirect::SHaRC,VansPathIndirect::NRC,VansPathIndirect::ReSTIRPT})
                        if (ImGui::Selectable(PathIndirectName(mode),mode==indirect)) indirect=mode;
                if (m_PathTracingEdit.RequestsSHaRC()) VisitSHaRCFields(m_PathTracingEdit.realtime,editTracing);
                if (m_PathTracingEdit.RequestsNRC()) VisitNRCFields(m_PathTracingEdit.realtime,editTracing);
            }
            if (VansEditorWidgets::HistoryButton("Apply Path Tracing Settings", u8"应用渲染模式"))
                m_PathTracingApplyMessage = renderAPI.ApplyPathTracingSettings(m_PathTracingEdit).message;
            ImGui::SameLine();
            if (VansEditorWidgets::HistoryButton("Reload Path Tracing Settings", u8"重新读取"))
            { m_PathTracingEdit = liveTracing.settings; m_PathTracingApplyMessage.clear(); }
            ImGui::EndDisabled();
            DrawDisabledText(u8"实际模式：%s", RenderModeName(liveTracing.effectiveMode));
            if (liveTracing.effectiveMode == VansRenderMode::PathTracing)
            {
                const auto& c = liveTracing.settings.realtime;
                const bool fallback = (liveTracing.settings.RequestsNRC() && liveTracing.capabilities.nrcUnavailable) ||
                    (liveTracing.settings.RequestsSHaRC() && liveTracing.capabilities.sharcUnavailable);
                DrawDisabledText(u8"实际间接光：%s", fallback || (c.indirect==VansPathIndirect::ReSTIRPT && !c.UsesReplay()) ?
                    "PathTrace" : PathIndirectName(c.indirect));
            }
            if (m_PathTracingEdit.RequestsSHaRC() && liveTracing.capabilities.sharcUnavailable)
                DrawDisabledText("%s", liveTracing.capabilities.sharcUnavailable);
            if (m_PathTracingEdit.RequestsNRC() && liveTracing.capabilities.nrcUnavailable)
                DrawDisabledText("%s", liveTracing.capabilities.nrcUnavailable);
            if (liveTracing.effectiveMode != VansRenderMode::Raster)
                DrawDisabledText(u8"上一帧实际 SPP %u，累计样本 %u",
                    liveTracing.sampling.lastFrameSpp, liveTracing.sampling.accumulatedSamples);
            if (!liveTracing.capabilities.reason.empty()) DrawDisabledText("%s", liveTracing.capabilities.reason.c_str());
            if (!m_PathTracingApplyMessage.empty()) ImGui::TextWrapped("%s", m_PathTracingApplyMessage.c_str());

			VansEditorWidgets::PanelHeader(u8"透明渲染 / Transparency", VansEditorIcon::Sphere);
			const auto liveTransparency = renderAPI.GetTransparencySettings();
			const auto transparencyProjectRoot = projectAPI.GetProjectRootPath();
			if (!m_TransparencyEditInitialized || m_TransparencyProjectRoot != transparencyProjectRoot)
			{
				m_TransparencyEdit = liveTransparency;
				m_TransparencyProjectRoot = transparencyProjectRoot;
                m_VolumeEdit = renderAPI.GetVolumeQuality();
                m_VolumeMessage.clear();
				m_TransparencyEditInitialized = true;
				m_TransparencyApplyMessage.clear();
			}
			ImGui::BeginDisabled(!liveTransparency.available);
			VansEditorWidgets::BooleanProperty("Unified Transparency", u8"统一透明渲染", &m_TransparencyEdit.enabled, true);

			VansEditorWidgets::CompactPropertyRow(u8"捕获预算 (MiB)", [&] { return ImGui::InputScalar("Capture Budget (MiB)", ImGuiDataType_U32, &m_TransparencyEdit.captureBudgetMiB); });
			DrawDisabledText(u8"预算包含全部在途帧。");
			if (VansEditorWidgets::HistoryButton("Apply Transparency Settings", u8"应用透明设置"))
			{
				const auto result = renderAPI.ApplyTransparencySettings(m_TransparencyEdit);
				m_TransparencyApplySucceeded = result.accepted;
				m_TransparencyApplyMessage = result.message;
			}
			VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"重新加载").x + ImGui::GetStyle().FramePadding.x * 2.0f);
			if (VansEditorWidgets::HistoryButton("Reload Transparency Settings", u8"重新加载"))
			{
				m_TransparencyEdit = liveTransparency;
				m_TransparencyApplyMessage.clear();
			}
			ImGui::EndDisabled();
			DrawDisabledText(u8"已应用：%s，%u MiB", liveTransparency.enabled ? "Enabled" : "Disabled", liveTransparency.captureBudgetMiB);
			if (!m_TransparencyApplyMessage.empty())
				ImGui::TextColored(m_TransparencyApplySucceeded
					? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success)
					: VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error), "%s", m_TransparencyApplyMessage.c_str());

            VansEditorWidgets::PanelHeader(u8"稀疏体积烟雾 / SVT", VansEditorIcon::Sphere);
            ImGui::BeginDisabled(!liveTransparency.available);
            using Tier = VansGraphics::VansVolumeResolution;
            int tier = static_cast<int>(m_VolumeEdit.resolution);
            VansEditorWidgets::CompactPropertyRow(u8"积分宽高", [&] {
                return ImGui::Combo("##SVTResolution", &tier, "Ultra  100%\0High  75%\0Medium  50%\0Low  25%\0"); });
            m_VolumeEdit.resolution = static_cast<Tier>(tier);
            ImGui::BeginDisabled(m_VolumeEdit.resolution == Tier::Ultra);
            VansEditorWidgets::CompactPropertyRow(u8"边缘补采阈值", [&] {
                return ImGui::SliderFloat("##SVTEdge", &m_VolumeEdit.edgeThreshold, .001f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp); });
            VansEditorWidgets::BooleanProperty("SVT Temporal", u8"时域重建（实验）", &m_VolumeEdit.temporalReconstruction, false);
            ImGui::BeginDisabled(!m_VolumeEdit.AllowsAdaptiveSampling());
            VansEditorWidgets::BooleanProperty("SVT Adaptive", u8"烟内自适应采样", &m_VolumeEdit.adaptiveSampling, false);
            ImGui::EndDisabled();
            DrawDisabledText(u8"High / Medium 关闭时域重建时可用。单个非发光烟体内，体素足够大时积分宽高减半，边缘仍逐像素补采。");
            ImGui::BeginDisabled(!m_VolumeEdit.temporalReconstruction);
            VansEditorWidgets::CompactPropertyRow(u8"历史权重", [&] {
                return ImGui::SliderFloat("##SVTHistory", &m_VolumeEdit.historyWeight, 0.f, .5f, "%.2f", ImGuiSliderFlags_AlwaysClamp); });
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            bool inherit = m_VolumeEdit.shadowStepVoxels == 0.f;
            if (VansEditorWidgets::BooleanProperty("SVT Shadow Inherit", u8"阴影沿用资产步长", &inherit, true))
                m_VolumeEdit.shadowStepVoxels = inherit ? 0.f : .75f;
            if (!inherit) VansEditorWidgets::CompactPropertyRow(u8"阴影步长（体素）", [&] {
                return ImGui::SliderFloat("##SVTShadow", &m_VolumeEdit.shadowStepVoxels, .25f, 4.f, "%.2f", ImGuiSliderFlags_AlwaysClamp); });
            DrawDisabledText(u8"降分辨率只影响直接积分的背景烟雾。阈值越低，逐像素补采越多。");
            if (VansEditorWidgets::HistoryButton("Apply SVT", u8"应用烟雾设置"))
                renderAPI.ApplyVolumeQuality(m_VolumeEdit,m_VolumeMessage);
            VansEditorWidgets::SameLineIfFits(160.f);
            if (VansEditorWidgets::HistoryButton("Reload SVT", u8"重新加载烟雾设置"))
            {
                m_VolumeEdit = renderAPI.GetVolumeQuality();
                m_VolumeMessage.clear();
            }
            ImGui::EndDisabled();
            if (!m_VolumeMessage.empty()) ImGui::TextWrapped("%s", m_VolumeMessage.c_str());
			ImGui::EndTabItem();
		}

        if (ImGui::BeginTabItem("Project Render Passes"))
        {
            const auto state=renderAPI.GetProjectRenderResourceSettings();
            using ApplyState = Vans::EditorAPI::ProjectRenderResourceApplyState;
            const auto root=projectAPI.GetProjectRootPath();
            if(!m_ProjectPassEditInitialized||m_ProjectPassProjectRoot!=root)
            {m_ProjectPassGuids=state.assetGuids;m_ProjectPassProjectRoot=root;m_ProjectPassEditInitialized=true;}
            ImGui::BeginDisabled(!state.available || state.applyState == ApplyState::Preparing);
            using Mode = Vans::VansTextureStreamingMode;

            if (VansEditorWidgets::VansPropertyCombo combo{"Texture Streaming", Vans::TextureStreamingModeName(state.textureStreaming), 0, u8"纹理流送", true})
            {
                for (const auto mode : {Mode::Disabled, Mode::ExplicitNodes, Mode::SupportedDomains})
                {
                    const bool selected = mode == state.textureStreaming;
                    if (ImGui::Selectable(Vans::TextureStreamingModeName(mode), selected) && !selected)
                        renderAPI.ApplyTextureStreamingMode(mode);
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
            }
            VansEditorWidgets::PanelHeader(u8"内置渲染前 / BeforeBuiltInRender", VansEditorIcon::Node);
            DrawStringList("ProjectPassRoots",m_ProjectPassGuids,"");
            if(VansEditorWidgets::HistoryButton("Apply Project Passes", u8"应用渲染通道"))
                renderAPI.ApplyProjectRenderPassSettings(m_ProjectPassGuids);
            ImGui::SameLine();
            if(VansEditorWidgets::HistoryButton("Reload Pass List", u8"重新加载"))m_ProjectPassGuids=state.assetGuids;
            ImGui::EndDisabled();
            if (state.applyState == ApplyState::Preparing)
                ImGui::TextUnformatted(u8"正在准备渲染资源…");
            else if (state.applyState == ApplyState::Applied)
                ImGui::TextColored(VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success),
                    u8"已应用到内存；保存项目文档后写入磁盘。");
            else if (state.applyState == ApplyState::Failed)
                ImGui::TextColored(VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error),
                    "%s", state.applyError.c_str());
            ImGui::TextWrapped("%u passes | %u drawn instances | generation %llu | %.2f MiB payload",state.passCount,state.draws,
                static_cast<unsigned long long>(state.generation),state.allocatedBytes/(1024.0*1024.0));
            if(!state.runtimeError.empty())ImGui::TextWrapped("%s",state.runtimeError.c_str());
            for(const auto& pass:state.passes)
            {
                if(!ImGui::TreeNode(pass.passId.c_str()))continue;
                ImGui::TextWrapped("%s | %s",pass.enabled?"Enabled":"Disabled",pass.submitted?"Submitted":"No submission");
                if(pass.commandSlot!=UINT32_MAX)ImGui::TextWrapped("CB slot %u",pass.commandSlot);
                if(pass.targetSlot!=UINT32_MAX)ImGui::TextWrapped("RT physical slot %u (GENERAL after submission)",pass.targetSlot);
                ImGui::TextWrapped("%u batches | %u instances | %u image barriers",pass.batches,pass.instances,pass.imageBarriers);
                ImGui::TextWrapped("Upload %.2f KiB | payload %.2f MiB",pass.uploadedBytes/1024.0,pass.payloadBytes/(1024.0*1024.0));
                ImGui::TextWrapped("Unique scene candidates: %u",pass.candidates);
                ImGui::TextWrapped("Inactive %u | Shader mismatch %u | Layer excluded %u",pass.inactive,pass.unmatchedShader,pass.excludedLayer);
                ImGui::TextWrapped("Missing proxy %u | Dynamic unsupported %u | Capacity exceeded %u | Culled %u",
                    pass.missingProxy,pass.unsupportedDynamic,pass.capacityExceeded,pass.cameraCulled);
                for(const auto& shader:pass.shaders)ImGui::TextWrapped("Shader: %s",shader.c_str());
                ImGui::TreePop();
            }
            ImGui::EndTabItem();
        }
		if (ImGui::BeginTabItem("Navigation"))
		{
			VansEditorWidgets::PanelHeader(u8"导航预览 / Navigation", VansEditorIcon::Spline);
			VansEditorWidgets::BooleanProperty("Navigation Preview", u8"导航预览", &m_DebugViewState.navigationPreviewGizmos, true);
			DrawNavigationSettings(editorAPI);
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Physics"))
		{
			VansEditorWidgets::PanelHeader(u8"车辆调试 / Vehicle", VansEditorIcon::Settings);
			VansEditorWidgets::BooleanProperty("Vehicle Debug", u8"车辆调试", &m_DebugViewState.vehicleDebugGizmos, true);
			VansEditorWidgets::PanelHeader(u8"物理步进 / Physics", VansEditorIcon::Settings);

			VansEditorWidgets::CompactPropertyRow(u8"固定时间步长", [&] { return ImGui::InputFloat("Fixed Timestep", &m_PhysicsTiming.fixedTimeStep, 0.001f, 0.008333f, "%.6f"); });
			const float simulationHz = m_PhysicsTiming.fixedTimeStep > 0.0f
				? 1.0f / m_PhysicsTiming.fixedTimeStep : 0.0f;
			DrawDisabledText("%.2f Hz", simulationHz);

			VansEditorWidgets::CompactPropertyRow(u8"最大子步数", [&] { return ImGui::InputScalar("Maximum Substeps", ImGuiDataType_U32,
				&m_PhysicsTiming.maximumSubsteps); });
			DrawDisabledText(u8"最大追帧窗口：%.2f ms",
				1000.0f * m_PhysicsTiming.fixedTimeStep *
				static_cast<float>(m_PhysicsTiming.maximumSubsteps));

			VansEditorWidgets::CompactPropertyRow(u8"布料时间步长", [&] { return ImGui::InputFloat("Cloth Fixed Time Step", &m_PhysicsTiming.clothFixedTimeStep,
				0.001f, 0.01f, "%.6f"); });

			VansEditorWidgets::CompactPropertyRow(u8"布料最大步数", [&] { return ImGui::InputScalar("Cloth Maximum Steps", ImGuiDataType_U32,
				&m_PhysicsTiming.clothMaximumSteps); });
			if (VansEditorWidgets::HistoryButton("Apply Physics", u8"应用物理设置"))
			{
				m_LastEditResult = projectAPI.SetProjectPhysicsTiming(m_PhysicsTiming);
				if (m_LastEditResult.success)
					m_PhysicsTiming = projectAPI.GetProjectPhysicsTiming();
			}
			DrawEditResult(m_LastEditResult);

			VansEditorWidgets::PanelHeader(u8"碰撞层 / Collision Layers", VansEditorIcon::Grid);
			const std::vector<std::string> layerNames = sceneInteractionAPI.GetRuntimeCollisionLayerNames();
			if (ImGui::BeginTable("ProjectCollisionLayers", 2, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn(u8"序号");
				ImGui::TableSetupColumn(u8"碰撞层");
				ImGui::TableHeadersRow();
				for (std::size_t index = 0; index < layerNames.size(); ++index)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextWrapped("%zu", index);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(layerNames[index].c_str());
				}
				ImGui::EndTable();
			}
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("GAF"))
		{
			DrawGAFSettings(gafAPI);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Diagnostics"))
		{
			if (snapshot.diagnostics.empty())
			{
				DrawDisabledText(u8"没有项目配置诊断");
			}
			else if (ImGui::BeginTable("ProjectConfigDiagnostics", 3, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn(u8"级别");
				ImGui::TableSetupColumn(u8"字段");
				ImGui::TableSetupColumn(u8"消息");
				ImGui::TableHeadersRow();
				for (const Vans::EditorAPI::ProjectConfigDiagnostic& diagnostic : snapshot.diagnostics)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(SeverityLabel(diagnostic.severity));
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(diagnostic.propertyPointer.c_str());
					ImGui::TableNextColumn();
					ImGui::TextWrapped("%s", diagnostic.message.c_str());
				}
				ImGui::EndTable();
			}
			ImGui::EndTabItem();
		}

		ImGui::EndTabBar();
	}

	ImGui::End();
}
}
