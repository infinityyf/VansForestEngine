"""Read-only native views of the formal warehouse; no desktop automation."""
from pathlib import Path
import os,json,subprocess,sys,argparse
W=Path('D:/WorkSpace/ForestEngine');F=W/'ForestEngine/ForestEngine';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnWarehouseDetail_20261211'
p=argparse.ArgumentParser();p.add_argument('--name',required=True);p.add_argument('--pose',required=True);p.add_argument('--output-root');a=p.parse_args()
if a.output_root:
 E=Path(a.output_root).resolve();E.relative_to((W/'EngineDoc/07_Evidence').resolve());E.mkdir(parents=True,exist_ok=True)
plan=E/(a.name+'_plan.json');plan.write_text(json.dumps(dict(mode='preview',giMode='clipmapDDGI',endAfterAcceptedFrames=480,events=[],captures=[dict(afterAcceptedFrames=420,display=True,giViews=False)]),indent=2),'utf-8')
env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env['FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE']=a.pose
cmd=[sys.executable,str(F/'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'),'--editor',str(W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'),'--engine',str(F),'--project',str(W/'LightGoesOnSliceDemoProject'),'--output',str(E/a.name),'--mode','editor','--timeout','180','--gi-event-plan',str(plan)]
raise SystemExit(subprocess.call(cmd,env=env))
