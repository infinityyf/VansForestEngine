#pragma once

#include <cstdint>

namespace Vans::EditorAPI
{
	using EditorTextureHandle = void*;
	using ViewportId = std::uint32_t;
	using RenderTextureId = std::uint64_t;

	constexpr ViewportId MainViewportId = 0;
}
