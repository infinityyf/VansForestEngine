from pathlib import Path
import subprocess as sp,os,time,json,hashlib,sys,uuid,re
F=Path(__file__).resolve().parent;W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnStreetOpening_20261206'
B=W/'ForestEngine/.build/cmake-win/ForestEngine';exe=B/'Release/ForestEditor.exe'
ff=next((W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries').glob('*.exe'))
def ps(cmd):return sp.run(['powershell','-NoProfile','-Command',cmd],capture_output=True,text=True,creationflags=sp.CREATE_NO_WINDOW).stdout.strip()
def sha(b):return hashlib.sha256(b).hexdigest()
def encode(d):return (json.dumps(d,ensure_ascii=False,indent=2)+'\n').encode()
lease=json.loads((E/'coordination.json').read_text('utf-8-sig'))['nativeLease']
assert lease['allowed'] and lease['ownerThreadId']=='01a24a05-0a88-7611-b420-c0fe97eb01be'
assert sha(exe.read_bytes())=='366a624cce74981240fbdd731527fa0abc68b30521b5facf1337d8a25dad8fb5'
assert not ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender,ffmpeg* -ErrorAction SilentlyContinue|select Id,ProcessName')
out=E/sys.argv[1];seconds=int(sys.argv[2]);mode=sys.argv[3];out.mkdir()
scene=P/'Scenes/LightGoesOn.json';orig=scene.read_bytes();doc=json.loads(orig)
assert mode in ('clean','repeat','story','retry','long','ordinary')
driver=P/'Scripts/StreetReview.lua';code=b''
if mode!='clean':
 route=(F.parent/'LightGoesOnWarehouse/Cinematics/native_route.lua').read_bytes()
 code=b'local warehouseDriver=(function()\n'+route+b'\nend)().Driver\n'+(F/'route.lua').read_bytes()
host=next(e for e in doc['entities'] if e['name']=='WarehouseSequence_Runtime')
cid=str(uuid.uuid4());host['components'].append(dict(id=cid,type='Script',version=1,enabled=True,data=dict(path='Scripts/StreetReview.lua',language='lua',entry='Review',fields=dict(mode=mode,gatePath=str(out/'run.json')))))
# Add just the fixture component, preserving all other scene bytes.
i=orig.index(host['id'].encode());i=orig.index(b'[',orig.index(b'"components"',i))+1
addition=json.dumps(host['components'][-1]).encode()+b','
temp=orig if mode=='clean' else orig[:i]+addition+orig[i:]
proc=rec=None
report=dict(date='2026-12-06',run=out.name,mode=mode,scene=sha(orig),editorClosed=True,fixture=None if mode=='clean' else sha(code),scripts={x.name:sha(x.read_bytes()) for x in (P/'Scripts').glob('*.lua')})
def save():
 (out/'run.json').write_bytes(encode(report));(E/'status.json').write_bytes(encode(dict(owner=lease['ownerThreadId'],state='REVIEW' if report['editorClosed'] else 'NATIVE_RUNNING',run=out.name,editorClosed=report['editorClosed'],pid=report.get('pid'),scene=report['scene'])))
env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='2' if mode=='repeat' else '1',FORESTENGINE_AUTOCLOSE_SECONDS='0')
log=(out/'editor.log').open('wb');media=(out/'capture.log').open('wb')
assert not driver.exists() and scene.read_bytes()==orig
if mode!='clean':driver.write_bytes(code)
try:
 assert scene.read_bytes()==orig
 if temp!=orig:scene.write_bytes(temp)
 proc=sp.Popen([exe],cwd=B,env=env,stdout=log,stderr=sp.STDOUT,creationflags=sp.CREATE_NO_WINDOW)
 report.update(pid=proc.pid,editorClosed=False);save();deadline=time.monotonic()+seconds*int(env['FORESTENGINE_AUTOPLAY_CYCLES'])+165
 while proc.poll() is None and time.monotonic()<deadline:
  if rec is None:
   hwnd=ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle')
   if hwnd.isdigit() and int(hwnd):
    rec=sp.Popen([ff,'-hide_banner','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,crop=1556:874:410:160','-c:v','libx264','-preset','veryfast','-crf','21','-pix_fmt','yuv420p',out/'window.mp4'],stdin=sp.PIPE,stdout=media,stderr=media,creationflags=sp.CREATE_NO_WINDOW)
    report.update(hwnd=hwnd,recorder=rec.pid);save()
  time.sleep(.3)
finally:
 if proc and proc.poll() is None:proc.terminate();proc.wait(20);report['timeout']=True
 if rec:
  if rec.poll() is None:rec.communicate(b'q\n',timeout=20)
  report['captureExit']=rec.returncode
 log.close();media.close()
 if scene.read_bytes()==temp:
  if temp!=orig:scene.write_bytes(orig)
 elif mode!='clean':
  now=scene.read_bytes()
  if now.count(addition)==1:scene.write_bytes(now.replace(addition,b'',1))
  else:report['reviewConcurrentChange']=True
 if mode!='clean' and driver.exists() and driver.read_bytes()==code:driver.unlink()
 report.update(editorClosed=True,exit=proc and proc.returncode,restored=scene.read_bytes()==orig);save();print(out,report['exit'],report['restored'])
