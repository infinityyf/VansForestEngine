#include "VansUIAuthoring.h"
#include "VansUICompiler.h"
#include "../RuntimeUI/Format/VansUIAsset.h"
#include "../RuntimeUI/Format/VansUIValues.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include <algorithm>
#include <set>

namespace VansRuntime
{
    namespace
    {
        namespace fs=std::filesystem;
        bool LoadSource(const fs::path& path,std::string_view source,VansUIXamlAsset& asset,std::string& error)
        {
            VansUIXamlAsset candidate;
            if (!VansUICompiler::Compile(source,candidate.blueprint,error)) return false;
            auto owner=path.parent_path();
            auto root=owner;
            while (!root.empty() && root.parent_path()!=root &&
                   _wcsicmp(root.filename().c_str(),L"Assets") && _wcsicmp(root.filename().c_str(),L"EngineAssets"))
                root=root.parent_path();
            if (root.empty() || root==root.parent_path()) root=owner;
            std::error_code ec;
            const auto allowed=fs::weakly_canonical(root,ec);
            if (ec) { error="Invalid UI asset root"; return false; }
            auto resolve=[&](const std::string& uri,fs::path& result) {
                const auto ref=fs::u8path(uri);
                if (ref.has_root_name() || uri.find(':')!=uri.npos) { error="Invalid UI URI "+uri; return false; }
                const auto base=ref.has_root_directory() ? root.parent_path() : owner;
                result=fs::weakly_canonical(base/ref.relative_path(),ec);
                auto relative=result.lexically_relative(allowed);
                if (ec || relative.empty() || *relative.begin()=="..")
                { error="UI URI outside asset root "+uri; return false; }
                return true;
            };
            size_t bytes=source.size();
            auto load=[&](const fs::path& file,VansUIXamlAsset::Bytes& slot) {
                std::string buffer;
                if (!Vans::VansFileStorage::ReadAllBytes(file,buffer,error,VansUIXamlAsset::MaxBytes-bytes) || buffer.empty())
                {
                    error="Cannot import UI resource "+file.u8string()+" "+error;
                    return false;
                }
                bytes+=buffer.size();
                slot=std::make_shared<std::vector<std::uint8_t>>(buffer.begin(),buffer.end());
                return true;
            };
            for (auto& name:candidate.blueprint.images)
            {
                fs::path file;
                if (!resolve(name,file) || !load(file,candidate.images[name])) return false;
            }
            std::set<std::string> directories;
            for (const auto& n:candidate.blueprint.nodes)
            {
                std::string_view family=n.kind==VansUIKind::FontFamily ? std::string_view(n.text) :
                    (n.kind==VansUIKind::Setter && n.Find("Property")=="FontFamily" ? n.Find("Value") : n.Find("FontFamily"));
                while (!family.empty())
                {
                    auto pos=family.find(',');
                    auto token=VansUIValues::Trim(family.substr(0,pos));
                    auto hash=token.find('#');
                    if (hash!=token.npos && hash>0) directories.emplace(token.substr(0,hash));
                    if (pos==family.npos) break;
                    family.remove_prefix(pos+1);
                }
            }
            for (const auto& directory:directories)
            {
                fs::path folder;
                if (!resolve(directory,folder)) return false;
                size_t count=candidate.fonts.size();
                for (fs::directory_iterator it(folder,ec),end; !ec && it!=end; it.increment(ec))
                {
                    const auto& file=it->path();
                    auto ext=file.extension().wstring();
                    if (_wcsicmp(ext.c_str(),L".ttf") && _wcsicmp(ext.c_str(),L".otf") && _wcsicmp(ext.c_str(),L".ttc")) continue;
                    auto name=(fs::u8path(directory)/file.filename()).generic_u8string();
                    fs::path target;
                    if (!resolve(name,target) || !load(target,candidate.fonts[name])) return false;
                }
                if (ec || count==candidate.fonts.size()) { error="Missing UI font directory "+directory; return false; }
            }
            asset=std::move(candidate);
            return true;
        }
    }

    void InstallVansUIAuthoring()
    {
        VansUIXamlAsset::InstallAuthoringLoader(LoadSource);
    }
}
