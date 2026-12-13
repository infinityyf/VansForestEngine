"""Native ordinary-view review of reference-led wheel PBR rework."""
from pathlib import Path
import importlib.util,sys,json
sys.dont_write_bytecode=True
F=Path(__file__).parent;sp=importlib.util.spec_from_file_location('natural_native_base',F.parent/'StreetDetail/run_native.py');b=importlib.util.module_from_spec(sp);sp.loader.exec_module(b)
b.F=F;b.E=b.W/'EngineDoc/07_Evidence/Projects/LightGoesOnWheelNaturalness_20261207';save_base=b.save
def save(p,j):
 if p.name=='run.json':j['launcherSha256']=b.sha(Path(__file__));j['configuration']='Real-photo-informed neutral broken tread transfer; 41 changed wheel asset files only'
 save_base(p,j)
 if p==b.E/'coordination.json':
  for name in ['LightGoesOnFootprintWheelVisibility_20261207','LightGoesOnSidewalkDecals_20261207']:
   save_base(b.E.parent/name/'coordination.json',dict(j,currentEvidence=str(b.E),gpuLease={'released':j['nativeLease']['released']}))
b.save=save
b.own_runtime_files=lambda:{p.relative_to(b.P).as_posix():b.sha(p)for root in ['Assets','Scripts','ProjectSettings']for p in(b.P/root).rglob('*')if p.is_file()and not p.name.startswith('_StreetDetailNative')}
if __name__=='__main__':
 for rel in ['Projects/LightGoesOnStreetCurb_20261207','Animation/LightGoesOnUserModelReplacement_20261207']:assert json.loads((b.W/'EngineDoc/07_Evidence'/rel/'coordination.json').read_text('utf-8-sig'))['nativeLease']['released']
 assert b.sha(b.P/'Scenes/LightGoesOn.json')==json.loads((b.E/'publication.json').read_text('utf-8-sig'))['sceneSha256']
 b.main()
