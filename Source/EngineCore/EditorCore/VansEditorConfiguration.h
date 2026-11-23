#pragma once

#include "VansEditorWindowCatalog.h"
#include "../PackagingCore/VansGamePackageBuilder.h"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace VansGraphics
{
struct VansEditorFontConfiguration
{
	float sizePixels = 0.0f;
	float headingSizePixels = 0.0f;
	float captionSizePixels = 0.0f;
	float monospaceSizePixels = 0.0f;
	std::vector<std::string> primaryCandidates;
	std::vector<std::string> emphasisCandidates;
	std::vector<std::string> monospaceCandidates;
	std::vector<std::string> fallbackCandidates;
};

struct VansEditorGraphLayoutConfiguration
{
	float leftRatio = 0.0f;
	float rightRatio = 0.0f;
	float resultsRatio = 0.0f;
	float outlineRatio = 0.0f;
};

struct VansEditorTerrainLayoutConfiguration
{
	float leftRatio = 0.0f;
	float rightRatio = 0.0f;
	float bottomRatio = 0.0f;
	float vegetationRatio = 0.0f;
};

struct VansEditorAnimationLayoutConfiguration
{
	float leftRatio = 0.0f;
	float rightRatio = 0.0f;
	float timelineRatio = 0.0f;
	float curveRatio = 0.0f;
	float trackTreeRatio = 0.0f;
	float resourcesRatio = 0.0f;
};

struct VansEditorStyleConfiguration
{
	float windowRounding = 0.0f;
	float childRounding = 0.0f;
	float frameRounding = 0.0f;
	float popupRounding = 0.0f;
	float scrollbarRounding = 0.0f;
	float grabRounding = 0.0f;
	float tabRounding = 0.0f;
	std::array<float, 2> windowPadding{};
	std::array<float, 2> framePadding{};
	std::array<float, 2> itemSpacing{};
	std::array<float, 2> itemInnerSpacing{};
	float indentSpacing = 0.0f;
	float scrollbarSize = 0.0f;
	float grabMinSize = 0.0f;
	float windowBorderSize = 0.0f;
	float childBorderSize = 0.0f;
	float frameBorderSize = 0.0f;
	float popupBorderSize = 0.0f;
	float tabBorderSize = 0.0f;
	std::array<float, 2> windowTitleAlign{};
	float rowHeight = 0.0f;
	float headerHeight = 0.0f;
	float toolbarHeight = 0.0f;
	float labelRatio = 0.0f;
	float labelMinimum = 0.0f;
	float labelMaximum = 0.0f;
	float stackedPropertyWidth = 0.0f;
	float dockLeftRatio = 0.0f;
	float dockRightRatio = 0.0f;
	float dockFolderRatio = 0.0f;
	float assetTileWidth = 0.0f;
	float assetTileHeight = 0.0f;
	float assetIconSize = 0.0f;
	float dockBottomRatio = 0.0f;
	VansEditorGraphLayoutConfiguration graphLayout;
	VansEditorTerrainLayoutConfiguration terrainLayout;
	VansEditorAnimationLayoutConfiguration animationLayout;
	std::array<float, 2> animationPreviewSize{};
	std::array<float, 2> documentWindowSize{};
	std::array<float, 2> documentMinimumSize{};
	std::array<float, 2> dialogWindowSize{};
	std::array<float, 2> dialogMinimumSize{};
	float bindingListWidth = 0.0f;
	float bindingColumnsMinimum = 0.0f;
	float startupContentWidth = 0.0f;
	float startupColumnsMinimum = 0.0f;
	float startupPanelHeight = 0.0f;
};

struct VansEditorToolbarConfiguration
{
	float buttonWidth = 0.0f;
	float buttonHeight = 0.0f;
	float buttonSpacing = 0.0f;
};

struct VansEditorConfiguration
{
	VansEditorFontConfiguration fonts;
	VansEditorStyleConfiguration style;
	VansEditorToolbarConfiguration toolbar;
	std::array<bool, static_cast<std::size_t>(VansEditorWindowId::Count)> windowDefaults{};
	Vans::VansGamePackagePlatform packagePlatform = Vans::VansGamePackagePlatform::Unknown;

	static std::filesystem::path ResolveBuiltInPath();
	static bool Decode(std::string_view bytes, VansEditorConfiguration& configuration, std::string& error);
	static bool Load(
		const std::filesystem::path& path,
		VansEditorConfiguration& configuration,
		std::string& error);
};
}
