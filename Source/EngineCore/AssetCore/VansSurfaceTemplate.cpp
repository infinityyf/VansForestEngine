#include "VansSurfaceTemplate.h"
#include "VansShaderUsage.h"

namespace Vans
{
std::uint32_t VansShaderAuthoringAsset::FieldTableColumn() const
{
    if (surface == "Decal" || surface == "Glass") return 1;
    if (surface == "Hair") return 2;
    if (surface == "Grass" || surface == "SimpleColor") return 3;
    return 0;
}

// 低档复用普通延迟受光出口，按原档位约定从基础色 A 取遮罩。
// 只有能证明等价的专用表面才允许降档。作者 GUID、声明类型和覆盖记录不变。
bool CompileOrdinaryLighting(VansShaderAuthoringAsset& shader, std::string& error)
{
    const bool cloth = shader.surface == "Cloth";
    if (!shader.fixedSurface || (!cloth && shader.surface != "Skin" && shader.surface != "Subsurface"))
    {
        error = "No ordinary lighting output for " + shader.surface;
        return false;
    }
    VansShaderAuthoringAsset result;
    result.surface = "PBR";
    result.bodyLine = shader.bodyLine;
    for (auto field : shader.fields)
    {
        const auto& key = field.key;
        if (key == "BaseMap" || key == "NormalMap" || key == "RoughnessMap" || key == "AoMap" ||
            key == "roughness" || key == "ao" || key == "albedo" || key == "alphaMode" || key == "alphaCutoff")
        {
            if (key == "roughness") field.defaultValue = VansSerializedValue::Float(0.5);
            result.fields.push_back(std::move(field));
        }
        else result.inactiveFields.push_back(std::move(field));
    }
    const auto texture = [&](const char* key, const char* meaning, const char* sampling)
    {
        const auto* field = result.FindField(key);
        return field && field->IsTexture() && !field->arraySize && field->sampling == sampling &&
            field->semantic == meaning;
    };
    if (!texture("BaseMap", "basecolor", "color") || !texture("NormalMap", "normal", "normalTS") ||
        !texture("RoughnessMap", "roughness", "linear") ||
        (cloth && (!texture("AoMap", "ao", "linear") || !result.FindField("alphaMode") ||
            result.FindField("alphaMode")->choices != std::vector<std::string>{"opaque", "mask"})))
    {
        error = "Incompatible ordinary lighting inputs for " + shader.surface;
        return false;
    }
    if (cloth)
        result.body = "float Coverage(in CoverageInput i){if(alphaMode==0)return 1.0;"
            "return SampleBaseMap(i.uv).a-alphaCutoff;}\n";
    result.body += "void Surface(in SurfaceInput i, inout SurfaceData s){\n";
    result.body += cloth ? "s.baseColor=albedo*SampleBaseMap(i.uv).rgb;s.ao=ao*SampleAoMap(i.uv).r;\n" :
        "s.baseColor=SampleBaseMap(i.uv).rgb;\n";
    result.body += "s.normalTS=SampleNormalTS(NormalMap,i.uv);s.metallic=0.0;s.specular=0.5;\n";
    if (result.FindField("roughness")) result.body += "s.roughness=roughness*SampleRoughnessMap(i.uv).r;";
    else result.body += "s.roughness=0.5*SampleRoughnessMap(i.uv).r;";
    result.body += "}\n";
    if (!ExpandSurfaceTemplate(result, shader.programs.front().line, error) ||
        !result.BuildFieldLayout(error) || !ValidateSurfaceBody(result, error)) return false;
    result.fixedSurface = result.standardVoxelInputs = result.standardCoverage = true;
    shader = std::move(result);
    return true;
}

bool ExpandSurfaceTemplate(VansShaderAuthoringAsset& asset, std::uint32_t line, std::string& error)
{
    namespace Use = VansGraphics::VansPass;
    const auto add = [&](const char* usage, const char* prototype)
    {
        auto& entry = asset.programs.emplace_back();
        entry.usage = usage;
        entry.line = line;
        entry.prototype = prototype;
        if (asset.surface != "Grass" && asset.surface != "Cloth" && (entry.usage == Use::GBUFFER ||
            entry.usage == Use::SHADOW || entry.usage == Use::PUNCTUAL_SHADOW))
            entry.instanceLayout = "MeshInstance";
    };
    const auto shadows = [&](const char* cascade, const char* punctual)
    {
        add(Use::SHADOW, cascade);
        add(Use::PUNCTUAL_SHADOW, punctual);
    };
    const auto& surface = asset.surface;
    if (surface == "PBR")
    {
        add(Use::GBUFFER, "Lit");
        shadows("LitShadow", "LitPunctualShadow");
        add(Use::ROAD_DECAL_MODIFIER, "RoadDecal");
    }
    else if (surface == "Emissive") add(Use::GBUFFER, "Emissive");
    else if (surface == "PBREmissive" || surface == "Skin" || surface == "Subsurface")
    {
        add(Use::GBUFFER, surface.c_str());
        shadows("Shadow", "PunctualShadow");
    }
    else if (surface == "Cloth")
    {
        add(Use::GBUFFER, "Cloth");
        shadows("ClothShadow", "ClothPunctualShadow");
    }
    else if (surface == "Hair")
    {
        add(Use::HAIR_VISIBILITY, "HairVisibility");
        add(Use::TRANSPARENCY_CAPTURE, "HairCapture");
        add(Use::HAIR_QUERY_CAPTURE, "HairQueryCapture");
        add(Use::HAIR_LIGHTING, "HairLighting");
        shadows("HairShadow", "HairPunctualShadow");
    }
    else if (surface == "Grass") add(Use::GBUFFER, "GrassGBuffer");
    else if (surface == "Decal")
    {
        add(Use::DECAL_MODIFIER, "Decal");
        add(Use::SPLINE_DECAL_MODIFIER, "SplineDecal");
    }
    else if (surface == "Glass" || surface == "SimpleColor")
    {
        const bool glass = surface == "Glass";
        add(Use::FORWARD_TRANSPARENT, glass ? "TransmissionGlass" : "TransparentSimpleColor");
        add(Use::TRANSPARENCY_CAPTURE, glass ? "TransmissionGlassCapture" : "SimpleColorCapture");
    }
    else
    {
        error = "Shader line " + std::to_string(line) + ": unknown surface template " + surface;
        return false;
    }
    return true;
}
}
