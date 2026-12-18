"""qrenderdoc --python: one actual Preview frame, no input simulation."""
import ctypes as c,json,os,time,traceback,hashlib
from ctypes import wintypes as w
from pathlib import Path
import renderdoc as rd
out=Path(os.environ['STREAK_OUTPUT']);root=Path(os.environ['STREAK_RUNTIME']);report=dict(state='STARTING',scope='Native RenderDoc diagnostic; not performance acceptance');target=None;handle=None;code=1
def save():(out/'capture.json').write_text(json.dumps(report,indent=2)+'\n','utf8')
kernel=c.WinDLL('kernel32');kernel.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD];kernel.OpenProcess.restype=w.HANDLE
kernel.WaitForSingleObject.argtypes=[w.HANDLE,w.DWORD];kernel.WaitForSingleObject.restype=w.DWORD
kernel.CloseHandle.argtypes=[w.HANDLE];kernel.CloseHandle.restype=w.BOOL
try:
 options=rd.CaptureOptions();options.apiValidation=False;options.refAllResources=False;options.hookIntoChildren=False
 start=time.monotonic();wall=time.time();result=rd.ExecuteAndInject(os.environ['STREAK_EDITOR'],str(root),'',[],str(out/'Streak'),options,False)
 assert result.result==rd.ResultCode.Succeeded,str(result.result)
 target=rd.CreateTargetControl('',result.ident,'AnamorphicLampFlare',True);assert target and target.Connected()
 report.update(state='WARMUP',pid=int(target.GetPID()));save();handle=kernel.OpenProcess(0x100000|0x1000,False,report['pid']);assert handle
 ready=None;trigger=False;log=Path(os.environ['LOCALAPPDATA']) / 'ForestEngine/Tools/Logs/ForestEngine.log'
 while time.monotonic()-start<200:
  if kernel.WaitForSingleObject(handle,0)==0:break
  if ready is None and log.exists() and log.stat().st_mtime>=wall and 'Preview camera pose' in log.read_text('utf8',errors='replace'):ready=time.monotonic()
  if target.Connected():
   message=target.ReceiveMessage(None)
   if message.type==rd.TargetControlMessageType.NewCapture:
    source=Path(message.newCapture.path).resolve();destination=out/'frame.rdc'
    assert source.is_file() and (out.resolve() in source.parents or root.resolve() in source.parents)
    if source!=destination:source.replace(destination)
    report.update(state='CAPTURED',path=str(destination),frame=message.newCapture.frameNumber,bytes=destination.stat().st_size);save()
   if not trigger and ready is not None and time.monotonic()-ready>=10:target.TriggerCapture(1);trigger=True
  time.sleep(.1)
 assert kernel.WaitForSingleObject(handle,0)==0,'Owned Editor did not close by its deadline'
 text=log.read_text('utf8',errors='replace');(out/'engine.log').write_text(text,'utf8')
 report.update(normalShutdown='Engine shutdown complete' in text,errors=[x for x in text.splitlines() if '[ERROR]' in x or 'VUID-' in x])
 assert report.get('path') and report['normalShutdown'];report['state']='COMPLETE';code=0
except Exception:report.update(state='FAILED',exception=traceback.format_exc())
finally:
 if handle:kernel.CloseHandle(handle)
 if target:target.Shutdown()
 save();os._exit(code)
