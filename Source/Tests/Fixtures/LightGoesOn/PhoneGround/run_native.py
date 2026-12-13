"""Same-project bounded native phone-ground verification. No OS input or camera/actor placement."""
from pathlib import Path
import sys,importlib.util,json
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location('detail',F.parent/'StreetDetail/run_native.py');base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.F=F;base.E=base.W/'EngineDoc/07_Evidence/Projects/LightGoesOnPhoneGround_20261208'
def files():return {p.relative_to(base.P).as_posix():base.sha(p)for p in(base.P/'Assets/Slice/PhoneGround20261208').rglob('*')if p.is_file()}
base.own_runtime_files=files
old=base.save
def save(path,data):
 if path.name=='run.json' and path.parent.name in ('Native02','Native03'):data.update(explicitDiagnosticLens=True,normalGameplayFovAcceptance=False)
 if path.name=='run.json':data.update(date='2026-12-08',kind='same_project_native_phone_ground',allExistingPlacementsPreserved=True,launcherSha256=base.sha(Path(__file__)))
 if path==base.E/'coordination.json':
  data.update(date='2026-12-08',owner='01a24e56-5a81-7ac2-84c2-0db143d8bc38',currentFollowupEvidence=str(base.E))
  old(base.E.parent/'LightGoesOnStreetCurb_20261207/coordination.json',data)
  old(base.E.parent/'LightGoesOnStreetAccumulation_20261207/coordination.json',data)
 return old(path,data)
base.save=save
if __name__=='__main__':
 for rel in('Projects/LightGoesOnSidewalkDecals_20261207/coordination.json','Animation/LightGoesOnEnemyKimodoAttacks_20261207/coordination.json'):
  data=json.loads((base.W/'EngineDoc/07_Evidence'/rel).read_text('utf-8-sig'));assert data['nativeLease']['released'],rel
 assert base.sha(base.P/'Scenes/LightGoesOn.json')==json.loads((base.E/'integration.json').read_text('utf-8-sig'))['sceneSha256']
 base.main()
