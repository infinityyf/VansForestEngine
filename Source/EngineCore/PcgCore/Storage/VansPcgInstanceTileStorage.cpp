#include "VansPcgInstanceTileStorage.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include <set>
#include <unordered_set>

namespace Vans
{
std::filesystem::path VansPcgInstanceTileStorage::Path(const std::filesystem::path& manifest,const std::string& content)
{return manifest.parent_path()/(manifest.filename().u8string()+".tiles")/(content+".pcgtiles");}
bool VansPcgInstanceTileStorage::Load(const std::filesystem::path& manifest,VansPcgRecipeAsset& recipe,std::string& error)
{
    std::map<std::string,std::map<std::string,std::shared_ptr<const std::string>>> containers;
    for(auto& region:recipe.regions)for(auto& layer:region.layers)
    {
        std::unordered_set<std::string> authored,overrides;
        for(auto& [key,tile]:layer.instanceTiles)
        {
            auto found=containers.find(tile.container);
            if(found==containers.end())
            {
                std::string bytes;
                if(!VansFileStorage::ReadAllBytes(Path(manifest,tile.container),bytes,error,256ull*1024*1024))return false;
                std::map<std::string,std::shared_ptr<const std::string>> blocks;
                if(!ReadPcgTileContainer(bytes,tile.container,blocks,error))return false;
                found=containers.emplace(tile.container,std::move(blocks)).first;
            }
            const auto block=found->second.find(tile.content);
            if(block==found->second.end()){error="PCG container is missing a referenced tile block";return false;}
            tile.payload=block->second;
            VansPcgInstanceTileRecords records;if(!ReadPcgInstanceTile(key,tile,records,error))return false;
            for(const auto* list:{&records.fixed,&records.added})for(const auto& value:*list)
                if(!authored.insert(value.id).second){error="PCG layer has duplicate authored identities across tiles";return false;}
            for(const auto& value:records.edits)
                if(!overrides.insert(value.target).second){error="PCG layer has duplicate override identities across tiles";return false;}
        }
    }
    return true;
}
bool VansPcgInstanceTileStorage::Stage(const std::filesystem::path& manifest,const VansPcgRecipeAsset& recipe,
    std::vector<VansStagedFile>& files,std::string& error)
{
    auto prepared=recipe;std::vector<VansPcgTileContainer> containers;
    if(!PackPcgInstanceTiles(prepared,containers,true,error))return false;
    for(std::size_t r=0;r<recipe.regions.size();++r)for(std::size_t l=0;l<recipe.regions[r].layers.size();++l)
        for(const auto& item:recipe.regions[r].layers[l].instanceTiles)
            if(item.second.container!=prepared.regions[r].layers[l].instanceTiles.at(item.first).container)
            {error="PCG tile container layout must be committed with its manifest";return false;}
    for(const auto& container:containers)
    {
        const auto path=Path(manifest,container.content);std::error_code ec;
        if(std::filesystem::is_regular_file(path,ec))
        {
            std::string existing;if(!VansFileStorage::ReadAllBytes(path,existing,error,256ull*1024*1024))return false;
            if(existing!=*container.payload){error="Existing PCG tile container does not match its digest";return false;}
            continue;
        }
        VansStagedFile file;if(!VansFileStorage::StageWriteBytes(path,*container.payload,file,error))return false;
        file.requireAbsent=true;files.push_back(std::move(file));
    }
    return true;
}
bool VansPcgInstanceTileStorage::Verify(const std::filesystem::path& manifest,const VansPcgRecipeAsset& recipe,std::string& error)
{auto checked=recipe;return Load(manifest,checked,error);}
bool VansPcgInstanceTileStorage::Prune(const std::filesystem::path& manifest,const VansPcgRecipeAsset& recipe,std::string& error)
{
    std::set<std::filesystem::path> keep;
    for(const auto& region:recipe.regions)for(const auto& layer:region.layers)for(const auto& item:layer.instanceTiles)
        keep.insert(Path(manifest,item.second.container).lexically_normal());
    const auto directory=Path(manifest,"unused").parent_path();std::error_code ec;
    if(!std::filesystem::exists(directory,ec))return !ec;
    for(std::filesystem::directory_iterator it(directory,ec),end;!ec&&it!=end;it.increment(ec))
    {
        const auto path=it->path().lexically_normal();std::uint64_t hash=0;
        if(path.parent_path()!=directory.lexically_normal() || path.extension()!=".pcgtiles" ||
            !VansPcgPointGenerator::ReadPointIdText(path.stem().u8string(),hash) || keep.count(path))continue;
        if(!std::filesystem::remove(path,ec) || ec)break;
    }
    if(ec){error="Cannot remove retired PCG tile container: "+ec.message();return false;}return true;
}
}
