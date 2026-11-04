#include "VansSceneClothConfig.h"

#include "../AssetCore/VansAssetGuid.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string_view>

namespace Vans
{
namespace
{
using Value = VansSerializedValue;

bool Fail(const std::string& path, const char* reason, std::string& error)
{
    error = "Cloth/" + path + ": " + reason;
    return false;
}

bool Fields(const Value& value, const std::vector<std::string>& names,
    const std::string& path, std::string& error)
{
    if (value.kind != Value::Kind::Object || value.objectFields.size() != names.size())
        return Fail(path, "requires exactly the current fields", error);
    std::set<std::string> seen;
    for (const auto& field : value.objectFields)
        if (std::find(names.begin(), names.end(), field.first) == names.end() || !seen.insert(field.first).second)
            return Fail(path + "/" + field.first, "unknown or duplicate field", error);
    return true;
}

bool Number(const Value& value, float& out)
{
    if (value.kind != Value::Kind::Float && value.kind != Value::Kind::Int) return false;
    const double number = value.kind == Value::Kind::Float ? value.floatValue : double(value.intValue);
    if (!std::isfinite(number) || std::abs(number) > (std::numeric_limits<float>::max)()) return false;
    out = float(number);
    return true;
}

bool Index(const Value& value, std::uint32_t& out)
{
    if (value.kind != Value::Kind::Int || value.intValue < 0 || value.intValue > UINT32_MAX) return false;
    out = std::uint32_t(value.intValue);
    return true;
}

bool Guid(const Value& value, std::string& out)
{
    VansAssetGuid guid;
    if (value.kind != Value::Kind::String || !VansAssetGuid::TryParse(value.stringValue, guid) || !guid.IsValid()) return false;
    out = guid.ToString();
    return true;
}

Value ScalarSection(const VansSceneClothConfig& config, const char* section)
{
    Value result = Value::Object({});
    for (const auto& field : VansEngine::VansClothScalarFields())
        if (std::string_view(field.section) == section)
            result.objectFields.emplace_back(field.name, Value::Float(config.settings.*field.member));
    return result;
}
}

VansSerializedValue VansWriteClothData(const VansSceneClothConfig& config)
{
    std::vector<Value> groups, pins, spheres, capsules;
    for (const auto& group : config.weldGroups)
    {
        std::vector<Value> vertices;
        for (auto vertex : group) vertices.push_back(Value::Int(vertex));
        groups.push_back(Value::Array(std::move(vertices)));
    }
    for (const auto& pin : config.pins)
    {
        std::vector<Value> influences;
        for (const auto& influence : pin.influences)
            influences.push_back(Value::Object({{"boneGuid", Value::String(influence.boneGuid)},
                {"weight", Value::Float(influence.weight)}}));
        pins.push_back(Value::Object({{"id", Value::String(pin.id)}, {"vertex", Value::Int(pin.vertex)},
            {"influences", Value::Array(std::move(influences))}}));
    }
    for (const auto& sphere : config.spheres)
        spheres.push_back(Value::Object({{"id", Value::String(sphere.id)},
            {"entityGuid", Value::String(sphere.entityGuid)}, {"radius", Value::Float(sphere.radius)}}));
    for (const auto& capsule : config.capsules)
        capsules.push_back(Value::Object({{"sphereA", Value::String(capsule.sphereA)},
            {"sphereB", Value::String(capsule.sphereB)}}));
    Value source;
    if (config.animationSource)
        source = Value::Object({{"entityGuid", Value::String(config.animationSource->entityGuid)},
            {"componentGuid", Value::String(config.animationSource->componentGuid)}});
    Value collision = ScalarSection(config, "collision");
    Value simulationMesh;
    if(config.simulationMesh)
    {
        std::vector<Value> triangles,bindings;
        for(const auto vertex:config.simulationMesh->triangles)triangles.push_back(Value::Int(vertex));
        for(const auto& binding:config.simulationMesh->surfaceBindings)
            bindings.push_back(Value::Object({{"triangle",Value::Int(binding.triangle)},
                {"weights",Value::Array({Value::Float(binding.weights.x),Value::Float(binding.weights.y),Value::Float(binding.weights.z)})}}));
        simulationMesh=Value::Object({{"sourceBindingFingerprint",Value::String(config.simulationMesh->sourceBindingFingerprint)},
            {"triangles",Value::Array(std::move(triangles))},
            {"surfaceBindings",Value::Array(std::move(bindings))}});
    }
    collision.objectFields.emplace_back("spheres", Value::Array(std::move(spheres)));
    collision.objectFields.emplace_back("capsules", Value::Array(std::move(capsules)));
    return Value::Object({
        {"meshBinding", Value::Object({{"geometryFingerprint", Value::String(config.geometryFingerprint)},
            {"weldGroups", Value::Array(std::move(groups))}, {"pins", Value::Array(std::move(pins))},
            {"simulationMesh",std::move(simulationMesh)}})},
        {"attachment", Value::Object({{"animationSource", std::move(source)}})},
        {"simulation", ScalarSection(config, "simulation")}, {"collision", std::move(collision)},
        {"wind", ScalarSection(config, "wind")}, {"reset", ScalarSection(config, "reset")}
    });
}

void VansRemoveClothResponseFields(VansSerializedValue& data)
{
    for(const auto& field:VansEngine::VansClothScalarFields())
        if(auto* section=FindObjectField(data,field.section)) EraseSerializedObjectField(*section,field.name);
}

bool VansClothBindingsEqual(const VansSceneClothConfig& a,const VansSceneClothConfig& b)
{
    auto left=VansWriteClothData(a),right=VansWriteClothData(b);
    VansRemoveClothResponseFields(left);VansRemoveClothResponseFields(right);
    return SerializedValuesEqual(left,right);
}

VansSerializedValue VansDefaultClothData()
{
    return VansWriteClothData({});
}

bool VansReadClothData(const Value& data, VansSceneClothConfig& config, std::string& error)
{
    error.clear();
    if (!Fields(data, {"meshBinding", "attachment", "simulation", "collision", "wind", "reset"}, "data", error)) return false;
    VansSceneClothConfig next;
    for (const char* section : {"simulation", "collision", "wind", "reset"})
    {
        std::vector<std::string> names;
        for (const auto& field : VansEngine::VansClothScalarFields())
            if (std::string_view(field.section) == section) names.emplace_back(field.name);
        if (std::string_view(section) == "collision") { names.emplace_back("spheres"); names.emplace_back("capsules"); }
        const auto& object = *FindObjectField(data, section);
        if (!Fields(object, names, section, error)) return false;
        for (const auto& field : VansEngine::VansClothScalarFields())
            if (std::string_view(field.section) == section &&
                !Number(*FindObjectField(object, field.name), next.settings.*field.member))
                return Fail(std::string(section) + "/" + field.name, "requires a finite number", error);
    }
    if (!VansEngine::VansValidateClothSettings(next.settings, error)) return false;
    const auto& binding = *FindObjectField(data, "meshBinding");
    if (!Fields(binding, {"geometryFingerprint", "weldGroups", "pins", "simulationMesh"}, "meshBinding", error)) return false;
    const auto& fingerprint = *FindObjectField(binding, "geometryFingerprint");
    if (fingerprint.kind != Value::Kind::String || fingerprint.stringValue.size() != 16 ||
        fingerprint.stringValue.find_first_not_of("0123456789abcdef") != std::string::npos)
        return Fail("meshBinding/geometryFingerprint", "requires the selected mesh's 16-digit geometry fingerprint", error);
    next.geometryFingerprint = fingerprint.stringValue;
    const auto& simulation=*FindObjectField(binding,"simulationMesh");
    if(simulation.kind!=Value::Kind::Null)
    {
        if(!Fields(simulation,{"sourceBindingFingerprint","triangles","surfaceBindings"},"meshBinding/simulationMesh",error))return false;
        const auto& triangles=*FindObjectField(simulation,"triangles");
        const auto& bindings=*FindObjectField(simulation,"surfaceBindings");
        if(triangles.kind!=Value::Kind::Array || triangles.arrayItems.empty() || triangles.arrayItems.size()%3 ||
            bindings.kind!=Value::Kind::Array || bindings.arrayItems.empty())
            return Fail("meshBinding/simulationMesh","requires simulation triangles and baked surface bindings",error);
        auto& mesh=next.simulationMesh.emplace();
        const auto& sourceFingerprint=*FindObjectField(simulation,"sourceBindingFingerprint");
        if(sourceFingerprint.kind!=Value::Kind::String || sourceFingerprint.stringValue.size()!=16 ||
            sourceFingerprint.stringValue.find_first_not_of("0123456789abcdef")!=std::string::npos)
            return Fail("meshBinding/simulationMesh/sourceBindingFingerprint","requires the baked source binding fingerprint",error);
        mesh.sourceBindingFingerprint=sourceFingerprint.stringValue;
        for(const auto& value:triangles.arrayItems)
        {
            std::uint32_t vertex;
            if(!Index(value,vertex))return Fail("meshBinding/simulationMesh/triangles","requires vertex indices",error);
            mesh.triangles.push_back(vertex);
        }
        for(const auto& value:bindings.arrayItems)
        {
            if(!Fields(value,{"triangle","weights"},"meshBinding/simulationMesh/surfaceBindings",error))return false;
            auto& surface=mesh.surfaceBindings.emplace_back();
            const auto& weights=*FindObjectField(value,"weights");
            if(!Index(*FindObjectField(value,"triangle"),surface.triangle) || surface.triangle>=mesh.triangles.size()/3 ||
                weights.kind!=Value::Kind::Array || weights.arrayItems.size()!=3)
                return Fail("meshBinding/simulationMesh/surfaceBindings","invalid triangle or weight array",error);
            for(unsigned axis=0;axis<3;++axis)
                if(!Number(weights.arrayItems[axis],surface.weights[axis]) || surface.weights[axis]<0)
                    return Fail("meshBinding/simulationMesh/surfaceBindings","requires finite nonnegative weights",error);
            if(std::abs(surface.weights.x+surface.weights.y+surface.weights.z-1.f)>1.e-4f)
                return Fail("meshBinding/simulationMesh/surfaceBindings","weights must sum to one",error);
        }
    }
    const auto& groups = *FindObjectField(binding, "weldGroups");
    if (groups.kind != Value::Kind::Array) return Fail("meshBinding/weldGroups", "requires an array", error);
    std::set<std::uint32_t> weldedVertices;
    for (std::size_t i = 0; i < groups.arrayItems.size(); ++i)
    {
        const auto path = "meshBinding/weldGroups/" + std::to_string(i);
        const auto& group = groups.arrayItems[i];
        if (group.kind != Value::Kind::Array || group.arrayItems.size() < 2) return Fail(path, "requires at least two vertices", error);
        auto& indices = next.weldGroups.emplace_back();
        for (const auto& vertex : group.arrayItems)
        {
            std::uint32_t index;
            if (!Index(vertex, index) || !weldedVertices.insert(index).second)
                return Fail(path, "invalid or multiply welded vertex", error);
            indices.push_back(index);
        }
    }
    const auto& attachment = *FindObjectField(data, "attachment");
    if (!Fields(attachment, {"animationSource"}, "attachment", error)) return false;
    const auto& source = *FindObjectField(attachment, "animationSource");
    if (source.kind != Value::Kind::Null)
    {
        if (!Fields(source, {"entityGuid", "componentGuid"}, "attachment/animationSource", error)) return false;
        VansClothAnimationSource resolved;
        if (!Guid(*FindObjectField(source, "entityGuid"), resolved.entityGuid) ||
            !Guid(*FindObjectField(source, "componentGuid"), resolved.componentGuid))
            return Fail("attachment/animationSource", "requires stable entity and component GUIDs", error);
        next.animationSource = std::move(resolved);
    }
    const auto& pins = *FindObjectField(binding, "pins");
    if (pins.kind != Value::Kind::Array) return Fail("meshBinding/pins", "requires an array", error);
    std::set<std::string> pinIds;
    std::set<std::uint32_t> pinVertices;
    for (std::size_t i = 0; i < pins.arrayItems.size(); ++i)
    {
        const auto path = "meshBinding/pins/" + std::to_string(i);
        const auto& pin = pins.arrayItems[i];
        if (!Fields(pin, {"id", "vertex", "influences"}, path, error)) return false;
        VansClothPin resolved;
        if (!Guid(*FindObjectField(pin, "id"), resolved.id) || !pinIds.insert(resolved.id).second ||
            !Index(*FindObjectField(pin, "vertex"), resolved.vertex) || !pinVertices.insert(resolved.vertex).second)
            return Fail(path, "requires a unique pin GUID and vertex", error);
        const auto& influences = *FindObjectField(pin, "influences");
        if (influences.kind != Value::Kind::Array || influences.arrayItems.size() > 4 ||
            (next.animationSource.has_value() != !influences.arrayItems.empty()))
            return Fail(path + "/influences", "requires 1-4 bones for an animation source, or none for Transform binding", error);
        float sum = 0;
        std::set<std::string> bones;
        for (const auto& influence : influences.arrayItems)
        {
            if (!Fields(influence, {"boneGuid", "weight"}, path + "/influences", error)) return false;
            VansGraphics::VansClothBoneInfluence item;
            if (!Guid(*FindObjectField(influence, "boneGuid"), item.boneGuid) || !bones.insert(item.boneGuid).second ||
                !Number(*FindObjectField(influence, "weight"), item.weight) || item.weight <= 0 || item.weight > 1)
                return Fail(path + "/influences", "requires unique bone GUIDs and positive weights", error);
            sum += item.weight;
            resolved.influences.push_back(std::move(item));
        }
        if (!resolved.influences.empty() && std::abs(sum - 1.0f) > 1.0e-4f)
            return Fail(path + "/influences", "weights must sum to one", error);
        next.pins.push_back(std::move(resolved));
    }
    if (next.animationSource && next.pins.empty()) return Fail("meshBinding/pins", "bone attachment requires at least one pin", error);
    const auto& collision = *FindObjectField(data, "collision");
    const auto& spheres = *FindObjectField(collision, "spheres");
    const auto& capsules = *FindObjectField(collision, "capsules");
    if (spheres.kind != Value::Kind::Array || spheres.arrayItems.size() > 32 ||
        capsules.kind != Value::Kind::Array || capsules.arrayItems.size() > 32)
        return Fail("collision", "requires at most 32 spheres and 32 capsules", error);
    std::set<std::string> sphereIds;
    for (std::size_t i = 0; i < spheres.arrayItems.size(); ++i)
    {
        const auto path = "collision/spheres/" + std::to_string(i);
        const auto& sphere = spheres.arrayItems[i];
        if (!Fields(sphere, {"id", "entityGuid", "radius"}, path, error)) return false;
        VansClothCollisionSphere resolved;
        if (!Guid(*FindObjectField(sphere, "id"), resolved.id) || !sphereIds.insert(resolved.id).second ||
            !Guid(*FindObjectField(sphere, "entityGuid"), resolved.entityGuid) ||
            !Number(*FindObjectField(sphere, "radius"), resolved.radius) || resolved.radius <= 0)
            return Fail(path, "requires a unique sphere GUID, entity GUID and positive radius", error);
        next.spheres.push_back(std::move(resolved));
    }
    std::set<std::pair<std::string, std::string>> pairs;
    for (std::size_t i = 0; i < capsules.arrayItems.size(); ++i)
    {
        const auto path = "collision/capsules/" + std::to_string(i);
        const auto& capsule = capsules.arrayItems[i];
        if (!Fields(capsule, {"sphereA", "sphereB"}, path, error)) return false;
        VansClothCollisionCapsule resolved;
        if (!Guid(*FindObjectField(capsule, "sphereA"), resolved.sphereA) ||
            !Guid(*FindObjectField(capsule, "sphereB"), resolved.sphereB) || resolved.sphereA == resolved.sphereB ||
            !sphereIds.count(resolved.sphereA) || !sphereIds.count(resolved.sphereB) ||
            !pairs.emplace(std::min(resolved.sphereA, resolved.sphereB), std::max(resolved.sphereA, resolved.sphereB)).second)
            return Fail(path, "requires a unique pair of existing distinct spheres", error);
        next.capsules.push_back(std::move(resolved));
    }
    config = std::move(next);
    return true;
}
}
