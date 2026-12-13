"""Bounded one-shot: wait for another owner's native release, refine, review."""
from pathlib import Path
import json,subprocess,sys,time
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent;lease=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207/coordination.json';refine=P/'SourceAssets/Refinement/SidewalkTraceReadability20261207/NaturalTransfer/refine_dry.py';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnWheelNaturalness_20261207';deadline=time.monotonic()+360
while time.monotonic()<deadline:
 if json.loads(lease.read_text('utf-8-sig'))['nativeLease']['released']:
  r=subprocess.run([sys.executable,str(refine)],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
  if r.returncode==0:
   print(r.stdout,flush=True)
   sys.exit(subprocess.run([sys.executable,str(F/'run_native.py'),'--run','Native02','--case','appearance','--execute','--capture-width','2560'],creationflags=subprocess.CREATE_NO_WINDOW).returncode)
  if (E/'dry_contrast_revision.json').exists():raise RuntimeError('Authoring partly completed; inspect instead of retrying')
 time.sleep(.25)
raise TimeoutError('Another native owner did not release in bounded wait; no process was stopped')
