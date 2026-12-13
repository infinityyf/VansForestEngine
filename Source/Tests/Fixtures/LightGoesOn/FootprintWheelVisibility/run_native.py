"""新证据边界：真实第三人称脚印和多种轮迹可读性，不发送系统输入。"""
from pathlib import Path
import importlib.util,sys,json
sys.dont_write_bytecode=True
F=Path(__file__).parent;sp=importlib.util.spec_from_file_location('trace_native_base',F.parent/'StreetDetail/run_native.py');b=importlib.util.module_from_spec(sp);sp.loader.exec_module(b)
b.F=F;b.E=b.W/'EngineDoc/07_Evidence/Projects/LightGoesOnFootprintWheelVisibility_20261207';OLD=b.E.parent/'LightGoesOnSidewalkDecals_20261207'
original_save=b.save
def save(p,j):
 if p.name=='run.json':j['launcherSha256']=b.sha(Path(__file__));j['configuration']='footprint pigment/coverage calibration and nine installed tire traces'
 original_save(p,j)
 if p==b.E/'coordination.json':
  shared=dict(j,currentEvidence=str(b.E));shared['gpuLease']={'released':j['nativeLease']['released']};original_save(OLD/'coordination.json',shared)
b.save=save
def frozen():
 return {p.relative_to(b.P).as_posix():b.sha(p) for root in ['Assets','Scripts','ProjectSettings'] for p in (b.P/root).rglob('*') if p.is_file() and not p.name.startswith('_StreetDetailNative')}
b.own_runtime_files=frozen

def require_authoring_scope():
 assert json.loads((b.E.parent/'LightGoesOnStreetCurb_20261207/coordination.json').read_text('utf-8-sig'))['nativeLease']['released']
 animation=b.W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207/coordination.json'
 if animation.exists():assert json.loads(animation.read_text('utf-8-sig'))['nativeLease']['released'],'Another owner has an active native candidate; do not launch or replace it.'
 publication=json.loads((b.E/'publication.json').read_text('utf-8-sig'))
 if b.sha(b.P/'Scenes/LightGoesOn.json')==publication['sceneSha256']:return
 # Later cumulative scenes are permitted only when the exact reviewed decal
 # entities and resources remain intact; never restore an older scene snapshot.
 own=json.loads((b.E/'own_scope_freeze.json').read_text('utf-8-sig'))
 scene=json.loads((b.P/'Scenes/LightGoesOn.json').read_text('utf-8-sig'));entities={e['id']:e for e in scene['entities']}
 assert all(entities.get(i)==v for i,v in own['entities'].items()),'Reviewed decal entities changed'
 assert all(b.sha(b.P/k)==v for k,v in own['files'].items()),'Reviewed decal resources changed'

if __name__=='__main__':
 require_authoring_scope()
 try:b.main()
 finally:
  if json.loads((b.E/'coordination.json').read_text('utf-8-sig'))['nativeLease']['released'] is not True:save(b.E/'coordination.json',{'state':'NATIVE_RELEASED','nativeLease':{'released':True}})
