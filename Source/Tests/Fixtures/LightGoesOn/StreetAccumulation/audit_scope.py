"""Validate the actual accumulated formal scene, original entities, protected files and declared runtime."""
from pathlib import Path
import json,hashlib
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207'
OLD=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207'
S=P/'SourceAssets/Refinement/StreetAccumulation20261207'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
 baseline=read(E/'baseline.json');before=read(E/'scene_before.json');current=read(P/'Scenes/LightGoesOn.json')
 a={e['id']:e for e in before['entities']};b={e['id']:e for e in current['entities']}
 assert len(b)==len(current['entities']) and not a.keys()-b.keys()
 for i in a:assert a[i]==b[i],a[i]['name']
 assert {k:v for k,v in before.items()if k!='entities'}=={k:v for k,v in current.items()if k!='entities'}
 for rel,h in baseline['coreFiles'].items():assert sha(P/rel)==h,rel
 prior=read(OLD/'freeze.json')
 for r in prior['runtimeFiles']:assert sha(P/r['path'])==r['sha256'],r['path']
 approved=read(OLD/'approved_assets_before.json')
 for rel,h in approved.items():assert sha(P/rel)==h,rel
 delta=read(S/'scene_delta.json');assert not delta['replaceEntities']
 expected={e['id']:e for e in delta['addEntities']};actual={i:b[i]for i in b.keys()-a.keys()}
 assert actual==expected,'Published entities must match the reviewed current additive delta'
 runtime=read(E/'runtime_manifest.json');paths=set()
 for r in runtime:
  assert sha(P/r['path'])==r['sha256'] and(P/r['path']).stat().st_size==r['bytes'],r['path'];paths.add(r['path'])
 actualPaths={p.relative_to(P).as_posix()for root in ('Assets/Slice/StreetAccumulation20261207','Assets/Backdrop/StreetAccumulation20261207')for p in(P/root).rglob('*')if p.is_file()}
 assert paths==actualPaths,'No undeclared new runtime files'
 for r in prior['engineSourceAndBinaries']:
  if r['path'].endswith(('.cpp','.h','.exe')):assert sha(W/r['path'])==r['sha256'],r['path']
 assert not(P/'Scripts/_StreetDetailNative.lua').exists() and not(P/'Scripts/_StreetDetailNative.lua.meta').exists()
 assert not any('_StreetDetailNative'in json.dumps(e)for e in current['entities'])
 physics=[{'id':e['id'],'parent':e.get('parent'),'transform':next((c for c in e['components']if c['type']=='Transform'),None),'physics':[c for c in e['components']if c['type']=='Physics']}for e in current['entities']if any(c['type']=='Physics'for c in e['components'])]
 result={'date':'2026-12-07','type':'additive_scene_and_protected_original_scope','status':'PASS','baselineSceneSha256':baseline['sceneSha256'],'sceneSha256':sha(P/'Scenes/LightGoesOn.json'),'originalEntitiesExact':len(a),'entities':len(b),'addedEntities':len(actual),'removedOriginalEntities':0,'modifiedOriginalEntities':0,'sceneSettingsExact':True,'coreFilesExact':baseline['coreFiles'],'priorRuntimeFilesExact':len(prior['runtimeFiles']),'approvedDependencyFilesExact':len(approved),'runtimeFiles':len(runtime),'runtimeBytes':sum(x['bytes']for x in runtime),'engineGIAndOfficialBinariesUnchanged':True,'physicsEntities':len(physics),'physicsInputSha256':hashlib.sha256(json.dumps(physics,sort_keys=True,separators=(',',':')).encode()).hexdigest(),'temporaryDriverAbsent':True}
 save(E/'scope_audit.json',result);print(json.dumps(result,ensure_ascii=False))
if __name__=='__main__':main()
