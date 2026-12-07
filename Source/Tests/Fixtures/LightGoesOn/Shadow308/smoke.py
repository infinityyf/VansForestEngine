"""Process-only smoke. Does not import renderdoc, inject, open a capture or launch an Editor."""
import os,sys,time,json,traceback,subprocess
from pathlib import Path
sys.dont_write_bytecode=True
if os.environ.get('SH308_SMOKE')=='inside':
    out=Path(os.environ['SH308_OUT']);sys.path.insert(0,os.environ['SH308_HOME']);code=1
    try:
        from guard308 import exclusive_inside_qrenderdoc
        import matching,decode
        observations=[]
        for delay in (0,.3,1.0):
            time.sleep(delay);observations.append(exclusive_inside_qrenderdoc())
        (out/'smoke.json').write_text(json.dumps(dict(version=sys.version,observations=observations),indent=2),'utf8')
        code=0
    except BaseException:(out/'failure.txt').write_text(traceback.format_exc(),'utf8')
    os._exit(code)
if __name__=='__main__':
    from guard308 import require_idle,register,inventory,save
    from run import EV,D,D5
    out=Path(sys.argv[1]).resolve();assert EV.resolve() in out.parents and not out.exists()
    q=Path('C:/Program Files/RenderDoc/qrenderdoc.exe').resolve(strict=True)
    require_idle();out.mkdir(parents=True);save(out/'before.json',inventory())
    env=dict(os.environ,SH308_SMOKE='inside',SH308_HOME=str(D),SH308_OUT=str(out),PYTHONDONTWRITEBYTECODE='1')
    si=subprocess.STARTUPINFO();si.dwFlags|=subprocess.STARTF_USESHOWWINDOW;si.wShowWindow=0
    with (out/'stdout.log').open('wb') as stdout,(out/'stderr.log').open('wb') as stderr:
        require_idle()
        with subprocess.Popen([str(q),'--python',str(D/'smoke.py')],cwd=D5,env=env,stdout=stdout,stderr=stderr,startupinfo=si,creationflags=subprocess.CREATE_NO_WINDOW) as proc:
            register(out,proc.pid,q);print('Owned qrenderdoc PID',proc.pid,flush=True);code=proc.wait()
    save(out/'after-processes.json',inventory())
    if code or not (out/'smoke.json').exists():raise RuntimeError('Inspect '+str(out))
    print((out/'smoke.json').read_text('utf8'))
