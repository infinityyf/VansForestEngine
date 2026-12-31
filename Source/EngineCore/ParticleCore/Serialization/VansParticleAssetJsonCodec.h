#pragma once

#include "../VansParticleAsset.h"
#include "../../AssetCore/Serialization/VansSerializedValue.h"

#include <filesystem>
#include <string>

namespace VansGraphics
{
class VansParticleAssetJsonCodec
{
public:
    // Optional per-preview cache. Never share source documents or mutable pools
    // between editor sessions. Two bounded passes cover authored and bound values.
    class Cache
    {
        friend class VansParticleAssetJsonCodec;
        struct Row
        {
            Vans::VansSerializedValue input;
            std::shared_ptr<const VansParticleEmitter> emitter;
        };
        std::vector<Row> authored, specialized;
    };
    static Vans::VansSerializedValue Encode(const VansParticleAsset& asset);
    static bool Decode(
        const Vans::VansSerializedValue& root,
        const std::filesystem::path& filePath,
        VansParticleAsset& asset,
        std::string& error, Cache* cache=nullptr);
private:
    static bool DecodeDefinition(const Vans::VansSerializedValue& root, const std::filesystem::path& filePath,
        VansParticleAsset& asset, std::string& error, Cache* cache, bool specialized);
};
}
