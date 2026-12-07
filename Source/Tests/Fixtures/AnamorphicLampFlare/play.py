"""Record current opening and warehouse through the existing engine input facade."""
from pathlib import Path
import argparse,copy,json,os,subprocess as sp,sys,time,traceback,uuid
sys.dont_write_bytecode=True
from audit import W,F,P,E,OWNER,sha,save
from preview import section
sys.path.insert(0,str(F/'Source/Tests/Fixtures/LightGoesOn/Shadow308'))
from guard308 import require_idle,inventory

def main():
 ap=argparse.ArgumentParser();ap.add_argument('--name',required=True);ap.add_argument('--seconds',type=int,default=105)
 ap.add_argument('--amount',type=float,default=1.1);ap.add_argument('--length',type=float,default=64);ap.add_argument('--attenuation',type=float,default=.60);ap.add_argument('--cycles',type=int,default=1)
 ap.add_argument('--mode',choices=('ordinary','long','retry'),default='ordinary');ap.add_argument('--record',action='store_true');a=ap.parse_args()
 out=E/a.name;out.mkdir();require_idle();save(out/'processes_before.json',inventory())
 scene=P/'Scenes/LightGoesOn.json';raw=scene.read_bytes();block,profile=section(raw,'postProcess');q=copy.deepcopy(profile)
 q['bloom'].update(shapeMode=1,shapeIntensity=a.amount,streakLength=a.length,streakAttenuation=a.attenuation)
 pp=json.dumps(q,ensure_ascii=False,indent=6).encode();assert raw.count(block)==1
 fixture=F/'Source/Tests/Fixtures'
 code=b'local warehouseDriver=(function()\n'+(fixture/'LightGoesOnWarehouse/Cinematics/native_route.lua').read_bytes()+b'\nend)().Driver\n'+(fixture/'LightGoesOnStreetOpening/route.lua').read_bytes()
 marker=b"' bloom='..b..' blur='"
 assert code.count(marker)==1
 code=code.replace(marker,b"' bloom='..b..' shapeMode='..profile.bloom.shapeMode..' shapeLength='..profile.bloom.streakLength..' shapeAmount='..profile.bloom.shapeIntensity..' blur='")
 path=P/'Scripts/AnamorphicReview.lua';assert not path.exists()
 host=next(e for e in json.loads(raw)['entities'] if e['name']=='WarehouseSequence_Runtime')
 comp=dict(id=str(uuid.uuid4()),type='Script',version=1,enabled=True,data=dict(path='Scripts/AnamorphicReview.lua',language='lua',entry='Review',fields=dict(mode=a.mode,gatePath=str(out/'run.json'))))
 i=raw.index(host['id'].encode());i=raw.index(b'[',raw.index(b'"components"',i))+1
 addition=json.dumps(comp).encode()+b',';temp=(raw[:i]+addition+raw[i:]).replace(block,pp,1)
 B=W/'ForestEngine/.build/cmake-win/ForestEngine';exe=B/'Release/ForestEditor.exe'
 report=dict(owner=OWNER,type='Native opening/warehouse input route',date='2026-12-06',scene=sha(raw),testScene=sha(temp),driver=sha(code),editor=sha(exe.read_bytes()),mode=a.mode,cycles=a.cycles,profile=q,state='PREPARING',closed=True,launchUnix=time.time())
 def publish():
  save(out/'run.json',report);save(E/'status.json',dict(owner=OWNER,state=report['state'],editorClosed=report['closed'],run=a.name,pid=report.get('pid'),scene=sha(raw)))
 env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES=str(a.cycles),FORESTENGINE_AUTOCLOSE_SECONDS='0')
 ff=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe' if a.record else None
 assert ff is None or ff.is_file(),'Shared media tool unavailable; do not install a duplicate'
 proc=rec=None;publish()
 log=(out/'editor.log').open('wb');media=(out/'capture.log').open('wb')
 try:
  assert scene.read_bytes()==raw;path.write_bytes(code);scene.write_bytes(temp)
  proc=sp.Popen([exe],cwd=B,env=env,stdout=log,stderr=sp.STDOUT,creationflags=sp.CREATE_NO_WINDOW)
  report.update(pid=proc.pid,state='NATIVE_RUNNING',closed=False);publish();deadline=time.monotonic()+a.seconds*a.cycles+180
  while proc.poll() is None and time.monotonic()<deadline:
   if a.record and rec is None:
    r=sp.run(['powershell','-NoProfile','-Command',f'(Get-Process -Id {proc.pid}).MainWindowHandle'],capture_output=True,text=True,creationflags=sp.CREATE_NO_WINDOW)
    hwnd=r.stdout.strip()
    if hwnd.isdigit() and int(hwnd):
     rec=sp.Popen([ff,'-hide_banner','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra','-c:v','libx264','-preset','veryfast','-crf','21','-pix_fmt','yuv420p',out/'native_window.mp4'],stdin=sp.PIPE,stdout=media,stderr=media,creationflags=sp.CREATE_NO_WINDOW)
     report.update(recorder=rec.pid,hwnd=hwnd,recordStartUnix=time.time());publish()
   time.sleep(.3)
 except Exception:report['exception']=traceback.format_exc()
 finally:
  if proc and proc.poll() is None:proc.terminate();proc.wait(20);report['timeout']=True
  if rec:
   if rec.poll() is None:rec.communicate(b'q\n',timeout=20)
   report['captureExit']=rec.returncode
  log.close();media.close()
  now=scene.read_bytes()
  if now==temp:scene.write_bytes(raw)
  else:
   if now.count(addition)==1:now=now.replace(addition,b'',1)
   if now.count(pp)==1:now=now.replace(pp,block,1)
   scene.write_bytes(now);report['concurrentFieldsPreserved']=True
  if path.exists() and path.read_bytes()==code:path.unlink()
  text=(out/'editor.log').read_text('utf8',errors='replace')
  report.update(closed=True,state='REVIEW',exit=proc and proc.returncode,sceneRestored=scene.read_bytes()==raw,normalShutdown='Engine shutdown complete' in text,errors=[s[:1600] for s in text.splitlines() if '[ERROR]' in s or 'VUID-' in s or 'Faulted Scripts/' in s or '[WarehouseSequenceRoute] FAIL' in s])
  publish();print(json.dumps({k:report[k] for k in ('closed','sceneRestored','normalShutdown','errors')},ensure_ascii=False))
 return 0 if report.get('exit')==0 and report['sceneRestored'] and report['normalShutdown'] else 1
if __name__=='__main__':raise SystemExit(main())
