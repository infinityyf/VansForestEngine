"""Actual original flashlight in B1/B2; optional temporary fallback=None proves atlas-only shadows."""
from pathlib import Path
import sys,importlib.util,json,hashlib
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location('detail',F.parent/'StreetDetail/run_native.py')
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.F=F;base.E=base.W/'EngineDoc/07_Evidence/Rendering/LightGoesOnTorchShadow_20261208'
atlas_only='--atlas-only'in sys.argv
if atlas_only:sys.argv.remove('--atlas-only')
scene=base.P/'Scenes/LightGoesOn.json';formal=scene.read_bytes();original=json.loads(formal.decode('utf-8-sig'))
baseline=json.loads((base.E/'baseline.json').read_text('utf-8-sig'))
def files():return{r:base.sha(base.P/r)for r in baseline['productionFiles']}
base.own_runtime_files=files
oldsave=base.save
def save(path,data):
 if path.name=='run.json':data.update(date='2026-12-08',kind='original_character_torch_room_shadow',trueFormalSceneSha256=hashlib.sha256(formal).hexdigest(),explicitActorPlacement=True,ordinaryTraversalAcceptance=False,diagnosticLensSeparate=True,atlasOnlyDiagnostic=atlas_only,onlyTemporaryLightConfigChange='shadowFallback=None'if atlas_only else None)
 if path==base.E/'coordination.json':
  data.update(date='2026-12-08',owner='01a24e56-5a81-7ac2-84c2-0db143d8bc38',currentFollowupEvidence=str(base.E))
  for rel in('LightGoesOnPhoneGround_20261208','LightGoesOnStreetCurb_20261207','LightGoesOnStreetAccumulation_20261207'):
   oldsave(base.W/'EngineDoc/07_Evidence/Projects'/rel/'coordination.json',data)
 return oldsave(path,data)
base.save=save
if __name__=='__main__':
 assert not base.ps('Get-Process ForestEditor,ForestRuntime,ForestContractTests,renderdoccmd,qrenderdoc -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress').stdout.strip(),'Native process busy'
 for rel in('Projects/LightGoesOnSidewalkDecals_20261207','Animation/LightGoesOnEnemyKimodoAttacks_20261207'):
  assert json.loads((base.W/'EngineDoc/07_Evidence'/rel/'coordination.json').read_text('utf-8-sig'))['nativeLease']['released'],rel
 variant=formal
 if atlas_only:
  torch=next(c for e in original['entities']if e['name']=='Survival_Pistol_Flashlight'for c in e['components']if c['type']=='SpotLight')
  old_fallback=torch['data']['shadowFallback'];torch['data']['shadowFallback']='None'
  variant=(json.dumps(original,ensure_ascii=False,indent=2)+'\n').encode('utf8')
  scene.write_bytes(variant)
 try:base.main()
 finally:
  if atlas_only:
   if scene.read_bytes()==variant:scene.write_bytes(formal)
   else:
    current=json.loads(scene.read_text('utf-8-sig'))
    t=next(c for e in current['entities']if e['name']=='Survival_Pistol_Flashlight'for c in e['components']if c['type']=='SpotLight')
    assert t['data']['shadowFallback']=='None','Concurrent torch setting changed; do not overwrite'
    t['data']['shadowFallback']=old_fallback;oldsave(scene,current)
   run=sys.argv[sys.argv.index('--run')+1];f=base.E/run/'run.json'
   if f.exists():
    d=json.loads(f.read_text('utf-8-sig'));d['trueFormalSceneRestored']=base.sha(scene)==hashlib.sha256(formal).hexdigest();oldsave(f,d)
