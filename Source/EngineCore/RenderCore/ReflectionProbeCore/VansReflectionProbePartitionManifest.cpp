#include "VansReflectionProbePartitionManifest.h"
#include "../../AssetCore/Serialization/VansJsonDocumentCodec.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../SceneCore/VansSceneReflectionProbeConfig.h"

extern "C"
{
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace VansGraphics
{
    namespace
    {
        using Json = nlohmann::ordered_json;
        using Vans::VansAssetGuid;
        using Vans::VansDerivedArtifactLayout;

        bool IsDigest(std::string_view value)
        {
            return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
        }

        VansAssetGuid ReadGuid(const Json& value)
        {
            const auto& text = value.get_ref<const std::string&>();
            VansAssetGuid id;
            if (!VansAssetGuid::TryParse(text, id) || id.ToString() != text)
                throw std::runtime_error("Reflection manifest requires canonical GUIDs");
            return id;
        }

        template<class Integer>
        Integer ReadUnsigned(const Json& value)
        {
            if (!value.is_number_unsigned() || value.get<uint64_t>() > std::numeric_limits<Integer>::max())
                throw std::runtime_error("Reflection manifest integer is out of range");
            return value.get<Integer>();
        }

        float ReadFloat(const Json& value)
        {
            if (!value.is_number()) throw std::runtime_error("Reflection manifest expected a number");
            return value.get<float>();
        }

        bool Validate(const VansReflectionProbePartitionManifest& manifest, std::string& error)
        {
            if (!manifest.sceneGuid.IsValid() || !manifest.partitionGuid.IsValid() || manifest.probes.empty())
            {
                error = "Reflection manifest identity or probe list is invalid";
                return false;
            }
            std::unordered_set<VansAssetGuid> ids;
            std::vector<VansReflectionProbeCacheSurface> surfaces;
            for (const auto& probe : manifest.probes)
            {
                if (!probe.id.IsValid() || !ids.insert(probe.id).second || !IsDigest(probe.checksum) ||
                    !std::all_of(probe.capturePosition.begin(), probe.capturePosition.end(), [](float v) { return std::isfinite(v); }) ||
                    !std::isfinite(probe.nearPlane) || !std::isfinite(probe.farPlane) ||
                    probe.nearPlane <= 0.0f || probe.farPlane <= probe.nearPlane || probe.specularSamples != 128)
                {
                    error = "Reflection manifest contains invalid or duplicate probe " + probe.id.ToString();
                    return false;
                }
                uint64_t payloadBytes = 0;
                uint32_t mipCount = 0;
                if (probe.resolution < 32 || !VansReflectionProbeCache::Describe(probe.resolution, surfaces, payloadBytes, mipCount, error) ||
                    probe.mipCount != mipCount || probe.bytes != VansReflectionProbeCache::HeaderBytes + payloadBytes)
                {
                    error = "Reflection manifest has invalid DDS dimensions or size for " + probe.id.ToString();
                    return false;
                }
            }
            return true;
        }

        Json ParseManifest(std::string_view bytes)
        {
            std::vector<std::unordered_set<std::string>> keys;
            return Json::parse(bytes.begin(), bytes.end(), [&](int depth, Json::parse_event_t event, Json& value) {
                if (depth > 4) throw std::runtime_error("Reflection manifest nesting exceeds its schema");
                switch (event)
                {
                case Json::parse_event_t::object_start: keys.emplace_back(); break;
                case Json::parse_event_t::object_end: keys.pop_back(); break;
                case Json::parse_event_t::key:
                    if (!keys.back().insert(value.get_ref<const std::string&>()).second)
                        throw std::runtime_error("Reflection manifest contains a duplicate field");
                    break;
                default: break;
                }
                return true;
            });
        }
    }

    bool VansReflectionProbePartitionManifest::Encode(std::string& bytes, std::string& error) const
    {
        error.clear();
        if (!Validate(*this, error)) return false;
        Json entries = Json::array();
        for (const auto& probe : probes)
        {
            entries.push_back({
                {"id", probe.id.ToString()}, {"capturePosition", probe.capturePosition},
                {"nearPlane", probe.nearPlane}, {"farPlane", probe.farPlane}, {"cullingMask", probe.cullingMask},
                {"resolution", probe.resolution}, {"mipCount", probe.mipCount}, {"specularSamples", probe.specularSamples},
                {"file", VansDerivedArtifactLayout::ReflectionProbeCubeName(probe.id).generic_string()},
                {"bytes", probe.bytes}, {"checksum", probe.checksum}});
        }
        const Json document = {{"sceneGuid", sceneGuid.ToString()}, {"partitionGuid", partitionGuid.ToString()},
            {"probes", std::move(entries)}};
        std::string encoded;
        if (!Vans::VansJsonDocumentCodec::Emit(document, encoded, error)) return false;
        if (encoded.size() > MaxBytes)
        {
            error = "Reflection manifest exceeds its byte limit";
            return false;
        }
        bytes = std::move(encoded);
        return true;
    }

    bool VansReflectionProbePartitionManifest::Decode(std::string_view bytes, VansAssetGuid sceneGuid,
        VansAssetGuid partitionGuid, VansReflectionProbePartitionManifest& result, std::string& error)
    {
        error.clear();
        if (bytes.empty() || bytes.size() > MaxBytes)
        {
            error = "Reflection manifest is empty or exceeds its byte limit";
            return false;
        }
        VansReflectionProbePartitionManifest pending;
        try
        {
            const Json root = ParseManifest(bytes);
            if (!root.is_object() || root.size() != 3) throw std::runtime_error("Invalid reflection manifest fields");
            pending.sceneGuid = ReadGuid(root.at("sceneGuid"));
            pending.partitionGuid = ReadGuid(root.at("partitionGuid"));
            if (pending.sceneGuid != sceneGuid || pending.partitionGuid != partitionGuid)
                throw std::runtime_error("Reflection manifest does not match the requested scene and partition");
            const auto& entries = root.at("probes");
            if (!entries.is_array()) throw std::runtime_error("Reflection manifest probes must be an array");
            pending.probes.reserve(entries.size());
            for (const auto& entry : entries)
            {
                if (!entry.is_object() || entry.size() != 11) throw std::runtime_error("Invalid reflection probe fields");
                auto& probe = pending.probes.emplace_back();
                probe.id = ReadGuid(entry.at("id"));
                const auto& position = entry.at("capturePosition");
                if (!position.is_array() || position.size() != 3 ||
                    !std::all_of(position.begin(), position.end(), [](const Json& value) { return value.is_number(); }))
                    throw std::runtime_error("Invalid reflection probe capture position");
                probe.capturePosition = position.get<std::array<float, 3>>();
                probe.nearPlane = ReadFloat(entry.at("nearPlane"));
                probe.farPlane = ReadFloat(entry.at("farPlane"));
                probe.cullingMask = ReadUnsigned<uint32_t>(entry.at("cullingMask"));
                probe.resolution = ReadUnsigned<uint32_t>(entry.at("resolution"));
                probe.mipCount = ReadUnsigned<uint32_t>(entry.at("mipCount"));
                probe.specularSamples = ReadUnsigned<uint32_t>(entry.at("specularSamples"));
                probe.bytes = ReadUnsigned<uint64_t>(entry.at("bytes"));
                probe.checksum = entry.at("checksum").get<std::string>();
                if (entry.at("file").get_ref<const std::string&>() != VansDerivedArtifactLayout::ReflectionProbeCubeName(probe.id).generic_string())
                    throw std::runtime_error("Reflection probe file must be derived from its GUID");
            }
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            return false;
        }
        if (!Validate(pending, error)) return false;
        result = std::move(pending);
        return true;
    }

    bool VansReflectionProbePartitionManifest::InspectCube(const VansBakedReflectionProbe& probe,
        std::string_view bytes, VansReflectionProbeCacheView& result, std::string& error)
    {
        if (bytes.size() != probe.bytes || !IsDigest(probe.checksum) || ContentDigest(bytes) != probe.checksum)
        {
            error = "Reflection cube size or checksum does not match its manifest";
            return false;
        }
        VansReflectionProbeCacheView pending;
        if (!VansReflectionProbeCache::Inspect(bytes, pending, error)) return false;
        if (pending.resolution != probe.resolution || pending.mipCount != probe.mipCount)
        {
            error = "Reflection cube dimensions do not match its manifest";
            return false;
        }
        result = std::move(pending);
        return true;
    }

    const VansBakedReflectionProbe* VansReflectionProbePartitionManifest::FindMatchingCapture(
        const Vans::VansSceneReflectionProbeDescConfig& probe) const
    {
        const auto entry = std::find_if(probes.begin(), probes.end(), [&](const auto& item) { return item.id == probe.id; });
        if (entry == probes.end() || entry->resolution != probe.resolution || entry->mipCount != probe.mipCount ||
            entry->capturePosition != probe.capturePosition || entry->nearPlane != probe.nearPlane ||
            entry->farPlane != probe.farPlane || entry->cullingMask != probe.cullingMask) return nullptr;
        return &*entry;
    }

    std::string VansReflectionProbePartitionManifest::ContentDigest(std::string_view bytes)
    {
        const std::unique_ptr<AVSHA, decltype(&av_free)> sha(av_sha_alloc(), &av_free);
        if (!sha || av_sha_init(sha.get(), 256) != 0) return {};
        if (!bytes.empty()) av_sha_update(sha.get(), reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
        std::array<uint8_t, 32> digest{};
        av_sha_final(sha.get(), digest.data());
        constexpr char hex[] = "0123456789abcdef";
        std::string output;
        output.reserve(64);
        for (const uint8_t byte : digest)
        {
            output.push_back(hex[byte >> 4u]);
            output.push_back(hex[byte & 0xfu]);
        }
        return output;
    }
}
