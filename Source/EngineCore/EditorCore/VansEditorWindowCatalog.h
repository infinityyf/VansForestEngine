#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace VansGraphics
{
enum class VansEditorWindowId : std::uint8_t
{
	Light,
	Scriptor,
	Console,
	Profiler,
	ProjectSettings,
	UIEditor,
	AudioDebug,
	GAFDebugger,
	AIDebug,
	SkeletonDebug,
	MotionMatchingDebug,
	GBuffer,
	ShadowDebugger,
	WaterGBuffer,
	RenderDebug,
	ParticleDebug,
	HiZCull,
	HairDebug,
	Water,
	Weather,
	Terrain,
	Pcg,
	PostProcess,
	ReflectionProbe,
	GI,
	RenderTexturePreview,
	Count
};

enum class VansEditorWindowMenuGroup : std::uint8_t
{
	General,
	Animation,
	Rendering
};

struct VansEditorWindowDescriptor
{
	VansEditorWindowId id;
	std::string_view configurationKey;
	std::string_view menuLabel;
	std::string_view windowName;
	VansEditorWindowMenuGroup menuGroup;
};

class VansEditorWindowCatalog final
{
public:
	using OpenFlags = std::array<bool, static_cast<std::size_t>(VansEditorWindowId::Count)>;

	bool IsOpen(VansEditorWindowId id) const { return m_Open[ToIndex(id)]; }
	bool* OpenState(VansEditorWindowId id) { return &m_Open[ToIndex(id)]; }
	const OpenFlags& OpenWindows() const { return m_Open; }
	void OpenAndRequestFocus(VansEditorWindowId id)
	{
		m_Open[ToIndex(id)] = true;
		m_FocusRequested = id;
	}
	const char* TakeRequestedFocus()
	{
		if (!m_FocusRequested)
			return nullptr;
		const auto id = *m_FocusRequested;
		m_FocusRequested.reset();
		return Descriptors[ToIndex(id)].windowName.data();
	}
	void ApplyDefaults(const OpenFlags& defaults)
	{
		m_Open = defaults;
	}

	static constexpr const std::array<VansEditorWindowDescriptor, 26>& All()
	{
		return Descriptors;
	}

private:
	static constexpr std::size_t ToIndex(VansEditorWindowId id)
	{
		return static_cast<std::size_t>(id);
	}

	inline static constexpr std::array<VansEditorWindowDescriptor, 26> Descriptors{{
		{ VansEditorWindowId::Light, "Light", u8"灯光", "Light Info", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::Scriptor, "Scriptor", u8"脚本", "Scripts", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::Console, "Console", u8"控制台", "Console", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::Profiler, "Profiler", u8"Profiler", "Profiler", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::ProjectSettings, "ProjectSettings", u8"项目设置", "Project Settings", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::UIEditor, "UIEditor", u8"UI 资源与预览", "UI Editor", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::AudioDebug, "AudioDebug", u8"音频诊断", "Audio Debug", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::GAFDebugger, "GAFDebugger", u8"GAF 调试器", "GAF Debugger", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::AIDebug, "AIDebug", u8"AI 诊断", "AI Debug", VansEditorWindowMenuGroup::General },
		{ VansEditorWindowId::SkeletonDebug, "SkeletonDebug", u8"骨架诊断", "Skeleton Debug", VansEditorWindowMenuGroup::Animation },
		{ VansEditorWindowId::MotionMatchingDebug, "MotionMatchingDebug", u8"Motion Matching 诊断", "Motion Matching Debug", VansEditorWindowMenuGroup::Animation },
		{ VansEditorWindowId::GBuffer, "GBuffer", u8"GBuffer", "GBuffer Visualization", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::ShadowDebugger, "ShadowDebugger", u8"阴影诊断", "Shadow Debugger", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::WaterGBuffer, "WaterGBuffer", u8"水体 GBuffer", "Water GBuffer Visualization", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::RenderDebug, "RenderDebug", u8"渲染诊断", "Render Debug", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::ParticleDebug, "ParticleDebug", u8"粒子诊断", "Particle Debug", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::HiZCull, "HiZCull", u8"HiZ 遮挡剔除", "HiZ Occlusion Culling", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::HairDebug, "HairDebug", u8"毛发诊断", "Hair Debug", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::Water, "Water", u8"水体", "Water", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::Weather, "Weather", u8"天气", "Weather", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::Terrain, "Terrain", u8"地形", "Terrain", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::Pcg, "Pcg", u8"PCG", "PCG", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::PostProcess, "PostProcess", u8"后处理", "Post Process", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::ReflectionProbe, "ReflectionProbe", u8"反射探针", "Reflection Probe Inspector", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::GI, "GI", u8"GI", "GI Inspector", VansEditorWindowMenuGroup::Rendering },
		{ VansEditorWindowId::RenderTexturePreview, "RenderTexturePreview", u8"渲染纹理预览", "RenderTexture Preview", VansEditorWindowMenuGroup::Rendering }
	}};

	OpenFlags m_Open{};
	std::optional<VansEditorWindowId> m_FocusRequested;
};
}
