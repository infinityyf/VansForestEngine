#include "VansSceneReflectionProbeConfigReader.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace Vans
{
namespace
{
using Value = VansSerializedValue;

template<class T, class Visit> bool Fields(T& o, const Visit& f);

template<class Visit, class T>
bool LightingFields(T& o, const Visit& f)
{
    return f("maxBlendCount", o.maxBlendCount) &&
        f("ssrRoughnessFadeStart", o.ssrRoughnessFadeStart) && f("ssrRoughnessFadeEnd", o.ssrRoughnessFadeEnd);
}

template<class Visit, class T>
bool StreamingFields(T& o, const Visit& f)
{
    return f("gpuBudgetMiB", o.gpuBudgetMiB) && f("nearDistanceMeters", o.nearDistanceMeters) &&
        f("releaseDistanceMeters", o.releaseDistanceMeters) && f("idleReleaseSeconds", o.idleReleaseSeconds) &&
        f("prefetchSeconds", o.prefetchSeconds);
}

template<class Visit, class T>
bool PlacementFields(T& o, const Visit& f)
{
    return f("cellSize", o.cellSize) && f("minCaptureClearance", o.minCaptureClearance) &&
        f("indoorSpacing", o.indoorSpacing) && f("corridorSpacing", o.corridorSpacing) &&
        f("outdoorSpacing", o.outdoorSpacing) && f("solidThreshold", o.solidThreshold) &&
        f("refinementThreshold", o.refinementThreshold) && f("maxProbeCount", o.maxProbeCount) &&
        f("defaultResolution", o.defaultResolution) && f("defaultMipCount", o.defaultMipCount) &&
        f("uniformSpacing", o.uniformSpacing);
}

template<class Visit, class T>
bool ProbeFields(T& o, const Visit& f)
{
    return f("id", o.id) && f("name", o.name) && f("enabled", o.enabled) && f("pinned", o.pinned) &&
        f("residencyClass", o.residencyClass) && f("shape", o.shape) && f("position", o.position) &&
        f("capturePosition", o.capturePosition) && f("boxMin", o.boxMin) && f("boxMax", o.boxMax) &&
        f("radius", o.radius) && f("blendDistance", o.blendDistance) && f("priority", o.priority) &&
        f("intensity", o.intensity) && f("specularIntensity", o.specularIntensity) && f("nearPlane", o.nearPlane) &&
        f("farPlane", o.farPlane) && f("resolution", o.resolution) && f("mipCount", o.mipCount) &&
        f("cullingMask", o.cullingMask) && f("boxProjection", o.boxProjection);
}

template<class Visit, class T>
bool PartitionFields(T& o, const Visit& f)
{
    return f("id", o.id) && f("name", o.name) && f("enabled", o.enabled) &&
        f("boundsMin", o.boundsMin) && f("boundsMax", o.boundsMax) &&
        f("placement", o.placement) && f("probes", o.probes);
}

template<class T, class Visit>
bool Fields(T& o, const Visit& f)
{
    using U = std::remove_const_t<T>;
    if constexpr (std::is_same_v<U, VansSceneReflectionProbeLightingConfig>) return LightingFields(o, f);
    else if constexpr (std::is_same_v<U, VansSceneReflectionProbeStreamingConfig>) return StreamingFields(o, f);
    else if constexpr (std::is_same_v<U, VansSceneReflectionProbePlacementConfig>) return PlacementFields(o, f);
    else if constexpr (std::is_same_v<U, VansSceneReflectionProbeDescConfig>) return ProbeFields(o, f);
    else if constexpr (std::is_same_v<U, VansSceneReflectionProbePartitionConfig>) return PartitionFields(o, f);
    else
    {
        static_assert(std::is_same_v<U, VansSceneReflectionProbeConfig>);
        return f("lighting", o.lighting) && f("streaming", o.streaming) && f("partitions", o.partitions);
    }
}

bool Decode(const Value& v, float& out, std::string&)
{
    if (v.kind != Value::Kind::Int && v.kind != Value::Kind::Float) return false;
    out = static_cast<float>(ReadSerializedNumber(v));
    return std::isfinite(out);
}
bool Decode(const Value& v, uint32_t& out, std::string&)
{
    if (v.kind != Value::Kind::Int || v.intValue < 0 || v.intValue > std::numeric_limits<uint32_t>::max()) return false;
    out = static_cast<uint32_t>(v.intValue);
    return true;
}
bool Decode(const Value& v, bool& out, std::string&)
{
    if (v.kind != Value::Kind::Bool) return false;
    out = v.boolValue;
    return true;
}
bool Decode(const Value& v, std::string& out, std::string&)
{
    if (v.kind != Value::Kind::String || v.stringValue.empty()) return false;
    out = v.stringValue;
    return true;
}
bool Decode(const Value& v, VansAssetGuid& out, std::string&)
{
    return v.kind == Value::Kind::String && VansAssetGuid::TryParse(v.stringValue, out) &&
        out.ToString() == v.stringValue;
}
bool Decode(const Value& v, VansReflectionProbeShape& out, std::string&)
{
    if (v.kind != Value::Kind::String || (v.stringValue != "box" && v.stringValue != "sphere")) return false;
    out = v.stringValue == "box" ? VansReflectionProbeShape::Box : VansReflectionProbeShape::Sphere;
    return true;
}
bool Decode(const Value& v, VansReflectionProbeResidencyClass& out, std::string&)
{
    if (v.kind != Value::Kind::String || (v.stringValue != "coverage" && v.stringValue != "detail")) return false;
    out = v.stringValue == "coverage" ? VansReflectionProbeResidencyClass::Coverage : VansReflectionProbeResidencyClass::Detail;
    return true;
}
bool Decode(const Value& v, std::array<float, 3>& out, std::string& error)
{
    if (v.kind != Value::Kind::Array || v.arrayItems.size() != out.size()) return false;
    for (size_t i = 0; i < out.size(); ++i)
        if (!Decode(v.arrayItems[i], out[i], error)) return false;
    return true;
}

template<class T>
bool Decode(const Value& v, T& out, std::string& error);

template<class T>
bool Decode(const Value& v, std::vector<T>& out, std::string& error)
{
    if (v.kind != Value::Kind::Array || v.arrayItems.size() > 4096) return false;
    out.reserve(v.arrayItems.size());
    for (const auto& entry : v.arrayItems)
        if (!Decode(entry, out.emplace_back(), error)) return false;
    return true;
}

template<class T>
bool Decode(const Value& v, T& out, std::string& error)
{
    if (v.kind != Value::Kind::Object) return false;
    size_t fields = 0;
    const bool read = Fields(out, [&](const char* key, auto& field) {
        ++fields;
        const auto* input = FindObjectField(v, key);
        if (input && Decode(*input, field, error)) return true;
        error = std::string("/") + key + error;
        return false;
    });
    if (!read) return false;
    if (fields == v.objectFields.size()) return true;
    error = " contains unknown or duplicate fields";
    return false;
}

Value Encode(float v) { return Value::Float(v); }
Value Encode(uint32_t v) { return Value::Int(v); }
Value Encode(bool v) { return Value::Bool(v); }
Value Encode(const std::string& v) { return Value::String(v); }
Value Encode(const VansAssetGuid& v) { return Value::String(v.ToString()); }
Value Encode(VansReflectionProbeShape v) { return Value::String(v == VansReflectionProbeShape::Box ? "box" : "sphere"); }
Value Encode(VansReflectionProbeResidencyClass v)
{ return Value::String(v == VansReflectionProbeResidencyClass::Coverage ? "coverage" : "detail"); }
Value Encode(const std::array<float, 3>& v)
{ return Value::Array({Encode(v[0]), Encode(v[1]), Encode(v[2])}); }

template<class T>
Value Encode(const T& v);

template<class T>
Value Encode(const std::vector<T>& v)
{
    std::vector<Value> entries;
    entries.reserve(v.size());
    for (const auto& entry : v) entries.push_back(Encode(entry));
    return Value::Array(std::move(entries));
}

template<class T>
Value Encode(const T& v)
{
    std::vector<std::pair<std::string, Value>> fields;
    Fields(v, [&](const char* key, const auto& field) {
        fields.emplace_back(key, Encode(field));
        return true;
    });
    return Value::Object(std::move(fields));
}

bool Finite(std::initializer_list<float> values)
{
    return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
}
bool Finite3(const std::array<float, 3>& v) { return Finite({v[0], v[1], v[2]}); }
bool Bounds(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    return Finite3(a) && Finite3(b) && a[0] < b[0] && a[1] < b[1] && a[2] < b[2];
}
bool ValidMips(uint32_t resolution, uint32_t mips)
{
    const uint32_t expected = ReflectionProbeMipCount(resolution);
    return expected && expected == mips;
}
}

bool VansSceneReflectionProbeConfigReader::Validate(const VansSceneReflectionProbeConfig& config, std::string& error)
{
    error.clear();
    const auto& lighting = config.lighting;
    if (lighting.maxBlendCount < 1 || lighting.maxBlendCount > 4 ||
        !Finite({lighting.ssrRoughnessFadeStart, lighting.ssrRoughnessFadeEnd}) ||
        lighting.ssrRoughnessFadeStart < 0 || lighting.ssrRoughnessFadeEnd > 1 ||
        lighting.ssrRoughnessFadeStart > lighting.ssrRoughnessFadeEnd)
    { error = "Invalid reflection probe lighting settings"; return false; }
    const auto& streaming = config.streaming;
    if (!streaming.gpuBudgetMiB || streaming.gpuBudgetMiB > 4096 ||
        !Finite({streaming.nearDistanceMeters, streaming.releaseDistanceMeters,
                 streaming.idleReleaseSeconds, streaming.prefetchSeconds}) ||
        streaming.nearDistanceMeters < 0 || streaming.releaseDistanceMeters <= streaming.nearDistanceMeters ||
        streaming.idleReleaseSeconds < 0 || streaming.prefetchSeconds < 0)
    { error = "Invalid reflection probe streaming settings"; return false; }
    if (!config.partitions.empty() && !config.sceneGuid.IsValid())
    { error = "Reflection partitions require a stable scene GUID"; return false; }

    std::unordered_set<VansAssetGuid> partitionIds;
    std::unordered_set<VansAssetGuid> probeIds;
    for (const auto& p : config.partitions)
    {
        const auto& a = p.placement;
        if (!p.id.IsValid() || !partitionIds.insert(p.id).second || p.name.empty() ||
            !Bounds(p.boundsMin, p.boundsMax) || !ValidMips(a.defaultResolution, a.defaultMipCount) ||
            !Finite({a.cellSize, a.minCaptureClearance, a.indoorSpacing, a.corridorSpacing, a.outdoorSpacing,
                     a.solidThreshold, a.refinementThreshold, a.uniformSpacing}) ||
            a.cellSize < 0.05f || a.minCaptureClearance <= 0 || a.indoorSpacing < a.cellSize ||
            a.corridorSpacing < a.cellSize || a.outdoorSpacing < a.cellSize || a.solidThreshold < 0 ||
            a.solidThreshold > 1 || a.refinementThreshold < 0 || a.refinementThreshold > 1 ||
            a.uniformSpacing < 0.5f || !a.maxProbeCount || a.maxProbeCount > 4096)
        { error = "Invalid or duplicate reflection partition " + p.name; return false; }

        for (const auto& q : p.probes)
        {
            if (!q.id.IsValid() || !probeIds.insert(q.id).second || q.name.empty() ||
                !ValidMips(q.resolution, q.mipCount) || !Finite3(q.position) || !Finite3(q.capturePosition) ||
                !Bounds(q.boxMin, q.boxMax) ||
                !Finite({q.radius, q.blendDistance, q.priority, q.intensity, q.specularIntensity, q.nearPlane, q.farPlane}) ||
                q.radius <= 0 || q.blendDistance <= 0 || q.intensity < 0 || q.specularIntensity < 0 ||
                q.nearPlane <= 0 || q.farPlane <= q.nearPlane)
            { error = "Invalid or duplicate reflection probe " + q.name; return false; }
        }
    }
    return true;
}

bool VansSceneReflectionProbeConfigReader::Read(const Value& sceneRoot,
    VansSceneReflectionProbeConfig& config, std::string& error)
{
    error.clear();
    VansSceneReflectionProbeConfig pending;
    const auto* guid = FindObjectField(sceneRoot, "sceneGuid");
    const auto* settings = FindObjectField(sceneRoot, "settings");
    const auto* block = settings ? FindObjectField(*settings, "reflectionProbes") : nullptr;
    if (guid) Decode(*guid, pending.sceneGuid, error);
    if (block && !Decode(*block, pending, error))
    {
        error = "/settings/reflectionProbes" + error + " is invalid";
        return false;
    }
    if (!Validate(pending, error)) return false;
    config = std::move(pending);
    return true;
}

Value VansSceneReflectionProbeConfigReader::Write(const VansSceneReflectionProbeConfig& config)
{
    return Encode(config);
}
}
