"""Serial same-project native attack rehearsal and WGC. Temporary script component only."""
from pathlib import Path
import argparse,hashlib,json,os,re,subprocess,time,uuid
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnEnemyKimodoAttacks_20261207'
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n','utf-8')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def ps(s):return subprocess.run(['powershell','-NoProfile','-Command',s],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def stop(r):
 if r and r.poll()is None:
  try:r.stdin.write(b'q\n');r.stdin.flush()
  except(OSError,BrokenPipeError):pass
  return r.wait(timeout=20)
 return r.returncode if r else None
def main():
 a=argparse.ArgumentParser();a.add_argument('--run',required=True);a.add_argument('--scenario',choices=['normal','interrupt'],default='normal');a.add_argument('--seconds',type=int,default=85);a.add_argument('--execute',action='store_true');x=a.parse_args()
 assert x.execute
 busy=ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress');assert not busy.stdout.strip(),busy.stdout
 l=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207/coordination.json'
 assert json.loads(l.read_text('utf-8-sig'))['nativeLease']['released']is True
 assert 'gfxcapture'in subprocess.run([str(FF),'-hide_banner','-filters'],capture_output=True,text=True,check=True).stdout
 out=E/x.run;out.mkdir();gate=out/'capture.gate';sp=P/'Scripts/_EnemyKimodoNative.lua';assert not sp.exists()
 scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();d=json.loads(original.decode('utf-8-sig'));cid=str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/KimodoAttackNative'))
 host=next(e for e in d['entities']if e['name']=='WarehouseSequence_Runtime')
 host['components'].append(dict(id=cid,type='Script',version=1,enabled=True,data=dict(path='Scripts/_EnemyKimodoNative.lua',language='lua',entry='Driver',fields=dict(gatePath=gate.as_posix(),scenario=x.scenario))))
 temporary=(json.dumps(d,ensure_ascii=False,indent=2)+'\n').encode('utf-8')
 report=dict(date='2026-12-07',scenario=x.scenario,editor=str(EXE),editorSha256=sha(EXE),sceneBaselineSha256=hashlib.sha256(original).hexdigest(),sceneEntities=len(d['entities']),clips={n:sha(P/f'Assets/HandCombat/Enemy/{n}.vclip')for n in ['PalmWhip','PalmCatch']},startUnix=time.time(),computerUse=False,osInput=False,actorPlacement=False,hitInjection=False,errors=[])
 lease=json.loads((E/'coordination.json').read_text('utf-8'));lease.update(state='NATIVE_ATTACK_VALIDATION',nativeLease=dict(released=False,owner='root',run=x.run));save(E/'coordination.json',lease)
 cfgHash=sha(P/'ForestProject.json');proc=rec=None;lh=eh=rh=ph=None
 try:
  sp.write_bytes((F/'native_driver.lua').read_bytes());scene.write_bytes(temporary)
  env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(x.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='0')
  lh=(out/'stdout.log').open('wb');eh=(out/'stderr.log').open('wb');proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=lh,stderr=eh,creationflags=subprocess.CREATE_NO_WINDOW)
  report.update(editorPid=proc.pid,editorClosed=False);save(out/'run.json',report);print('EDITOR_PID',proc.pid,flush=True);deadline=time.monotonic()+x.seconds+180
  while proc.poll()is None:
   text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
   if not rec and '[KimodoAttackNative] START'in text:
    hwnd=int(ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle').stdout.strip());assert hwnd>0
    rh=(out/'recorder.log').open('wb');ph=(out/'progress.log').open('wb')
    rec=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,scale=1280:-2','-t',str(x.seconds),'-c:v','libx264','-preset','veryfast','-crf','24','-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=ph,stderr=rh,creationflags=subprocess.CREATE_NO_WINDOW)
    report['hwnd']=hwnd;print('RECORDING',flush=True)
   if rec and not gate.exists():
    ns=re.findall(r'^frame=(\d+)\s*$',(out/'progress.log').read_text('utf-8',errors='replace'),re.M)
    if ns and max(map(int,ns))>=3:gate.write_text('Actual WGC frames captured.\n','utf-8');print('CAPTURE_GATE',flush=True)
    if rec.poll()is not None:raise RuntimeError('Recorder failed before gate')
   if '[KimodoAttackNative] DONE'in text and rec and rec.poll()is None:report['recorderExit']=stop(rec);report['routeFinished']=True;print('ATTACK_ROUTE_DONE',flush=True)
   report['errors']=list(dict.fromkeys(line for line in text.splitlines()if re.search(r'\[(ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',line,re.I)))
   if(out/'native_window.mp4').exists()and(out/'native_window.mp4').stat().st_size>32*1048576:raise RuntimeError('32MiB capture budget exceeded')
   if time.monotonic()>deadline:raise RuntimeError('Owned Editor timed out')
   time.sleep(.1)
  report['exitCode']=proc.wait(timeout=20)
 finally:
  if rec:report['recorderExit']=stop(rec)
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
  for h in(lh,eh,rh,ph):
   if h:h.close()
  if scene.read_bytes()==temporary:scene.write_bytes(original)
  else:
   current=json.loads(scene.read_text('utf-8-sig'))
   for e in current['entities']:e['components']=[c for c in e['components']if c['id']!=cid]
   save(scene,current);report['concurrentSceneChangesPreserved']=True
  for f in[sp,sp.with_suffix('.lua.meta'),gate]:
   if f.exists():f.unlink()
  report.update(editorClosed=proc is None or proc.poll()is not None,sceneRestored=sha(scene)==hashlib.sha256(original).hexdigest(),projectConfigUnchanged=sha(P/'ForestProject.json')==cfgHash,endUnix=time.time());save(out/'run.json',report)
  lease.update(state='NATIVE_REVIEW',nativeLease=dict(released=True),lastRun=x.run);save(E/'coordination.json',lease)
 print(json.dumps(report,ensure_ascii=False),flush=True)
 assert report.get('routeFinished')and report.get('exitCode')==0 and not report['errors'],report
if __name__=='__main__':main()
