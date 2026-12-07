#include "VansPcgRecipeAuthoringSession.h"
#include "../VansAssetDocumentEditService.h"
#include "../../PcgCore/Storage/VansPcgInstanceTileStorage.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../SceneCore/VansAssetObjectBootstrapper.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"

namespace Vans
{
std::shared_ptr<VansPcgRecipeAuthoringSession> VansPcgRecipeAuthoringSession::Open(const VansAssetRecord& record,
    VansAssetObjectRepository& repository,std::string& error)
{
    auto document=VansAssetDocumentRegistry::Get().GetOrOpen(record.sourcePath);
    if(!document || !document->sourceDocument.IsLoaded()){error="Cannot open vegetation authoring document";return {};}
    if(auto companion=document->companion.lock())
    {
        auto existing=std::dynamic_pointer_cast<VansPcgRecipeAuthoringSession>(companion);
        if(!existing || existing->m_Repository!=&repository || existing->m_Record.guid!=record.guid)
        {error="Vegetation document already has a different companion";return {};}
        return existing;
    }
    auto self=std::shared_ptr<VansPcgRecipeAuthoringSession>(new VansPcgRecipeAuthoringSession());
    self->m_Record=record;self->m_Repository=&repository;self->m_Document=std::move(document);
    if(!self->Current(self->m_Saved,error))return {};
    self->m_Document->companion=self;return self;
}
bool VansPcgRecipeAuthoringSession::Current(VansPcgRecipeAsset& recipe,std::string& error) const
{
    VansVegetationConfigAsset decoded;
    if(!VansVegetationConfigCodec::Decode(m_Document->sourceDocument.SerializedRootSnapshot(),decoded,error))return false;
    const auto asset=m_Repository->ResolveLatest<VansVegetationConfigAsset>(m_Record.guid);
    if(!asset || !BindPcgRecipeTiles(decoded.config,asset->config,error))return false;
    recipe=std::move(decoded.config);return true;
}
bool VansPcgRecipeAuthoringSession::Publish(const VansPcgRecipeAsset& recipe,std::string& error)
{
    auto asset=std::make_shared<VansVegetationConfigAsset>();asset->config=recipe;
    auto hash=ContinueUint64LittleEndianFnv1a64(AssetObjectContentHash(m_Record),m_Document->sourceDocument.CurrentStateId());
    const auto text=[&](const std::string& value){hash=ContinueUint64LittleEndianFnv1a64(hash,value.size());hash=ContinueMemoryFnv1a64(hash,value.data(),value.size());};
    for(const auto& region:recipe.regions)
    {
        text(region.id);
        for(const auto& layer:region.layers)
        {
            text(layer.id);
            for(const auto& item:layer.instanceTiles)
            {hash=ContinueUint64LittleEndianFnv1a64(hash,std::uint64_t(item.first.x));hash=ContinueUint64LittleEndianFnv1a64(hash,std::uint64_t(item.first.z));text(item.second.content);}
        }
    }
    if(!m_Repository->Publish(m_Record.guid,VansAssetType::VegetationConfig,hash,
        std::shared_ptr<const VansVegetationConfigAsset>(std::move(asset)),recipe.Dependencies(),error).IsValid())return false;
    return VansAssetObjectBootstrapper::PublishMetadataSerialized(m_Record,
        m_Document->metaDocument.SerializedRootSnapshot(),hash,*m_Repository,error);
}
bool VansPcgRecipeAuthoringSession::Replace(VansPcgRecipeAsset recipe,std::string& error)
{
    VansPcgRecipeAsset before;if(!Current(before,error))return false;
    for(const auto& region:recipe.regions)for(const auto& layer:region.layers)
        if(layer.budget.maxInstances && layer.source==VansPcgSourceMode::Fixed &&
            PcgAuthoredInstanceCount(layer.instanceTiles,false)+PcgAuthoredInstanceCount(layer.instanceTiles,true)>layer.budget.maxInstances)
        {error="PCG authored layer instance budget exceeded";return false;}
    InvalidateChangedPcgContainers(recipe,before);
    VansSerializedValue root;if(!VansVegetationConfigCodec::Encode(recipe,root,error))return false;
    if(SerializedValuesEqual(root,m_Document->sourceDocument.SerializedRootSnapshot())){error="Vegetation instance data is unchanged";return false;}
    if(!Publish(recipe,error))return false;
    const auto previous=std::make_shared<const VansPcgRecipeAsset>(std::move(before));
    const auto next=std::make_shared<const VansPcgRecipeAsset>(std::move(recipe));
    const std::weak_ptr<VansPcgRecipeAuthoringSession> weak=shared_from_this();
    const auto restore=[weak](const auto& value)
    {const auto self=weak.lock();std::string message;return self && self->Publish(*value,message);};
    const auto result=VansAssetDocumentEditService::RecordExternalEdit(m_Document->sourceDocument,std::move(root),
        [restore,previous]{return restore(previous);},[restore,next]{return restore(next);});
    if(!result){std::string rollback;if(!Publish(*previous,rollback))VANS_LOG_ERROR("[PCG] "<<rollback);error=result.message;return false;}
    return true;
}
bool VansPcgRecipeAuthoringSession::IsDirty() const
{
    VansPcgRecipeAsset current;std::string error;if(!Current(current,error))return true;
    const auto contents=[](const auto& recipe)
    {std::vector<std::string> values;for(const auto& region:recipe.regions)for(const auto& layer:region.layers)
        for(const auto& item:layer.instanceTiles)values.push_back(region.id+"/"+layer.id+"/"+item.second.content);return values;};
    return contents(current)!=contents(m_Saved);
}
bool VansPcgRecipeAuthoringSession::StageSave(std::vector<VansStagedFile>& files,std::string& error)
{return Current(m_Staged,error) && VansPcgInstanceTileStorage::Stage(m_Record.sourcePath,m_Staged,files,error);}
bool VansPcgRecipeAuthoringSession::ObservePublishedSave(std::string& error)
{return VansPcgInstanceTileStorage::Verify(m_Record.sourcePath,m_Staged,error);}
void VansPcgRecipeAuthoringSession::AdoptObservedSave()
{
    m_Saved=std::move(m_Staged);std::string error;
    if(!VansPcgInstanceTileStorage::Prune(m_Record.sourcePath,m_Saved,error))VANS_LOG_ERROR("[PCG] "<<error);
}
}
