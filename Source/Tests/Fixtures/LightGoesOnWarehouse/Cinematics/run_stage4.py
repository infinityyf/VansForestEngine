"""Own-lease main-scene native route runner. No UI/OS input, teleport or hit injection."""
from pathlib import Path
import argparse,hashlib,json,os,re,subprocess,sys,time,uuid
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent;E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Cinematics'
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe';FF=W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n','utf-8')
def production_inputs():
 paths={EXE,F/'native_route.lua',Path(__file__),P/'Scenes/LightGoesOn.json',P/'ForestProject.json',P/'Tools/OpenEditor.ps1'}
 paths.update((P/'Scripts').rglob('*.lua'))
 for x in (P/'Assets').rglob('*'):
  if x.is_file() and (x.suffix.lower() in {'.vbonemask','.vanimator','.vanimrig','.vclip','.vnavmesh','.vtimeline','.vaction','.vactiongraph','.vtagtree','.veffect'} or x.name.startswith('HC_Mimic') or any(k in x.parts for k in ('GAF','WarehouseSequence','Mimic'))):paths.add(x)
 return {str(x):sha(x) for x in sorted(paths)}
def lease():
 l=read(E.parent/'coordination.json')['editorLease'];assert l['ownerThreadId']=='01a2465e-0347-7d81-a835-5d4f31b9f149'and'C sole protected delta integration' in l['scope'];return l
def ps(command):return subprocess.run(['powershell','-NoProfile','-Command',command],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def stop(recorder):
 if recorder and recorder.poll()is None:
  try:recorder.stdin.write(b'q\n');recorder.stdin.flush()
  except (BrokenPipeError,OSError):pass
  return recorder.wait(timeout=15)
 return recorder.returncode if recorder else None
def main():
 a=argparse.ArgumentParser();a.add_argument('--switch-case',choices=['story','cycles','dark_story','reset_before','reset_after','cancel_press','ordinary','empty','attack_recovery','hit_recovery','death_stand','death_low','death_interrupt','death_fatal','boundary','cover','cancel_wait','cancel_guard','cancel_approach'],default='ordinary');a.add_argument('--run',required=True);a.add_argument('--seconds',type=int,default=25);a.add_argument('--execute',action='store_true');a.add_argument('--gpu-frames',default='');a.add_argument('--end-frame',type=int);args=a.parse_args()
 assert args.execute,'Explicit --execute required';l=lease()
 busy=ps('Get-Process -Name ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender,ffmpeg -ErrorAction SilentlyContinue | Select-Object Id,ProcessName,Path | ConvertTo-Json -Compress')
 assert not busy.stdout.strip(),busy.stdout;assert busy.returncode in[0,1],busy.stderr
 out=E/args.run;out.mkdir();scratch=W/'.scratch/WarehouseSequenceControl';scratch.mkdir(exist_ok=True)
 gate=scratch/(args.run+'.gate');abort=scratch/(args.run+'.abort');assert not gate.exists()and not abort.exists()
 scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();doc=json.loads(original.decode('utf-8-sig'))
 host=next(e for e in doc['entities']if e['name']=='WarehouseSequence_Runtime');cid=str(uuid.uuid5(uuid.NAMESPACE_URL,'WarehouseSequence/native-route-fixture'))
 assert not any(c['id']==cid for c in host['components'])
 inputs=production_inputs();save(out/'inputs.json',dict(before=inputs))
 driver=P/'Scripts/WarehouseSequence_NativeRoute.lua';assert not driver.exists();driver.write_bytes((F/'native_route.lua').read_bytes());driverHash=sha(driver)
 if args.switch_case=='death_interrupt':
  owner=next(c for c in host['components']if c['type']=='Script'and c['data']['entry']=='Sequence')
  owner['data']['fields'].update(noShake=True,noBlur=True,reduceFlashes=True)
 host['components'].append(dict(id=cid,type='Script',version=1,enabled=True,data=dict(path='Scripts/WarehouseSequence_NativeRoute.lua',language='lua',entry='Driver',fields=dict(switchCase=args.switch_case,gatePath=str(gate),abortPath=str(abort)))))
 temporary=(json.dumps(doc,ensure_ascii=False,indent=2)+'\n').encode('utf-8');config=P/'ForestProject.json';configBytes=config.read_bytes()
 report=dict(date=time.strftime('%Y-%m-%d'),type='Stage4 actual main-scene native route',run=args.run,switchCase=args.switch_case,lease=l,editor=str(EXE),editorSha256=sha(EXE),sceneBaselineSha256=hashlib.sha256(original).hexdigest(),fixtureSha256=driverHash,fixtureMovesSpawn=False,formalActorFoot=next(c['data']['position'] for e in doc['entities'] if e['name']=='SurvivalCharacter' for c in e['components'] if c['type']=='Transform'),computerUse=False,osUiInput=False,hitInjection=False,teleport=False,explicitCheckpointInput=args.switch_case.startswith(('death_','reset_'))or args.switch_case=='attack_recovery',editorClosed=True,errors=[],startUnix=time.time())
 env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(args.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='0')
 if args.gpu_frames:
  frames=[int(x)for x in args.gpu_frames.split(',')]
  plan=dict(mode='play',giMode='clipmapDDGI',endAfterAcceptedFrames=args.end_frame or max(max(frames)+200,args.seconds*120),events=[],captures=[dict(afterAcceptedFrames=f,display=True,giViews=False)for f in frames]);save(out/'plan.json',plan)
  env.update(FORESTENGINE_AUTOMATION_GI_EVENT_PLAN=str(out/'plan.json'),FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT=str(out/'gpu'))
 proc=None;recorder=None;recordStopped=False;logHandle=errHandle=recordLog=progress=None
 error=re.compile(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/|\[WarehouseSequence\] ERROR|\[WarehouseSequenceRoute\] FAIL',re.I)
 try:
  lease();scene.write_bytes(temporary)
  logHandle=(out/'stdout.log').open('wb');errHandle=(out/'stderr.log').open('wb')
  proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=logHandle,stderr=errHandle,creationflags=subprocess.CREATE_NO_WINDOW)
  report.update(editorPid=proc.pid,editorClosed=False);save(out/'run.json',report)
  status=read(E/'status.json');status.update(state='stage4_native_running',editorPid=proc.pid,editorClosed=False,currentStep='Actual main Scene native route '+args.run);save(E/'status.json',status)
  deadline=time.monotonic()+args.seconds+180;lastSeen=set()
  while proc.poll()is None:
   text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
   for line in text.splitlines():
    if error.search(line)and line not in lastSeen:report['errors'].append(line);lastSeen.add(line);print('NATIVE_ERROR',line[:450],flush=True)
   if recorder is None and '[WarehouseSequenceRoute] START' in text:
    lease();found=ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle');hwnd=int(found.stdout.strip());assert hwnd>0
    report.update(capturedHwnd=hwnd,recordStartUnix=time.time());recordLog=(out/'recorder.log').open('wb');progress=(out/'progress.log').open('wb')
    recorder=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,crop=1556:874:410:160','-t',str(args.seconds+10),'-c:v','libx264','-preset','veryfast','-crf','24','-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=progress,stderr=recordLog,creationflags=subprocess.CREATE_NO_WINDOW)
    report['recorderPid']=recorder.pid;print('EDITOR_PID',proc.pid,'HWND',hwnd,flush=True)
   if recorder and not gate.exists():
    frames=re.findall(r'^frame=(\d+)\s*$',(out/'progress.log').read_text('utf-8',errors='replace'),re.M)
    if frames and max(map(int,frames))>=3:lease();gate.write_text('WGC real frames captured; original input route starts.\n','utf-8');report['gateUnix']=time.time();print('ROUTE_GATE',flush=True)
   if report['errors']and not abort.exists():abort.write_text('Release fixture inputs; bounded normal Editor stop.\n','utf-8')
   if recorder and not recordStopped:
    if recorder.poll()is not None:
     report['recorderExit']=recorder.returncode;recordStopped=True
     if recorder.returncode:report['errors'].append('WGC recorder failed')
    elif '[WarehouseSequenceRoute] CONTROLLED_ROUTE_FINISHED' in text or '[WarehouseSequenceRoute] SPECIAL_FINISHED' in text:
     report['recorderExit']=stop(recorder);recordStopped=True;report['routeFinished']=True
    elif (out/'native_window.mp4').exists()and(out/'native_window.mp4').stat().st_size>48*1048576:
     report['recorderExit']=stop(recorder);recordStopped=True;report['errors'].append('48MiB video budget reached');abort.write_text('video budget','utf-8')
   if time.monotonic()>deadline:
    report['errors'].append('Own Editor timeout forced termination');proc.terminate();report['forcedTermination']=True;proc.wait(timeout=15);break
   time.sleep(.10)
  report['exitCode']=proc.wait();report['editorClosed']=True
  if recorder and not recordStopped:report['recorderExit']=stop(recorder)
 finally:
  if recorder and recorder.poll()is None:report['recorderExit']=stop(recorder)
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=15);report['forcedTermination']=True
  report['editorClosed']=proc is None or proc.poll()is not None
  for handle in[logHandle,errHandle,recordLog,progress]:
   if handle:handle.close()
  if scene.read_bytes()==temporary:scene.write_bytes(original)
  else:
   now=read(scene);h=next(e for e in now['entities']if e['name']=='WarehouseSequence_Runtime');h['components']=[c for c in h['components']if c['id']!=cid];save(scene,now);report['unexpectedSceneMutation']=True
  if driver.exists()and sha(driver)==driverHash:driver.unlink()
  for p in[gate,abort]:
   if p.exists():p.unlink()
  report.update(sceneRestored=sha(scene)==report['sceneBaselineSha256'],configRestored=config.read_bytes()==configBytes,endUnix=time.time(),nativeAcceptance='OPEN_REQUIRES_NATIVE_REVIEW')
  after=production_inputs()
  changed={k:after.get(k) for k in inputs.keys()|after.keys() if inputs.get(k)!=after.get(k)}
  save(out/'inputs.json',dict(before=inputs,afterChanged=changed,unchanged=not changed))
  report['productionInputsUnchanged']=not changed
  if changed:report['errors'].append('Production input changes: '+str(list(changed)))
  if(out/'stdout.log').exists():
   text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace');report['events']=[x for x in text.splitlines()if '[WarehouseSequence' in x]
   report['proceduralRejects']=text.count('Procedural transaction rejected')
   if '[WarehouseSequenceRoute] FAIL' in text or '[WarehouseResponse] timeout' in text or '[WarehouseResponse] owner error' in text:report['errors'].append('Story/route failure, inspect native log')
   if report['proceduralRejects']:report['errors'].append('Native procedural transaction rejected')
   edges=re.findall(r'\[WarehouseSwitchInput\] edge phase=(\w+) subphase=(\w+) recovery=(\w+)',text)
   issued=text.count('[WarehouseSequenceRoute] single_F case=')
   matched=len(edges)==1 and (args.switch_case in ('story','cycles','dark_story','reset_before','reset_after','cancel_press','ordinary','empty') or
    (args.switch_case=='hit_recovery' and edges[0][0]=='body_recoil' and edges[0][2]=='hit' and '[PalmImpact] react' in text) or
    (args.switch_case=='attack_recovery' and (edges[0][0]=='release_tail' or
      (edges[0][0]=='attack' and edges[0][1] in ('recover','exit')))))
   report['singleF']=dict(issued=issued,consumed=edges,requestedPhaseObserved=matched,
    routeReceiptsComplete='[WarehouseSequenceRoute] CONTROLLED_ROUTE_FINISHED' in text,
    verdict='OPEN_REVIEW' if issued==1 and matched and '[WarehouseSequenceRoute] CONTROLLED_ROUTE_FINISHED' in text else 'INCOMPLETE')
   if args.switch_case.startswith(('death_','cancel_','reset_')) or args.switch_case in ('boundary','cover'):
    report.pop('singleF');report['specialFinished']='[WarehouseSequenceRoute] SPECIAL_FINISHED' in text
    if not report['specialFinished']:report['errors'].append('Missing specialist route completion')
   elif report['singleF']['verdict']=='INCOMPLETE':report['errors'].append('Missing single F, requested consumption phase or route receipts')
   if args.switch_case=='death_fatal':
    fatal=text.find('health=0.0 low=')
    start=text.rfind('[WarehouseSequenceRoute] late presentation',0,fatal)
    end=text.find('[WarehouseDefeat] start handle=',fatal)
    section=text[start:end] if 0<=start<fatal<end else ''
    if not ('pistol state: Reloading' in section and '[WarehouseReload] request' in section
            and 'accepted=true' in section and 'completed=false' in section):
     report['errors'].append('Missing genuine fatal presentation overlap and ended receipt')
   if args.switch_case=='death_interrupt':
    if not ('ended requestedHandle=none completed=true' in text and
            all('[WarehouseReload] request reason='+r in text for r in ('LeonBound','LeonFlinch'))):
     report['errors'].append('Missing ordinary completion or either real takeover')
   report['switchInputEvents']=[line for line in text.splitlines() if '[WarehouseSwitchInput]' in line]
   report['vmaZeroObserved']=bool(re.search(r'\[VMA\].*\ballocations=0\b',text))
  save(out/'run.json',report);status=read(E/'status.json');status.update(editorClosed=report['editorClosed'],state='stage4_native_review_open',latestNativeRun=str(out/'run.json'));save(E/'status.json',status)
  print(json.dumps({k:report.get(k)for k in ['exitCode','editorClosed','sceneRestored','configRestored','recorderExit','routeFinished','errors']}),flush=True)
if __name__=='__main__':main()
