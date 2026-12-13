"""Current formal scene, explicit inspection camera only, unchanged gameplay/lighting."""
from pathlib import Path
import sys, importlib.util, json
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location('detail',F.parent/'StreetDetail/run_native.py')
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.F=F;base.E=base.W/'EngineDoc/07_Evidence/Projects/LightGoesOnRoomShadowAudit_20261208'
audit=json.loads((base.E/'configuration_audit.json').read_text('utf-8-sig'))
def files():
 return{r:base.sha(base.P/r)for r in audit['protectedFiles']if r!='Scenes/LightGoesOn.json'}
base.own_runtime_files=files
oldsave=base.save
def save(path,data):
 if path.name=='run.json':
  data.update(date='2026-12-08',kind='current_formal_scene_inspection',explicitInspectionCamera=True,ordinaryTraversalAcceptance=False,productionLightingUnchanged=True,explicitActorPlacement=False)
  if data.get('routeCase')=='details':data.update(productionLightingUnchanged=False,existingAfternoonProfileDiagnostic=True,noSerializedLightingChange=True)
 if path==base.E/'coordination.json':
  data.update(date='2026-12-08',currentFollowupEvidence=str(base.E),scope='Read-only room and street shadow inspection; temporary diagnostic camera only')
  for rel in('LightGoesOnPhoneGround_20261208','LightGoesOnStreetCurb_20261207','LightGoesOnStreetAccumulation_20261207'):
   oldsave(base.E.parent/rel/'coordination.json',data)
 return oldsave(path,data)
base.save=save
if __name__=='__main__':
 for rel in('Projects/LightGoesOnSidewalkDecals_20261207','Animation/LightGoesOnEnemyKimodoAttacks_20261207'):
  d=json.loads((base.W/'EngineDoc/07_Evidence'/rel/'coordination.json').read_text('utf-8-sig'))
  assert d['nativeLease']['released'],rel
 assert base.sha(base.P/'Scenes/LightGoesOn.json')==audit['sceneSha256'],'Scene advanced: rerun read-only inventory before capture'
 base.main()
