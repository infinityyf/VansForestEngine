"""Capture an exact Present index through the current Runtime C API.

Run the parent with qrenderdoc --python. Required environment:
TRANSPARENCY_AUDIT_SOURCE_ROOT, TRANSPARENCY_RUNTIME_DLL,
TRANSPARENCY_RUNTIME_MANIFEST, TRANSPARENCY_CAPTURE_PYTHON,
TRANSPARENCY_CAPTURE_OUTPUT. The default is RenderFrame alone. Set
TRANSPARENCY_CAPTURE_TICK=1 to advance the production runtime clock before each frame.
"""
import ctypes as c
from ctypes import wintypes as w
import hashlib,json,os,re,subprocess,sys,time,traceback
from pathlib import Path


def write(path,value):
    temporary=path.with_suffix(path.suffix+'.tmp')
    temporary.write_text(json.dumps(value,indent=2)+'\n',encoding='utf-8')
    os.replace(temporary,path)


def file_sha256(path):
    digest=hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda:source.read(1024*1024),b''):digest.update(block)
    return digest.hexdigest()


def capture_present():
    value=int(os.environ.get('TRANSPARENCY_CAPTURE_PRESENT','32'))
    assert 1<=value<=10000,'Capture Present index is outside the bounded observation range'
    return value


def host():
    out=Path(os.environ['TRANSPARENCY_CAPTURE_OUTPUT']);dll=Path(os.environ['TRANSPARENCY_RUNTIME_DLL']).resolve(strict=True)
    manifest=Path(os.environ['TRANSPARENCY_RUNTIME_MANIFEST']).resolve(strict=True)
    report=dict(passed=False,scope='render-only current C API; no Tick, fixed render call count; not dynamic simulation',tick_calls=0,render_calls=0)
    runtime=None;api=None;code=1
    try:
        tick_option=os.environ.get('TRANSPARENCY_CAPTURE_TICK','0')
        assert tick_option in ('0','1'),'TRANSPARENCY_CAPTURE_TICK must be 0 or 1'
        tick_enabled=tick_option=='1'
        if tick_enabled:
            report['scope']='Runtime Tick and RenderFrame with the production VansTimer clock'
        dependency=os.add_dll_directory(str(dll.parent))
        with (out/'host.stdout.log').open('wb') as stream:
            os.dup2(stream.fileno(), 1)
        api=c.CDLL(str(dll))
        api.ForestRuntime_GetAbiVersion.argtypes=[]
        api.ForestRuntime_GetAbiVersion.restype=c.c_int
        abi=api.ForestRuntime_GetAbiVersion()
        if abi!=2:
            raise RuntimeError(f'Unsupported ForestRuntime ABI version: {abi}')
        report['runtime_abi']=abi
        api.ForestRuntime_Create.argtypes=[]
        api.ForestRuntime_Create.restype=c.c_void_p
        signatures={
            'LoadPackage':([c.c_void_p,c.c_char_p],c.c_int),
            'CreateWindow':([c.c_void_p,c.c_int,c.c_int,c.c_char_p],c.c_int),
            'LoadCurrentScene':([c.c_void_p],c.c_int),'RenderFrame':([c.c_void_p],c.c_int),
            'Tick':([c.c_void_p],c.c_int),
            'Shutdown':([c.c_void_p],None),'Destroy':([c.c_void_p],None),'GetLastError':([c.c_void_p],c.c_char_p)}
        for name,(arguments,result) in signatures.items():
            function=getattr(api,'ForestRuntime_'+name);function.argtypes=arguments;function.restype=result
        runtime=api.ForestRuntime_Create();assert runtime
        def checked(result):
            assert result==1,(api.ForestRuntime_GetLastError(runtime) or b'unknown runtime failure').decode('utf-8',errors='replace')
        checked(api.ForestRuntime_LoadPackage(runtime,str(manifest).encode('utf-8')))
        checked(api.ForestRuntime_CreateWindow(runtime,1280,720,b'Forest source transparency baseline'))
        checked(api.ForestRuntime_LoadCurrentScene(runtime))
        report.update(phase='ready',runtime_sha256=file_sha256(dll),manifest_sha256=file_sha256(manifest))
        write(out/'runtime-host.json',report)
        limit=time.monotonic()+120
        while not(out/'capture-armed.json').exists():
            assert time.monotonic()<limit,'Capture queue was not armed'
            time.sleep(.02)
        for frame in range(capture_present()+48):
            assert not(out/'capture-rejected.json').exists(),'Native renderer rejected the frame; see capture-rejected.json'
            if tick_enabled:
                checked(api.ForestRuntime_Tick(runtime))
                report['tick_calls']+=1
            checked(api.ForestRuntime_RenderFrame(runtime));report['render_calls']=frame+1
        limit=time.monotonic()+120
        while not(out/'capture-received.json').exists():
            assert not(out/'capture-rejected.json').exists(),'Native renderer rejected the frame; see capture-rejected.json'
            assert time.monotonic()<limit,'Queued capture was not received'
            time.sleep(.02)
        report.update(passed=True,phase='rendered');code=0
    except BaseException:report.update(error=traceback.format_exc(),phase='failed')
    finally:
        if runtime and api:
            api.ForestRuntime_Shutdown(runtime);api.ForestRuntime_Destroy(runtime)
            report['shutdown_completed']=True
        write(out/'runtime-host.json',report)
    return code


def parent():
    import renderdoc as rd
    root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT']).resolve(strict=True)
    out=Path(os.environ['TRANSPARENCY_CAPTURE_OUTPUT']).resolve()
    assert root in out.parents and not out.exists(),'Use a fresh owned output inside the source root'
    out.mkdir();report=dict(passed=False,phase='starting',scope='exact queued Present, render-only Runtime C API baseline')
    target=None;process=None;code=1;original=None
    kernel=c.WinDLL('kernel32',use_last_error=True)
    kernel.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD];kernel.OpenProcess.restype=w.HANDLE
    kernel.WaitForSingleObject.argtypes=[w.HANDLE,w.DWORD];kernel.WaitForSingleObject.restype=w.DWORD
    kernel.GetExitCodeProcess.argtypes=[w.HANDLE,c.POINTER(w.DWORD)];kernel.GetExitCodeProcess.restype=w.BOOL
    kernel.TerminateProcess.argtypes=[w.HANDLE,w.UINT];kernel.TerminateProcess.restype=w.BOOL
    kernel.CloseHandle.argtypes=[w.HANDLE];kernel.CloseHandle.restype=w.BOOL
    started=time.monotonic();wall=time.time();log=out/'host.stdout.log'
    try:
        active=subprocess.run(['powershell','-NoProfile','-Command',
            '@(Get-Process ForestEditor,ForestContractTests,ForestPackageTool,ForestAssetTool -ErrorAction SilentlyContinue).Count'],stdout=subprocess.PIPE,check=True,universal_newlines=True)
        assert active.stdout.strip()=='0','Another engine executable owns the shared engine log'
        script=root/'Tools/Rendering/TransparencyCapture/RunRuntimeRenderCapture.py'
        python=Path(os.environ['TRANSPARENCY_CAPTURE_PYTHON']).resolve(strict=True)
        options=rd.CaptureOptions();options.apiValidation=True;options.debugOutputMute=False;options.refAllResources=False;options.hookIntoChildren=False
        result=rd.ExecuteAndInject(str(python),str(root),subprocess.list2cmdline([str(script),'--native-host']),[],str(out/'Runtime'),options,False)
        assert result.ident,str(result.result)
        target=rd.CreateTargetControl('',result.ident,'ForestRuntimeSourceBaseline',True);assert target and target.Connected()
        pid=int(target.GetPID());process=kernel.OpenProcess(0x100000|0x1000|0x1,False,pid);assert process,c.WinError(c.get_last_error())
        present=capture_present()
        report.update(pid=pid,ident=int(result.ident),phase='running',queued_present_index=present)
        target.QueueCapture(present,1)
        write(out/'capture-armed.json',dict(queued_present_index=present))
        write(out/'capture-validation.json',report)
        last_log_check=0.0
        while time.monotonic()-started<600:
            if kernel.WaitForSingleObject(process,0)==0:break
            if time.monotonic()-last_log_check>1.0:
                last_log_check=time.monotonic()
                if log.is_file() and log.stat().st_mtime>=wall:
                    current=log.read_text(encoding='utf-8-sig',errors='replace')
                    rejected=[line for line in current.splitlines() if '[Transparency] Frame preparation rejected:' in line or '[Transparency] GPU result rejected' in line]
                    if rejected and not(out/'capture-rejected.json').exists():
                        report['native_rejection']=rejected[0]
                        write(out/'capture-rejected.json',dict(reason=rejected[0],rejected_frames_observed=len(rejected)))
            if target.Connected():
                message=target.ReceiveMessage(None)
                if message.type==rd.TargetControlMessageType.NewCapture:
                    item=message.newCapture;assert item.local
                    original=Path(item.path).resolve(strict=True);assert root in original.parents
                    path=out/('Runtime_frame'+str(item.frameNumber)+'.rdc')
                    if original!=path:
                        assert (root/'Captures/RenderDoc').resolve() in original.parents and original.suffix=='.rdc'
                        assert original.stat().st_mtime>=wall and not path.exists(),'Capture relocation requires the current owned file and a fresh destination'
                        size=original.stat().st_size;os.replace(str(original),str(path))
                        report['original_capture_relocated']=dict(path=str(original),bytes=size)
                    report.update(path=str(path),capture_frame=int(item.frameNumber),capture_bytes=path.stat().st_size,capture_sha256=file_sha256(path))
                    write(out/'capture-received.json',dict(capture_frame=int(item.frameNumber)))
                    write(out/'capture-validation.json',report)
            time.sleep(.02)
        assert kernel.WaitForSingleObject(process,0)==0,'Owned Runtime host exceeded deadline'
        exit_code=w.DWORD();assert kernel.GetExitCodeProcess(process,c.byref(exit_code))
        report.update(exit_code=int(exit_code.value),host=json.loads((out/'runtime-host.json').read_text(encoding='utf-8-sig')))
        if report['host']['tick_argument_seconds']>0:
            assert report['host']['tick_calls']==report['host']['render_calls'],'Host did not call Tick before every RenderFrame'
            report['scope']='Exact queued Present; Runtime Tick/RenderFrame calls with the production engine clock; no fixed-step or full dynamic image-quality claim'
        assert log.is_file() and log.stat().st_mtime>=wall,'No current native engine log'
        content=log.read_text(encoding='utf-8-sig',errors='replace');(out/'engine.log').write_text(content,encoding='utf-8')
        report.update(normal_shutdown=report['host'].get('shutdown_completed',False),allocations_zero='allocations=0 allocBytes=0' in content,
            process_vuids=sorted(set(re.findall(r'VUID-[A-Za-z0-9-]+',content))),elapsed_seconds=time.monotonic()-started)
        assert report.get('path') and report['capture_frame']==present and report['host']['passed'] and exit_code.value==0
        assert report['allocations_zero'] and report['normal_shutdown'],'Runtime host did not complete native shutdown'
        report.update(passed=True,phase='checked');code=0
    except BaseException:report.update(phase='failed',error=traceback.format_exc())
    finally:
        if process:
            if kernel.WaitForSingleObject(process,0)!=0:
                kernel.TerminateProcess(process,1);kernel.WaitForSingleObject(process,10000);report['owned_process_terminated']=True
            kernel.CloseHandle(process)
        if target:target.Shutdown()
        if original and original.exists() and str(original)!=report.get('path'):
            report['original_capture_removed']=dict(path=str(original),bytes=original.stat().st_size);original.unlink()
        write(out/'capture-validation.json',report)
    return code


if '--native-host' in getattr(sys,'argv',[]):
    raise SystemExit(host())
else:
    try:result=parent()
    except BaseException:
        out=Path(os.environ['TRANSPARENCY_CAPTURE_OUTPUT']);out.mkdir(parents=True,exist_ok=True)
        write(out/'capture-validation.json',dict(passed=False,error=traceback.format_exc(),phase='setup_failed'));result=1
    os._exit(result)
