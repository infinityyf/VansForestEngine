"""Lease-aware launcher for a single RenderDoc Preview capture."""
import copy,json,os,subprocess as sp,sys
from audit import W,F,P,E,OWNER,sha,save
from preview import section
sys.path.insert(0,str(F/'Source/Tests/Fixtures/LightGoesOn/Shadow308'))
from guard308 import require_idle,inventory
out=E/sys.argv[1];out.mkdir();require_idle();save(out/'processes_before.json',inventory())
scene=P/'Scenes/LightGoesOn.json';raw=scene.read_bytes();block,profile=section(raw,'postProcess');q=copy.deepcopy(profile);q['bloom'].update(shapeMode=1,shapeIntensity=1.5,streakLength=48)
pp=json.dumps(q,ensure_ascii=False,indent=6).encode();assert raw.count(block)==1;temp=raw.replace(block,pp,1)
B=W/'ForestEngine/.build/cmake-win/ForestEngine';exe=B/'Release/ForestEditor.exe';env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
env.update(STREAK_OUTPUT=str(out),STREAK_RUNTIME=str(B),STREAK_EDITOR=str(exe),FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE='16.8 1.65 10 34 270 0',FORESTENGINE_AUTOCLOSE_SECONDS='75')
report=dict(owner=OWNER,date='2026-12-06',scene=sha(raw),testScene=sha(temp),profile=q,editor=sha(exe.read_bytes()),closed=False)
startup=sp.STARTUPINFO();startup.dwFlags|=sp.STARTF_USESHOWWINDOW;startup.wShowWindow=0
try:
 assert scene.read_bytes()==raw;scene.write_bytes(temp)
 with (out/'qrenderdoc.log').open('wb') as log:
  proc=sp.Popen(['C:/Program Files/RenderDoc/qrenderdoc.exe','--python',str(F/'Source/Tests/Fixtures/AnamorphicLampFlare/capture.py')],cwd=B,env=env,stdout=log,stderr=sp.STDOUT,startupinfo=startup,creationflags=sp.CREATE_NO_WINDOW)
  report['helperPid']=proc.pid;save(out/'run.json',report);save(E/'status.json',dict(owner=OWNER,state='RENDERDOC_DIAGNOSTIC_RUNNING',editorClosed=False,run=out.name,helperPid=proc.pid))
  report['exit']=proc.wait(230)
finally:
 if scene.read_bytes()==temp:scene.write_bytes(raw)
 else:report['restoreConflict']=True
 remaining=inventory()
 report.update(closed=not any(x['name'].lower().startswith('forest') for x in remaining),remainingHelpers=remaining,sceneRestored=scene.read_bytes()==raw);save(out/'run.json',report);save(E/'status.json',dict(owner=OWNER,state='REVIEW',editorClosed=report['closed'],run=out.name))
 print(json.dumps(report,ensure_ascii=False))
