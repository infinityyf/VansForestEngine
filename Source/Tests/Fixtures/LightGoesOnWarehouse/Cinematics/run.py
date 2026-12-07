"""Lease-guarded native Editor rehearsal; same project, temporary default scene."""
import os,json,subprocess,time,hashlib,argparse
from pathlib import Path
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Cinematics'
ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--seconds',type=int,default=30);ap.add_argument('--record',action='store_true');ap.add_argument('--switch',action='store_true');ap.add_argument('--photos',action='store_true');a=ap.parse_args()
lease=json.loads((E.parent/'coordination.json').read_text('utf-8-sig'))['editorLease']
assert lease['ownerThreadId']==os.environ['CODEX_THREAD_ID'] and 'Stage1' in lease['scope']
q=subprocess.run(['powershell','-NoProfile','-Command','Get-Process -Name ForestEditor,ForestRuntime,ForestGameLauncher,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress'],capture_output=True,text=True)
assert not q.stdout.strip(),q.stdout
out=E/a.run;out.mkdir()
cfg=P/'ForestProject.json';original=cfg.read_bytes();doc=json.loads(original.decode('utf-8-sig'));doc['defaultScene']='Scenes/WarehouseSequence_'+('SwitchPrevis'if a.switch else 'Previs')+'.json'
(out/'original_project_config.json').write_bytes(original)
sp=P/doc['defaultScene'];sd=json.loads(sp.read_text('utf-8'))
fields=next(c for e in sd['entities']if e['name']=='WarehouseSequence_PrevisDriver'for c in e['components']if c['type']=='Script')['data']['fields']
fields.pop('manualStart',None);fields['photoMode']=a.photos
sp.write_text(json.dumps(sd,ensure_ascii=False,indent=2)+'\n','utf-8')
plan=dict(mode='play',giMode='clipmapDDGI',endAfterAcceptedFrames=6000,events=[],captures=[dict(afterAcceptedFrames=f,display=True,giViews=False)for f in [125,170,230,300,400,550,700,900]])
if a.photos:
 frames=[500,800,1100]if a.switch else [500,850]
 plan.update(endAfterAcceptedFrames=max(frames)+4,captures=[dict(afterAcceptedFrames=f,display=True,giViews=False)for f in frames])
(out/'plan.json').write_text(json.dumps(plan))
env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='0',FORESTENGINE_AUTOMATION_GI_EVENT_PLAN=str(out/'plan.json'),FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT=str(out/'gpu'))
if a.record:
 env.pop('FORESTENGINE_AUTOMATION_GI_EVENT_PLAN');env.pop('FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT')
root=W/'RuntimeSnapshots/RendererClipmapGI_20261205';exe=root/'Release/ForestEditor.exe'
report=dict(editor=str(exe),editorSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),sceneSha256=hashlib.sha256((P/doc['defaultScene']).read_bytes()).hexdigest(),startUnix=time.time(),editorClosed=False)
try:
 cfg.write_text(json.dumps(doc,ensure_ascii=False,indent=2)+'\n','utf-8')
 with (out/'stdout.log').open('wb')as log,(out/'stderr.log').open('wb')as err:
  proc=subprocess.Popen([str(exe)],cwd=root,env=env,stdout=log,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW)
  report['pid']=proc.pid;(out/'run.json').write_text(json.dumps(report,indent=2))
  status=json.loads((E/'status.json').read_text('utf-8-sig'));status.update(state='native_previs_running',editorPid=proc.pid,editorClosed=False);(E/'status.json').write_text(json.dumps(status,indent=2))
  print('EDITOR_PID',proc.pid,flush=True)
  recorder=None
  while proc.poll()is None:
   if a.record and recorder is None and '[WarehouseSequence] fixture_started' in (out/'stdout.log').read_text('utf-8',errors='replace'):
    ff=W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
    title='ForestEngine — LightGoesOnSliceDemoProject — '+('WarehouseSequence_SwitchPrevis'if a.switch else 'WarehouseSequence_Previs')
    report['recordStartUnix']=time.time()
    found=subprocess.run(['powershell','-NoProfile','-Command',f'(Get-Process -Id {proc.pid}).MainWindowHandle'],capture_output=True,text=True,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    handle=int(found.stdout.strip());assert handle>0,'Owned Editor window handle unavailable'
    report['capturedHwnd']=handle
    filter_name=f'gfxcapture=hwnd={handle}:max_framerate=30:capture_cursor=0'
    recorder=subprocess.Popen([str(ff),'-hide_banner','-y','-f','lavfi','-i',filter_name,'-vf','hwdownload,format=bgra','-t','26','-c:v','libx264','-preset','ultrafast','-crf','21','-pix_fmt','yuv420p',str(out/'native_window.mp4')],stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=(out/'recorder.log').open('wb'),creationflags=subprocess.CREATE_NO_WINDOW)
   time.sleep(.1)
  report['exitCode']=proc.returncode
  if recorder:report['recorderExit']=recorder.wait()
 report['editorClosed']=True
finally:
 cfg.write_bytes(original);report['configRestored']=cfg.read_bytes()==original;report['endUnix']=time.time();(out/'run.json').write_text(json.dumps(report,indent=2))
 print(json.dumps(report),flush=True)

