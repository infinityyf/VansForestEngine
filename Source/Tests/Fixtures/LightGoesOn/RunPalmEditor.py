"""Run the Release Editor on an isolated author snapshot, with optional Play captures."""
import argparse,os,json,subprocess,shutil,uuid,hashlib
from pathlib import Path
ap=argparse.ArgumentParser()
ap.add_argument('workspace',type=Path);ap.add_argument('run');ap.add_argument('--frames',type=int,nargs='*');ap.add_argument('--seconds',type=int,default=22);ap.add_argument('--cycles',type=int,default=1);ap.add_argument('--plain',action='store_true');ap.add_argument('--pose')
ap.add_argument('--side',action='store_true')
a=ap.parse_args();w=a.workspace.resolve();src=w/'LightGoesOnSliceDemoProject';r=w/'.scratch/PalmStudy/Editor'
out=w/'EngineDoc/07_Evidence/Animation/PalmPerformance_20261203'/a.run;out.mkdir(parents=True)
for folder in ['Assets','Scripts','ProjectSettings']:
 for p in (src/folder).rglob('*'):
  if not p.is_file():continue
  q=r/p.relative_to(src)
  if q.exists() and q.stat().st_mtime_ns==p.stat().st_mtime_ns and q.stat().st_size==p.stat().st_size:continue
  q.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(p,q)
shutil.copy2(src/'ForestProject.json',r)
p=src/'Scenes/LightGoesOn.json';s=json.loads(p.read_text('utf-8-sig'));(r/'Scenes').mkdir(exist_ok=True)
if not a.plain:
 g=lambda n:str(uuid.uuid5(uuid.NAMESPACE_URL,'PalmEditor/'+n))
 s['entities'].append(dict(id=g('driver'),name='PalmEditorInput',parent=None,components=[dict(id=g('transform'),type='Transform',version=1,enabled=True,data=dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),dict(id=g('script'),type='Script',version=1,enabled=True,data=dict(path='Scripts/PalmEditorDriver.lua',entry='Driver',language='lua',fields={}))]))
 shutil.copy2(Path(__file__).with_name('PalmEditorDriver.lua'),r/'Scripts')
 if a.side:
  driver=r/'Scripts/PalmEditorDriver.lua'
  driver.write_text(driver.read_text('utf8').replace('self.t=0;self.last','self.side=true;self.t=0;self.last'),'utf8')
(r/'Scenes/LightGoesOn.json').write_text(json.dumps(s,ensure_ascii=False,indent=2)+'\n','utf8')
env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
env.update(FORESTENGINE_AUTOPEN_PROJECT=str(r),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_CYCLES=str(a.cycles),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOCLOSE_SECONDS='0')
if a.pose:env['FORESTENGINE_AUTOPLAY_CAMERA_POSE']=a.pose
if a.frames:
 plan=dict(mode='play',giMode=s['settings']['globalIllumination']['mode'],endAfterAcceptedFrames=max(a.frames)+3,events=[],captures=[dict(afterAcceptedFrames=n,display=True,giViews=False) for n in a.frames])
 (out/'plan.json').write_text(json.dumps(plan));env.update(FORESTENGINE_AUTOMATION_GI_EVENT_PLAN=str(out/'plan.json'),FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT=str(out/'events'))
exe=w/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
with (out/'stdout.log').open('wb')as f,(out/'stderr.log').open('wb')as err:
 proc=subprocess.Popen([str(exe)],cwd=w/'ForestEngine/ForestEngine',env=env,stdout=f,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW)
 report=dict(pid=proc.pid,project=str(r),scene=hashlib.sha256(p.read_bytes()).hexdigest(),args=vars(a))
 def save():(out/'run.json').write_text(json.dumps(report,default=str,indent=2))
 save();print(proc.pid,flush=True);report['exit']=proc.wait();save();raise SystemExit(proc.returncode)
