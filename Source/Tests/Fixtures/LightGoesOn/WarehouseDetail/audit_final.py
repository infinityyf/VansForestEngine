"""Check authored scope, collision-only changes and runtime asset closure; no movement claims."""
from pathlib import Path
import sys,json,re,hashlib,collections
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/WarehouseDetail_20261211';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnWarehouseDetail_20261211';sys.path.insert(0,str(S))
from assets import read,save,sha
scene=read(P/'Scenes/LightGoesOn.json');base=read(E/'scene_before.json');baseIds={e['id']for e in base['entities']};preCollision=read(E/'scene_before_collision.json');publication=read(E/'collision_publication.json');by={e['id']:e for e in scene['entities']};assert len(by)==len(scene['entities'])
assert sha(P/'Scenes/LightGoesOn.json')==publication['afterSHA256'];assert all(scene[k]==base[k]for k in base if k!='entities')
componentIds=[c['id']for e in scene['entities']for c in e['components']];assert len(componentIds)==len(set(componentIds));assert not any(e['name'].startswith('TEMP_InspectionOnly_Warehouse_')for e in scene['entities'])
for e in scene['entities']:
 seen={e['id']};p=e['parent']
 while p:
  if p.get('kind')!='entity':assert e['id']in baseIds;break
  assert p.get('kind')=='entity'and p['entityGuid']in by and p['entityGuid']not in seen;seen.add(p['entityGuid']);p=by[p['entityGuid']]['parent']
removed={r['componentId']for r in publication['removed']};changed={r['componentId']:publication['meshGuidMap'][r['sourceGuid']]for r in publication['replaced']}
for e in preCollision['entities']:
 expected=json.loads(json.dumps(e));expected['components']=[c for c in expected['components']if c['id']not in removed]
 for c in expected['components']:
  if c['id']in changed:c['data']['mesh']=changed[c['id']]
 assert by[e['id']]==expected,e['name']
baseIds={e['id']for e in base['entities']};new=[e for e in scene['entities']if e['id']not in baseIds];assert len(new)==116 and all(e['name'].startswith('WarehouseDetail/')for e in new)
for e in base['entities']:
 assert{k:v for k,v in e.items()if k!='components'}=={k:v for k,v in by[e['id']].items()if k!='components'}
 assert[c for c in e['components']if c['type']!='Physics']==[c for c in by[e['id']]['components']if c['type']!='Physics']
changedFiles=[];baselineFiles=read(E/'baseline_files.json')
for name,r in baselineFiles.items():
 p=P/name
 if not p.is_file()or p.stat().st_size!=r['size']or sha(p)!=r['sha256']:changedFiles.append(name)
assert not changedFiles,changedFiles
index={};duplicates=[]
for p in(P/'Assets').rglob('*.meta'):
 m=read(p);g=m['guid']
 if g in index:duplicates.append(g)
 index[g]=p.with_suffix('')
assert not duplicates
def refs(x):
 out=set()
 if isinstance(x,dict):
  for k,v in x.items():
   if k=='guid'and isinstance(v,str):out.add(v)
   elif k=='mesh'and isinstance(v,str)and re.fullmatch(r'[0-9a-f-]{36}',v):out.add(v)
   else:out|=refs(v)
 elif isinstance(x,list):
  for v in x:out|=refs(v)
 return out
pending=set();missing=[]
for e in scene['entities']:
 for c in e['components']:
  if c['type']=='ModelRenderer':
   d=c['data'];pending|=refs({k:d[k]for k in ['model','materialOverrides','submeshMaterialOverrides']if k in d})
  elif c['type']=='Physics'and c['data'].get('mesh'):pending.add(c['data']['mesh'])
reached=set()
while pending:
 g=pending.pop()
 if g in reached:continue
 reached.add(g);p=index.get(g)
 if not p or not p.is_file():missing.append(g);continue
 if p.suffix=='.mat':pending|=refs(read(p))-reached
assert not missing,missing
formal=P/'Assets/Slice/WarehouseDetail20261211';own=[p for p in formal.rglob('*.meta')];orphans=[str(p)for p in own if read(p)['guid']not in reached];assert not orphans,orphans
for r in publication['shapeChecks']:
 if r['accepted']and r['structural']:assert r['newBlockedRaySamples']==0 and r['boundsErrorMetres']<.00002 and r['surfaceAreaRelativeChange']<r['surfaceAreaLimit']
for g in publication['meshGuidMap'].values():assert read(Path(str(index[g])+'.meta'))['settings']['buildRayTracingData']is False
services=read(E/'services_publication_recipe.json');types=collections.Counter(c['type']for e in new for c in e['components']);source=read(E/'source_readonly.json');assert source['unchanged']and source['files']==94
cleanupReports=[read(p)for p in E.glob('cleanup_*.json')if p.name in ['cleanup_source.json','cleanup_final.json']];deleted={(r['path'],r['sha256']):r for report in cleanupReports for r in report['deleted']};cleanupBytes=sum(r['bytes']for r in deleted.values())
report=dict(date='2026-12-11',scope='Static scene and dependencies; no gameplay, motion, combat or performance acceptance',sceneSHA256=sha(P/'Scenes/LightGoesOn.json'),originalEntities=len(base['entities']),newEntities=len(new),totalEntities=len(by),newComponentTypes=dict(types),originalNonPhysicsAndTransformsExact=True,originalPhysicsEditsExactlyMatchPublication=True,rootSettingsExact=True,baselineFilesChecked=len(baselineFiles),baselineFilesChanged=changedFiles,sourceUE=source,missingAssets=missing,duplicateGUIDs=duplicates,ownUnreferencedAssets=orphans,formalAssets=len(own),formalFileCount=sum(p.is_file()for p in formal.rglob('*')),formalBytes=sum(p.stat().st_size for p in formal.rglob('*')if p.is_file()),vents=services['vents'],wallDirtDecals=services['wallDirtDecals'],simplifiedCollisionSources=publication['simplifiedSourcesPublished'],collisionComponentsReplaced=publication['physicsComponentsReplaced'],fineCollidersRemoved=publication['finePhysicsComponentsRemoved'],reclaimedBytes=cleanupBytes,temporaryInspectionEntitiesRemoved=True,movementVerification=False)
save(E/'scope_asset_audit.json',report);print(json.dumps(report,ensure_ascii=True,indent=2))
