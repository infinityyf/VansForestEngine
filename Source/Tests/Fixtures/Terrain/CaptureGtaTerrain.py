"""原生 Editor Preview/Play 抓图；只设置观察相机，不修改项目作者文件。"""
import argparse,json,pathlib,os,subprocess,time,hashlib,shutil,ctypes

ROOT=pathlib.Path(r'D:/WorkSpace/ForestEngine')
ENGINE=ROOT/'ForestEngine/ForestEngine'
PROJECT=ROOT/'DemoHall2Project'
EDITOR=ROOT/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
def main():
    ap=argparse.ArgumentParser();ap.add_argument('--output',type=pathlib.Path,required=True);ap.add_argument('--mode',choices=['preview','play'],required=True)
    ap.add_argument('--pose',nargs=6,type=float);ap.add_argument('--route',type=pathlib.Path);ap.add_argument('--frames',type=int,default=360);ap.add_argument('--timeout',type=int,default=900)
    a=ap.parse_args();out=a.output.resolve();out.mkdir(parents=True,exist_ok=False)
    assert bool(a.pose)!=bool(a.route),'Choose pose or route'
    active=subprocess.run(['powershell','-NoProfile','-Command','@(Get-Process ForestEditor* -ErrorAction SilentlyContinue).Count'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.stdout.strip()=='0','Existing Editor owns shared log; refusing to launch'
    count=a.frames
    caps=[count-60] if not a.route else [int(count*v) for v in (.15,.3,.45,.6,.75,.9)]
    plan=dict(mode=a.mode,giMode='fixedWorldDDGI',endAfterAcceptedFrames=count,events=[],captures=[dict(afterAcceptedFrames=n,display=True,giViews=False) for n in caps])
    planpath=out/'capture_plan.json';planpath.write_text(json.dumps(plan,indent=2),encoding='utf-8')
    env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
    env.update(FORESTENGINE_AUTOPEN_PROJECT=str(PROJECT),FORESTENGINE_AUTOCLOSE_SECONDS='0',FORESTENGINE_AUTOMATION_GI_EVENT_PLAN=str(planpath),FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT=str(out/'events'))
    if a.mode=='play':env.update(FORESTENGINE_AUTOPLAY_SECONDS='180',FORESTENGINE_AUTOPLAY_UI_ACTION='ui.start_game')
    prefix='FORESTENGINE_EDITOR_PREVIEW_CAMERA_' if a.mode=='preview' else 'FORESTENGINE_AUTOPLAY_CAMERA_'
    if a.pose:env[prefix+'POSE']=' '.join(map(str,a.pose))
    if a.route:env[prefix+'ROUTE']=str(a.route.resolve())
    sourcehash=hashlib.sha256((PROJECT/'Scenes/DemoHall2.json').read_bytes()).hexdigest()
    report=dict(mode=a.mode,editor=str(EDITOR),sceneSha256=sourcehash,pose=a.pose,route=str(a.route) if a.route else None)
    def save():(out/'run.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    start=time.monotonic();process=None
    try:
        with (out/'stdout.log').open('wb') as stdout,(out/'stderr.log').open('wb') as stderr:
            process=subprocess.Popen([str(EDITOR)],cwd=ENGINE,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
            report['pid']=process.pid;save();print(json.dumps(dict(phase='launched',**report)),flush=True)
            while process.poll() is None:
                if time.monotonic()-start>a.timeout:raise TimeoutError('Native capture timed out')
                time.sleep(.25)
        report['exitCode']=process.returncode
    except Exception as e:report['error']=str(e)
    finally:
        if process and process.poll() is None:
            user=ctypes.windll.user32;callback=ctypes.WINFUNCTYPE(ctypes.c_bool,ctypes.c_void_p,ctypes.c_void_p)
            def close(hwnd,_):
                pid=ctypes.c_ulong();user.GetWindowThreadProcessId(hwnd,ctypes.byref(pid))
                if pid.value==process.pid:user.PostMessageW(hwnd,0x0010,0,0)
                return True
            user.EnumWindows(callback(close),0)
            try:process.wait(timeout=20)
            except subprocess.TimeoutExpired:process.terminate();process.wait(timeout=20)
        log=ENGINE/'LOG/ForestEngine.log'
        if log.exists():shutil.copy2(log,out/'ForestEngine.log')
        text=(out/'ForestEngine.log').read_text(encoding='utf-8-sig',errors='replace') if (out/'ForestEngine.log').exists() else ''
        event=out/'events/gi_event_report.json'
        report.update(elapsedSeconds=round(time.monotonic()-start,2),normalShutdown='Engine shutdown complete!' in text,
          captures=[str(p.relative_to(out)) for p in out.rglob('display.png')],
          sceneUnchanged=sourcehash==hashlib.sha256((PROJECT/'Scenes/DemoHall2.json').read_bytes()).hexdigest(),
          errors=[s[:1000] for s in text.splitlines() if '[error]' in s.lower() or 'VUID-' in s],
          eventReport=json.loads(event.read_text(encoding='utf-8')) if event.exists() else None)
        save();print(json.dumps({k:v for k,v in report.items() if k!='eventReport'}),flush=True)
    if not report.get('captures') or report.get('exitCode')!=0:raise SystemExit(1)
if __name__=='__main__':main()
