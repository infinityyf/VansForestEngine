"""Capture one owned Editor Play frame through the installed RenderDoc API.

Run with qrenderdoc --python. Required environment: TRANSPARENCY_AUDIT_SOURCE_ROOT,
TRANSPARENCY_CAPTURE_PROJECT, TRANSPARENCY_CAPTURE_EDITOR and
TRANSPARENCY_CAPTURE_OUTPUT. Native validation remains a separate check.
"""
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time
import traceback
import renderdoc as rd


def file_sha256(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(4 * 1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT']).resolve(strict=True)
    project=Path(os.environ['TRANSPARENCY_CAPTURE_PROJECT']).resolve(strict=True)
    editor=Path(os.environ['TRANSPARENCY_CAPTURE_EDITOR']).resolve(strict=True)
    output=Path(os.environ['TRANSPARENCY_CAPTURE_OUTPUT']).resolve()
    evidence_root=root.parents[1]/'EngineDoc'/'07_Evidence'
    assert (root in output.parents or evidence_root in output.parents) and (project/'ForestProject.json').is_file()
    assert not output.exists(),'Use a fresh owned capture output'
    active=subprocess.run(['powershell','-NoProfile','-Command',
        '@(Get-Process ForestEditor,ForestContractTests,ForestPackageTool,ForestAssetTool -ErrorAction SilentlyContinue | Where-Object {-not $_.HasExited}).Count'],
        stdout=subprocess.PIPE,check=True,universal_newlines=True)
    assert active.stdout.strip()=='0','Another engine executable owns the shared engine log'
    output.mkdir(parents=True)
    report=dict(passed=False,phase='starting',project=str(project),editor=str(editor),
        runner_sha256=hashlib.sha256((root/'Tools/Rendering/TransparencyCapture/RunRenderDocCapture.py').read_bytes()).hexdigest())
    target=None;process=None;original_capture=None;exit_code=1
    kernel=c.WinDLL('kernel32',use_last_error=True)
    kernel.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD];kernel.OpenProcess.restype=w.HANDLE
    kernel.WaitForSingleObject.argtypes=[w.HANDLE,w.DWORD];kernel.WaitForSingleObject.restype=w.DWORD
    kernel.GetExitCodeProcess.argtypes=[w.HANDLE,c.POINTER(w.DWORD)];kernel.GetExitCodeProcess.restype=w.BOOL
    kernel.TerminateProcess.argtypes=[w.HANDLE,w.UINT];kernel.TerminateProcess.restype=w.BOOL
    kernel.CloseHandle.argtypes=[w.HANDLE];kernel.CloseHandle.restype=w.BOOL
    log=Path(os.environ['LOCALAPPDATA']) / 'ForestEngine/Tools/Logs/ForestEngine.log'
    capture_directory=root/'Captures/RenderDoc'
    before_captures={str(p.resolve()):(p.stat().st_size,p.stat().st_mtime_ns)
        for p in capture_directory.glob('ForestEngine_frame*.rdc')}
    start=time.monotonic();start_wall=time.time()
    timeout=int(os.environ.get('TRANSPARENCY_CAPTURE_TIMEOUT','300'))
    ready_marker=os.environ.get('TRANSPARENCY_CAPTURE_READY_MARKER','Automation Play confirmed')
    assert ready_marker,'Capture readiness marker must be nonempty'
    def publish():
        (output/'capture-validation.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    try:
        os.environ['FORESTENGINE_AUTOPEN_PROJECT']=str(project)
        os.environ['FORESTENGINE_AUTOCLOSE_SECONDS']=os.environ.get('TRANSPARENCY_CAPTURE_AUTOCLOSE_SECONDS','110')
        play_seconds=int(os.environ.get('TRANSPARENCY_CAPTURE_PLAY_SECONDS','15'))
        assert 1<=play_seconds<=600,'Capture Play observation must be bounded'
        os.environ['FORESTENGINE_AUTOPLAY_SECONDS']=str(play_seconds)
        api_validation=os.environ.get('TRANSPARENCY_CAPTURE_API_VALIDATION','1')=='1'
        report.update(play_seconds=play_seconds,capture_api_validation=api_validation)
        options=rd.CaptureOptions();options.apiValidation=api_validation;options.debugOutputMute=False
        options.refAllResources=False;options.hookIntoChildren=False
        result=rd.ExecuteAndInject(str(editor),str(root),'',[],str(output/'ForestEngine'),options,False)
        report.update(launch=str(result.result),ident=int(result.ident))
        assert result.ident,str(result.result)
        target=rd.CreateTargetControl('',result.ident,'ForestTransparencyValidation',True)
        assert target is not None and target.Connected(),'Target control did not connect'
        pid=int(target.GetPID());process=kernel.OpenProcess(0x100000|0x1000|0x1,False,pid)
        assert process,c.WinError(c.get_last_error())
        report.update(pid=pid,phase='running');publish()
        triggered=False;ready_at=None
        while time.monotonic()-start<timeout:
            if kernel.WaitForSingleObject(process,0)==0:break
            if log.exists() and log.stat().st_mtime>=start_wall:
                content=log.read_text(encoding='utf-8-sig',errors='replace')
                if ready_marker in content and ready_at is None:
                    ready_at=time.monotonic();report['ready_marker']=ready_marker
            if target.Connected():
                message=target.ReceiveMessage(None)
                if message.type==rd.TargetControlMessageType.NewCapture:
                    capture=message.newCapture
                    assert capture.local,'This runner only owns a local target'
                    original_capture=Path(capture.path).resolve(strict=True)
                    assert root in original_capture.parents,'Capture path left the owned workspace'
                    destination=output/('ForestEngine_frame'+str(capture.frameNumber)+'.rdc')
                    if destination!=original_capture:
                        assert not destination.exists(),'Owned capture destination already exists'
                        original_capture.rename(destination)
                    report.update(phase='captured',path=str(destination),frame=int(capture.frameNumber),
                        capture_bytes=destination.stat().st_size,capture_sha256=file_sha256(destination))
                    publish()
                if ready_at is not None and not triggered and time.monotonic()-ready_at>=2:
                    target.TriggerCapture(1);triggered=True
            time.sleep(.05)
        assert kernel.WaitForSingleObject(process,0)==0,'Owned capture Editor exceeded deadline'
        code=w.DWORD();assert kernel.GetExitCodeProcess(process,c.byref(code)),c.WinError(c.get_last_error())
        report['exit_code']=int(code.value)
        # 大场景的文件写入可能跨过最后一次 Present，进程退出时控制消息尚未
        # 被读取。只恢复本次独占进程期间新建或覆盖的唯一捕获，不重启场景。
        if not report.get('path'):
            candidates=[p for p in capture_directory.glob('ForestEngine_frame*.rdc')
                if p.stat().st_mtime>=start_wall and
                before_captures.get(str(p.resolve()))!=(p.stat().st_size,p.stat().st_mtime_ns)]
            if len(candidates)==1:
                original_capture=candidates[0].resolve(strict=True)
                assert root in original_capture.parents
                destination=output/original_capture.name
                assert not destination.exists()
                original_capture.rename(destination)
                frame_match=re.fullmatch(r'ForestEngine_frame(\d+)\.rdc',destination.name)
                assert frame_match,'Unexpected owned capture name'
                report.update(path=str(destination),capture_bytes=destination.stat().st_size,
                    frame=int(frame_match.group(1)),capture_sha256=file_sha256(destination),
                    capture_recovered_after_exit=True)
        content=log.read_text(encoding='utf-8-sig',errors='replace')
        (output/'engine.log').write_text(content,encoding='utf-8')
        report.update(actual_play='Automation Play confirmed' in content,
            normal_shutdown='Engine shutdown complete' in content,
            allocations_zero='allocations=0 allocBytes=0' in content,
            process_vuids=sorted(set(re.findall(r'VUID-[A-Za-z0-9-]+',content))),
            elapsed_seconds=time.monotonic()-start)
        assert report.get('path') and report['capture_bytes']>0,'No completed capture'
        assert code.value==0 and report['actual_play'] and report['normal_shutdown'] and report['allocations_zero'],report
        report.update(passed=True,phase='checked');exit_code=0
    except Exception:
        report.update(phase='failed',error=traceback.format_exc())
    finally:
        if process:
            if kernel.WaitForSingleObject(process,0)!=0:
                kernel.TerminateProcess(process,1);kernel.WaitForSingleObject(process,10000)
                report['owned_process_terminated']=True
            kernel.CloseHandle(process)
        if target is not None:target.Shutdown()
        if original_capture and original_capture.exists() and str(original_capture)!=report.get('path'):
            report['temporary_capture_removed']=dict(path=str(original_capture),bytes=original_capture.stat().st_size)
            original_capture.unlink()
        publish()
    os._exit(exit_code)


try:
    main()
except BaseException:
    # qrenderdoc 不保证注入 __file__，也不会在未捕获的脚本异常后退出应用。
    failure=dict(passed=False,phase='runner_setup_failed',error=traceback.format_exc())
    destination=Path(os.environ['TRANSPARENCY_CAPTURE_OUTPUT']).resolve()
    source=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT']).resolve()
    evidence_root=source.parents[1]/'EngineDoc'/'07_Evidence'
    if (source in destination.parents or evidence_root in destination.parents) and not (destination/'capture-validation.json').exists():
        destination.mkdir(parents=True,exist_ok=True)
        (destination/'capture-validation.json').write_text(json.dumps(failure,indent=2)+'\n',encoding='utf-8')
    os._exit(1)
