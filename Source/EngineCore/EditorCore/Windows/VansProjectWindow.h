#pragma once
#include "VansBaseWindowComponent.h"
#include "../../EngineAPILayer/Public/AssetAuthoringDTOs.h"
#include "../../EngineAPILayer/Public/AssetCatalogDTOs.h"

#include <filesystem>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace Vans::EditorAPI
{
	class IAssetAuthoringEditorAPI;
	class IAssetEditorAPI;
}

namespace VansGraphics
{
	class VansProjectWindow : public VansBaseWindowComponent
	{
	public:
		void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&) override;
		void RequestAssetCreation(Vans::EditorAPI::ProjectAssetCreationKind kind);

	private:
		struct DirectoryView
		{
			std::shared_ptr<const Vans::EditorAPI::ProjectDirectorySnapshot> snapshot;
			std::vector<std::size_t> folders, files;
			std::uint64_t lastUsedFrame = 0;
		};
		struct AssetDrag
		{
			std::weak_ptr<const Vans::EditorAPI::ProjectDirectorySnapshot> page;
			std::filesystem::path path;
			std::size_t index = 0;
			std::uint32_t itemId = 0;
		};
		const DirectoryView& ReadDirectoryView(Vans::EditorAPI::IAssetEditorAPI& assetAPI,
			const std::filesystem::path& path);
		void DrawProjectContents(Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
			Vans::EditorAPI::IAssetEditorAPI& assetAPI);
		void ProcessAssetCreation(Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
			const Vans::EditorAPI::ProjectBrowserRootSnapshot& root);
		void DrawCreationPopup(Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
			Vans::EditorAPI::IAssetEditorAPI& assetAPI);
		std::filesystem::path ResolveAssetCreationDirectory(
			const Vans::EditorAPI::ProjectBrowserRootSnapshot& root) const;

		std::filesystem::path m_CurrentDirectory;
		std::string m_CachedRootPath;
		std::unordered_map<std::filesystem::path, DirectoryView> m_DirectoryViews;
		std::uint64_t m_DirectoryViewFrame = 0;
		std::optional<AssetDrag> m_AssetDrag;
		Vans::EditorAPI::ProjectAssetCreationKind m_PendingAssetCreation =
			Vans::EditorAPI::ProjectAssetCreationKind::Timeline;
		bool m_HasPendingAssetCreation = false;
		Vans::EditorAPI::ProjectAssetCreationKind m_DialogAssetKind =
			Vans::EditorAPI::ProjectAssetCreationKind::Timeline;
		std::filesystem::path m_CreationDirectory;
		std::string m_CreationStatus;
		char m_TimelineName[128] = "NewTimeline";
		std::vector<Vans::EditorAPI::AssetEntry> m_AnimationRigs;
		std::string m_SelectedRigGuid;
		bool m_OpenCreationPopup = false;
	};
}
