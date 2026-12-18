#include "VansUIAsset.h"
#include <atomic>

namespace VansRuntime
{
    namespace
    {
        std::atomic<VansUIXamlAsset::AuthoringLoader> authoring{nullptr};
        constexpr std::string_view magic("FUIA\x01\0\0\0",8);
        std::uint32_t Hash(std::string_view data)
        {
            std::uint32_t hash=2166136261u;
            for (unsigned char c:data) hash=(hash^c)*16777619u;
            return hash;
        }
    }

    void VansUIXamlAsset::InstallAuthoringLoader(AuthoringLoader loader) { authoring.store(loader); }
    bool VansUIXamlAsset::Import(const std::filesystem::path& path,std::string_view bytes,
        VansUIXamlAsset& result,std::string& error)
    {
        if (auto loader=authoring.load()) return loader(path,bytes,result,error);
        error="UI source import requires the authoring toolchain";
        return false;
    }

    bool VansUIXamlAsset::Encode(std::string& bytes,std::string& error) const
    {
        std::string code;
        if (!blueprint.Encode(code,error)) return false;
        for (const auto& name : blueprint.images)
            if (!images.count(name)) { error="Missing UI image "+name; return false; }
        std::string buffer(magic);
        auto number=[&](std::uint32_t v){for (int i=0;i<4;++i) buffer.push_back(char(v>>(8*i)));};
        auto write=[&](std::string_view s){number(std::uint32_t(s.size())); buffer+=s;};
        write(code);
        for (auto* table:{&images,&fonts})
        {
            if (table->size()>4096) {error="Too many UI resources"; return false;}
            number(std::uint32_t(table->size()));
            for (const auto& [key,blob]:*table)
            {
                if (key.empty() || !blob || blob->empty() || buffer.size()+key.size()+blob->size()+16>MaxBytes)
                { error="Invalid UI resource size"; return false; }
                write(key);
                write({reinterpret_cast<const char*>(blob->data()),blob->size()});
            }
        }
        number(Hash(buffer));
        bytes.swap(buffer);
        return true;
    }

    bool VansUIXamlAsset::Decode(std::string_view bytes,VansUIXamlAsset& result,std::string& error)
    {
        error="Corrupt or unsupported UI asset";
        if (bytes.size()<20 || bytes.size()>MaxBytes || bytes.substr(0,8)!=magic) return false;
        auto number=[&](std::uint32_t& value) {
            if (bytes.size()<4) return false;
            value=0;
            for (int i=0;i<4;++i) value|=std::uint32_t(std::uint8_t(bytes[i]))<<(8*i);
            bytes.remove_prefix(4);
            return true;
        };
        auto read=[&](std::string_view& data) {
            std::uint32_t length;
            if (!number(length) || !length || length>bytes.size()) return false;
            data=bytes.substr(0,length);
            bytes.remove_prefix(length);
            return true;
        };
        auto body=bytes.substr(0,bytes.size()-4);
        bytes.remove_prefix(body.size());
        std::uint32_t checksum;
        if (!number(checksum) || Hash(body)!=checksum) return false;
        bytes=body.substr(8);
        std::string_view code;
        if (!read(code)) return false;
        VansUIXamlAsset candidate;
        for (auto* table:{&candidate.images,&candidate.fonts})
        {
            std::uint32_t count;
            if (!number(count) || count>4096) return false;
            for (std::uint32_t i=0;i<count;++i)
            {
                std::string_view name,data;
                if (!read(name) || name.find('\0')!=name.npos || !read(data) ||
                    !table->emplace(name,std::make_shared<std::vector<std::uint8_t>>(data.begin(),data.end())).second)
                    return false;
            }
        }
        if (!bytes.empty() || !VansUIBlueprint::Decode(code,candidate.blueprint,error)) return false;
        for (auto& source:candidate.blueprint.images)
            if (candidate.images.count(source)==0) { error="Missing UI image "+source; return false; }
        result=std::move(candidate);
        error.clear();
        return true;
    }
}
