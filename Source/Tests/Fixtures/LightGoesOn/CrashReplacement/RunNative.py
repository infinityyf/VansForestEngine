"""正式项目/现有 Release Editor 原生检查；仅使用引擎显式自动化入口，WGC仅录制窗口。"""
from pathlib import Path
import json,hashlib,os,subprocess,time,re,argparse,shutil
F=Path(__file__).resolve().parent;W=F.parents[6];P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnCrashReplacement_20261208/Implementation';ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe';FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def ps(s):return subprocess.run(['powershell','-NoProfile','-Command',s],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--probe',action='store_true');ap.add_argument('--seconds',type=int,default=45);ap.add_argument('--cycles',type=int,default=1);ap.add_argument('--pose',default='27 9 10 -29.6 -124.35 0');a=ap.parse_args();assert not ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress').stdout.strip(),'Other native process busy'
 out=E/a.run;out.mkdir(exist_ok=False);scene=P/'Scenes/LightGoesOn.json';before=scene.read_bytes();old=json.loads(before);driver=P/'Scripts/_CrashReplacementProbe.lua';cid='dd40684d-fd1d-55d1-b09c-d5bb3a86fe48';followOld=None;temporary=None;gate=out/'capture.gate';report={'date':'2026-12-08','type':'Native local crash asset review','probe':a.probe,'cycles':a.cycles,'editor':str(EXE),'editorSHA256':sha(EXE),'sceneBeforeSHA256':sha(scene),'noActorPlacement':True,'noDoorWrites':True,'noOSInput':True,'errors':[]}
 env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOCLOSE_SECONDS=str(a.seconds*a.cycles+95 if a.probe else a.seconds))
 if a.probe:
  assert not driver.exists();shutil.copyfile(F/'Probe.lua',driver);doc=json.loads(before);host=next(e for e in doc['entities']if e['name']=='WarehouseSequence_Runtime');host['components'].append({'id':cid,'type':'Script','version':1,'enabled':True,'data':{'path':'Scripts/_CrashReplacementProbe.lua','entry':'Driver','language':'lua','fields':{'gatePath':gate.as_posix()}}});follow=next(c for e in doc['entities']for c in e['components']if c['type']=='Script'and c['data'].get('entry')=='CameraFollow');followOld=json.loads(json.dumps(follow));follow['data']['fields']['captureMouse']=True;temporary=(json.dumps(doc,ensure_ascii=False,indent=2)+'\n').encode('utf-8');scene.write_bytes(temporary);env.update(FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_CYCLES=str(a.cycles),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4')
 else:env['FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE']=a.pose
 proc=rec=None;handles=[];captured=set();start=time.monotonic();readyAt=None
 try:
  lh=(out/'stdout.log').open('wb');eh=(out/'stderr.log').open('wb');handles.extend([lh,eh]);proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=lh,stderr=eh,creationflags=subprocess.CREATE_NO_WINDOW);report['pid']=proc.pid;save(out/'run.json',report);print('EDITOR_PID',proc.pid,flush=True)
  while proc.poll()is None:
   logs=(out/'stdout.log').read_text(encoding='utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text(encoding='utf-8',errors='replace');ready='[CrashProbe] START'in logs if a.probe else'Preview camera pose position='in logs
   if ready and readyAt is None:readyAt=time.monotonic()
   if ready and rec is None:
    h=ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle').stdout.strip();hwnd=int(h or'0')
    if hwnd:
     report['hwnd']=hwnd;rh=(out/'recorder.log').open('wb');ph=(out/'capture_progress.log').open('wb');handles.extend([rh,ph]);rec=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=24:capture_cursor=0','-vf','hwdownload,format=bgra,scale=1600:-2','-c:v','libx264','-preset','veryfast','-crf','23','-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=ph,stderr=rh,creationflags=subprocess.CREATE_NO_WINDOW)
   if rec:
    frames=re.findall(r'^frame=(\d+)',(out/'capture_progress.log').read_text(encoding='utf-8',errors='replace'),re.M)
    if a.probe and frames and max(map(int,frames))>=3 and not gate.exists():gate.write_text('WGC ready',encoding='utf-8')
    views=[(str(i)+'_'+m.group(1))for i,m in enumerate(re.finditer(r'\[CrashProbe\] CAPTURE_READY step=([^ ]+)',logs))]if a.probe else(['overview']if readyAt and time.monotonic()-readyAt>12 else[])
    for key in views:
     if key in captured:continue
     subprocess.run([str(FF),'-v','error','-y','-f','lavfi','-i',f'gfxcapture=hwnd={report["hwnd"]}:max_framerate=24:capture_cursor=0','-vf','hwdownload,format=bgra','-frames:v','1',str(out/(key+'.png'))],check=True,timeout=15,creationflags=subprocess.CREATE_NO_WINDOW);captured.add(key);print('CAPTURE',key,flush=True)
    if rec.poll()is not None:
     # WGC normally ends when the native window is destroyed, just before process cleanup finishes.
     try:proc.wait(timeout=15)
     except subprocess.TimeoutExpired:raise RuntimeError('WGC recorder ended before Editor shutdown')
     break
   if time.monotonic()-start>a.seconds*a.cycles+210:raise TimeoutError('Owned Editor native review deadline')
   time.sleep(.25)
  report['exitCode']=proc.wait(timeout=15)
 except Exception as err:report['errors'].append(type(err).__name__+': '+str(err));raise
 finally:
  if rec and rec.poll()is None:
   try:rec.stdin.write(b'q\n');rec.stdin.flush();rec.wait(timeout=20)
   except Exception:rec.terminate();rec.wait(timeout=10)
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
  for h in handles:h.close()
  if a.probe:
   if scene.read_bytes()==temporary:scene.write_bytes(before)
   else:
    doc=json.loads(scene.read_bytes())
    for e in doc['entities']:
     e['components']=[c for c in e['components']if c['id']!=cid]
     for c in e['components']:
      if c['id']==followOld['id']:
       if'captureMouse'in followOld['data']['fields']:c['data']['fields']['captureMouse']=followOld['data']['fields']['captureMouse']
       else:c['data']['fields'].pop('captureMouse',None)
    save(scene,doc);report['concurrentChangesPreserved']=True
   for f in [driver,Path(str(driver)+'.meta'),gate]:
    if f.exists():f.unlink()
  logs=(out/'stdout.log').read_text(encoding='utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text(encoding='utf-8',errors='replace');report.update(capturedViews=sorted(captured),sceneRestored=sha(scene)==hashlib.sha256(before).hexdigest(),editorClosed=proc is None or proc.poll()is not None,playConfirmations=len(re.findall('Automation Play confirmed',logs)),routeCompletions=logs.count('[CrashProbe] DONE'));report['errors']+=list(dict.fromkeys(l for l in logs.splitlines()if re.search(r'\[(ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',l)));save(out/'run.json',report);print(json.dumps(report,ensure_ascii=False),flush=True)
 assert report.get('exitCode')==0 and captured and not report['errors']and report['sceneRestored'],report
 if a.probe:assert report['routeCompletions']==a.cycles,report
if __name__=='__main__':main()
