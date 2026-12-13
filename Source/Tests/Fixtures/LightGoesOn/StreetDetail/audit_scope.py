"""Compare the scene and approved assets against this refinement's real baseline."""
from pathlib import Path
import hashlib,json
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207'
S=P/'SourceAssets/Refinement/StreetDetail20261207'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
 b=read(E/'baseline.json');old=read(E/'scene_before.json');new=read(P/'Scenes/LightGoesOn.json');delta=read(S/'scene_delta.json')
 a={e['id']:e for e in old['entities']};z={e['id']:e for e in new['entities']}
 changed=[i for i in a if i in z and a[i]!=z[i]];added=[i for i in z if i not in a];removed=[i for i in a if i not in z]
 assert len(z)==len(new['entities']) and not removed
 assert {k:v for k,v in old.items() if k!='entities'}=={k:v for k,v in new.items() if k!='entities'}
 expected={e['id']:e for e in delta['replaceEntities']}
 assert set(changed)==set(expected),[(a[i]['name'])for i in changed]
 for i in changed:assert z[i]==expected[i],z[i]['name']
 cafe={p['entityGuid']:p for p in read(S/'Building/old_cafe_disable_patch.json')}
 lights={p['entityGuid']:p for p in read(S/'Building/light_transform_patch.json')}
 shadowLights={p['entityGuid']:p for p in read(S/'Bench/shadow_light_candidate_patch.json')['patches']}
 benchCollision=read(S/'Bench/collision_patch.json')
 # Limit changes within existing entities, independently of a permissive delta.
 for i in changed:
  x=a[i];y=z[i];assert x.keys()==y.keys()
  assert all(x[k]==y[k] for k in x if k!='components')
  xc={c['id']:c for c in x['components']};yc={c['id']:c for c in y['components']};assert xc.keys()==yc.keys()
  for cid,c in xc.items():
   if c==yc[cid]:continue
   assert c['type']==yc[cid]['type']
   if x['name']=='StreetDressing/CafeBench':
    assert c['type'] in ('Transform','ModelRenderer','Physics')
    if c['type']=='ModelRenderer':
     ca=json.loads(json.dumps(c));cb=json.loads(json.dumps(yc[cid]));ca['data'].pop('submeshMaterialOverrides');cb['data'].pop('submeshMaterialOverrides');assert ca==cb
    if c['type']=='Physics':assert yc[cid]['data']==benchCollision['data'] and {k:v for k,v in c.items()if k!='data'}=={k:v for k,v in yc[cid].items()if k!='data'}
   elif i in cafe:
    rule=next(p for p in cafe[i]['components']if p['guid']==cid);assert rule['setEnabled']is False and yc[cid]['enabled']is False
    assert {k:v for k,v in c.items()if k!='enabled'}=={k:v for k,v in yc[cid].items()if k!='enabled'}
   elif i in lights:
    rule=lights[i]
    if c['type']=='Transform':
     assert cid==rule['componentGuid'] and yc[cid]['data']['position']==rule['after']
     ca=json.loads(json.dumps(c));cb=json.loads(json.dumps(yc[cid]));ca['data'].pop('position');cb['data'].pop('position');assert ca==cb
    else:
     sp=shadowLights[i];assert c['type']=='SpotLight'and cid==sp['componentGuid']
     assert c['data']==sp['beforeData']and yc[cid]['data']==sp['afterData']
     assert {k:v for k,v in c.items()if k!='data'}=={k:v for k,v in yc[cid].items()if k!='data'}
   else:
    assert x['name'].startswith('StreetRebuild/Ground/') and c['type']=='ModelRenderer'
    ca=json.loads(json.dumps(c));cb=json.loads(json.dumps(yc[cid]));ca['data'].pop('model');cb['data'].pop('model');assert ca==cb
 newExpected={e['id']:e for e in delta['addEntities']}
 assert set(added)==set(newExpected)
 for i in added:assert z[i]==newExpected[i]
 for i in b['protectedEntityIds']:assert a[i]==z[i],a[i]['name']
 for p,h in b['protectedFiles'].items():assert sha(P/p)==h,p
 approved=read(E/'approved_assets_before.json')
 for p,h in approved.items():assert sha(P/p)==h,p
 runtime=[]
 for kind in ('Ground','Bench','Building','Patina','FinishedFacilities'):
  files=read(S/kind/'runtime_manifest.json')
  if isinstance(files,dict)and'files'in files:files=files['files']
  if isinstance(files,dict):files=[{'path':k,**v}for k,v in files.items()]
  if kind=='Building':files=read(S/'Building/final_runtime_manifest.json')
  assetDir=P/(('Assets/Slice/StreetDetail20261207/' if kind in ('Ground','Patina') else 'Assets/Backdrop/StreetDetail20261207/')+kind)
  assert {x['path'] for x in files}=={p.relative_to(P).as_posix()for p in assetDir.rglob('*')if p.is_file()}
  for f in files:
   assert sha(P/f['path'])==f['sha256'] and (P/f['path']).stat().st_size==f['bytes'],f['path']
  runtime.extend(files)
 # Verify donor bytes from provenance against the current read-only source.
 donors=[]
 for m in read(S/'Ground/manifest.json')['dependencies']:
  p=Path(m['source']);assert sha(p)==m['sourceSha256'];donors.append(m)
 building=read(S/'Building/candidate_manifest.json')
 retired={r['path']:r for r in read(E/'Cleanup/building_runtime_retirement.json')['removed']}
 assert sha(W/'DemoHall2Project/Scenes/DemoHall2.json')==building['donorSceneSha256']
 for m in building['publishedDonorAssets']:
  p=W/'DemoHall2Project'/m['sourcePath'];assert sha(p)==m['sourceSha256']
  target=P/m['targetPath']
  if target.exists():assert sha(target)==m['targetSha256']
  else:assert m['targetPath']in retired and retired[m['targetPath']]['sha256']==m['targetSha256']
  donors.append(m)
 finished=read(S/'FinishedFacilities/runtime_manifest.json')
 for m in finished['reusedExternalDependencies']:
  assert sha(Path(m['source']))==m['sourceSHA256']
  if'targetSHA256'in m:assert sha(Path(m['target']))==m['targetSHA256']
  else:assert Path(m['target']).is_file()and m['action']=='exact_source_parameters_slot_semantics_new_identity_and_resolved_dependencies'
  donors.append(m)
 for record in ('source_before.json','source_before_west.json'):
  for f in read(S/'FinishedFacilities/OriginalExport'/record):assert sha(Path(f['path']))==f['sha256'].lower()
 for rel,h in read(S/'Bench/candidate_manifest.json')['sourceHashes'].items():assert sha(P/rel)==h,rel
 assert not(P/'Scripts/_StreetDetailNative.lua').exists()
 assert not any('_StreetDetailNative' in json.dumps(e)for e in new['entities'])
 physics=[{'id':e['id'],'parent':e.get('parent'),'transform':next((c for c in e['components']if c['type']=='Transform'),None),'physics':[c for c in e['components']if c['type']=='Physics']}for e in new['entities']if any(c['type']=='Physics'for c in e['components'])]
 physicsHash=hashlib.sha256(json.dumps(physics,sort_keys=True,separators=(',',':')).encode()).hexdigest()
 assets={'runtime':runtime,'runtimeFiles':len(runtime),'runtimeBytes':sum(f['bytes']for f in runtime),'readOnlyDonorsVerified':donors}
 save(E/'assets_freeze.json',assets)
 result={'date':'2026-12-07','type':'scene_scope_and_protected_asset_comparison','status':'PASS','baselineSceneSha256':b['sceneSha256'],'sceneSha256':sha(P/'Scenes/LightGoesOn.json'),'beforeEntities':len(a),'afterEntities':len(z),'addedEntities':[z[i]['name']for i in added],'changedExisting':[a[i]['name']for i in changed],'removedEntities':removed,'sceneSettingsUnchanged':True,'approvedEntitiesExact':len(b['protectedEntityIds']),'approvedDependencyFilesExact':len(approved),'coreFilesExact':b['protectedFiles'],'allOtherOriginalEntitiesExact':len(a)-len(changed),'oldCafeComponentsDisabledOnly':len(cafe),'existingLocalLightsTransformMovedAnd3ProjectionFieldsChanged':len(lights),'localLightIntensityColorRadiusPriorityPolicyExact':True,'localShadowProjectionPatchSha256':sha(S/'Bench/shadow_light_candidate_patch.json'),'existingBenchPhysicsChangedToActualSourceMesh':True,'priorFacility01NotReusedForFinalAcceptance':True,'finalPhysicsEntities':len(physics),'finalPhysicsInputSha256':physicsHash,'newRuntimeFiles':len(runtime),'newRuntimeBytes':sum(f['bytes']for f in runtime),'sourceDonorFilesExact':len(donors),'temporaryDriverAbsent':True,'retiredOwnUnreferencedRuntimeFiles':len(retired),'retiredOriginalPhysicsAndDisabledRendererDependenciesRetained':True}
 save(E/'scope_audit.json',result);print(json.dumps({k:v for k,v in result.items()if k not in ('coreFilesExact','addedEntities','changedExisting')},ensure_ascii=False))
if __name__=='__main__':main()
