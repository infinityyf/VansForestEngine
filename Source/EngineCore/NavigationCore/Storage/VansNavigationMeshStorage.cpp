#include "VansNavigationMeshStorage.h"
#include "../Serialization/VansNavigationMeshCodec.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../AssetCore/Storage/VansStagedFileTransaction.h"
#include <new>

namespace Vans
{
bool VansNavigationMeshStorage::Load(const std::filesystem::path& path,
    std::shared_ptr<const VansNavigationMeshAsset>& asset, std::string& error)
try
{
    std::string bytes;
    return VansFileStorage::ReadAllBytes(path, bytes, error, VansNavigationMeshCodec::maximumAssetBytes) &&
        VansNavigationMeshCodec::Decode(bytes,asset,error);
}
catch(const std::bad_alloc&) { error="Navigation asset load allocation failed"; return false; }


bool VansNavigationMeshStorage::Save(const std::filesystem::path& path,
    const VansNavigationMeshAsset& asset, std::string& error)
{
    VansStagedFile stage;
    if (!StageSave(path, asset, stage, error)) return false;
    VansStagedFileTransaction transaction;
    transaction.Add(std::move(stage));
    return transaction.Publish(error);
}

bool VansNavigationMeshStorage::StageSave(const std::filesystem::path& path,
    const VansNavigationMeshAsset& asset, VansStagedFile& stage, std::string& error)
{
    std::string bytes;
    return VansNavigationMeshCodec::Encode(asset, bytes, error) &&
        VansFileStorage::StageWriteBytes(path, bytes, stage, error);
}
}
