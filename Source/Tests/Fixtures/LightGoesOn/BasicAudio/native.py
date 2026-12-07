"""Run an owned Release Editor, two Play cycles, temporary input scene and WASAPI output capture."""
import argparse,sys,os,json,hashlib,subprocess,time,shutil,ctypes,wave,threading
from pathlib import Path
root=Path('D:/WorkSpace/ForestEngine');project=root/'LightGoesOnSliceDemoProject';engine=root/'ForestEngine/.build/cmake-win/ForestEngine'
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'Shadow308'));from guard308 import require_idle,inventory
sys.path.insert(0,str(root/'.scratch/LightGoesOnBasicAudio_20261206/PythonLibs'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,x):p.write_text(json.dumps(x,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def close_owned(proc):
 if proc.poll()is not None:return
 u=ctypes.WinDLL('user32');cb=ctypes.WINFUNCTYPE(ctypes.c_bool,ctypes.c_void_p,ctypes.c_void_p)
 @cb
 def each(hwnd,param):
  pid=ctypes.c_ulong();u.GetWindowThreadProcessId(ctypes.c_void_p(hwnd),ctypes.byref(pid))
  if pid.value==proc.pid:u.PostMessageW(ctypes.c_void_p(hwnd),0x10,0,0)
  return True
 u.EnumWindows(each,0)
def main():
 a=argparse.ArgumentParser();a.add_argument('--output',type=Path,required=True);a.add_argument('--cycles',type=int,default=2);a.add_argument('--case',choices=['full','landing'],default='full');a.add_argument('--execute',action='store_true');a=a.parse_args();assert 1<=a.cycles<=2
 out=a.output.resolve();assert root/'EngineDoc/07_Evidence'in out.parents;assert not out.exists()
 if not a.execute:print('PRECHECK',inventory());return
 require_idle();out.mkdir(parents=True);editor=engine/'Release/ForestEditor.exe';config=project/'ForestProject.json';original=config.read_bytes()
 temp_scene=project/'Scenes/_BasicAudio_Verification.json';temp_script=project/'Scripts/_basic_audio_verification.lua';assert not temp_scene.exists()and not temp_script.exists()
 scene=json.loads((project/'Scenes/LightGoesOn.json').read_text('utf-8-sig'));baseline=sha(project/'Scenes/LightGoesOn.json')
 for e in scene['entities']:
  for c in e['components']:
   if c['type']=='Script'and c['data'].get('path')=='Scripts/basic_audio.lua':c['data']['fields']['diagnostics']=True
 hero=next(e for e in scene['entities']if e['name']=='SurvivalCharacter')
 hero['components'].append(dict(id='ae7dc102-51b7-4c12-891d-6069f0150948',type='Script',version=1,enabled=True,data=dict(path='Scripts/_basic_audio_verification.lua',language='lua',entry='Driver',fields={'routeCase':a.case})))
 save(temp_scene,scene);shutil.copy2(Path(__file__).with_name('driver.lua'),temp_script)
 j=json.loads(original.decode('utf-8-sig'));j['defaultScene']='Scenes/_BasicAudio_Verification.json';save(config,j);temporary=config.read_bytes()
 env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};options={'FORESTENGINE_AUTOPEN_PROJECT':str(project),'FORESTENGINE_AUTOPLAY_SECONDS':'48','FORESTENGINE_AUTOPLAY_CYCLES':str(a.cycles),'FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES':'45','FORESTENGINE_AUTOCLOSE_SECONDS':'240'};env.update(options)
 stop=threading.Event();audio_info={};capture_errors=[]
 def capture():
  try:
   import pyaudiowpatch as pa
   with pa.PyAudio()as audio:
    d=audio.get_default_wasapi_loopback();channels=min(2,int(d['maxInputChannels']));rate=int(d['defaultSampleRate']);audio_info.update(device=d['name'],rate=rate,channels=channels)
    with wave.open(str(out/'native-output.wav'),'wb')as f:
     f.setparams((channels,2,rate,0,'NONE','not compressed'))
     def callback(data,frames,timing,status):
      f.writeframesraw(data);return(None,pa.paComplete if stop.is_set()else pa.paContinue)
     with audio.open(format=pa.paInt16,channels=channels,rate=rate,input=True,input_device_index=d['index'],frames_per_buffer=1024,stream_callback=callback)as stream:
      while not stop.wait(.1):pass
  except Exception as error:capture_errors.append(repr(error))
 thread=threading.Thread(target=capture,daemon=True);thread.start();proc=None;closed=False
 try:
  require_idle()
  with (out/'stdout.log').open('wb')as stdout,(out/'stderr.log').open('wb')as stderr:
   proc=subprocess.Popen([str(editor)],cwd=engine,env=env,stdin=subprocess.DEVNULL,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
   save(out/'launch.json',dict(pid=proc.pid,editor=str(editor),editorSHA256=sha(editor),sceneBaselineSHA256=baseline,options=options))
   start=time.monotonic();completed=None
   while proc.poll()is None:
    text=(out/'stdout.log').read_text('utf-8-sig',errors='replace')
    if text.count('[BasicAudioTest] PASS')>=a.cycles and completed is None:completed=time.monotonic()
    if completed and time.monotonic()-completed>3 and not closed:
     stop.set();thread.join(4);close_owned(proc);closed=True
    if time.monotonic()-start>225:
     stop.set();thread.join(4);close_owned(proc);closed=True;break
    time.sleep(.5)
   try:code=proc.wait(25)
   except subprocess.TimeoutExpired:proc.terminate();code=proc.wait(20)
  log=(out/'stdout.log').read_text('utf-8-sig',errors='replace');errors=[x for x in log.splitlines()if '[ERROR]'in x];lines=[x for x in log.splitlines()if '[BasicAudio'in x or 'flashlight: 'in x or 'hrtfStatus='in x]
  save(out/'result.json',dict(date='2026-12-06',type='Native basic audio input/transport check',exitCode=code,routePasses=log.count('[BasicAudioTest] PASS'),playCycles=log.count('Automation Play confirmed:'),footEvents=log.count('[BasicAudio] foot '),lampEdges=log.count('[BasicAudio] lamp_edge'),torchSuccesses=log.count('pistol flashlight:'),errors=errors,audioCapture=audio_info,audioCaptureErrors=capture_errors,normalShutdown='Engine shutdown complete!'in log,vmaZero='allocations=0 allocBytes=0'in log,scope='Temporary scene with same production audio config; simulated real controller keys, no direct fixture sound playback. Recording is system output, not artistic acceptance.',observations=lines))
 finally:
  stop.set();thread.join(5)
  if proc is not None and proc.poll()is None:raise RuntimeError('Owned Editor still alive; refuse restoring config')
  assert config.read_bytes()==temporary,'Project configuration changed concurrently; refuse overwrite'
  config.write_bytes(original);temp_scene.unlink();temp_script.unlink()
  save(out/'restore.json',dict(projectConfigExact=config.read_bytes()==original,productionSceneUnchanged=sha(project/'Scenes/LightGoesOn.json')==baseline,temporaryFilesRemoved=not temp_scene.exists()and not temp_script.exists(),afterProcesses=inventory()))
 print((out/'result.json').read_text('utf-8')[:1800])
if __name__=='__main__':main()
