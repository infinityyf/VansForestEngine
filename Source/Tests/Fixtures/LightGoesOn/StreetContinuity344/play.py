"""Temporary real-input Play route in the sole author project; restores its exact scene after exit."""
import argparse,ctypes,hashlib,json,os,re,shutil,subprocess,sys,time,uuid
from pathlib import Path
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');F=W/'ForestEngine/ForestEngine';M=W/'LightGoesOnSliceDemoProject';R=W/'RuntimeSnapshots/RendererClipmapGI_20261204'
sys.path.insert(0,str(F/'Source/Tests/Fixtures/LightGoesOn/Shadow308'));from guard308 import require_idle,inventory
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf8')
def close_owned(proc):
 assert proc.poll() is None
 U=ctypes.WinDLL('user32',use_last_error=True);CB=ctypes.WINFUNCTYPE(ctypes.c_bool,ctypes.c_void_p,ctypes.c_void_p)
 found=[]
 @CB
 def callback(hwnd,param):
  pid=ctypes.c_ulong();U.GetWindowThreadProcessId(ctypes.c_void_p(hwnd),ctypes.byref(pid))
  if pid.value==proc.pid:found.append(hwnd)
  return True
 U.EnumWindows(callback,0)
 assert found,'Owned Editor has no window'
 for hwnd in found:U.PostMessageW(ctypes.c_void_p(hwnd),0x10,0,0)
def main():
 p=argparse.ArgumentParser();p.add_argument('--name',required=True);p.add_argument('--case',default='north');p.add_argument('--scan360',action='store_true');p.add_argument('--vertical',action='store_true');p.add_argument('--jump',action='store_true');p.add_argument('--hold',type=float,default=1.8);a=p.parse_args()
 E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetContinuity344_20261205'/a.name;assert not E.exists();E.mkdir(parents=True)
 scene=M/'Scenes/LightGoesOn.json';baseline=scene.read_bytes();published=sha(scene);temp=M/'Scripts/street344_review.lua';assert not temp.exists()
 require_idle();proc=None;requested=False;timedout=False
 try:
  d=json.loads(baseline.decode('utf-8-sig'));hero=next(e for e in d['entities'] if e['name']=='SurvivalCharacter');camera=next(e for e in d['entities'] if e['name']=='MainCamera')
  next(c for c in camera['components'] if c['type']=='Script' and c['data'].get('entry')=='CameraFollow')['data']['fields']['captureMouse']=True
  for e in d['entities']:
   for c in e['components']:
    if c['type']=='Script' and c['data'].get('path')=='Scripts/street_lighting.lua':c['data']['fields']['diagnostics']=True
  hero['components'].append({'id':str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/Street341/QA')),'type':'Script','version':1,'enabled':True,'data':{'path':'Scripts/street344_review.lua','language':'lua','entry':'Driver','fields':{'routeCase':a.case,'scan360':a.scan360,'scanVertical':a.vertical,'probeJump':a.jump,'holdSeconds':a.hold}}})
  shutil.copy2(Path(__file__).with_name('street344_review.lua'),temp);save(scene,d);save(E/'temporary-scene.json',d)
  data=E/'data';data.mkdir();frames=[600,2600,4300,6000,7900,9800,12000,14500] if a.case=='all' else [600,1200,1800,2400,3000,3700,4300,4900]
  plan={'mode':'play','giMode':'clipmapDDGI','endAfterAcceptedFrames':16000,'events':[],'captures':[{'afterAcceptedFrames':n,'display':True,'giViews':False} for n in frames]};save(E/'event_plan.json',plan)
  env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')};env.update({'FORESTENGINE_AUTOPEN_PROJECT':str(M),'FORESTENGINE_AUTOPLAY_SECONDS':'420','FORESTENGINE_AUTOCLOSE_SECONDS':'480','FORESTENGINE_AUTOMATION_GI_EVENT_PLAN':str(E/'event_plan.json'),'FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT':str(data),'VK_LOADER_LAYERS_DISABLE':'VK_LAYER_KHRONOS_validation'})
  require_idle()
  with (E/'stdout.log').open('wb') as log,(E/'stderr.log').open('wb') as err:
   proc=subprocess.Popen([str(R/'Release/ForestEditor.exe')],cwd=R,env=env,stdin=subprocess.DEVNULL,stdout=log,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW)
   save(E/'launch.json',{'pid':proc.pid,'project':str(M),'baselineSceneSHA256':published,'fixtureSHA256':sha(temp),'options':{k:v for k,v in env.items() if k.startswith(('FORESTENGINE_','VK_LOADER_'))}})
   started=time.monotonic();finishAt=None
   while proc.poll() is None:
    s=(E/'stdout.log').read_text('utf-8-sig',errors='replace')
    done=bool(re.search(r'\[Street341\] event=(PASS|FAIL|ABORT)',s))
    if done and finishAt is None:finishAt=time.monotonic()+3
    if finishAt and time.monotonic()>=finishAt and not requested:close_owned(proc);requested=True
    if time.monotonic()-started>460:timedout=True;close_owned(proc);requested=True;break
    time.sleep(.5)
   try:code=proc.wait(30)
   except subprocess.TimeoutExpired:proc.terminate();code=proc.wait(15);timedout=True
  s=(E/'stdout.log').read_text('utf-8-sig',errors='replace');lines=[l for l in s.splitlines() if '[Street341]' in l];errors=[l for l in s.splitlines() if '[ERROR]' in l]
  save(E/'route.json',{'case':a.case,'scan360':a.scan360,'exitCode':code,'normalShutdown':'Engine shutdown complete!' in s,'vmaZero':'allocations=0 allocBytes=0' in s,'passed':code==0 and any('event=PASS ' in l for l in lines) and not errors and not timedout,'errors':errors,'routeLog':lines,'captureFiles':[str(p.relative_to(E)) for p in data.rglob('display.png')],'observerScope':'Snapshots taken at actual accepted frames while existing player controller and camera consume injected W/mouse; observer intentionally closed by owner after route, no GI quality/performance acceptance.','afterProcesses':inventory()})
 finally:
  if proc is not None and proc.poll() is None:raise RuntimeError('Refuse restoring scene while owned process still running')
  scene.write_bytes(baseline)
  if temp.exists():temp.unlink()
  save(E/'restore.json',{'sceneSHA256':sha(scene),'publishedSceneSHA256':published,'exact':scene.read_bytes()==baseline,'temporaryScriptRemoved':not temp.exists()})
 print((E/'route.json').read_text('utf8')[:1800]);assert json.loads((E/'route.json').read_text('utf8'))['passed']
if __name__=='__main__':main()
