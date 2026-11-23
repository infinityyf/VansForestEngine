#include "../VansEditorWidgets.h"
#include "VansAudioDebugWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IAudioEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace
{
	using namespace Vans::EditorAPI;
	namespace Widgets = VansGraphics::VansEditorWidgets;

	constexpr auto TableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
		ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;

	float TableHeight(std::size_t rowCount, float rowContentHeight = ImGui::GetTextLineHeight())
	{
		const auto& style = ImGui::GetStyle();
		const float headerHeight = ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f;
		const float rowHeight = rowContentHeight + style.CellPadding.y * 2.0f;
		const float contentHeight = headerHeight + rowHeight * static_cast<float>(rowCount) + style.ScrollbarSize;
		return std::min(contentHeight, std::max(headerHeight + rowHeight * 2.0f + style.ScrollbarSize,
			ImGui::GetContentRegionAvail().y));
	}

	void SetupColumn(const char* label, float widthInEms)
	{
		ImGui::TableSetupColumn(label, ImGuiTableColumnFlags_WidthFixed, widthInEms * ImGui::GetFontSize());
	}

	float ObjectColumnWidth()
	{
		return std::min(11.0f * ImGui::GetFontSize(), ImGui::GetContentRegionAvail().x * 0.40f);
	}

	void DrawPosition(const Vec3& position)
	{
		ImGui::Text("%.2f, %.2f, %.2f", position.x, position.y, position.z);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
			ImGui::SetTooltip("%.2f, %.2f, %.2f", position.x, position.y, position.z);
	}

	void DrawFilter(ImGuiTextFilter& filter, const char* id, const char* hint)
	{
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint(id, hint, filter.InputBuf, sizeof(filter.InputBuf),
			ImGuiInputTextFlags_EscapeClearsAll))
			filter.Build();
	}

	constexpr std::array<const char*, 6> kDefaultBuses{
		"Master", "SFX", "Music", "UI", "Ambient", "Voice"
	};

	Vans::EditorAPI::AudioBusDebugState FindOrDefaultBus(
		const Vans::EditorAPI::AudioBusDebugSnapshot& snapshot,
		const char* name)
	{
		for (const Vans::EditorAPI::AudioBusDebugState& bus : snapshot.buses)
		{
			if (bus.name == name)
				return bus;
		}

		Vans::EditorAPI::AudioBusDebugState fallback;
		fallback.name = name;
		return fallback;
	}

	std::vector<Vans::EditorAPI::AudioBusDebugState> BuildBusRows(
		const Vans::EditorAPI::AudioBusDebugSnapshot& snapshot)
	{
		std::vector<Vans::EditorAPI::AudioBusDebugState> rows;
		rows.reserve(snapshot.buses.size() + kDefaultBuses.size());

		for (const char* busName : kDefaultBuses)
			rows.push_back(FindOrDefaultBus(snapshot, busName));

		for (const Vans::EditorAPI::AudioBusDebugState& bus : snapshot.buses)
		{
			const auto isDefault = [&bus](const char* defaultName)
			{
				return bus.name == defaultName;
			};
			if (std::any_of(kDefaultBuses.begin(), kDefaultBuses.end(), isDefault))
				continue;
			rows.push_back(bus);
		}

		return rows;
	}

	void DrawRuntime(IAudioEditorAPI& audioAPI, const AudioBusDebugSnapshot& snapshot)
	{
		ImGui::PushTextWrapPos(0.0f);
		ImGui::Text(u8"音频系统 %s  |  OpenAL EFX %s",
			snapshot.audioSystemInitialized ? u8"已初始化" : u8"未初始化",
			snapshot.efxSupported ? u8"可用" : u8"不可用");
		ImGui::Text(u8"混响预设 %s  湿声增益 %.2f",
			snapshot.defaultReverbPreset.c_str(), snapshot.defaultReverbWetGain);
		if (snapshot.listenerAvailable)
			ImGui::Text(u8"监听器  %.2f, %.2f, %.2f",
				snapshot.listenerPosition.x, snapshot.listenerPosition.y, snapshot.listenerPosition.z);
		ImGui::Text(u8"声源 %d  已绑定 %d  播放中 %d  空间声源 %d  虚拟声源 %d  硬件声部 %d",
			snapshot.sourceCount, snapshot.boundSourceCount, snapshot.playingSourceCount,
			snapshot.spatialSourceCount, snapshot.virtualizedSourceCount, snapshot.hardwareVoiceActiveCount);
		ImGui::Text(u8"声源池  使用中 %d  空闲 %d  上限 %d",
			snapshot.activeSourceLeaseCount, snapshot.pooledSourceCount, snapshot.sourceLimit);
		ImGui::Text(u8"分配失败  超限 %d  后端 %d",
			snapshot.sourceLimitRejectionCount, snapshot.sourceBackendFailureCount);
		ImGui::Text(u8"本帧硬件声部  挂起 %d  恢复 %d",
			snapshot.hardwareVoiceSuspendedThisFrame, snapshot.hardwareVoiceResumedThisFrame);
		ImGui::PopTextWrapPos();

		Widgets::TaskSpacing();
		int maxActiveVoices = std::max(1, snapshot.maxActiveVoices);
		if (Widgets::CompactPropertyRow(u8"活动声部上限", [&] {
			return ImGui::SliderInt("##MaxActiveVoices", &maxActiveVoices, 1, std::max(1, snapshot.sourceLimit));
		}))
			audioAPI.SetAudioMaxActiveVoices(maxActiveVoices);
		int sourceLimit = std::max(1, snapshot.sourceLimit);
		if (Widgets::CompactPropertyRow(u8"硬件声源上限", [&] {
			return ImGui::SliderInt("##HardwareSourceLimit", &sourceLimit, 1, 256);
		}))
			audioAPI.SetAudioSourceLimit(sourceLimit);
	}

	void DrawMixer(IAudioEditorAPI& audioAPI, const AudioBusDebugSnapshot& snapshot)
	{
		const std::vector<Vans::EditorAPI::AudioBusDebugState> rows = BuildBusRows(snapshot);
		if (ImGui::Button(u8"重置混音"))
		{
			for (const Vans::EditorAPI::AudioBusDebugState& row : rows)
			{
				audioAPI.SetAudioBusGain(row.name, 1.0f);
				audioAPI.SetAudioBusMuted(row.name, false);
				audioAPI.SetAudioBusSoloed(row.name, false);
			}
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
			ImGui::SetTooltip(u8"总线增益归 1，解除静音与独奏。");
		if (ImGui::BeginTable("AudioBusDebugTable", 7, TableFlags,
			ImVec2(0.0f, TableHeight(std::min<std::size_t>(rows.size(), 8), ImGui::GetFrameHeight()))))
		{
			SetupColumn(u8"总线", 7.0f);
			SetupColumn(u8"增益", 9.0f);
			SetupColumn(u8"压低", 4.0f);
			SetupColumn(u8"实际增益", 5.0f);
			SetupColumn(u8"发声数", 4.0f);
			SetupColumn(u8"静音", 4.0f);
			SetupColumn(u8"独奏", 4.0f);
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableHeadersRow();

			for (const Vans::EditorAPI::AudioBusDebugState& row : rows)
			{
				ImGui::PushID(row.name.c_str());
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(row.name.c_str());

				ImGui::TableSetColumnIndex(1);
				float gain = std::clamp(row.gain, 0.0f, 4.0f);
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::SliderFloat("##gain", &gain, 0.0f, 4.0f, "%.2f"))
					audioAPI.SetAudioBusGain(row.name, gain);

				ImGui::TableSetColumnIndex(2);
				ImGui::Text("%.2f", row.duckingGain);

				ImGui::TableSetColumnIndex(3);
				ImGui::Text("%.2f", row.effectiveGain);

				ImGui::TableSetColumnIndex(4);
				ImGui::Text("%d", row.activeVoiceCount);

				ImGui::TableSetColumnIndex(5);
				bool muted = row.muted;
				if (ImGui::Checkbox("##mute", &muted))
					audioAPI.SetAudioBusMuted(row.name, muted);

				ImGui::TableSetColumnIndex(6);
				bool soloed = row.soloed;
				if (ImGui::Checkbox("##solo", &soloed))
					audioAPI.SetAudioBusSoloed(row.name, soloed);

				ImGui::PopID();
			}
			ImGui::EndTable();
		}


		ImGui::Spacing();
		ImGui::TextUnformatted(u8"压低规则");
		if (snapshot.duckingRules.empty())
		{
			ImGui::TextDisabled(u8"没有已注册的压低规则。");
		}
		else if (ImGui::BeginTable("AudioDuckingRuleDebugTable", 6, TableFlags,
			ImVec2(0.0f, TableHeight(snapshot.duckingRules.size()))))
		{
			SetupColumn(u8"触发总线", 7.0f);
			SetupColumn(u8"目标总线", 7.0f);
			SetupColumn(u8"增益", 9.0f);
			SetupColumn(u8"启动 (s)", 5.0f);
			SetupColumn(u8"释放 (s)", 5.0f);
			SetupColumn(u8"状态", 5.0f);
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableHeadersRow();

			for (const Vans::EditorAPI::AudioDuckingRuleDebugState& rule : snapshot.duckingRules)
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(rule.triggerBusName.c_str());
				ImGui::TableSetColumnIndex(1);
				ImGui::TextUnformatted(rule.targetBusName.c_str());
				ImGui::TableSetColumnIndex(2);
				ImGui::Text("%.2f", rule.targetGain);
				ImGui::TableSetColumnIndex(3);
				ImGui::Text("%.2f", rule.attackSeconds);
				ImGui::TableSetColumnIndex(4);
				ImGui::Text("%.2f", rule.releaseSeconds);
				ImGui::TableSetColumnIndex(5);
				ImGui::TextUnformatted(!rule.enabled ? u8"停用" : (rule.active ? u8"生效" : u8"待触发"));
			}
			ImGui::EndTable();
		}

	}

	void DrawSources(const AudioBusDebugSnapshot& snapshot)
	{
		static ImGuiTextFilter filter;
		DrawFilter(filter, "##AudioSourceFilter", u8"搜索对象、声源或总线…");
		std::vector<const AudioSourceDebugState*> rows;
		rows.reserve(snapshot.sources.size());
		for (const auto& source : snapshot.sources)
		{
			if (!filter.IsActive() || filter.PassFilter(
				(source.objectName + " " + source.sourceName + " " + source.busName).c_str()))
				rows.push_back(&source);
		}
		if (rows.empty())
		{
			ImGui::TextDisabled("%s", snapshot.sources.empty()
				? u8"场景没有音频声源。" : u8"没有匹配的声源。");
			return;
		}

		const float objectWidth = ObjectColumnWidth();
		if (!ImGui::BeginTable("AudioSourceDebugTable", 15, TableFlags, ImVec2(0.0f, TableHeight(rows.size()))))
			return;
		ImGui::TableSetupColumn(u8"对象", ImGuiTableColumnFlags_WidthFixed, objectWidth);
		SetupColumn(u8"声源", 11.0f);
		SetupColumn(u8"总线", 6.0f);
		SetupColumn(u8"状态", 5.0f);
		SetupColumn(u8"绑定", 6.0f);
		SetupColumn(u8"距离", 5.0f);
		SetupColumn(u8"音量", 4.0f);
		SetupColumn(u8"总线增益", 5.0f);
		SetupColumn(u8"混响发送", 5.0f);
		SetupColumn(u8"遮挡增益", 5.0f);
		SetupColumn(u8"高频增益", 5.0f);
		SetupColumn(u8"遮挡计时", 5.0f);
		SetupColumn(u8"材质 / 厚度", 9.0f);
		SetupColumn(u8"世界位置", 10.0f);
		SetupColumn(u8"标记", 8.0f);
		ImGui::TableSetupScrollFreeze(1, 1);
		ImGui::TableHeadersRow();

		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(rows.size()));
		while (clipper.Step())
		{
			for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
			{
				const auto& source = *rows[i];
				ImGui::TableNextRow();
				if (ImGui::TableNextColumn())
				{
					ImGui::TextUnformatted(source.objectName.c_str());
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
						ImGui::SetTooltip("%s", source.objectName.c_str());
				}
				if (ImGui::TableNextColumn())
				{
					ImGui::TextUnformatted(source.sourceName.c_str());
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
						ImGui::SetTooltip("%s", source.sourceName.c_str());
				}
				if (ImGui::TableNextColumn()) ImGui::TextUnformatted(source.busName.c_str());
				if (ImGui::TableNextColumn()) ImGui::TextUnformatted(
					source.playing ? u8"播放" : (source.paused ? u8"暂停" : u8"停止"));
				if (ImGui::TableNextColumn()) ImGui::TextUnformatted(source.bound ? source.voiceKind.c_str() : u8"未绑定");
				if (ImGui::TableNextColumn()) ImGui::Text("%.1f", source.listenerDistance);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", source.volume);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", source.effectiveBusGain);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", source.reverbSend);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", source.occlusionGain);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", source.occlusionHighFrequencyGain);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", source.occlusionQueryTimer);
				if (ImGui::TableNextColumn()) ImGui::Text("%s %.2f", source.occlusionMaterial.c_str(), source.occlusionMaterialThickness);
				if (ImGui::TableNextColumn()) DrawPosition(source.position);
				if (ImGui::TableNextColumn())
				{
					std::string flags;
					if (!source.objectActive) flags += u8"未激活 ";
					if (!source.componentEnabled) flags += u8"停用 ";
					if (source.virtualized) flags += u8"虚拟 ";
					if (!source.hardwareVoiceActive) flags += u8"无硬件声部 ";
					if (source.spatial) flags += "3D ";
					if (source.occlusionEnabled) flags += u8"遮挡检测 ";
					if (source.occlusionBlocked) flags += u8"被遮挡 ";
					if (source.dopplerEnabled) flags += u8"多普勒 ";
					ImGui::TextUnformatted(flags.empty() ? "-" : flags.c_str());
					if (!flags.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
						ImGui::SetTooltip("%s", flags.c_str());
				}
			}
		}
		ImGui::EndTable();
	}

	void DrawReverb(const AudioBusDebugSnapshot& snapshot)
	{
		ImGui::Text(u8"混响区域 %d  监听器范围内 %d", snapshot.reverbZoneCount, snapshot.affectingReverbZoneCount);
		static ImGuiTextFilter filter;
		DrawFilter(filter, "##AudioReverbFilter", u8"搜索对象、组件或预设…");
		std::vector<const AudioReverbZoneDebugState*> rows;
		rows.reserve(snapshot.reverbZones.size());
		for (const auto& zone : snapshot.reverbZones)
		{
			if (!filter.IsActive() || filter.PassFilter(
				(zone.objectName + " " + zone.componentType + " " + zone.preset).c_str()))
				rows.push_back(&zone);
		}
		if (rows.empty())
		{
			ImGui::TextDisabled("%s", snapshot.reverbZones.empty()
				? u8"场景没有混响区域。" : u8"没有匹配的混响区域。");
			return;
		}

		const float objectWidth = ObjectColumnWidth();
		if (!ImGui::BeginTable("AudioReverbZoneDebugTable", 10, TableFlags, ImVec2(0.0f, TableHeight(rows.size()))))
			return;
		ImGui::TableSetupColumn(u8"对象", ImGuiTableColumnFlags_WidthFixed, objectWidth);
		SetupColumn(u8"组件", 11.0f);
		SetupColumn(u8"形状", 4.0f);
		SetupColumn(u8"预设", 9.0f);
		SetupColumn(u8"优先级", 4.0f);
		SetupColumn(u8"混合系数", 5.0f);
		SetupColumn(u8"湿声增益", 5.0f);
		SetupColumn(u8"实际湿声", 5.0f);
		SetupColumn(u8"世界位置", 10.0f);
		SetupColumn(u8"状态", 5.0f);
		ImGui::TableSetupScrollFreeze(1, 1);
		ImGui::TableHeadersRow();

		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(rows.size()));
		while (clipper.Step())
		{
			for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
			{
				const auto& zone = *rows[i];
				ImGui::TableNextRow();
				if (ImGui::TableNextColumn())
				{
					ImGui::TextUnformatted(zone.objectName.c_str());
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
						ImGui::SetTooltip("%s", zone.objectName.c_str());
				}
				if (ImGui::TableNextColumn()) ImGui::TextUnformatted(zone.componentType.c_str());
				if (ImGui::TableNextColumn()) ImGui::TextUnformatted(zone.shape.c_str());
				if (ImGui::TableNextColumn()) ImGui::TextUnformatted(zone.preset.c_str());
				if (ImGui::TableNextColumn()) ImGui::Text("%d", zone.priority);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", zone.blend);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", zone.wetGain);
				if (ImGui::TableNextColumn()) ImGui::Text("%.2f", zone.effectiveWetGain);
				if (ImGui::TableNextColumn()) DrawPosition(zone.position);
				if (ImGui::TableNextColumn())
				{
					const char* state = !zone.enabled ? u8"停用" : (zone.selected ? u8"主预设" :
						(zone.affectsListener ? u8"范围内" : u8"范围外"));
					ImGui::TextUnformatted(state);
				}
			}
		}
		ImGui::EndTable();
	}
}

namespace VansGraphics
{
	void VansAudioDebugWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		Vans::EditorAPI::IAudioEditorAPI& audioAPI = editorAPI;
		if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::AudioDebug))
			return;

		VansEditorWidgets::PrepareCompanionWindow("Inspector");
		if (!ImGui::Begin("Audio Debug", VansEditorWindow::WindowOpenState(VansEditorWindowId::AudioDebug)))
		{
			ImGui::End();
			return;
		}

		const AudioBusDebugSnapshot snapshot = audioAPI.GetAudioBusDebugSnapshot();
		if (!snapshot.available)
		{
			ImGui::TextDisabled(u8"当前没有可诊断的场景。");
			ImGui::End();
			return;
		}

		if (ImGui::BeginTabBar("AudioDebugTabs"))
		{
			if (ImGui::BeginTabItem(u8"运行时"))
			{
				DrawRuntime(audioAPI, snapshot);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(u8"混音"))
			{
				DrawMixer(audioAPI, snapshot);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(u8"声源"))
			{
				DrawSources(snapshot);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(u8"混响"))
			{
				DrawReverb(snapshot);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		ImGui::End();
	}
}
