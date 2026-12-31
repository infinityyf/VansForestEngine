#pragma once
#include "VansShaderAuthoringAsset.h"

namespace Vans
{
// 视图根据可用环境资源选择的内部实现，不是作者要填写的独立用途。
struct VansShaderViewVariant { const char* usage; const char* prototype; };
inline constexpr VansShaderViewVariant HairViewVariants[] = {
    {"hairQueryCaptureSky", "HairQueryCaptureSky"}, {"hairLightingSky", "HairLightingSky"},
    {"hairLightingMedia", "HairLightingMedia"}, {"hairLightingMediaSky", "HairLightingMediaSky"}
};
inline bool SurfaceHasCullVariant(std::string_view prototype)
{
    return prototype == "Lit" || prototype == "LitPunctualShadow" ||
        prototype == "TransmissionGlass" || prototype == "TransmissionGlassCapture" ||
        prototype == "PBREmissive" || prototype == "PunctualShadow";
}

inline constexpr const char* OrdinaryLightingTarget = "FOREST_TARGET_ORDINARY_LIGHTING";
bool CompileOrdinaryLighting(VansShaderAuthoringAsset& shader, std::string& error);
bool ExpandSurfaceStage(const VansShaderAuthoringAsset& asset, std::string& source, std::string& error);
bool ValidateSurfaceBody(VansShaderAuthoringAsset& asset, std::string& error);
bool ExpandSurfaceTemplate(VansShaderAuthoringAsset& asset, std::uint32_t line, std::string& error);
}
