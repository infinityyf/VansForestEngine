#include "VansSceneCrowdConfig.h"

#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../AssetCore/VansAssetReference.h"
#include "../AssetCore/VansModelLod.h"
#include "../AnimationCore/VansCrowdLocomotion.h"

#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace Vans
{
namespace
{
bool ReadFloat(const VansSerializedValue* value, float& output)
{
    if (!value)
        return false;
    output = static_cast<float>(ReadSerializedNumber(*value,
        std::numeric_limits<double>::quiet_NaN()));
    return std::isfinite(output);
}

template <std::size_t N>
bool ReadVector(const VansSerializedValue& value, std::array<float, N>& output)
{
    if (value.kind != VansSerializedValue::Kind::Array || value.arrayItems.size() != N)
        return false;
    for (std::size_t i = 0; i < N; ++i)
        if (!ReadFloat(&value.arrayItems[i], output[i]))
            return false;
    return true;
}
bool ReadRepresentation(const VansSerializedValue& data, VansSceneCrowdConfig::Representation& candidate)
{
    const auto* model = FindObjectField(data, "model");
    if (!model || !TryReadAssetGuidReference(*model, candidate.model) ||
        FindObjectField(data, "idleClip") || FindObjectField(data, "walkClip") ||
        FindObjectField(data, "walkCycleMeters"))
        return false;
    const auto* animations = FindObjectField(data, "animations");
    if (!animations || animations->kind != VansSerializedValue::Kind::Array ||
        animations->arrayItems.empty() ||
        animations->arrayItems.size() > VansGraphics::MaximumCrowdAnimationCount)
        return false;
    std::unordered_set<std::string> animationIds;
    for (const auto& value : animations->arrayItems)
    {
        auto& animation = candidate.animations.emplace_back();
        animation.id = ReadSerializedStringField(value, "id");
        const auto* clip = FindObjectField(value, "clip");
        const auto* loop = FindObjectField(value, "loop");
        if (animation.id.empty() || animation.id.size() > 64 || !animationIds.insert(animation.id).second ||
            !clip || !TryReadAssetGuidReference(*clip, animation.clip) ||
            !loop || loop->kind != VansSerializedValue::Kind::Bool)
            return false;
        animation.loop = loop->boolValue;
        if (const auto* cycle = FindObjectField(value, "cycleMeters"))
            if (!ReadFloat(cycle, animation.cycleMeters) || animation.cycleMeters <= 0.0f || !animation.loop)
                return false;
        if (const auto* motion = FindObjectField(value, "motionBound"))
        {
            if (motion->kind != VansSerializedValue::Kind::Bool)
                return false;
            animation.motionBound = motion->boolValue;
        }
    }
    const auto* locomotion = FindObjectField(data, "locomotion");
    if (!locomotion || locomotion->kind != VansSerializedValue::Kind::Object)
        return false;
    candidate.idleAnimation = ReadSerializedStringField(*locomotion, "idle");
    candidate.walkAnimation = ReadSerializedStringField(*locomotion, "walk");
    if (const auto* run = FindObjectField(*locomotion, "run"))
    {
        if (run->kind != VansSerializedValue::Kind::String || run->stringValue.empty())
            return false;
        candidate.runAnimation = run->stringValue;
    }
    const auto findAnimation = [&](const std::string& id) -> const VansSceneCrowdConfig::Animation*
    {
        for (const auto& animation : candidate.animations)
            if (animation.id == id)
                return &animation;
        return nullptr;
    };
    const auto* idle = findAnimation(candidate.idleAnimation);
    const auto* walk = findAnimation(candidate.walkAnimation);
    if (!idle || !walk || idle == walk || !idle->loop || idle->cycleMeters > 0.0f ||
        !walk->loop || walk->cycleMeters <= 0.0f)
        return false;
    if (!candidate.runAnimation.empty())
    {
        const auto* run = findAnimation(candidate.runAnimation);
        if (!run || run == idle || run == walk || !run->loop || run->cycleMeters <= 0.0f)
            return false;
    }
    if (const auto* threshold = FindObjectField(*locomotion, "runThresholdMetersPerSecond"))
        if (candidate.runAnimation.empty() || !ReadFloat(threshold, candidate.runThresholdMetersPerSecond) ||
            candidate.runThresholdMetersPerSecond <= 0.05f)
            return false;
    if (const auto* scale = FindObjectField(data, "scale"))
        if (!ReadFloat(scale, candidate.scale) || candidate.scale <= 0.0f)
            return false;
    if (const auto* orientation = FindObjectField(data, "modelOrientation"))
    {
        std::array<float, 4> xyzw{};
        if (!ReadVector(*orientation, xyzw))
            return false;
        const glm::quat rotation{xyzw[3], xyzw[0], xyzw[1], xyzw[2]};
        const float length = glm::length(rotation);
        if (!std::isfinite(length) || length < 1e-4f)
            return false;
        candidate.modelOrientation = rotation / length;
    }
    if (const auto* levels = FindObjectField(data, "lods"))
    {
        if (levels->kind != VansSerializedValue::Kind::Array || levels->arrayItems.size()>MaximumModelLodLevelCount)
            return false;
        float previousDistance=0.f;
        for (const auto& level:levels->arrayItems)
        {
            auto& lod=candidate.lods.emplace_back();
            if (!ReadFloat(FindObjectField(level,"minDistanceMeters"),lod.minDistanceMeters) ||
                lod.minDistanceMeters<=previousDistance)
                return false;
            previousDistance=lod.minDistanceMeters;
            const auto* models=FindObjectField(level,"models");
            if (!models || models->kind!=VansSerializedValue::Kind::Array || models->arrayItems.empty())
                return false;
            if (const auto* slots = FindObjectField(level, "materialSlots"))
            {
                if (slots->kind != VansSerializedValue::Kind::Array || slots->arrayItems.empty())
                    return false;
                for (const auto& slot : slots->arrayItems)
                {
                    if (slot.kind != VansSerializedValue::Kind::Int || slot.intValue < 0 ||
                        slot.intValue > std::numeric_limits<std::uint32_t>::max())
                        return false;
                    lod.materialSlots.push_back(static_cast<std::uint32_t>(slot.intValue));
                }
            }
            for (const auto& model:models->arrayItems)
                if (!TryReadAssetGuidReference(model,lod.models.emplace_back()))
                    return false;
        }
    }
    if (const auto* weight = FindObjectField(data, "weight"))
        if (!ReadFloat(weight, candidate.weight) || candidate.weight <= 0.f)
            return false;
    const auto* sets = FindObjectField(data, "materialSets");
    if (!sets || sets->kind != VansSerializedValue::Kind::Array ||
        sets->arrayItems.empty() || sets->arrayItems.size() > 32)
        return false;
    for (const auto& set : sets->arrayItems)
    {
        if (set.kind != VansSerializedValue::Kind::Array || set.arrayItems.empty())
            return false;
        auto& materials = candidate.materialSets.emplace_back();
        for (const auto& value : set.arrayItems)
            if (!TryReadAssetGuidReference(value, materials.emplace_back()))
                return false;
        if (materials.size() != candidate.materialSets.front().size())
            return false;
    }
    return true;
}
}

bool ReadSceneCrowdConfig(const VansSerializedValue& settings,
    std::optional<VansSceneCrowdConfig>& output, std::string& error)
{
    output.reset();
    const auto* data = FindObjectField(settings, "crowd");
    if (!data)
        return true;
    const auto fail = [&](const std::string& field)
    {
        error = "Invalid scene settings.crowd." + field;
        return false;
    };
    VansSceneCrowdConfig candidate;
    if (const auto* limit = FindObjectField(*data, "independentLimit"))
    {
        if (limit->kind!=VansSerializedValue::Kind::Int || limit->intValue<0 ||
            limit->intValue>std::numeric_limits<std::uint32_t>::max())
            return fail("independentLimit");
        candidate.independentLimit=static_cast<std::uint32_t>(limit->intValue);
    }
    if (const auto* distance = FindObjectField(*data, "maxActiveDistanceMeters"))
        if (!ReadFloat(distance, candidate.maxActiveDistanceMeters) ||
            candidate.maxActiveDistanceMeters <= 0.0f ||
            !std::isfinite(candidate.maxActiveDistanceMeters * candidate.maxActiveDistanceMeters))
            return fail("maxActiveDistanceMeters");
    for (const char* field : {"model", "material", "idleClip", "walkClip", "scale", "modelOrientation",
        "lods", "weight", "walkCycleMeters", "materialSets"})
        if (FindObjectField(*data, field))
            return fail(field);

    const auto* types = FindObjectField(*data, "representations");
    if (!types || types->kind != VansSerializedValue::Kind::Array ||
        types->arrayItems.empty() || types->arrayItems.size() > 32)
        return fail("representations");
    std::unordered_set<std::string> ids;
    for (const auto& value : types->arrayItems)
    {
        auto& representation = candidate.representations.emplace_back();
        representation.id = ReadSerializedStringField(value, "id");
        if (representation.id.empty() || !ids.insert(representation.id).second)
            return fail("representations.id");
        if (!ReadRepresentation(value, representation))
            return fail("representations." + representation.id);
    }
    const auto* routes = FindObjectField(*data, "routes");
    if (!routes || routes->kind != VansSerializedValue::Kind::Array || routes->arrayItems.empty())
        return fail("routes");
    const auto* spawns = FindObjectField(*data, "spawns");
    if (spawns && (spawns->kind != VansSerializedValue::Kind::Array ||
        spawns->arrayItems.empty() || spawns->arrayItems.size() > MaximumCrowdResidents))
        return fail("spawns");
    if (const auto* mode = FindObjectField(*data, "initialMotion"))
    {
        if (mode->kind != VansSerializedValue::Kind::String ||
            (mode->stringValue != "hold" && mode->stringValue != "roam"))
            return fail("initialMotion");
        candidate.initialMotion = mode->stringValue == "hold"
            ? VansCrowdInitialMotion::Hold : VansCrowdInitialMotion::Roam;
    }
    std::unordered_map<std::string, std::uint32_t> routeIds;
    for (const auto& value : routes->arrayItems)
    {
        VansCrowdRoute route;
        const auto* count = FindObjectField(value, "count");
        const auto* points = FindObjectField(value, "points");
        if (const auto* closed = FindObjectField(value, "closed"))
        {
            if (closed->kind != VansSerializedValue::Kind::Bool) return fail("routes.closed");
            route.closed = closed->boolValue;
        }
        if (const auto* direction = FindObjectField(value, "directionMode"))
        {
            if (direction->kind != VansSerializedValue::Kind::String ||
                (direction->stringValue != "forward" && direction->stringValue != "both"))
                return fail("routes.directionMode");
            route.bidirectional = direction->stringValue == "both";
        }
        if ((!count && !spawns) || (count && (count->kind != VansSerializedValue::Kind::Int ||
            count->intValue < 0 || count->intValue > std::numeric_limits<std::uint32_t>::max())) ||
            !points || points->kind != VansSerializedValue::Kind::Array ||
            points->arrayItems.size() < (route.closed ? 3u : 2u))
            return fail("routes");
        if (count) route.count = static_cast<std::uint32_t>(count->intValue);
        if (spawns)
        {
            const auto* name = FindObjectField(value, "name");
            if (!name || name->kind != VansSerializedValue::Kind::String || name->stringValue.empty() ||
                !routeIds.emplace(name->stringValue, static_cast<std::uint32_t>(candidate.routes.size())).second)
                return fail("routes.name");
            if (route.count != 0) return fail("spawns.uniformConflict");
        }
        if (const auto* weight = FindObjectField(value, "junctionWeight"))
        {
            if (weight->kind != VansSerializedValue::Kind::Int || weight->intValue < 1 ||
                weight->intValue > std::numeric_limits<std::uint16_t>::max())
                return fail("routes.junctionWeight");
            route.junctionWeight = static_cast<std::uint16_t>(weight->intValue);
        }
        if (const auto* width = FindObjectField(value, "halfWidth"))
            if (!ReadFloat(width, route.halfWidth) || route.halfWidth <= 0.0f)
                return fail("routes.halfWidth");
        for (const auto& point : points->arrayItems)
        {
            std::array<float, 3> xyz{};
            if (!ReadVector(point, xyz))
                return fail("routes.points");
            route.points.emplace_back(xyz[0], xyz[1], xyz[2]);
        }
        if (const auto* junctions = FindObjectField(value, "junctionPoints"))
        {
            if (junctions->kind != VansSerializedValue::Kind::Array)
                return fail("routes.junctionPoints");
            for (const auto& point : junctions->arrayItems)
            {
                if (point.kind != VansSerializedValue::Kind::Int || point.intValue < 0 ||
                    static_cast<std::uint64_t>(point.intValue) >= route.points.size())
                    return fail("routes.junctionPoints");
                route.junctionPoints.push_back(static_cast<std::uint32_t>(point.intValue));
            }
        }
        candidate.routes.push_back(std::move(route));
    }
    if (spawns)
        for (const auto& value : spawns->arrayItems)
        {
            const auto* name = FindObjectField(value, "route");
            VansCrowdSpawn spawn;
            if (!name || name->kind != VansSerializedValue::Kind::String ||
                !ReadFloat(FindObjectField(value, "progressMeters"), spawn.progressMeters) ||
                spawn.progressMeters < 0.f ||
                !ReadFloat(FindObjectField(value, "headingRadians"), spawn.headingRadians))
                return fail("spawns.pose");
            const auto route = routeIds.find(name->stringValue);
            if (route == routeIds.end()) return fail("spawns.route");
            spawn.route = route->second;
            candidate.spawns.push_back(spawn);
        }
    output = std::move(candidate);
    return true;
}
}
