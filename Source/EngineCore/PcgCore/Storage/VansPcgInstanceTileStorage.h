#pragma once
#include "../VansPcgRecipeAsset.h"
#include "../../AssetCore/Storage/VansStagedFileTransaction.h"
#include <filesystem>

namespace Vans
{
class VansPcgInstanceTileStorage
{
public:
    static std::filesystem::path Path(const std::filesystem::path& manifest,const std::string& content);
    static bool Load(const std::filesystem::path& manifest,VansPcgRecipeAsset& recipe,std::string& error);
    static bool Stage(const std::filesystem::path& manifest,const VansPcgRecipeAsset& recipe,
        std::vector<VansStagedFile>& files,std::string& error);
    static bool Verify(const std::filesystem::path& manifest,const VansPcgRecipeAsset& recipe,std::string& error);
    static bool Prune(const std::filesystem::path& manifest,const VansPcgRecipeAsset& recipe,std::string& error);
};
}
