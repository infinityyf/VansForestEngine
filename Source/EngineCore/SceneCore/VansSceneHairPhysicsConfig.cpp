#include "VansSceneHairPhysicsConfig.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <cmath>
#include <limits>
#include <set>

namespace Vans
{
namespace
{
using Value = VansSerializedValue;
bool Fields(const Value& value, std::initializer_list<const char*> names, std::string& error)
{
    if (value.kind != Value::Kind::Object || value.objectFields.size() != names.size())
    { error = "HairPhysics requires exactly its current data fields"; return false; }
    std::set<std::string> seen;
    for (const auto& field : value.objectFields)
    {
        bool known = false;
        for (const auto* name : names) known |= field.first == name;
        if (!known || !seen.insert(field.first).second)
        { error = "HairPhysics has an unknown or duplicate field: " + field.first; return false; }
    }
    return true;
}
bool Number(const Value& value, float& result)
{
    if (value.kind != Value::Kind::Float && value.kind != Value::Kind::Int) return false;
    const double number = value.kind == Value::Kind::Float ? value.floatValue : static_cast<double>(value.intValue);
    if (!std::isfinite(number) || std::abs(number) > (std::numeric_limits<float>::max)()) return false;
    result = static_cast<float>(number);
    return true;
}
bool Vector(const Value& value, glm::vec3& result)
{
    if (value.kind != Value::Kind::Array || value.arrayItems.size() != 3) return false;
    for (int i = 0; i < 3; ++i) if (!Number(value.arrayItems[i], result[i])) return false;
    return true;
}
Value Vector(const glm::vec3& value)
{ return Value::Array({Value::Float(value.x), Value::Float(value.y), Value::Float(value.z)}); }
}

VansSerializedValue VansWriteHairGuides(const std::vector<VansHairGuide>& guides)
{
    std::vector<Value> values;
    for (const auto& guide : guides)
    {
        std::vector<Value> points;
        for (const auto& point : guide.points) points.push_back(Vector(point));
        values.push_back(Value::Array(std::move(points)));
    }
    return Value::Array(std::move(values));
}

VansSerializedValue VansDefaultHairPhysicsData()
{
    const VansSceneHairPhysicsConfig c;
    const auto& s = c.simulation;
    return Value::Object({
        {"guideCount", Value::Int(c.guideCount)}, {"pointsPerGuide", Value::Int(c.pointsPerGuide)},
        {"rootAtMinimumV", Value::Bool(c.rootAtMinimumV)}, {"collideWithPhysics", Value::Bool(c.collideWithPhysics)},
        {"guides", Value::Array({})},
        {"attachments", Value::Array({})},
        {"simulation", Value::Object({
            {"fixedStep", Value::Float(s.fixedStep)}, {"maximumSteps", Value::Int(s.maximumSteps)},
            {"iterations", Value::Int(s.iterations)}, {"stretchCompliance", Value::Float(s.stretchCompliance)},
            {"bendCompliance", Value::Float(s.bendCompliance)}, {"shapeCompliance", Value::Float(s.shapeCompliance)},
            {"rootAttachmentFalloff", Value::Float(s.rootAttachmentFalloff)},
            {"damping", Value::Float(s.damping)}, {"airDrag", Value::Float(s.airDrag)},
            {"gravity", Vector(s.gravity)},
            {"particleRadius", Value::Float(s.particleRadius)}, {"friction", Value::Float(s.friction)},
            {"teleportDistance", Value::Float(s.teleportDistance)}
        })}
    });
}

VansSerializedValue VansWriteHairAttachments(const std::vector<VansHairAttachmentRegion>& regions)
{
    std::vector<Value> result;
    for (const auto& region : regions)
    {
        std::vector<Value> guides;
        for (const auto guide : region.guides) guides.push_back(Value::Int(guide));
        result.push_back(Value::Object({{"center", Vector(region.center)}, {"radius", Value::Float(region.radius)},
            {"falloff", Value::Float(region.falloff)}, {"cardAnchor", Vector(region.cardAnchor)},
            {"cardUV", Value::Array({Value::Float(region.cardUV.x), Value::Float(region.cardUV.y)})},
            {"guides", Value::Array(std::move(guides))}}));
    }
    return Value::Array(std::move(result));
}

bool VansReadHairPhysicsData(const VansSerializedValue& data, VansSceneHairPhysicsConfig& config, std::string& error)
{
    error.clear();
    if (!Fields(data, {"guideCount", "pointsPerGuide", "rootAtMinimumV", "collideWithPhysics", "guides", "attachments", "simulation"}, error)) return false;
    VansSceneHairPhysicsConfig next;
    const auto integer = [&](const Value& object, const char* name, std::uint32_t& result)
    {
        const auto* field = FindObjectField(object, name);
        if (!field || field->kind != Value::Kind::Int || field->intValue < 0 || field->intValue > UINT32_MAX)
        { error = std::string("HairPhysics requires an unsigned integer: ") + name; return false; }
        result = static_cast<std::uint32_t>(field->intValue); return true;
    };
    if (!integer(data, "guideCount", next.guideCount) || !integer(data, "pointsPerGuide", next.pointsPerGuide)) return false;
    if (next.guideCount < 1 || next.guideCount > 128 || next.pointsPerGuide < 3 || next.pointsPerGuide > 64 ||
        next.guideCount * (next.pointsPerGuide - 1) > 256)
    { error = "HairPhysics generation must fit the existing 256-matrix deformation palette (guideCount * (pointsPerGuide - 1))"; return false; }
    for (const auto& field : std::initializer_list<std::pair<const char*, bool*>>{
        {"rootAtMinimumV", &next.rootAtMinimumV}, {"collideWithPhysics", &next.collideWithPhysics}})
    {
        const auto* value = FindObjectField(data, field.first);
        if (!value || value->kind != Value::Kind::Bool)
        { error = std::string("HairPhysics requires a boolean: ") + field.first; return false; }
        *field.second = value->boolValue;
    }
    const auto& simulation = *FindObjectField(data, "simulation");
    if (!Fields(simulation, {"fixedStep", "maximumSteps", "iterations", "stretchCompliance", "bendCompliance", "shapeCompliance",
        "rootAttachmentFalloff", "damping", "airDrag", "gravity", "particleRadius", "friction", "teleportDistance"}, error)) return false;
    auto& s = next.simulation;
    if (!integer(simulation, "maximumSteps", s.maximumSteps) || !integer(simulation, "iterations", s.iterations)) return false;
    for (const auto& field : std::initializer_list<std::pair<const char*, float*>>{
        {"fixedStep", &s.fixedStep}, {"stretchCompliance", &s.stretchCompliance}, {"bendCompliance", &s.bendCompliance},
        {"shapeCompliance", &s.shapeCompliance}, {"rootAttachmentFalloff", &s.rootAttachmentFalloff},
        {"damping", &s.damping}, {"airDrag", &s.airDrag},
        {"particleRadius", &s.particleRadius}, {"friction", &s.friction}, {"teleportDistance", &s.teleportDistance}})
        if (!Number(*FindObjectField(simulation, field.first), *field.second))
        { error = std::string("HairPhysics requires a finite number: ") + field.first; return false; }
    if (!Vector(*FindObjectField(simulation, "gravity"), s.gravity))
    { error = "HairPhysics gravity requires three finite numbers"; return false; }
    if (!VansHairSimulation::Validate(s, error)) return false;
    const auto& attachments = *FindObjectField(data, "attachments");
    if (attachments.kind != Value::Kind::Array || attachments.arrayItems.size() > VansHairMaximumAttachmentRegions)
    { error = "HairPhysics attachments exceed the model-space region budget"; return false; }
    for (const auto& value : attachments.arrayItems)
    {
        if (!Fields(value, {"center", "radius", "falloff", "cardAnchor", "cardUV", "guides"}, error)) return false;
        VansHairAttachmentRegion region;
        if (!Vector(*FindObjectField(value, "center"), region.center) ||
            !Number(*FindObjectField(value, "radius"), region.radius) ||
            !Number(*FindObjectField(value, "falloff"), region.falloff) ||
            !Vector(*FindObjectField(value, "cardAnchor"), region.cardAnchor))
        { error = "HairPhysics attachment center, radius and falloff must be finite numbers"; return false; }
        const auto& uv = *FindObjectField(value, "cardUV");
        if (uv.kind != Value::Kind::Array || uv.arrayItems.size() != 2 ||
            !Number(uv.arrayItems[0], region.cardUV.x) || !Number(uv.arrayItems[1], region.cardUV.y))
        { error = "HairPhysics cardUV requires two finite coordinates"; return false; }
        const auto& references = *FindObjectField(value, "guides");
        if (references.kind != Value::Kind::Array || references.arrayItems.size() > 128)
        { error = "HairPhysics attachment guides must be a bounded index array"; return false; }
        for (const auto& reference : references.arrayItems)
        {
            if (reference.kind != Value::Kind::Int || reference.intValue < 0 || reference.intValue > UINT32_MAX)
            { error = "HairPhysics attachment guide references must be unsigned integers"; return false; }
            region.guides.push_back(static_cast<std::uint32_t>(reference.intValue));
        }
        next.attachments.push_back(region);
    }
    if (!ValidateHairAttachments(next.attachments, error)) return false;
    const auto& guides = *FindObjectField(data, "guides");
    if (guides.kind != Value::Kind::Array || guides.arrayItems.size() > 128)
    { error = "HairPhysics guides must be an array of at most 128 curves"; return false; }
    std::size_t segments = 0;
    for (const auto& value : guides.arrayItems)
    {
        if (value.kind != Value::Kind::Array || value.arrayItems.size() < 3 || value.arrayItems.size() > 64)
        { error = "HairPhysics guide must contain 3..64 positions"; return false; }
        VansHairGuide guide;
        for (const auto& point : value.arrayItems)
        {
            glm::vec3 position;
            if (!Vector(point, position)) { error = "HairPhysics guide position must contain three finite numbers"; return false; }
            guide.points.push_back(position);
        }
        segments += guide.points.size() - 1;
        next.guides.push_back(std::move(guide));
    }
    if (segments > 256) { error = "HairPhysics guides exceed the 256-matrix deformation palette"; return false; }
    if (!next.guides.empty())
    {
        VansHairSimulation validation;
        if (!validation.Initialize(next.guides, s, error, next.attachments)) return false;
    }
    config = std::move(next);
    return true;
}
}
