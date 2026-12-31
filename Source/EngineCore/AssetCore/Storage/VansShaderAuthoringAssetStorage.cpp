#include "../Serialization/VansSerializedValueJsonAdapter.h"
#include <nlohmann/json.hpp>
#include <unordered_set>
#include "VansShaderAuthoringAssetStorage.h"

#include "VansFileStorage.h"

namespace Vans
{
// 包内只存编译后声明和绑定所需的事实，无源码、目录或条件编译入口。
std::string VansShaderAuthoringAssetStorage::EncodeLayout(const VansShaderAuthoringAsset& shader, bool forReload)
{
    using Json = nlohmann::ordered_json;
    Json root{{"version",2}, {"template",shader.surface}, {"coverage",shader.hasCoverage},
        {"standardCoverage",shader.standardCoverage}, {"voxel",shader.standardVoxelInputs}, {"fixed",shader.fixedSurface},
        {"fields",Json::array()}, {"programs",Json::array()}};
    const auto appendField = [&](const VansShaderField& field, bool active)
    {
        Json value{{"key",field.key},{"type",field.type},{"width",field.width},{"length",field.arraySize},
            {"line",forReload ? 0u : field.line},{"semantic",field.semantic},{"sampling",field.sampling},{"fallback",field.fallback},
            {"default",EncodeSerializedValueJson<Json>(field.defaultValue)},{"choices",field.choices},
            {"offset",field.offset},{"stride",field.stride}};
        if (field.minimum) value["min"] = *field.minimum;
        if (field.maximum) value["max"] = *field.maximum;
        value["active"] = active;
        root.at("fields").push_back(std::move(value));
    };
    for (const auto& field : shader.fields) appendField(field, true);
    for (const auto& field : shader.inactiveFields) appendField(field, false);
    for (const auto& program : shader.programs)
    {
        root.at("programs").push_back({{"use",program.usage},{"template",program.prototype},
            {"kind",program.kind},{"line",forReload ? 0u : program.line},{"instances",program.instanceLayout},
            {"outputs",program.outputs},{"blends",program.blends},{"push",program.pushBytes}});
        // 就地替换只允许入口实现变化。源文件和固定管线状态改变必须重新装配资源。
        if (forReload)
            root.at("programs").back()["source"] = Json::array({program.stages, program.cull, program.frontFace,
                program.depthTest, program.depthWrite});
    }
    const auto bytes = Json::to_cbor(root);
    return std::string(bytes.begin(), bytes.end());
}

bool VansShaderAuthoringAssetStorage::LoadLayout(const std::filesystem::path& path,
    VansShaderAuthoringAsset& shader, std::string& error)
{
    std::string bytes;
    if (!VansFileStorage::ReadAllBytes(path, bytes, error, 16u << 20)) return false;
    try
    {
        const auto root = nlohmann::ordered_json::from_cbor(bytes);
        if (root.at("version") != 2 || !root.at("fields").is_array() ||
            !root.at("programs").is_array() || root.at("programs").empty())
            throw std::runtime_error("Invalid compiled shader layout");
        VansShaderAuthoringAsset result;
        root.at("template").get_to(result.surface);
        root.at("coverage").get_to(result.hasCoverage);
        root.at("standardCoverage").get_to(result.standardCoverage);
        root.at("voxel").get_to(result.standardVoxelInputs);
        root.at("fixed").get_to(result.fixedSurface);
        std::unordered_set<std::string> keys;
        for (const auto& item : root.at("fields"))
        {
            const bool active = item.at("active").get<bool>();
            if (active && !result.inactiveFields.empty()) throw std::runtime_error("Misordered target layout");
            auto& field = (active ? result.fields : result.inactiveFields).emplace_back();
            item.at("key").get_to(field.key);
            item.at("line").get_to(field.line);
            item.at("type").get_to(field.type);
            item.at("width").get_to(field.width);
            item.at("length").get_to(field.arraySize);
            item.at("semantic").get_to(field.semantic);
            item.at("sampling").get_to(field.sampling);
            item.at("fallback").get_to(field.fallback);
            item.at("choices").get_to(field.choices);
            field.defaultValue = DecodeSerializedValueJson(item.at("default"));
            if (item.contains("min")) field.minimum = item.at("min").get<double>();
            if (item.contains("max")) field.maximum = item.at("max").get<double>();
            if (field.type < VansShaderFieldType::Bool || field.type > VansShaderFieldType::SkinProfile ||
                field.width < 1 || field.width > 4 || field.arraySize > 4096 || field.key.empty() ||
                !keys.insert(field.key).second) throw std::runtime_error("Invalid field " + field.key);
            if (!field.defaultValue.IsNull() && !field.Validate(field.defaultValue, error)) return false;
        }
        keys.clear();
        for (const auto& item : root.at("programs"))
        {
            auto& program = result.programs.emplace_back();
            item.at("use").get_to(program.usage);
            item.at("template").get_to(program.prototype);
            item.at("kind").get_to(program.kind);
            item.at("line").get_to(program.line);
            item.at("instances").get_to(program.instanceLayout);
            item.at("outputs").get_to(program.outputs);
            item.at("blends").get_to(program.blends);
            item.at("push").get_to(program.pushBytes);
            if (program.usage.empty() || !keys.insert(program.usage).second ||
                program.kind < VansShaderProgramKind::Graphics || program.kind > VansShaderProgramKind::RayTracing)
                throw std::runtime_error("Invalid program " + program.usage);
        }
        if (!result.BuildFieldLayout(error)) return false;
        for (std::size_t i = 0; i < result.fields.size(); ++i)
        {
            const auto& packed = root.at("fields").at(i);
            if (packed.at("offset") != result.fields[i].offset || packed.at("stride") != result.fields[i].stride)
                throw std::runtime_error("Field layout mismatch at " + result.fields[i].key);
        }
        shader = std::move(result);
        return true;
    }
    catch (const std::exception& e)
    {
        error = path.u8string() + ": " + e.what();
        return false;
    }
}

bool VansShaderAuthoringAssetStorage::Load(
    const std::filesystem::path& path,
    VansShaderAuthoringAsset& asset,
    std::string& error)
{
    std::string source;
    if (!VansFileStorage::ReadAllBytes(path, source, error, 4u << 20)) return false;
    if (ParseShaderSource(source, asset, error)) return true;
    error = path.u8string() + ": " + error;
    return false;
}
}
