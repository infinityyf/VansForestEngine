#pragma once

#include <cstdint>

namespace VansGraphics
{
enum class VansRenderTextureDiagnosticGroup : std::uint32_t
{
    None = 0,
    GBuffer = 1u << 0,
    WaterGBuffer = 1u << 1,
    Water = 1u << 2,
    Spline = 1u << 3,
    RenderDebug = 1u << 4,
    Hair = 1u << 5,
    DirectionalShadow = 1u << 6,
};
enum class VansRenderTexturePreviewChannel : std::uint8_t {RGBA, R, G, B, A};
struct VansRenderTexturePreviewViewSpec
{
	std::uint32_t layer = 0, mipLevel = 0;
	VansRenderTexturePreviewChannel channel = VansRenderTexturePreviewChannel::RGBA;
	float minimum = 0.0f, maximum = 1.0f, exposure = 0.0f, gamma = 1.0f;
	bool previousFrame = false, opaque = true;
};
}
