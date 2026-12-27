#pragma once

#include <cstdint>
#include <string_view>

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

// The diagnostic grid and the full inspector must open on the same channel
// and transfer function. Manual inspector adjustments remain local to its view.
inline VansRenderTexturePreviewViewSpec VansDefaultTexturePreview(std::string_view key)
{
    VansRenderTexturePreviewViewSpec view;
    if (key.substr(0,3) != "pt.") return view;
    using Channel = VansRenderTexturePreviewChannel;
    if (key == "pt.normalDepth" || key == "pt.rrNormal") view.minimum = -1.f;
    else if (key == "pt.roughness") view.channel = Channel::A;
    else if (key == "pt.distance" || key == "pt.rrHit")
    {
        view.channel = key == "pt.distance" ? Channel::A : Channel::R;
        view.maximum = 50.f;
    }
    else if (key == "pt.motion") { view.minimum = -.02f; view.maximum = .02f; }
    else
    {
        view.gamma = 2.2f;
        // Invert the RELAX input scales in PTMaterialFactors for display.
        if (key == "pt.diffuse" || key == "pt.relaxDiffuse") view.exposure = 2.f;
        else if (key == "pt.specular" || key == "pt.relaxSpecular") view.exposure = 5.f;
    }
    return view;
}
}
