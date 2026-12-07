"""租约/进程保护的原生 Editor 自动运行和 WGC 连续捕获，无 UI 输入模拟。"""
from pathlib import Path
import argparse,hashlib,json,os,subprocess,time
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Enemy'
FF=W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--seconds',type=int,default=34);a=ap.parse_args()
 lease=json.loads((E.parent/'coordination.json').read_bytes())['editorLease']
 assert lease['ownerThreadId']==os.environ['CODEX_THREAD_ID'] and 'Enemy AI' in lease['scope']
 q=subprocess.run(['powershell','-NoProfile','-Command','Get-Process -Name ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
 assert not q.stdout.strip(),q.stdout
 out=E/a.run;out.mkdir();cfg=P/'ForestProject.json';original=cfg.read_bytes();doc=json.loads(original)
 doc['defaultScene']='Scenes/WarehouseEnemy_Stage2Native.json'
 report={'editor':str(EXE),'editorSha256':hashlib.sha256(EXE.read_bytes()).hexdigest(),
         'sceneSha256':hashlib.sha256((P/doc['defaultScene']).read_bytes()).hexdigest(),
         'fixture':json.loads((P/'SourceAssets/WarehouseEnemy_20261205/native-fixture.json').read_bytes()),'startUnix':time.time(),
         'editorClosed':False,'noComputerUse':True,'noRuntimeTeleport':True,'noHitInjection':True}
 files=[P/'Scripts'/name for name in ['WarehouseEnemyNative_Driver.lua','palm_performance.lua','palm_filament.lua','palm_locomotion.lua','palm_tracks.lua','palm_decision.lua','palm_step_tracks.lua','palm_motion_tracks.lua','demohall_runtime.lua']]
 files += [P/'Assets/HandCombat/Enemy/WarehouseFloor.vnavmesh',P/'ProjectSettings/NavigationSettings.json']
 files += list((P/'Assets/HandCombat/Enemy').glob('Palm*.vclip'))
 files += [P/'Assets/Crowd/CitySample/TownJacket.vanimator',P/'Assets/Crowd/CitySample/TownJacket.vanimrig',W/'ForestEngine/ForestEngine/Source/EngineCore/RenderCore/VansScenePhysics.cpp',W/'ForestEngine/ForestEngine/Source/EngineCore/GameplayActionAdapters/Combat/VansCombatActionService.cpp']
 report['inputSha256']={str(p.relative_to(W)):hashlib.sha256(p.read_bytes()).hexdigest()for p in files}
 env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
 env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='0')
 recorder=None;proc=None
 try:
  cfg.write_text(json.dumps(doc,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
  with(out/'stdout.log').open('wb')as stdout,(out/'stderr.log').open('wb')as stderr:
   proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
   report['pid']=proc.pid
   status=json.loads((E/'status.json').read_bytes());status.update(status='NATIVE_ENEMY_RUNNING',stage=a.run,editorPid=proc.pid,editorClosed=False,buildRoot=str(ROOT));(E/'status.json').write_text(json.dumps(status,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
   print('EDITOR_PID',proc.pid,flush=True)
   while proc.poll()is None:
    log=(out/'stdout.log').read_text('utf-8',errors='replace')
    if 'Scene load scene_build_failed:' in log:
     report['sceneLoadFailed']=True;report['abnormalTermination']=True;proc.terminate();break
    if recorder is None and '[EnemyNative] fixture_started' in log:
     q=subprocess.run(['powershell','-NoProfile','-Command',f'(Get-Process -Id {proc.pid}).MainWindowHandle'],capture_output=True,text=True,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
     hwnd=int(q.stdout.strip());assert hwnd>0
     report.update(capturedHwnd=hwnd,recordStartUnix=time.time())
     recorder=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra','-t',str(a.seconds-4),'-c:v','libx264','-preset','veryfast','-crf','24','-pix_fmt','yuv420p',str(out/'native_window.mp4')],stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=(out/'recorder.log').open('wb'),creationflags=subprocess.CREATE_NO_WINDOW)
     print('RECORDING_HWND',hwnd,flush=True)
    if time.time()-report['startUnix']>a.seconds+180:
     report['timeout']=True;proc.terminate();break
    time.sleep(.1)
   report['exitCode']=proc.wait(timeout=15);report['editorClosed']=True
   if recorder:report['recorderExit']=recorder.wait(timeout=a.seconds+20)
 finally:
  if proc and proc.poll()is None:proc.terminate();report['abnormalTermination']=True
  cfg.write_bytes(original);report.update(configRestored=cfg.read_bytes()==original,endUnix=time.time())
  (out/'run.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
  status=json.loads((E/'status.json').read_bytes());status.update(status='NATIVE_ENEMY_REVIEW_REQUIRED',editorPid=report.get('pid'),editorClosed=report['editorClosed'],lastNativeRun=a.run);(E/'status.json').write_text(json.dumps(status,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
  print(json.dumps(report,ensure_ascii=False),flush=True)
if __name__=='__main__':main()
