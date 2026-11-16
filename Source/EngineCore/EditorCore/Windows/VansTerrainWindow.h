#pragma once
#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/ITerrainEditorAPI.h"

#include <array>
#include <cstdint>
#include <string>

namespace Vans::EditorAPI { class IRenderEditorAPI; struct RenderTexturePreviewViewSpec; }

namespace VansGraphics
{
    class VansTerrainWindow : public VansBaseWindowComponent
    {
    private:
		enum class BrushMode
		{
			None,
			Sculpt,
			Paint
		};

        void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
		void DrawRvtDiagnostics(Vans::EditorAPI::IRenderEditorAPI& renderAPI,
			const Vans::EditorAPI::TerrainRvtDiagnosticsSnapshot& diagnostics);
		void DrawRvtFeedback(Vans::EditorAPI::IRenderEditorAPI& renderAPI, unsigned mipCount);
		void DrawRvtBaseGallery(Vans::EditorAPI::IRenderEditorAPI& renderAPI, const char* key,
			const Vans::EditorAPI::RenderTexturePreviewViewSpec& view, unsigned capacity);
		void ReleaseRvtPreview(Vans::EditorAPI::IRenderEditorAPI& renderAPI);
		void ReleaseRvtPhysicalPreview(Vans::EditorAPI::IRenderEditorAPI& renderAPI);
		void ReleaseRvtBaseGallery(Vans::EditorAPI::IRenderEditorAPI& renderAPI);
		static constexpr int RvtBaseTilesPerGroup = 16;

		Vans::EditorAPI::TerrainSettingsSnapshot m_SettingsDraft;
		Vans::VansTerrainInteraction m_InteractionDraft;
		bool m_InteractionDraftDirty = false;
		std::string m_SettingsAssetGuid;
		std::string m_BrushStateAssetGuid;
		std::string m_StatusMessage;
		BrushMode m_ActiveBrushMode = BrushMode::None;
		Vans::EditorAPI::TerrainBrushTool m_LastSculptTool =
			Vans::EditorAPI::TerrainBrushTool::Raise;
		Vans::EditorAPI::TerrainBrushTool m_LastPaintTool =
			Vans::EditorAPI::TerrainBrushTool::PaintLayer;
		bool m_HasSettingsDraft = false;
		std::uint64_t m_RvtGeneration = 0;
		std::uint64_t m_RvtPreviewRegistration = 0;
		std::uint64_t m_RvtFeedbackRegistration = 0;
		std::array<std::uint64_t, RvtBaseTilesPerGroup> m_RvtBaseGalleryRegistrations{};
		int m_RvtPhysicalSlot = -1;
		int m_RvtPcgPreviewChannel = 0;
		int m_RvtBasePreviewChannel = 0;
		int m_RvtBaseGalleryGroup = 0;
		bool m_RvtInspectDecals = false;
		bool m_RvtShowFeedback = false;
		bool m_RvtShowBaseGallery = false;
    };
}
