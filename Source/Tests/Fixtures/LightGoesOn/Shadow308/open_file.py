"""CPU file-open diagnostic only. Reuse launch metadata from an earlier replay."""
import os,sys,subprocess
from pathlib import Path
from run import D,EV,read,save,sha,require
from guard308 import require_idle,register,wait_helpers
old=Path(sys.argv[1]).resolve(strict=True)
out=Path(sys.argv[2]).resolve()
require(EV.resolve() in out.parents and not out.exists(),'fresh evidence directory required')
record=read(old/'launch.json')
p=Path(record['capture']).resolve(strict=True)
q=Path('C:/Program Files/RenderDoc/qrenderdoc.exe').resolve(strict=True)
require_idle()
digest=sha(p)
require(digest==read(p.parent/'capture-validation.json')['capture_sha256'],'changed capture')
out.mkdir(parents=True)
save(out/'probe.json',dict(size=p.stat().st_size,sha256=digest,previous=str(old),source=record,scope='CPU OpenFile only. No OpenCapture.'))
env=dict(os.environ,SH308_HOME=str(D),SH308_OUT=str(out),SH308_SOURCE=record['source'],SH308_INVENTORY=str(old/'inventory.json'),SH308_RDC=str(p),SH308_OPEN_FILE_ONLY='1',PYTHONDONTWRITEBYTECODE='1')
si=subprocess.STARTUPINFO();si.dwFlags|=subprocess.STARTF_USESHOWWINDOW;si.wShowWindow=0
with (out/'stdout.log').open('wb') as stdout,(out/'stderr.log').open('wb') as stderr:
    require_idle()
    with subprocess.Popen([str(q),'--python',str(D/'replay.py')],cwd=record['engine'],env=env,stdout=stdout,stderr=stderr,startupinfo=si,creationflags=subprocess.CREATE_NO_WINDOW) as proc:
        register(out,proc.pid,q);print('Owned qrenderdoc PID',proc.pid,flush=True);code=proc.wait()
        save(out/'after-processes.json',wait_helpers(out))
print(read(out/'report.json'))
sys.exit(code)
