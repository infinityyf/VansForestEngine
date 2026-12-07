"""Run the existing native route profiler and sample its owned Editor process memory."""
import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import subprocess
import shutil
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--editor', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--route', type=Path, required=True)
    parser.add_argument('--mode', choices=['Preview', 'Play'], required=True)
    parser.add_argument('--timeout', type=float, default=1000)
    parser.add_argument('--measurement-frames', type=int)
    args = parser.parse_args()
    assert not args.output.exists(), 'Use an unused evidence directory'
    shell=shutil.which('pwsh')
    assert shell, 'The workspace PowerShell runtime is required'
    active = subprocess.run([shell, '-NoProfile', '-Command',
        '@(Get-Process ForestEditor*,ForestContractTests*,ForestGameLauncher -ErrorAction SilentlyContinue).Count'],
        capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.returncode == 0 and active.stdout.strip() == '0', 'Another native render process is active'
    runner = Path(__file__).parents[1]/'EditorPerformance/RunEditorProfiler.ps1'
    engine = Path(__file__).resolve().parents[4]
    env = {k: v for k, v in os.environ.items() if not k.startswith('FORESTENGINE_')}
    env.pop('VK_INSTANCE_LAYERS', None)
    env['VK_LOADER_LAYERS_DISABLE'] = 'VK_LAYER_KHRONOS_validation'
    if args.measurement_frames is not None:
        assert args.measurement_frames>0
        env['FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES']=str(args.measurement_frames)
    command = [shell, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(runner),
               '-Mode', args.mode, '-OutputDirectory', str(args.output), '-RoutePath', str(args.route),
               '-ProjectPath', str(args.project), '-EditorPath', str(args.editor), '-FixedWindow']
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]

    class Counters(ctypes.Structure):
        _fields_ = [('cb', wintypes.DWORD), ('PageFaultCount', wintypes.DWORD)] + [
            (name, ctypes.c_size_t) for name in ('PeakWorkingSetSize', 'WorkingSetSize', 'QuotaPeakPagedPoolUsage',
            'QuotaPagedPoolUsage', 'QuotaPeakNonPagedPoolUsage', 'QuotaNonPagedPoolUsage', 'PagefileUsage', 'PeakPagefileUsage', 'PrivateUsage')]

    query = ctypes.WinDLL('psapi', use_last_error=True).GetProcessMemoryInfo
    query.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]
    query.restype = wintypes.BOOL
    args.output.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    handle, memory, editor_pid = None, None, None
    with (args.output.parent/(args.output.name+'_runner.log')).open('wb') as log:
        process = subprocess.Popen(command, cwd=engine, env=env, stdout=log, stderr=subprocess.STDOUT,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            while process.poll() is None:
                if time.monotonic()-started > args.timeout:
                    raise TimeoutError('Owned Editor profiling exceeded its timeout')
                if handle is None:
                    try:
                        launch = json.loads((args.output/'launch.json').read_text(encoding='utf-8-sig'))
                        editor_pid = launch.get('pid')
                        if editor_pid:
                            handle = kernel.OpenProcess(0x0410, False, editor_pid)
                            assert handle, 'Cannot sample owned Editor process'
                            memory = (args.output/'process_memory.jsonl').open('w', encoding='utf-8', buffering=1)
                    except (FileNotFoundError, json.JSONDecodeError):
                        pass
                if handle:
                    row = Counters();row.cb = ctypes.sizeof(row)
                    if query(handle, ctypes.byref(row), row.cb):
                        memory.write(json.dumps({'perfCounterNs': time.perf_counter_ns(), 'workingSetBytes': row.WorkingSetSize,
                            'privateBytes': row.PrivateUsage, 'peakWorkingSetBytes': row.PeakWorkingSetSize,
                            'peakCommitBytes': row.PeakPagefileUsage})+'\n')
                time.sleep(.5)
        finally:
            if process.poll() is None:
                # 仅向本 runner 在 launch.json 中记录的 Editor 发停止请求。
                if editor_pid:
                    subprocess.run(['taskkill', '/PID', str(editor_pid)], capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
                process.terminate();process.wait(timeout=30)
            if memory:
                memory.close()
            if handle:
                kernel.CloseHandle(handle)
    assert process.returncode == 0, process.returncode
    print(json.dumps({'exitCode': process.returncode, 'output': str(args.output), 'memorySampled': bool(handle)}), flush=True)


if __name__ == '__main__':
    main()
