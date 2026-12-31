"""Source closure and protected-owner checks for the published street, separate from image acceptance."""
import json,hashlib,sys
from pathlib import Path
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');M=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetContinuity344_20261205'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
m=read(E/'manifest.json');s=read(M/'Scenes/LightGoesOn.json');before=read(E/'before-scene.json')
assert sha(M/'Scenes/LightGoesOn.json')==m['sceneSHA256']
expected={**m['protected'],**{x['path']:x['sha256'] for x in m['files']}}
assert all(sha(M/p)==h for p,h in expected.items())
ids={e['id'] for e in s['entities']};assert len(ids)==len(s['entities'])
index={};duplicates=[]
for p in (M/'Assets').rglob('*.meta'):
 d=read(p);g=d.get('guid')
 if g in index:duplicates.append([g,str(p),str(index[g])])
 if g:index[g]=Path(str(p)[:-5])
assert not duplicates
issues=[];counts={};references=0
def ref(g,label):
 global references
 references+=1
 if g not in index:issues.append(label+' missing '+str(g))
for e in s['entities']:
 if e.get('parent'):assert e['parent']['entityGuid'] in ids
 for c in e['components']:
  if not c.get('enabled',True):continue
  typ=c['type'];d=c['data'];counts[typ]=counts.get(typ,0)+1
  if typ=='Script':assert (M/d['path']).is_file() and d['path'] not in ['Scripts/street341.lua','Scripts/street344_review.lua']
  if typ=='ModelRenderer':
   ref(d['model']['guid'],e['name'])
   for k in ['materialOverrides','submeshMaterialOverrides']:
    for a in d.get(k,{}).values():ref(a['guid'],e['name'])
  if typ=='Physics' and d.get('mesh'):ref(d['mesh'],e['name'])
materials=list((M/'Assets/Backdrop').rglob('*.mat'))
materials+=list((M/'Assets/Slice/StreetSurface344').rglob('*.mat'))
materials+=list((M/'Assets/Slice/StreetPaint344').rglob('*.mat'))
for p in materials:
 d=read(p)
 for field in d.get('textures',{}).values():
  for a in (field if isinstance(field,list)else [field]):
   if isinstance(a,dict) and a.get('guid'):ref(a['guid'],str(p.relative_to(M)))
assert not issues,issues
for key in ['globalIllumination','postProcess','weather','terrain']:assert s['settings'][key]==before['settings'][key],key
for key in ['physicalAtmosphere','volumetricClouds','skyLighting','planet']:assert s['settings']['environment'][key]==before['settings']['environment'][key],key
for name in ['SurvivalCharacter','MainCamera','SliceEncounter']:
 assert next(e for e in s['entities'] if e['name']==name)==next(e for e in before['entities'] if e['name']==name)
enemy='c16e34b3-3e44-58b1-b119-6a7438bc2a5f';assert next(e for e in s['entities'] if e['id']==enemy)==next(e for e in before['entities'] if e['id']==enemy)
layers=read(M/'ProjectSettings/PhysicsLayers.json')['collisionMatrix'];assert 'StreetBoundary' in layers['Player'] and 'StreetBoundary' not in layers['Camera']
for a,bs in layers.items():
 for b in bs:assert a in layers[b],(a,b)
lamps=[e for e in s['entities'] if e['name'].startswith('Street342_') and e['name'].endswith('_Light')];assert len(lamps)==3
for e in lamps:
 d=next(c['data'] for c in e['components'] if c['type']=='SpotLight');assert d['castShadows'] and d['shadowAffectsFog'] and d['shadowAffectsGI'] and d['shadowFallback']=='None' and d['shadowResolution']==1024
out={'date':'2026-12-05','status':'CPU_PASS_NATIVE_VISUAL_SEPARATE','sceneSHA256':m['sceneSHA256'],'protectedAndPublishedFiles':len(expected),'entities':len(ids),'enabledComponents':counts,'checkedReferences':references,'duplicateAssetGUIDs':duplicates,'referenceIssues':issues,'GICloudWeatherPostprocessTerrainExact':True,'heroEnemyMainCameraEncounterExact':True,'streetLights':3,'projectCameraFilterSymmetric':True,'scope':'Serialized assets, references, configuration and protected owners only. Does not claim visual, collision traversal, packaging or performance acceptance.'}
(E/'static-verification.json').write_text(json.dumps(out,ensure_ascii=False,indent=2)+'\n','utf8');print(json.dumps(out,ensure_ascii=False))
