"""Street accumulation native validation: reuse the official same-project launcher, no OS input."""
from pathlib import Path
import importlib.util,sys,json
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location("street_detail_launcher",F.parent/"StreetDetail/run_native.py")
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.F=F
base.E=base.W/"EngineDoc/07_Evidence/Projects/LightGoesOnStreetCurb_20261207"
old_runtime=base.own_runtime_files
def runtime_files():
 result=old_runtime()
 for r in ("Assets/Slice/StreetCurb20261207","Assets/Slice/SidewalkDecals20261207","Assets/Slice/StreetAccumulation20261207","Assets/Backdrop/StreetAccumulation20261207"):
  for p in sorted((base.P/r).rglob("*")):
   if p.is_file(): result[p.relative_to(base.P).as_posix()]=base.sha(p)
 return result
base.own_runtime_files=runtime_files
original_popen=base.subprocess.Popen
def bounded_launch(command,*args,**kwargs):
 command=list(command)
 if str(command[0])==str(base.EXE):
  kwargs['env']=dict(kwargs['env'],FORESTENGINE_AUTOPLAY_SECONDS='265')
 elif str(command[0])==str(base.FF) and '-t'in command:
  command[command.index('-t')+1]='275'
 return original_popen(command,*args,**kwargs)
base.subprocess.Popen=bounded_launch
original_save=base.save
def save_with_harness(path,data):
 if path.name=='run.json':
  data['editorAutoplayBoundSeconds']=265;data['captureBoundSeconds']=275
  data['launcherSha256']=base.sha(Path(__file__))
  snapshot=path.parent/'launcher_executed.py.txt'
  if not snapshot.exists():snapshot.write_bytes(Path(__file__).read_bytes())
 if path==base.E/'coordination.json':
  shared=base.W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207/coordination.json'
  mirrored=dict(data,owner='01a24e56-5a81-7ac2-84c2-0db143d8bc38',currentFollowupEvidence=str(base.E),doNotRestoreOldScene=True)
  original_save(shared,mirrored)
 return original_save(path,data)
base.save=save_with_harness
if __name__=="__main__":
 parent_lease=base.W/"EngineDoc/07_Evidence/Animation/LightGoesOnEnemyKimodoAttacks_20261207/coordination.json"
 if parent_lease.exists():
  ownership=json.loads(parent_lease.read_text("utf-8-sig"))
  assert ownership.get('nativeLease',{}).get('released')is True and ownership.get('gpuLease',{}).get('released')is True,'Enemy animation owner still holds the native/GPU window'
 other=base.W/'EngineDoc/07_Evidence/Projects/LightGoesOnSidewalkDecals_20261207/coordination.json'
 assert json.loads(other.read_text('utf-8-sig')).get('nativeLease',{}).get('released')is True,'Other sidewalk owner holds native slot'
 published=json.loads((base.E/"integration.json").read_text("utf-8-sig"))
 assert base.sha(base.P/"Scenes/LightGoesOn.json")==published["sceneSha256"],"Publish current delta successfully before native validation"
 base.main()
