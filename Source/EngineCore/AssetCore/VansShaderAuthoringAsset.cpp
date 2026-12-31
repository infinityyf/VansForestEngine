#include "VansShaderAuthoringAsset.h"
#include "VansAssetReference.h"
#include "VansSurfaceTemplate.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <sstream>
#include <unordered_set>

namespace Vans
{
namespace
{
using Value = VansSerializedValue;
using FieldType = VansShaderFieldType;
using Tokens = std::vector<std::string>;

bool Identifier(const std::string& word)
{
    return !word.empty() && (std::isalpha(static_cast<unsigned char>(word.front())) || word.front() == '_') &&
        word.compare(0, 3, "gl_") != 0 && std::all_of(word.begin(), word.end(),
            [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

template<class T>
bool Number(const std::string& s, T& result)
{
    const auto parsed = std::from_chars(s.data(), s.data() + s.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == s.data() + s.size() && std::isfinite(result);
}

bool OneOf(const std::string& token, std::initializer_list<std::string_view> choices)
{
    return std::find(choices.begin(), choices.end(), token) != choices.end();
}

Tokens Split(const std::string& text, char delimiter)
{
    std::istringstream input(text);
    Tokens result;
    for (std::string word; std::getline(input, word, delimiter);)
        result.emplace_back(std::move(word));
    if (!text.empty() && text.back() == delimiter) result.emplace_back();
    return result;
}

bool Option(const std::string& token, std::string& key, std::string& arg)
{
    const auto open = token.find('(');
    if (!open || open == std::string::npos || token.back() != ')' || open + 2 >= token.size()) return false;
    key = token.substr(0, open);
    arg = token.substr(open + 1, token.size() - open - 2);
    return Identifier(key);
}

bool TypeInfo(const std::string& name, VansShaderField& field)
{
    static const struct { const char* name; FieldType type; unsigned width; } types[] = {
        {"bool", FieldType::Bool, 1}, {"int", FieldType::Int, 1}, {"float", FieldType::Float, 1},
        {"enum", FieldType::Enum, 1}, {"vec2", FieldType::Vec2, 2}, {"vec3", FieldType::Vec3, 3},
        {"vec4", FieldType::Vec4, 4}, {"color", FieldType::Color, 4}, {"color3", FieldType::Color, 3},
        {"hdr", FieldType::HDRColor, 4}, {"hdr3", FieldType::HDRColor, 3},
        {"texture2D", FieldType::Texture2D, 1}, {"skinProfile", FieldType::SkinProfile, 1}
    };
    for (const auto& info : types)
        if (info.name == name)
        {
            field.type = info.type;
            field.width = info.width;
            return true;
        }
    return false;
}

bool ReadDefault(const Tokens& words, VansShaderField& field)
{
    if (words.size() < 2 + field.width) return false;
    const auto& first = words[2];
    auto& value = field.defaultValue;
    if (field.IsTexture())
    {
        if (!OneOf(first, {"color", "linear", "normalTS", "normalOS", "normalCoverage", "mask", "flow", "height"}))
            return false;
        field.sampling = first;
    }
    else if (field.type == FieldType::SkinProfile)
        return first == "optional";
    else if (field.type == FieldType::Bool)
    {
        if (!OneOf(first, {"true", "false"})) return false;
        value = Value::Bool(first == "true");
    }
    else if (field.type == FieldType::Enum) value = Value::String(first);
    else if (field.type == FieldType::Int)
    {
        int integer;
        if (!Number(first, integer)) return false;
        value = Value::Int(integer);
    }
    else
    {
        std::vector<Value> values;
        for (unsigned i = 0; i < field.width; ++i)
        {
            double x;
            if (!Number(words[i + 2], x)) return false;
            values.push_back(Value::Float(x));
        }
        value = field.width == 1 ? values.front() : Value::Array(std::move(values));
    }
    return true;
}

bool ReadOption(VansShaderField& field, const std::string& key, const std::string& arg)
{
    if (key == "semantic" && Identifier(arg)) field.semantic = arg;
    else if (key == "label" || key == "group")
    {
        auto& target = key == "group" ? field.group : field.label;
        target = arg.size() >= 2 && arg.front() == '"' && arg.back() == '"' ? arg.substr(1, arg.size()-2) : arg;
        return !target.empty();
    }
    else if (key == "array" && field.IsTexture())
        return Number(arg, field.arraySize) && field.arraySize > 0 && field.arraySize <= 4096;
    else if (key == "default" && field.IsTexture())
    {
        if (OneOf(arg, {"white","black","flatNormal","required","none"})) field.fallback = arg;
        else
        {
            VansAssetGuid guid;
            if (!VansAssetGuid::TryParse(arg, guid)) return false;
            field.defaultValue = Value::Object({{"guid", Value::String(guid.ToString())}});
        }
    }
    else if (key == "values" && field.type == FieldType::Enum)
    {
        field.choices = Split(arg, ',');
        std::unordered_set<std::string> seen;
        for (const auto& choice : field.choices)
            if (!Identifier(choice) || !seen.insert(choice).second) return false;
    }
    else if (key == "range" && !field.IsTexture() && field.type != FieldType::Bool &&
        field.type != FieldType::Enum && field.type != FieldType::SkinProfile)
    {
        const auto values = Split(arg, ',');
        double lo, hi;
        if (values.size() != 2 || !Number(values[0], lo) || !Number(values[1], hi) || lo > hi) return false;
        field.minimum = lo;
        field.maximum = hi;
    }
    else return false;
    return true;
}

// 只识别声明区的指令。GLSL 正文连同行号交由编译器处理。
struct ShaderReader
{
    VansShaderAuthoringAsset asset;
    std::uint32_t line = 0;
    std::string message;
    std::unordered_set<std::string> state;
    bool blockComment = false;

    bool Fail(const std::string& reason)
    {
        message = "Shader line " + std::to_string(line) + ": " + reason;
        return false;
    }

    bool Field(const Tokens& words, VansShaderField field)
    {
        if (words.size() < 3 || !Identifier(words[1])) return Fail("expected field key and default");
        field.line = line;
        field.label = field.key = words[1];
        if (asset.FindField(field.key)) return Fail("duplicate field " + field.key);
        if (!ReadDefault(words, field)) return Fail("invalid " + words[0] + " default for " + field.key);
        std::unordered_set<std::string> options;
        for (std::size_t i = 2 + field.width; i < words.size(); ++i)
        {
            std::string key, arg;
            if (!Option(words[i], key, arg) || !options.insert(key).second || !ReadOption(field, key, arg))
                return Fail("invalid or repeated " + words[i] + " for " + field.key);
        }
        if (field.IsTexture() && field.fallback.empty() && field.defaultValue.IsNull())
            return Fail("texture " + field.key + " needs default(...) or default(required)");
        if (!field.defaultValue.IsNull())
        {
            if (field.arraySize) field.defaultValue = Value::Array(std::vector<Value>(field.arraySize, field.defaultValue));
            if (!field.Validate(field.defaultValue, message)) return false;
        }
        asset.fields.push_back(std::move(field));
        return true;
    }

    bool Declaration(const Tokens& words)
    {
        if (words.size() < 2) return Fail("incomplete forest declaration");
        const auto& key = words[0];
        const auto& arg = words[1];
        VansShaderField field;
        if (TypeInfo(key, field)) return Field(words, std::move(field));
        if (key == "surface")
        {
            if (words.size() != 2 || !asset.surface.empty() || !asset.programs.empty())
                return Fail("expected a single surface template");
            asset.surface = arg;
            return ExpandSurfaceTemplate(asset, line, message);
        }
        if (!asset.surface.empty()) return Fail("surface cannot override template state or stages: " + key);
        if (OneOf(key, {"kernel", "pass", "rayTracing"}))
        {
            if (!Identifier(arg) || asset.FindProgram(arg)) return Fail("invalid or repeated entry " + arg);
            VansShaderProgram entry;
            entry.line = line;
            entry.usage = arg;
            if (key == "kernel")
            {
                if (words.size() != 3 || words[2] != "main") return Fail("expected kernel <name> main");
                entry.kind = VansShaderProgramKind::Compute;
            }
            else
            {
                if (words.size() != 2) return Fail("unexpected entry attributes");
                if (key == "rayTracing") entry.kind = VansShaderProgramKind::RayTracing;
                else if (!OneOf(arg, {"SurfaceStamp", "ParticleForward", "ParticleCapture", "ParticlePT",
                    "Scene", "Fullscreen", "Transparent", "TransparencyCapture"}))
                    return Fail("unknown drawing usage " + arg);
            }
            if (!asset.programs.empty() && asset.programs.front().kind != entry.kind)
                return Fail("incompatible program categories");
            asset.programs.push_back(std::move(entry));
            state.clear();
            return true;
        }
        if (asset.programs.empty()) return Fail("expected surface, pass or kernel before " + key);
        auto& program = asset.programs.back();
        if (!state.insert(key).second) return Fail("repeated " + key + " in " + program.usage);
        if (OneOf(key, {"vertex","fragment","geometry","compute",
            "rayGen","closestHit","anyHit","intersection","miss"}))
        {
            if (words.size() != 3 || words[2] != "main" || arg.size() < 3 || arg.front() != '"' || arg.back() != '"')
                return Fail("expected quoted stage path and main");
            const auto kind = key == "compute" ? VansShaderProgramKind::Compute :
                OneOf(key, {"rayGen","closestHit","anyHit","intersection","miss"}) ?
                VansShaderProgramKind::RayTracing : VansShaderProgramKind::Graphics;
            if (program.kind != kind) return Fail("stage " + key + " conflicts with " + program.usage);
            const auto file = arg.substr(1, arg.size() - 2);
            if (file[0] == '/' || file.find_first_of(":\\\"") != std::string::npos)
                return Fail("expected relative source path");
            program.stages.emplace(key, file);
            return true;
        }
        if (words.size() == 2 && key == "pushBytes" && Number(arg, program.pushBytes) && program.pushBytes % 4 == 0)
            return true;
        if (program.kind != VansShaderProgramKind::Graphics) return Fail("unknown program declaration " + key);
        if (key == "depth" && words.size() == 3 && OneOf(arg, {"test(on)", "test(off)"}) &&
            OneOf(words[2], {"write(on)", "write(off)"}))
        {
            program.depthTest = arg == "test(on)";
            program.depthWrite = words[2] == "write(on)";
        }
        else if (key == "outputs")
        {
            if (words.size() == 2 && arg == "none") return true;
            for (std::size_t i=1; i<words.size(); ++i)
            {
                std::string output, blend;
                if (!Option(words[i], output, blend) || !OneOf(blend, {"opaque","alpha","add","max"}) ||
                    std::find(program.outputs.begin(), program.outputs.end(), output) != program.outputs.end())
                    return Fail("invalid output " + words[i]);
                program.outputs.push_back(output);
                program.blends.push_back(blend);
            }
        }
        else if (words.size() == 2 && key == "instances" && arg == "StampInstance") program.instanceLayout = arg;
        else if (words.size() == 2 && key == "cull" && OneOf(arg, {"back","front","none"})) program.cull = arg;
        else if (words.size() == 2 && key == "frontFace" && OneOf(arg, {"clockwise","counterClockwise"})) program.frontFace = arg;
        else return Fail("invalid declaration " + key);
        return true;
    }

    // 屏蔽注释时保留字符位置。声明与 GLSL 不能共享一行。
    bool LexLine(std::string& text)
    {
        bool quoted = false;
        for (std::size_t i=0; i<text.size(); ++i)
        {
            if (blockComment)
            {
                if (text.compare(i, 2, "*/") == 0)
                {
                    text[i++] = ' ';
                    blockComment = false;
                }
                text[i] = ' ';
            }
            else if (text[i] == '"') quoted = !quoted;
            else if (!quoted && text.compare(i, 2, "//") == 0) { text.resize(i); break; }
            else if (!quoted && text.compare(i, 2, "/*") == 0)
            {
                text[i++] = ' ';
                text[i] = ' ';
                blockComment = true;
            }
        }
        return !quoted || Fail("unterminated quote");
    }

    bool Parse(std::string_view source)
    {
        if (source.substr(0, 3) == "\xef\xbb\xbf") source.remove_prefix(3);
        if (source.size() > (4u << 20) || source.find('\0') != std::string_view::npos)
            return Fail("invalid source size or embedded NUL");
        std::istringstream input{std::string(source)};
        for (std::string text; std::getline(input, text);)
        {
            ++line;
            if (!LexLine(text)) return false;
            std::istringstream statement(text);
            std::string first, second;
            if (!(statement >> first))
            {
                if (asset.bodyLine) asset.body += '\n';
                continue;
            }
            if (first == "#pragma" && statement >> second && second == "forest")
            {
                if (asset.bodyLine) return Fail("declaration after GLSL or conditional directive");
                Tokens tokens;
                for (std::string word; statement >> word;)
                {
                    if (std::count(word.begin(), word.end(), '"') == 1)
                    {
                        std::string rest;
                        while (statement >> rest)
                        {
                            word += ' ' + rest;
                            if (rest.find('"') != std::string::npos) break;
                        }
                    }
                    tokens.push_back(std::move(word));
                }
                if (!Declaration(tokens)) return false;
            }
            else
            {
                if (asset.programs.empty()) return Fail("expected #pragma forest declaration before GLSL");
                if (!asset.bodyLine) asset.bodyLine = line;
                asset.body += text;
                asset.body += '\n';
            }
        }
        if (blockComment) return Fail("unterminated comment");
        if (asset.programs.empty()) return Fail("missing program declaration");
        if (!asset.surface.empty())
        {
            if (asset.body.empty()) return Fail("expected Surface function");
            return ValidateSurfaceBody(asset, message);
        }
        for (const auto& program : asset.programs)
        {
            line = program.line;
            const auto has = [&](const char* stage) { return program.stages.count(stage) != 0; };
            if (program.kind == VansShaderProgramKind::Compute)
            {
                if (!asset.fields.empty()) return Fail("declare kernel resources in GLSL");
                if (program.stages.empty() == asset.body.empty() || (!asset.body.empty() && asset.programs.size() != 1))
                    return Fail("expected one inline kernel or an explicit compute file per kernel");
                continue;
            }
            if (!asset.body.empty()) return Fail("explicit programs require stage files");
            if (program.kind == VansShaderProgramKind::RayTracing)
            {
                if (!has("rayGen") || !has("miss") || !has("closestHit")) return Fail("incomplete ray tracing program");
                continue;
            }
            if (!has("vertex") || !has("fragment"))
                return Fail("incomplete graphics stages for " + program.usage);
            if ((program.usage == "SurfaceStamp") != (program.instanceLayout == "StampInstance"))
                return Fail("stamp input layout and usage mismatch");
            if (program.usage == "SurfaceStamp" &&
                (program.depthTest || program.depthWrite || program.cull != "none" || program.pushBytes ||
                program.outputs != Tokens{"albedo", "normal", "height"} || program.blends != Tokens{"alpha", "alpha", "max"}))
                return Fail("SurfaceStamp requires albedo(alpha) normal(alpha) height(max), depth and cull off, no push constants");
        }
        return true;
    }
};
}

bool ParseShaderSource(std::string_view source, VansShaderAuthoringAsset& asset, std::string& error)
{
    ShaderReader reader;
    if (!reader.Parse(source))
    {
        error = std::move(reader.message);
        return false;
    }
    if (!reader.asset.BuildFieldLayout(error)) return false;
    asset = std::move(reader.asset);
    error.clear();
    return true;
}

bool ReadShaderAuthoringAsset(const VansSerializedValue& root, VansShaderAuthoringAsset& asset, std::string& error)
{
    if (root.kind != VansSerializedValue::Kind::String)
    {
        error = "Expected .vshader source text";
        return false;
    }
    return ParseShaderSource(root.stringValue, asset, error);
}
}
