"""Read-only native Editor Preview view of the formal street scene."""
import argparse,json,os,subprocess,sys
from pathlib import Path
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');F=W/'ForestEngine/ForestEngine'
sys.path.insert(0,str(F/'Source/Tests/Fixtures/LightGoesOn/Shadow308'))
from guard308 import require_idle
p=argparse.ArgumentParser();p.add_argument('--name',required=True);p.add_argument('--pose',required=True);p.add_argument('--frames',type=int,default=900);a=p.parse_args()
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetContinuity344_20261205'/a.name;E.mkdir(parents=True,exist_ok=True)
plan={'mode':'preview','giMode':'clipmapDDGI','endAfterAcceptedFrames':a.frames,'events':[],'captures':[{'afterAcceptedFrames':a.frames-64,'display':True,'giViews':False}]}
q=E/'event_plan.json';q.write_text(json.dumps(plan,indent=2),'utf8')
env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')};env['FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE']=a.pose
R=W/'RuntimeSnapshots/RendererClipmapGI_20261204'
require_idle();code=subprocess.call([sys.executable,str(F/'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'),'--editor',str(R/'Release/ForestEditor.exe'),'--engine',str(R),'--project',str(W/'LightGoesOnSliceDemoProject'),'--output',str(E/'native'),'--mode','editor','--timeout','240','--gi-event-plan',str(q)],env=env)
raise SystemExit(code)
