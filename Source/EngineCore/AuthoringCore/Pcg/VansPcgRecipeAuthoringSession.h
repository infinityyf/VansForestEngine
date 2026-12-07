#pragma once
#include "../VansAssetDocumentRegistry.h"
#include "../../SceneCore/Serialization/VansVegetationConfigCodec.h"
#include "../../AssetCore/VansAssetObjectRepository.h"

namespace Vans
{
class VansPcgRecipeAuthoringSession final : public IVansAssetDocumentCompanion,
    public std::enable_shared_from_this<VansPcgRecipeAuthoringSession>
{
public:
    static std::shared_ptr<VansPcgRecipeAuthoringSession> Open(const VansAssetRecord& record,
        VansAssetObjectRepository& repository,std::string& error);
    bool Replace(VansPcgRecipeAsset recipe,std::string& error);
    bool IsDirty() const override;
    bool StageSave(std::vector<VansStagedFile>& files,std::string& error) override;
    bool ObservePublishedSave(std::string& error) override;
    void AdoptObservedSave() override;
private:
    bool Publish(const VansPcgRecipeAsset& recipe,std::string& error);
    bool Current(VansPcgRecipeAsset& recipe,std::string& error) const;
    VansAssetRecord m_Record;
    VansAssetObjectRepository* m_Repository=nullptr;
    std::shared_ptr<VansOpenAssetDocument> m_Document;
    VansPcgRecipeAsset m_Saved,m_Staged;
};
}
