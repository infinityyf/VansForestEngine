#pragma once

#include "../Public/EngineDTOs.h"

namespace VansGraphics { class VansVKImage; }

namespace Vans::Editor
{
	class VansEditorTextureBridge
	{
	public:
		static EditorAPI::EditorTextureHandle RegisterTexture(
			VansGraphics::VansVKImage& image, void* sampler, void* imageView,
			int imageLayout, std::uint32_t mipLevel);
		static void RemoveTexture(EditorAPI::EditorTextureHandle texture);
	};
}
