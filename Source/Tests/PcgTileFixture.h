#pragma once
#include "../EngineCore/PcgCore/VansPcgRecipeAsset.h"
#include <stdexcept>

namespace Vans::Tests
{
inline VansPcgInstanceTileRecords ReadTileRecords(const VansPcgLayer& layer)
{
    VansPcgInstanceTileRecords result;
    for(const auto& [key,tile]:layer.instanceTiles)
    {
        VansPcgInstanceTileRecords records;std::string error;
        if(!ReadPcgInstanceTile(key,tile,records,error))throw std::runtime_error(error);
        result.fixed.insert(result.fixed.end(),records.fixed.begin(),records.fixed.end());
        result.added.insert(result.added.end(),records.added.begin(),records.added.end());
        result.edits.insert(result.edits.end(),records.edits.begin(),records.edits.end());
    }
    return result;
}
inline void SetTileRecords(VansPcgLayer& layer,const VansPcgInstanceTileRecords& records)
{
    std::map<VansPcgInstanceTileKey,VansPcgInstanceTileRecords> groups;
    for(const auto& value:records.fixed){VansPcgInstanceTileKey key;if(!PcgInstanceTileKey(value.position,key))throw std::runtime_error("Invalid fixture position");groups[key].fixed.push_back(value);}
    for(const auto& value:records.added){VansPcgInstanceTileKey key;if(!PcgInstanceTileKey(value.position,key))throw std::runtime_error("Invalid fixture position");groups[key].added.push_back(value);}
    for(const auto& value:records.edits){VansPcgInstanceTileKey key;if(!PcgInstanceTileKey(value.anchor,key))throw std::runtime_error("Invalid fixture anchor");groups[key].edits.push_back(value);}
    VansPcgInstanceTiles tiles;
    for(const auto& [key,data]:groups){VansPcgInstanceTile tile;std::string error;if(!BuildPcgInstanceTile(layer.category,key,data,tile,error))throw std::runtime_error(error);tiles.emplace(key,std::move(tile));}
    layer.instanceTiles=std::move(tiles);
}
}
