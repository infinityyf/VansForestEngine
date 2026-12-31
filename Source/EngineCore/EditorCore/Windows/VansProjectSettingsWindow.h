#pragma once
#include "../../RenderCore/VolumeCore/VansVolumeQuality.h"

#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/EngineDTOs.h"
#include "../../EngineAPILayer/Public/INavigationEditorAPI.h"
#include "../../PhysicsCore/VansPhysicsTiming.h"
#include <cstdint>

#include <cstddef>
#include <string>
#include <vector>
#include <array>

namespace Vans::EditorAPI { class IGAFEditorAPI; }

namespace VansGraphics
{
	struct VansEditorDebugViewState;
	class VansProjectSettingsWindow final : public VansBaseWindowComponent
	{
	public:
		explicit VansProjectSettingsWindow(VansEditorDebugViewState& debugViewState)
			: m_DebugViewState(debugViewState) {}
		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI) override;
		// 项目关闭时只丢弃窗口草稿；实际配置及保存仍由领域 API 持有。
		void ResetProjectDrafts();

	private:
		VansEditorDebugViewState& m_DebugViewState;
		std::string m_ProjectRoot;
		std::array<char, 260> m_DefaultScene{}, m_AssetsRoot{}, m_ArtifactRoot{};
		std::array<char, 260> m_RenderSettings{}, m_PhysicsSettings{}, m_CollisionLayers{};
		VansEngine::VansPhysicsTiming m_PhysicsTiming;
		Vans::EditorAPI::ProjectConfigEditResult m_LastEditResult;
		void ReloadGAF(Vans::EditorAPI::IGAFEditorAPI& editorAPI, const std::string& projectRoot);
		void SyncTemplateBuffer();
		void SelectTemplate(std::size_t index);
		void DrawGAFSettings(Vans::EditorAPI::IGAFEditorAPI& editorAPI);
		void DrawNavigationSettings(Vans::EditorAPI::INavigationEditorAPI& editorAPI);
		std::string m_NavigationProjectRoot;
		Vans::VansSerializedValue m_NavigationOriginal, m_NavigationDraft;
		Vans::EditorAPI::NavigationComponentValidation m_NavigationValidation;
		std::string m_NavigationApplyMessage;
		std::string m_NavigationPreviewMap,m_NavigationPreviewMessage;
        std::array<char,512> m_NavigationBakeOutput{};
        std::uint64_t m_NavigationBakePreviewId=0;
		bool m_NavigationInitialized=false;

		std::string m_GAFProjectRoot;
		Vans::EditorAPI::GAFProjectConfigurationSnapshot m_GAFConfiguration;
		Vans::EditorAPI::GAFProjectConfigurationResult m_GAFResult;
		std::size_t m_GAFTemplateIndex = 0;
		std::vector<char> m_GAFTemplateBuffer;
		bool m_UpscalerEditInitialized = false;
		bool m_UpscalerEditDirty = false;
		Vans::EditorAPI::UpscalerSettingsSnapshot m_UpscalerEdit;
		std::string m_UpscalerApplyMessage;
		bool m_UpscalerApplySucceeded = false;
		std::string m_CommandRecordingApplyMessage;
		bool m_CommandRecordingApplySucceeded = false;
        VansGraphics::VansSparseVolumeQuality m_VolumeEdit;
        std::string m_VolumeMessage;
		Vans::EditorAPI::TransparencySettingsSnapshot m_TransparencyEdit;
		std::string m_TransparencyProjectRoot, m_TransparencyApplyMessage;
		bool m_TransparencyEditInitialized = false, m_TransparencyApplySucceeded = false;
        VansPathTracingConfig m_PathTracingEdit;
        bool m_PathTracingEditInitialized = false;
        std::string m_PathTracingApplyMessage;
        std::string m_ProjectPassProjectRoot;
        std::vector<std::string> m_ProjectPassGuids;
        bool m_ProjectPassEditInitialized=false;
	};
}
