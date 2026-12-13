"""Bounded same-project StreetDetail rehearsal, native Editor and WGC, no OS input."""
from pathlib import Path
import argparse,hashlib,json,os,re,subprocess,time,uuid
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
def ps(s):return subprocess.run(['powershell','-NoProfile','-Command',s],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def stop(p):
 if p and p.poll()is None:
  try:p.stdin.write(b'q\n');p.stdin.flush()
  except (OSError,BrokenPipeError):pass
  return p.wait(timeout=20)
 return p.returncode if p else None
def own_runtime_files():
 # 冻结本任务实际资源，避免连续录像跨入混合作者版本。
 roots=['Assets/Slice/StreetDetail20261207/Ground','Assets/Slice/StreetDetail20261207/Patina']+['Assets/Backdrop/StreetDetail20261207/'+k for k in ('Bench','Building','FinishedFacilities','Facilities')]
 return {p.relative_to(P).as_posix():sha(p) for r in roots for p in sorted((P/r).rglob('*'))if p.is_file()}

def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--execute',action='store_true');ap.add_argument('--gi-capture',action='store_true');ap.add_argument('--case',choices=['tour','boundaries','wear','facilities','patina','details','appearance','gi'],default='tour');ap.add_argument('--capture-width',type=int,choices=[1600,2560],default=1600);a=ap.parse_args()
 assert a.execute,'Explicit --execute required'
 assert EXE.is_file()and FF.is_file(),'Official Editor and existing WGC recorder are required'
 filters=subprocess.run([str(FF),'-hide_banner','-filters'],capture_output=True,text=True,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
 assert 'gfxcapture' in filters.stdout,'Recorder must support native Windows Graphics Capture'
 busy=ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress')
 assert not busy.stdout.strip(),busy.stdout
 for rel,key in [('Gameplay/LightGoesOnStreetOpening_20261206/coordination.json','nativeLease'),('Rendering/AnamorphicLampFlare_20261206/coordination.json','nativeLease')]:
  lease=json.loads((W/'EngineDoc/07_Evidence'/rel).read_text('utf-8-sig'))[key]
  assert lease.get('released')is True,rel
 E.mkdir(parents=True,exist_ok=True);out=E/a.run;out.mkdir()
 gate=out/'capture.gate';driver=P/'Scripts/_StreetDetailNative.lua';assert not driver.exists()
 runtimeAtLaunch=own_runtime_files();save(out/'runtime_assets_at_launch.json',runtimeAtLaunch)
 scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();doc=json.loads(original.decode('utf-8-sig'))
 cid=str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/StreetDetailNative'))
 host=next(e for e in doc['entities']if e['name']=='WarehouseSequence_Runtime')
 host['components'].append({'id':cid,'type':'Script','version':1,'enabled':True,'data':{'path':'Scripts/_StreetDetailNative.lua','language':'lua','entry':'Driver','fields':{'gatePath':gate.as_posix(),'routeCase':a.case,'layoutPath':(F/'native_layout.lua').as_posix()}}})
 follow=next(c for e in doc['entities']for c in e['components']if c['type']=='Script'and c['data'].get('entry')=='CameraFollow');follow['data']['fields']['captureMouse']=True
 temporary=(json.dumps(doc,ensure_ascii=False,indent=2)+'\n').encode('utf-8')
 report={'date':'2026-12-07','kind':'same_project_native_editor_street_detail','editor':str(EXE),'editorSha256':sha(EXE),'formalSceneSha256':hashlib.sha256(original).hexdigest(),
  'controllerSha256':sha(P/'Scripts/leon_survival_controller.lua'),'driverSha256':sha(F/'native_driver.lua'),'recorder':str(FF),'startUnix':time.time(),
  'noComputerUse':True,'noOSInput':True,'routeCase':a.case,'captureWidth':a.capture_width,'explicitActorPlacement':a.case in ('boundaries','facilities'),'physicsGroundFlagsFabricated':False,'editorClosed':True,'errors':[]}
 save(E/'coordination.json',{'owner':os.environ.get('CODEX_THREAD_ID','root'),'state':'NATIVE_STREET_DETAIL_RUNNING','nativeLease':{'released':False,'scope':'street set dressing native validation only'},'run':a.run})
 cfg=P/'ForestProject.json';cfgHash=sha(cfg);proc=rec=None;lh=eh=rh=ph=None;detailCaptured=set()
 try:
  driver.write_bytes((F/'native_driver.lua').read_bytes());scene.write_bytes(temporary)
  (out/'driver_executed.lua.txt').write_bytes(driver.read_bytes());(out/'layout_executed.lua.txt').write_bytes((F/'native_layout.lua').read_bytes());report['layoutSha256']=sha(F/'native_layout.lua')
  env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
  env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS='190',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='0')
  if a.gi_capture:
   # 显式一次GI数值读回；不改变照明设置，不作为性能采样。
   assert __import__('shutil').disk_usage(W).free>5*1024**3
   env.update(FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(out/'GIDiagnostic'),FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES='1000000',FORESTENGINE_GPU_PROFILE_CAPTURE_GI_VIEWS='1',FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',FORESTENGINE_GPU_PROFILE_CAPTURE_SKY_LIGHTING='1')
   report['giDiagnosticCapture']='Existing native readback on shutdown after hold; no performance acceptance. Geometry participation is captured separately because the existing engine forbids mixing event QA with profile capture.'

  lh=(out/'stdout.log').open('wb');eh=(out/'stderr.log').open('wb')
  proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=lh,stderr=eh,creationflags=subprocess.CREATE_NO_WINDOW)
  report.update(pid=proc.pid,editorClosed=False);save(out/'run.json',report);print('EDITOR_PID',proc.pid,flush=True)
  deadline=time.monotonic()+450
  while proc.poll()is None:
   text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
   if rec is None and '[StreetDetailNative] START' in text:
    hwnd=int(ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle').stdout.strip());assert hwnd>0
    rh=(out/'recorder.log').open('wb');ph=(out/'progress.log').open('wb')
    rec=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0',
     '-vf',f'hwdownload,format=bgra,scale={a.capture_width}:-2','-t','195','-c:v','libx264','-preset','veryfast','-crf','24','-pix_fmt','yuv420p',
     '-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=ph,stderr=rh,creationflags=subprocess.CREATE_NO_WINDOW)
    report['capturedHwnd']=hwnd;print('RECORDING_HWND',hwnd,flush=True)
   if rec and not gate.exists():
    ns=re.findall(r'^frame=(\d+)\s*$',(out/'progress.log').read_text('utf-8',errors='replace'),re.M)
    if ns and max(map(int,ns))>=3:gate.write_text('Actual WGC frames captured.\n','utf-8');print('CAPTURE_GATE',flush=True)
   if rec and rec.poll()is not None and not gate.exists():
    raise RuntimeError('Native recorder failed before the capture gate; see recorder.log')
   if rec and a.case in ('details','appearance','gi'):
    for match in re.finditer(r'\[StreetDetailNative\] DETAIL_CAPTURE_READY[^\r\n]* step=([^ ]+)',text):
     name=match.group(1)
     if name in detailCaptured:continue
     detailCaptured.add(name)
     subprocess.run([str(FF),'-v','error','-y','-f','lavfi','-i',f'gfxcapture=hwnd={report["capturedHwnd"]}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra','-frames:v','1',str(out/(name+'_lossless_window.png'))],check=True,timeout=12,creationflags=subprocess.CREATE_NO_WINDOW)
   if '[StreetDetailNative] DONE' in text and rec and rec.poll()is None:report['recorderExit']=stop(rec);report['routeFinished']=True;print('ROUTE_FINISHED',flush=True);(out/'close.request').write_text('Route finished; close owned Editor normally.','utf-8')
   if '[StreetDetailNative] FAIL' in text and not (out/'close.request').exists():(out/'close.request').write_text('Owned test failed; close normally.','utf-8')
   if re.search(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',text,re.I):
    report['errors']=list(dict.fromkeys(x for x in text.splitlines()if re.search(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',x,re.I)))
   if (out/'close.request').exists() and proc.poll()is None:ps(f'(Get-Process -Id {proc.pid}).CloseMainWindow()')
   if time.monotonic()>deadline:report['errors'].append('Owned Editor timeout');proc.terminate();report['forcedTermination']=True;break
   time.sleep(.1)
  report['exitCode']=proc.wait(timeout=20);report['editorClosed']=True
 except Exception as ex:
  report['errors'].append(type(ex).__name__+': '+str(ex));raise
 finally:
  if rec:report['recorderExit']=stop(rec)
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
  for h in(lh,eh,rh,ph):
   if h:h.close()
  if scene.read_bytes()==temporary:scene.write_bytes(original)
  else:
   current=json.loads(scene.read_text('utf-8-sig'))
   for e in current['entities']:e['components']=[c for c in e['components']if c['id']!=cid]
   save(scene,current);report['concurrentSceneEditPreserved']=True
  for p in(driver,driver.with_suffix('.lua.meta'),out/'close.request'):
   if p.exists():p.unlink()
  if gate.exists():gate.unlink()
  report['ownRuntimeResourcesUnchangedDuringRun']=own_runtime_files()==runtimeAtLaunch
  report.update(sceneRestored=sha(scene)==hashlib.sha256(original).hexdigest(),projectConfigUnchanged=sha(cfg)==cfgHash,endUnix=time.time(),editorClosed=proc is None or proc.poll()is not None)
  save(out/'run.json',report);save(E/'coordination.json',{'state':'NATIVE_STREET_DETAIL_REVIEW','nativeLease':{'released':True},'run':a.run,'editorClosed':report['editorClosed']})
 print(json.dumps(report,ensure_ascii=False),flush=True)
 assert report.get('routeFinished')and report.get('exitCode')==0 and not report['errors']and report['ownRuntimeResourcesUnchangedDuringRun'],report
if __name__=='__main__':main()
