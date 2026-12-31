#include "../../VansSurfaceTemplate.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_set>

namespace Vans
{
namespace
{
using Type = VansShaderFieldType;

bool Identifier(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string ReadWord(std::uint32_t offset)
{
    return "forestFields.words[forestBase+" + std::to_string(offset) + "u]";
}

std::string ReadField(const VansShaderAuthoringAsset& shader, const VansShaderField& field)
{
    if (field.IsTexture()) return std::to_string(shader.parameterWords + field.offset) + "u";
    const auto word = ReadWord(field.offset);
    if (field.type == Type::Bool) return "(" + word + "!=0u)";
    if (field.type == Type::Int || field.type == Type::Enum) return "int(" + word + ")";
    if (field.width == 1) return "uintBitsToFloat(" + word + ")";
    std::string result = "vec" + std::to_string(field.width) + "(";
    for (std::uint32_t lane = 0; lane < field.width; ++lane)
        result += (lane ? "," : "") + std::string("uintBitsToFloat(") + ReadWord(field.offset + lane) + ")";
    return result + ")";
}

// 只替换独立的字段标识符，保留 s.roughness、向量分量、局部变量名和行号。
bool SurfaceBody(const VansShaderAuthoringAsset& shader, std::string& result, bool& coverage, std::string& error)
{
    static const std::unordered_set<std::string_view> forbidden = {
        "main", "layout", "discard", "buffer", "uniform", "shared", "subroutine", "attribute", "varying",
        "sampler2D", "samplerCube", "texture", "textureLod", "textureGrad", "texelFetch", "nonuniformEXT",
        "imageLoad", "imageStore", "atomicAdd", "barrier", "vansDrawDataPayload", "globalPBRTextures",
        "materialDataBuffer", "customMaterialDataBuffer"
    };
    const auto& body = shader.body;
    bool surface = false;
    char previous = 0;
    auto line = shader.bodyLine;
    for (std::size_t pos = 0; pos < body.size(); )
    {
        const char c = body[pos];
        if (c == '\n') ++line;
        if (!Identifier(c) && c != '#')
        {
            if (!std::isspace(static_cast<unsigned char>(c))) previous = c;
            result += c;
            ++pos;
            continue;
        }
        const auto first = pos++;
        while (pos < body.size() && Identifier(body[pos])) ++pos;
        const auto key = std::string_view(body).substr(first, pos - first);
        if (c == '#' || forbidden.count(key) || key.substr(0, 3) == "gl_" ||
            key.substr(0, 6) == "forest" || key.substr(0, 4) == "Vans")
        {
            error = "Shader line " + std::to_string(line) + ": unsupported surface access " + std::string(key);
            return false;
        }
        surface |= key == "Surface";
        coverage |= key == "Coverage";
        const auto* field = previous == '.' ? nullptr : shader.FindField(key);
        if (field && field->type != Type::SkinProfile)
        {
            result += ReadField(shader, *field);
            if (field->IsTexture() && field->arraySize)
            {
                const auto begin = body.find_first_not_of(" \t", pos);
                const auto end = begin == std::string::npos ? begin : body.find(']', begin);
                if (end == std::string::npos || body[begin] != '[')
                { error = "Expected an array index for " + field->key; return false; }
                const auto index = body.substr(begin + 1, end - begin - 1);
                const auto* selector = shader.FindField(index);
                if (!selector && (index.empty() || index.find_first_not_of("0123456789") != std::string::npos))
                { error = "Expected an integer index or declared integer field for " + field->key; return false; }
                if (selector && selector->type != Type::Int)
                { error = "Expected integer field for " + field->key; return false; }
                result = result.substr(0, result.size() - ReadField(shader, *field).size()) + "(" +
                    ReadField(shader, *field) + "+uint(clamp(" + (selector ? ReadField(shader, *selector) : index) +
                    ",0," + std::to_string(field->arraySize - 1) + ")))";
                pos = end + 1;
            }
        }
        else result.append(key);
        previous = c;
    }
    if (!surface) { error = "Shader requires void Surface(in SurfaceInput, inout SurfaceData)"; return false; }
    if (coverage && shader.surface != "PBR")
    { error = "This template owns its coverage calculation"; return false; }
    return true;
}
}

bool ValidateSurfaceBody(VansShaderAuthoringAsset& shader, std::string& error)
{
    std::string body;
    bool coverage = false;
    if (!SurfaceBody(shader, body, coverage, error)) return false;
    shader.hasCoverage = coverage;

    // 固定求交或离线采样只接受已验证的计算。自定义算式不阻止普通光栅绘制。
    const auto texture = [&](const char* name, const char* semantic, const char* sampling) {
        const auto* field = shader.FindField(name);
        return field && field->IsTexture() && !field->arraySize && field->semantic == semantic &&
            field->sampling == sampling;
    };
    const auto scalar = [&](const char* name, Type type) {
        const auto* field = shader.FindField(name);
        return field && field->type == type;
    };
    std::string code;
    for (const unsigned char c : shader.body)
        if (!std::isspace(c)) code += c;
    const auto consume = [&](std::string_view prefix) {
        if (code.compare(0, prefix.size(), prefix)) return false;
        code.erase(0, prefix.size());
        return true;
    };
    const bool lit = shader.surface == "PBR";
    const bool mixed = shader.surface == "PBREmissive";
    const bool base = texture("BaseMap", "basecolor", "color");
    shader.standardCoverage = !coverage && !shader.FindField("alphaTest");
    if (lit && coverage)
        shader.standardCoverage = base && scalar("alphaTest", Type::Bool) && scalar("alphaCutoff", Type::Float) &&
            consume("floatCoverage(inCoverageInputi){if(!alphaTest)return1.0;returnSampleBaseMap(i.uv).a-alphaCutoff;}");
    if (!consume("voidSurface(inSurfaceInputi,inoutSurfaceDatas){")) return true;
    if (lit || mixed)
    {
        if (!texture("MetalMap", "metallic", "linear") || !consume("vec4metal=SampleMetalMap(i.uv);")) return true;
        if (!base || !scalar("albedo", Type::Color) || shader.FindField("albedo")->width != 3 ||
            !consume("s.baseColor=albedo*SampleBaseMap(i.uv).rgb;")) return true;
        if (!texture("NormalMap", "normal", "normalTS") || !texture("RoughnessMap", "roughness", "linear") ||
            !scalar("metallicGreenIsSpecular", Type::Bool) || !scalar("specular", Type::Float) ||
            !scalar("roughness", Type::Float) || !scalar("metallic", Type::Float) || !scalar("ao", Type::Float) ||
            !consume("s.normalTS=SampleNormalTS(NormalMap,i.uv);s.metallic=metallic*metal.r;"
                     "s.specular=clamp(specular*(metallicGreenIsSpecular?metal.g:1.0),0.0,1.0);"
                     "s.roughness=roughness*SampleRoughnessMap(i.uv).r;")) return true;
        if (lit)
            shader.fixedSurface = shader.standardCoverage && texture("AoMap", "ao", "linear") &&
                code == "s.ao=ao*SampleAoMap(i.uv).r;}";
        else
            shader.fixedSurface = texture("EmissionMap","emissive","color") && scalar("emissive_intensity",Type::Float) &&
                code == "s.ao=ao;s.emission=SampleEmissionMap(i.uv).rgb;s.emissionStrength=emissive_intensity;}";
        // 体素输入只依赖固定覆盖、底色、金属度和粗糙度。不从字段名猜测自定义表面。
        shader.standardVoxelInputs = lit && shader.standardCoverage &&
            (shader.fixedSurface || code == "s.ao=ao;}" || code == "s.ao=1.0;}" || code == "}");
    }
    else if (shader.surface == "Emissive")
        shader.fixedSurface = texture("EmissionMap", "emissive", "color") && scalar("emissive_intensity", Type::Float) &&
            scalar("emissive_color",Type::HDRColor) && code == "s.emission=emissive_color*SampleEmissionMap(i.uv).rgb;"
            "s.emissionStrength=emissive_intensity;s.normalTS=SampleNormalTS(EmissionMap,i.uv);}";
    else if (shader.surface == "SimpleColor")
        shader.fixedSurface = texture("Diffuse", "diffuse", "color") &&
            code == "vec4texel=SampleDiffuse(i.uv);s.baseColor=texel.rgb;s.opacity*=texel.a;}";
    else if (shader.surface == "Skin" || shader.surface == "Grass")
        shader.fixedSurface = code == "s.roughness=clamp(s.roughness,0.045,1.0);}";
    else if (shader.surface == "Subsurface")
        shader.fixedSurface = code == "s.roughness=max(s.roughness,0.045);}";
    else if (shader.surface == "Hair")
        shader.fixedSurface = scalar("longitudinalRoughness", Type::Float) &&
            code == "s.roughness=clamp(s.roughness*longitudinalRoughness,0.035,1.0);}";
    else if (shader.surface == "Cloth")
        shader.fixedSurface = code == "s.ao=clamp(s.ao,0.0,1.0);}";
    else if (shader.surface == "Glass")
        shader.fixedSurface = scalar("albedo", Type::Color) && scalar("alphaCoverage", Type::Float) &&
            code == "s.baseColor*=max(albedo,vec3(0.0));s.opacity*=clamp(alphaCoverage,0.0,1.0);}";
    else if (shader.surface == "Decal")
        shader.fixedSurface = code == "s.baseColor=clamp(s.baseColor,0.0,1.0);}";
    return true;
}

bool ExpandSurfaceStage(const VansShaderAuthoringAsset& shader, std::string& source, std::string& error)
{
    constexpr std::string_view marker = "// @ForestSurface";
    const auto pos = source.find(marker);
    if (pos == std::string::npos) return true;
    bool coverage = false;
    std::string body;
    if (!SurfaceBody(shader, body, coverage, error)) return false;
    std::ostringstream code;
    code << R"glsl(
layout(set=0, binding=31, std430) readonly buffer ForestFieldBuffer { uint words[]; } forestFields;
uint forestBase;
void ForestSelect(int index) { forestBase = forestFields.words[4u * uint(index) + )glsl"
        << shader.FieldTableColumn() << "u]; }\n";
    code << R"glsl(
struct CoverageInput { vec2 uv; };
struct SurfaceInput { vec2 uv; vec3 worldPosition; };
struct SurfaceData {
    vec3 baseColor;
    vec3 normalTS;
    float metallic;
    float roughness;
    float specular;
    float ao;
    vec3 emission;
    float opacity;
    float emissionStrength;
};
SurfaceData ForestDefaults() {
    return SurfaceData(vec3(1), vec3(0,0,1), 0.0, 0.5, 0.5, 1.0, vec3(0), 1.0, 1.0);
}
)glsl";
    if (shader.textureCount && body.find("Sample") != std::string::npos)
    {
        if (shader.surface == "SimpleColor") code << "#define FOREST_UNBIASED\n";
        code << R"glsl(
#ifndef FOREST_TEXTURE_TABLE
layout(set=0, binding=50) uniform sampler2D forestTextures[];
#else
#define forestTextures globalPBRTextures
#endif
vec4 ForestSample(uint offset, vec2 uv) {
    uint index = forestFields.words[forestBase + offset];
    if (index == 0xffffffffu) return vec4(1.0);
#if defined(FOREST_SHADOW) || defined(FOREST_UNBIASED)
    return texture(forestTextures[nonuniformEXT(index)], uv);
#else
    return texture(forestTextures[nonuniformEXT(index)], uv, MaterialMipBias);
#endif
}
vec3 SampleNormalTS(uint offset, vec2 uv) {
    return VansDecodeTangentNormal(ForestSample(offset, uv).rgb);
}
vec4 SampleColor(uint offset, vec2 uv) { return ForestSample(offset, uv); }
vec4 SampleLinear(uint offset, vec2 uv) { return ForestSample(offset, uv); }
)glsl";
        for (const auto& field : shader.fields)
            if (field.IsTexture() && !field.arraySize)
                code << "vec4 Sample" << field.key << "(vec2 uv){ return ForestSample("
                    << ReadField(shader, field) << ",uv); }\n";
    }
    code << "const bool ForestMixedEmission = " << (shader.surface == "PBREmissive" ? "true" : "false") << ";\n";
    const auto* clip = shader.FindField("alphaTest");
    const auto* mask = shader.surface == "PBR" && !shader.inactiveFields.empty() ? shader.FindField("alphaMode") : nullptr;
    code << "bool ForestAlphaTest(){return " << (clip && clip->type == Type::Bool ? ReadField(shader,*clip) :
        mask ? ReadField(shader,*mask) + "!=0" : "false") << ";}\n";
    if (!coverage) code << "float Coverage(in CoverageInput i){return 1.0;}\n";
    code << "#line " << shader.bodyLine << " 1\n" << body << "\n#line "
        << 2 + std::count(source.begin(), source.begin() + pos, '\n') << " 0\n";
    if (shader.surface != "PBR" && shader.surface != "Emissive" && shader.surface != "PBREmissive")
        code << R"glsl(
SurfaceData ForestSurface(int index, vec2 uv, vec3 world, vec3 color, float roughness, float opacity, float ao)
{
    ForestSelect(index);
    SurfaceData s = ForestDefaults();
    s.baseColor = color;
    s.roughness = roughness;
    s.opacity = opacity;
    s.ao = ao;
    Surface(SurfaceInput(uv, world), s);
    return s;
}
)glsl";
    source.replace(pos, marker.size(), code.str());
    return true;
}
}
