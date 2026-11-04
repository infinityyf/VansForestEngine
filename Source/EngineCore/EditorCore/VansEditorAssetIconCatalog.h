#pragma once
#include "../EngineAPILayer/Public/AssetTypes.h"
#include "imgui.h"
#include <string_view>

namespace VansGraphics
{
class VansEditorAssetIconCatalog final
{
public:
	static Vans::EditorAPI::AssetType TypeForDisplayName(std::string_view name);
	static void Draw(Vans::EditorAPI::AssetType type, const ImVec2& origin, float size);
	static bool Tile(const char* id, const char* name, const char* extension,
		Vans::EditorAPI::AssetType type, bool selected);
};
}
