#include "EngineAPIImpl.h"
#include "../../RenderCore/VansScene.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../SceneCore/Serialization/VansVegetationConfigCodec.h"
#include "../../PcgCore/VansPcgExecutor.h"
#include "../../PcgCore/VansPcgUpdatePlanner.h"
#include "../../AuthoringCore/Pcg/VansPcgRecipeAuthoringSession.h"
#include "../../PcgCore/VansPcgTerrainSurface.h"
#include "../../TerrainCore/VansTerrainAsset.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Vans::EditorAPI
{
namespace {
struct InstanceDocument {
 std::shared_ptr<VansOpenAssetDocument> document;
 VansVegetationConfigAsset asset;
 VansPcgRegion* region=nullptr;
 VansPcgLayer* layer=nullptr;
 bool Open(const PcgBrushTarget& target,std::string& error) {
  VansAssetGuid guid;VansAssetGuid::TryParse(target.recipeGuid,guid);
  const auto* database=VansProjectManager::Get().GetAssetDatabase();
  const auto record=database?database->Find(guid):std::nullopt;
  if (!record || record->type!=VansAssetType::VegetationConfig) {error="The PCG recipe is unavailable.";return false;}
  document=VansAssetDocumentRegistry::Get().GetOrOpen(record->sourcePath);
  if (!document || !VansVegetationConfigCodec::Decode(document->sourceDocument.SerializedRootSnapshot(),asset,error)) return false;
  const auto published=VansProjectManager::Get().GetAssetObjectRepository().ResolveLatest<VansVegetationConfigAsset>(guid);
  if(!published || !BindPcgRecipeTiles(asset.config,published->config,error))return false;
  for (auto& r:asset.config.regions) if (r.id==target.regionId) {
   region=&r;for (auto& l:r.layers) if (l.id==target.layerId) {layer=&l;return true;}
  }
  error="The distribution layer no longer exists.";return false;
 }
};
}
PcgInstanceSnapshot EngineAPIImpl::GetPcgInstances(const PcgBrushTarget& target,uint64_t offset)
{
 PcgInstanceSnapshot result;result.offset=offset;
 InstanceDocument source;if (!source.Open(target,result.message)) return result;
 result.documentState=source.document->sourceDocument.CurrentStateId();
 const auto& layer=*source.layer;
 const auto append=[&](PcgInstanceItem item) {
  if (result.total>=offset && result.items.size()<128) result.items.push_back(std::move(item));
  ++result.total;
 };
 std::unordered_set<std::string> authored,seenOverrides;
 std::vector<VansPcgInstanceOverride> overrides;
 for(const auto& [key,tile]:layer.instanceTiles) {
  // 固定模式只解码当前页；总数直接读取 tile 目录。
  const auto count=std::uint64_t(tile.fixedCount)+tile.addedCount;
  if(layer.source==VansPcgSourceMode::Fixed && !tile.editCount &&
      (result.total+count<=offset || result.items.size()>=128)) {result.total+=count;continue;}
  VansPcgInstanceTileRecords records;
  if(!ReadPcgInstanceTile(key,tile,records,result.message))return result;
  for(const auto* list:{&records.fixed,&records.added})for(const auto& entry:*list) {
   PcgInstanceItem item;item.id=VansPcgPointGenerator::PointIdText(VansPcgPointGenerator::AuthoredInstanceId(source.region->id,layer.id,entry.id));
   item.authoredId=entry.id;item.variant=entry.variant;item.position=entry.position;item.sourcePosition=entry.position;
   item.rotation=entry.rotation;item.scale=entry.scale;item.origin=list==&records.fixed?PcgInstanceOrigin::Fixed:PcgInstanceOrigin::Added;
   authored.insert(item.id);append(std::move(item));
  }
  overrides.insert(overrides.end(),records.edits.begin(),records.edits.end());
 }
 const auto& repository=VansProjectManager::Get().GetAssetObjectRepository();
 VansPcgRecipeAsset selected;selected.name=source.asset.config.name;selected.regions={*source.region};selected.regions[0].layers={layer};
 const auto generated=layer.source==VansPcgSourceMode::Fixed?VansPcgExecutionResult{}:VansPcgExecutor::Generate(selected,repository,[&](const VansPcgSurfaceBinding& binding,std::string& error) {
  return CreatePcgTerrainSurface((m_Scene?static_cast<VansGraphics::VansScene*>(m_Scene)->ResolveEffectiveTerrain(binding.terrain):repository.ResolveLatest<VansTerrainAsset>(binding.terrain)),error);
 },std::nullopt,m_Scene?static_cast<VansGraphics::VansScene*>(m_Scene)->GetSplineFieldSnapshot():nullptr);
 if (!generated) result.message="Author edits available; generation failed: "+generated.error;
 else for (const auto& output:generated.layers) for (const auto& point:output.points) {
  const auto id=VansPcgPointGenerator::PointIdText(point.id);if (authored.count(id)) continue;
  PcgInstanceItem item;item.id=id;item.variant=output.variantIds[point.variantIndex];
  item.position=point.position;item.sourcePosition=point.position;item.rotation=point.rotation;item.scale=point.scale;
  const auto edit=std::find_if(overrides.begin(),overrides.end(),[&](const auto& e){return e.target==id;});
  if (edit!=overrides.end()) {seenOverrides.insert(id);item.locked=edit->kind==VansPcgOverrideKind::Lock;item.sourcePosition=edit->anchor;}
  append(std::move(item));
 }
 for (const auto& edit:overrides) if (!seenOverrides.count(edit.target)) {
  PcgInstanceItem item;item.id=edit.target;item.variant=edit.variant;item.origin=PcgInstanceOrigin::Override;
  item.removed=edit.kind==VansPcgOverrideKind::Remove;item.locked=edit.kind==VansPcgOverrideKind::Lock;
  item.orphan=!item.removed && !item.locked;item.sourcePosition=edit.anchor;item.position=edit.position;item.rotation=edit.rotation;item.scale=edit.scale;
  append(std::move(item));
 }
 result.success=true;return result;
}
PcgEditorOperationResult EngineAPIImpl::EditPcgInstance(const PcgInstanceEditRequest& request)
{
 if (m_PlayState!=EnginePlayState::Edit) return {false,"Edit instances in Edit mode."};
 InstanceDocument source;std::string error;if (!source.Open(request.target,error)) return {false,error};
 if (source.layer->locked) return {false,"Unlock the layer before editing instances."};
 if (source.document->sourceDocument.CurrentStateId()!=request.documentState) return {false,"The recipe changed. Refresh the instance list first."};
 const auto finished=FinishPcgStroke(false);if (!finished.success) return finished;
 auto& layer=*source.layer;const auto& item=request.instance;
 const auto plant=VansProjectManager::Get().GetAssetObjectRepository().ResolveLatest<VansPlantTypeAsset>(layer.plant);
 const auto validVariant=[&] {return plant && std::any_of(plant->variants.begin(),plant->variants.end(),[&](const auto& v){return v.id==item.variant;});};
 std::map<VansPcgInstanceTileKey,VansPcgInstanceTileRecords> changed;
 const auto openTile=[&](const VansPcgInstanceTileKey& key)->VansPcgInstanceTileRecords* {
  auto entry=changed.find(key);if(entry!=changed.end())return &entry->second;
  VansPcgInstanceTileRecords records;const auto old=layer.instanceTiles.find(key);
  if(old!=layer.instanceTiles.end() && !ReadPcgInstanceTile(key,old->second,records,error))return nullptr;
  return &changed.emplace(key,std::move(records)).first->second;
 };
 VansPcgInstanceTileKey originalKey,destinationKey;
 if(!PcgInstanceTileKey(item.sourcePosition,originalKey) || !PcgInstanceTileKey(item.position,destinationKey))
  return {false,"Invalid instance position."};
 if(request.action==PcgInstanceAction::Add || request.action==PcgInstanceAction::AddFixed)originalKey=destinationKey;
 auto* original=openTile(originalKey);if(!original)return {false,error};
 const auto clearOverride=[&] {auto& edits=original->edits;edits.erase(std::remove_if(edits.begin(),edits.end(),[&](const auto& e){return e.target==item.id;}),edits.end());};
 if(request.action==PcgInstanceAction::Add || request.action==PcgInstanceAction::AddFixed) {
  if(!validVariant())return {false,"Choose an existing plant variant."};
  auto* destination=openTile(destinationKey);if(!destination)return {false,error};
  VansPcgAuthoredInstance entry;entry.id=VansAssetGuid::New().ToString();entry.variant=item.variant;
  entry.position=item.position;entry.rotation=item.rotation;entry.scale=item.scale;
  (request.action==PcgInstanceAction::AddFixed?destination->fixed:destination->added).push_back(std::move(entry));
 } else if(request.action==PcgInstanceAction::ResetOverride)clearOverride();
 else if(item.origin==PcgInstanceOrigin::Fixed || item.origin==PcgInstanceOrigin::Added) {
  auto& list=item.origin==PcgInstanceOrigin::Fixed?original->fixed:original->added;
  const auto found=std::find_if(list.begin(),list.end(),[&](const auto& entry){return entry.id==item.authoredId;});
  if(found==list.end())return {false,"The authored instance no longer exists."};
  if(request.action==PcgInstanceAction::Remove){list.erase(found);clearOverride();}
  else if(request.action==PcgInstanceAction::Transform) {
   if(!validVariant())return {false,"Choose an existing variant."};
   auto entry=*found;list.erase(found);entry.variant=item.variant;entry.position=item.position;entry.rotation=item.rotation;entry.scale=item.scale;
   auto* destination=openTile(destinationKey);if(!destination)return {false,error};
   (item.origin==PcgInstanceOrigin::Fixed?destination->fixed:destination->added).push_back(std::move(entry));
  } else return {false,"Authored instances already retain their transforms."};
 } else {
  std::uint64_t id=0;if(!VansPcgPointGenerator::ReadPointIdText(item.id,id))return {false,"Select a stable instance ID."};
  VansPcgInstanceOverride edit;edit.target=item.id;edit.anchor=item.sourcePosition;
  edit.position=item.position;edit.rotation=item.rotation;edit.scale=item.scale;
  if(request.action==PcgInstanceAction::Remove)edit.kind=VansPcgOverrideKind::Remove;
  else if(request.action==PcgInstanceAction::Lock || (request.action==PcgInstanceAction::Transform && item.locked)) {
   if(!validVariant())return {false,"Choose an existing variant."};edit.kind=VansPcgOverrideKind::Lock;edit.variant=item.variant;
  } else if(request.action==PcgInstanceAction::Transform)edit.kind=VansPcgOverrideKind::Transform;
  else return {false,"Unknown instance operation."};
  clearOverride();original->edits.push_back(std::move(edit));
 }
 std::set<std::pair<std::int64_t,std::int64_t>> cells;
 const auto includeTile=[&](const VansPcgInstanceTileKey& key) {
  const auto bounds=PcgInstanceTileBounds(key);const double size=source.region->cellSize;
  const auto minX=std::int64_t(std::floor(double(bounds.min[0])/size)),maxX=std::int64_t(std::ceil(double(bounds.max[0])/size));
  const auto minZ=std::int64_t(std::floor(double(bounds.min[1])/size)),maxZ=std::int64_t(std::ceil(double(bounds.max[1])/size));
  if(double(maxX-minX)*double(maxZ-minZ)>1048576)return false;
  for(auto x=minX;x<maxX;++x)for(auto z=minZ;z<maxZ;++z)cells.insert({x,z});return true;
 };
 for(const auto& [key,records]:changed) {
  if(!includeTile(key))return {false,"Instance edit exceeds the cell work budget."};
  const auto includeEdits=[&](const auto& edits) {
   for(const auto& edit:edits){VansPcgInstanceTileKey target;if(!PcgInstanceTileKey(edit.position,target) || !includeTile(target))return false;}return true;
  };
  const auto previous=layer.instanceTiles.find(key);
  if(previous!=layer.instanceTiles.end()) {
   VansPcgInstanceTileRecords old;
   if(!ReadPcgInstanceTile(key,previous->second,old,error) || !includeEdits(old.edits))return {false,error};
  }
  if(!includeEdits(records.edits))return {false,"Override extent is invalid."};
  if(records.Empty())layer.instanceTiles.erase(key);
  else {VansPcgInstanceTile tile;if(!BuildPcgInstanceTile(layer.category,key,records,tile,error))return {false,error};layer.instanceTiles[key]=std::move(tile);}
 }
 const auto session=OpenPcgRecipeAuthoring(request.target.recipeGuid,error);
 if(!session || !session->Replace(source.asset.config,error))return {false,error};
 if(m_Scene && request.target.recipeGuid==m_PcgSceneRecipeGuid) {
  VansPcgUpdatePlan plan;const auto& repository=VansProjectManager::Get().GetAssetObjectRepository();
  auto& scene=*static_cast<VansGraphics::VansScene*>(m_Scene);
  if(!VansPcgUpdatePlanner::PlanLayerCells(source.asset.config.name,*source.region,layer,repository,
      [&](const VansPcgSurfaceBinding& binding,std::string& message){return CreatePcgTerrainSurface(scene.ResolveEffectiveTerrain(binding.terrain),message);},
      cells,scene.GetSplineFieldSnapshot(),plan,error))return {true,"Edit retained; preview failed: "+error};
  for(auto& update:plan.updates)scene.QueueVegetationUpdate(std::make_shared<const VansPcgBatchUpdate>(std::move(update)));
 }
 return {true,"Instance tiles updated. Save recipe to keep the edit."};
}
}
