"""Own-process native objective verification. Temporary input fixture only; no transform/fact injection."""
from pathlib import Path
import argparse, hashlib, json, os, re, subprocess, time, uuid

W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnObjectiveImplementation_20261208'
ERROR_PATTERN=re.compile(r'\[(ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/|\[ObjectiveNative\] FAIL|\[(WarehouseSequence|ObjectiveHUD|ObjectiveStages|WorkshopEvidence)\] ERROR',re.I)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def ps(s):return subprocess.run(['powershell','-NoProfile','-Command',s],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--scenario',choices=['smoke','inspect','route','cancel','early'],default='smoke');ap.add_argument('--seconds',type=int,default=25);ap.add_argument('--cycles',type=int,choices=[1,2],default=1);ap.add_argument('--execute',action='store_true');a=ap.parse_args()
 assert a.execute and re.fullmatch(r'[A-Za-z0-9_]+',a.run)
 busy=ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress')
 assert not busy.stdout.strip(),busy.stdout
 out=E/a.run;out.mkdir();gate=out/'capture.gate';script=P/'Scripts/_ObjectiveNative.lua';assert not script.exists()
 scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();s=json.loads(original);cid=str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/ObjectiveNative'))
 host=next(e for e in s['entities']if e['name']=='WarehouseSequence_Runtime')
 host['components'].append({'id':cid,'type':'Script','version':1,'enabled':True,'data':{'path':'Scripts/_ObjectiveNative.lua','language':'lua','entry':'Driver','fields':{'gatePath':gate.as_posix(),'scenario':a.scenario}}})
 temporary=(json.dumps(s,ensure_ascii=False,indent=2)+'\n').encode('utf-8')
 report={'date':'2026-12-08','scenario':a.scenario,'editorSha256':sha(EXE),'sourceSceneSha256':hashlib.sha256(original).hexdigest(),'scope':'Actual Release Editor, original input/controller/GAF/physics/UI; automated input, no manual-play claim.','actorPlacement':False,'businessFactInjection':False,'cameraOverride':False}
 proc=rec=None;handles=[]
 try:
  script.write_bytes((F/'native_driver.lua').read_bytes());assert scene.read_bytes()==original;scene.write_bytes(temporary)
  env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES=str(a.cycles),FORESTENGINE_AUTOCLOSE_SECONDS='0')
  stdout=(out/'stdout.log').open('wb');stderr=(out/'stderr.log').open('wb');handles.extend([stdout,stderr])
  proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
  report['pid']=proc.pid;save(out/'run.json',report);print('EDITOR_PID',proc.pid,flush=True)
  deadline=time.monotonic()+a.seconds*a.cycles+180
  ffpaths=[W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe',W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe']
  ff=next((p for p in ffpaths if p.is_file()),None);assert ff,'Known WGC ffmpeg unavailable'
  while proc.poll()is None:
   text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
   if not rec and '[ObjectiveNative] START'in text:
    hwnd=int(ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle').stdout.strip());assert hwnd>0
    progress=(out/'progress.log').open('wb');err=(out/'recorder.log').open('wb');handles.extend([progress,err])
    rec=subprocess.Popen([str(ff),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,scale=1600:-2','-t',str(a.seconds*a.cycles+30),'-c:v','libx264','-preset','veryfast','-crf','23','-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=progress,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW)
    report['hwnd']=hwnd;save(out/'run.json',report)
   if rec and not gate.exists():
    frames=re.findall(r'^frame=(\d+)\s*$',(out/'progress.log').read_text('utf-8',errors='replace'),re.M)
    if frames and max(map(int,frames))>=3:gate.write_text('WGC captured actual frames.\n',encoding='utf-8')
    if rec.poll()is not None:raise RuntimeError('Recorder failed before capture gate')
   errors=[line for line in text.splitlines()if ERROR_PATTERN.search(line)]
   if errors:report['errors']=errors;raise RuntimeError('\n'.join(errors[-6:]))
   if '[ObjectiveNative] DONE'in text and not report.get('routeFinished'):
    report['routeFinished']=True;print('ROUTE_DONE',flush=True)
   if time.monotonic()>deadline:raise TimeoutError('Owned native Editor deadline exceeded')
   time.sleep(.2)
  report['exitCode']=proc.wait(timeout=15)
  text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
  errors=[line for line in text.splitlines()if ERROR_PATTERN.search(line)]
  if errors:report['errors']=errors
  report['completedPlayCycles']=text.count('[ObjectiveNative] DONE')
  report['cleanedPlayCycles']=text.count('[ObjectiveNative] CLEAN input_restored=true')
  report['expectedPlayCycles']=a.cycles
 finally:
  if rec and rec.poll()is None:
   try:rec.stdin.write(b'q\n');rec.stdin.flush();rec.wait(timeout=20)
   except(BrokenPipeError,OSError,subprocess.TimeoutExpired):rec.terminate();rec.wait(timeout=10)
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
  for h in handles:h.close()
  if scene.read_bytes()==temporary:scene.write_bytes(original)
  else:
   current=json.loads(scene.read_text('utf-8-sig'))
   for ent in current['entities']:ent['components']=[c for c in ent['components']if c['id']!=cid]
   save(scene,current);report['concurrentSceneChangesPreserved']=True
  for p in [script,Path(str(script)+'.meta'),gate]:
   if p.is_file():p.unlink()
  report['sceneRestored']=sha(scene)==hashlib.sha256(original).hexdigest();report['editorClosed']=proc is None or proc.poll()is not None
  save(out/'run.json',report)
 print(json.dumps(report,ensure_ascii=False),flush=True)
 assert report.get('routeFinished')and report.get('exitCode')==0 and report['sceneRestored']and not report.get('errors')
 assert report['completedPlayCycles']==a.cycles and report['cleanedPlayCycles']==a.cycles
if __name__=='__main__':main()
