"""Native same-project lock/activation/CCT/lamp verification with exact test injection restoration."""
from pathlib import Path
import os,json,subprocess,time,re,hashlib,argparse,shutil
F=Path(__file__).resolve().parent;W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnConnectingDoorRedLight_20261210';EXE=W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe';FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,x):p.write_text(json.dumps(x,ensure_ascii=False,indent=2)+'\n','utf-8')
def ps(s):return subprocess.run(['powershell','-NoProfile','-Command',s],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--cycles',type=int,default=1);ap.add_argument('--seconds',type=int,default=85);a=ap.parse_args()
 busy=ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress');assert not busy.stdout.strip(),busy.stdout
 out=E/a.run;out.mkdir(exist_ok=False);gate=out/'capture.gate';driver=P/'Scripts/_ConnectingDoorNative.lua';assert not driver.exists();scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();doc=json.loads(original);cfg=sha(P/'ForestProject.json');host=next(e for e in doc['entities']if e['name']=='WarehouseSequence_Runtime');cid='54a3274e-dc30-54be-b570-ae167247b842';host['components'].append(dict(id=cid,type='Script',version=1,enabled=True,data=dict(path='Scripts/_ConnectingDoorNative.lua',entry='Driver',language='lua',fields=dict(gatePath=gate.as_posix()))));follow=next(c for e in doc['entities']for c in e['components']if c['type']=='Script'and c['data'].get('entry')=='CameraFollow');oldFollow=json.loads(json.dumps(follow));follow['data']['fields']['captureMouse']=True;temporary=(json.dumps(doc,ensure_ascii=False,indent=2)+'\n').encode('utf-8')
 report=dict(date='2026-12-10',cyclesRequested=a.cycles,secondsPerCycle=a.seconds,editorSHA=sha(EXE),sceneBefore=sha(scene),driverSHA=sha(F/'native_driver.lua'),noOSInput=True,noFInput=True,oneScopedCCTStartPlacement=True,noDoorTransformAngleOrForceWrites=True,errors=[]);proc=rec=None;handles=[];captured=set();completed=False
 try:
  shutil.copyfile(F/'native_driver.lua',driver);scene.write_bytes(temporary);env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES=str(a.cycles),FORESTENGINE_AUTOCLOSE_SECONDS=str(a.cycles*a.seconds+140));lh=(out/'stdout.log').open('wb');eh=(out/'stderr.log').open('wb');handles.extend([lh,eh]);proc=subprocess.Popen([str(EXE)],cwd=EXE.parent.parent,env=env,stdout=lh,stderr=eh,creationflags=subprocess.CREATE_NO_WINDOW);report['pid']=proc.pid;save(out/'run.json',report);print('EDITOR_PID',proc.pid,flush=True);deadline=time.monotonic()+a.cycles*a.seconds+190
  while proc.poll()is None:
   logs=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
   if rec is None and '[ConnectingDoorNative] START'in logs:
    hwnd=int(ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle').stdout.strip());assert hwnd>0;report['hwnd']=hwnd;rh=(out/'recorder.log').open('wb');ph=(out/'capture_progress.log').open('wb');handles.extend([rh,ph]);rec=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,scale=1600:-2','-c:v','libx264','-preset','veryfast','-crf','23','-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=ph,stderr=rh,creationflags=subprocess.CREATE_NO_WINDOW)
   if rec and not gate.exists():
    frames=re.findall(r'^frame=(\d+)',(out/'capture_progress.log').read_text('utf-8',errors='replace'),re.M)
    if frames and max(map(int,frames))>=3:gate.write_text('Native window frames captured.\n','utf-8');print('CAPTURE_GATE',flush=True)
    if rec.poll()is not None:raise RuntimeError('Window recorder ended before capture gate')
   if rec:
    for i,m in enumerate(re.finditer(r'\[ConnectingDoorNative\] CAPTURE_READY step=([^ ]+)',logs)):
     key=f'{i:02}_{m.group(1)}'
     if key in captured:continue
     subprocess.run([str(FF),'-v','error','-y','-f','lavfi','-i',f'gfxcapture=hwnd={report["hwnd"]}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,scale=1600:-2','-frames:v','1',str(out/(key+'.png'))],check=True,timeout=15,creationflags=subprocess.CREATE_NO_WINDOW);captured.add(key);print('CAPTURE',key,flush=True)
   if time.monotonic()>deadline:raise TimeoutError('Owned native test timed out')
   time.sleep(.3)
  report['exitCode']=proc.wait(timeout=20);completed=True
 finally:
  if rec and rec.poll()is None:
   try:rec.stdin.write(b'q\n');rec.stdin.flush();rec.wait(timeout=20)
   except(OSError,subprocess.TimeoutExpired):rec.terminate();rec.wait(timeout=10)
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
  for h in handles:h.close()
  logs=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace');report['errors']=list(dict.fromkeys(l for l in logs.splitlines()if re.search(r'\[(ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',l)));report['routeCompletions']=logs.count('[ConnectingDoorNative] DONE');report['playConfirmations']=logs.count('Automation Play confirmed');report['passReceipts']={k:logs.count(k)for k in['LOCKED_BLOCK_PASS','ACTIVATION_PASS','ENTER_PASS','EXIT_PASS','LAMP_ON_PASS','LAMP_OFF_PASS']};report['capturedViews']=sorted(captured)
  if scene.read_bytes()==temporary:scene.write_bytes(original)
  else:
   current=json.loads(scene.read_bytes())
   for e in current['entities']:
    e['components']=[c for c in e['components']if c['id']!=cid]
    for c in e['components']:
     if c['id']==oldFollow['id']:c['data']['fields']['captureMouse']=oldFollow['data']['fields'].get('captureMouse',False)
   save(scene,current);report['concurrentSceneEditPreserved']=True
  for f in[driver,Path(str(driver)+'.meta'),gate]:
   if f.exists():f.unlink()
  report.update(sceneRestored=sha(scene)==hashlib.sha256(original).hexdigest(),projectUnchanged=sha(P/'ForestProject.json')==cfg,editorClosed=proc is None or proc.poll()is not None,completed=completed);save(out/'run.json',report)
 print(json.dumps(report,ensure_ascii=False),flush=True);assert completed and report['exitCode']==0 and report['routeCompletions']==a.cycles and not report['errors']and report['sceneRestored'],report
if __name__=='__main__':main()
