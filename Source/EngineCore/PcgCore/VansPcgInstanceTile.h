#pragma once

#include "VansPcgPointGenerator.h"
#include <map>
#include <memory>
#include <tuple>

namespace Vans
{
inline constexpr float VansPcgInstanceTileSize = 32.f;
enum class VansPlantCategory;
enum class VansPcgOverrideKind { Remove, Transform, Lock };

struct VansPcgAuthoredInstance
{
    std::string id, variant;
    std::array<float, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    std::array<float, 3> scale{1, 1, 1};
};

struct VansPcgInstanceOverride
{
    std::string target;
    VansPcgOverrideKind kind = VansPcgOverrideKind::Remove;
    std::array<float, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    std::array<float, 3> scale{1, 1, 1};
    std::string variant;
    // 生成锚点固定不随 Transform 移动；局部更新同时考虑锚点和最终位置。
    std::array<float, 3> anchor{};
};

struct VansPcgInstanceTileKey
{
    std::int64_t x=0, z=0;
    bool operator<(const VansPcgInstanceTileKey& b) const {return std::tie(x,z)<std::tie(b.x,b.z);}
    bool operator==(const VansPcgInstanceTileKey& b) const {return x==b.x && z==b.z;}
};

struct VansPcgInstanceTileRecords
{
    std::vector<VansPcgAuthoredInstance> fixed, added;
    std::vector<VansPcgInstanceOverride> edits;
    bool Empty() const {return fixed.empty() && added.empty() && edits.empty();}
};

// 清单只复制此轻量值。payload 是 bootstrap 发布的不可变二进制，预览不回读作者文件。
struct VansPcgInstanceTile
{
    std::string content;
    std::uint32_t fixedCount=0, addedCount=0, editCount=0;
    VansPcgBounds influence;
    std::shared_ptr<const std::string> payload;
    std::string container;
};
using VansPcgInstanceTiles=std::map<VansPcgInstanceTileKey,VansPcgInstanceTile>;

bool PcgInstanceTileKey(const std::array<float,3>& position, VansPcgInstanceTileKey& key);
VansPcgBounds PcgInstanceTileBounds(const VansPcgInstanceTileKey& key);
bool BuildPcgInstanceTile(VansPlantCategory category, const VansPcgInstanceTileKey& key, const VansPcgInstanceTileRecords& records,
    VansPcgInstanceTile& tile, std::string& error);
bool ReadPcgInstanceTile(const VansPcgInstanceTileKey& key, const VansPcgInstanceTile& tile,
    VansPcgInstanceTileRecords& records, std::string& error);
bool BindPcgInstanceTiles(VansPcgInstanceTiles& tiles, const VansPcgInstanceTiles& published, std::string& error);
std::uint64_t PcgAuthoredInstanceCount(const VansPcgInstanceTiles& tiles, bool added);
struct VansPcgRecipeAsset;
struct VansPcgTileContainer {std::string content;std::shared_ptr<const std::string> payload;};
bool PackPcgInstanceTiles(VansPcgRecipeAsset& recipe,std::vector<VansPcgTileContainer>& containers,
    bool rebuildAll,std::string& error);
bool ReadPcgTileContainer(const std::string& bytes,const std::string& content,
    std::map<std::string,std::shared_ptr<const std::string>>& payloads,std::string& error);
void InvalidateChangedPcgContainers(VansPcgRecipeAsset& recipe,const VansPcgRecipeAsset& previous);
}
