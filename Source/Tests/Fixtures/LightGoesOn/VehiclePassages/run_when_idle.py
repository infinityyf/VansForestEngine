"""One bounded publication and native review after other native owners release."""
from pathlib import Path
import json,subprocess,sys,time
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent;E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnVehiclePassages_20261207';lease=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207/coordination.json';publisher=P/'SourceAssets/Refinement/SidewalkVehiclePassages20261207/publish.py';deadline=time.monotonic()+360
while time.monotonic()<deadline:
 if json.loads(lease.read_text('utf-8-sig'))['nativeLease']['released']:
  p=subprocess.run([sys.executable,str(publisher)],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
  if p.returncode==0:
   print(p.stdout,flush=True);sys.exit(subprocess.run([sys.executable,str(F/'run_native.py'),'--run','Native01','--case','appearance','--execute','--capture-width','2560'],creationflags=subprocess.CREATE_NO_WINDOW).returncode)
  if(E/'baseline.json').exists():print(p.stderr,flush=True);raise RuntimeError('Preserve partial-publication baseline and inspect; do not replay')
 time.sleep(.25)
raise TimeoutError('Other native activity did not release within bounded wait; no process was stopped')
