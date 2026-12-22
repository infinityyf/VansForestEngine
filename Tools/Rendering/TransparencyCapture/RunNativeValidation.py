"""Run an owned Windows editor or packaged player with Vulkan validation.

The Win32 debugger observes only the created child, so OutputDebugString messages
are collected without RenderDoc injection or application/rendering changes.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import re
import queue
import subprocess
import threading
import time
import traceback

DWORD = w.DWORD
HANDLE = w.HANDLE
PTR = c.c_void_p
UPTR = c.c_size_t


class StartupInfo(c.Structure):
    _fields_ = [('cb', DWORD), ('reserved', w.LPWSTR), ('desktop', w.LPWSTR), ('title', w.LPWSTR),
        ('x', DWORD), ('y', DWORD), ('xSize', DWORD), ('ySize', DWORD), ('xChars', DWORD),
        ('yChars', DWORD), ('fill', DWORD), ('flags', DWORD), ('show', w.WORD),
        ('reserved2Size', w.WORD), ('reserved2', PTR), ('stdin', HANDLE), ('stdout', HANDLE), ('stderr', HANDLE)]


class ProcessInfo(c.Structure):
    _fields_ = [('process', HANDLE), ('thread', HANDLE), ('pid', DWORD), ('tid', DWORD)]


class ExceptionRecord(c.Structure):
    _fields_ = [('code', DWORD), ('flags', DWORD), ('record', PTR), ('address', PTR),
        ('parameterCount', DWORD), ('parameters', UPTR * 15)]


class ExceptionInfo(c.Structure):
    _fields_ = [('record', ExceptionRecord), ('firstChance', DWORD)]


class CreateProcessInfo(c.Structure):
    _fields_ = [('file', HANDLE), ('process', HANDLE), ('thread', HANDLE), ('base', PTR),
        ('debugOffset', DWORD), ('debugSize', DWORD), ('localBase', PTR), ('start', PTR),
        ('imageName', PTR), ('unicode', w.WORD)]


class LoadDllInfo(c.Structure):
    _fields_ = [('file', HANDLE), ('base', PTR), ('debugOffset', DWORD), ('debugSize', DWORD),
        ('imageName', PTR), ('unicode', w.WORD)]


class DebugStringInfo(c.Structure):
    _fields_ = [('address', PTR), ('unicode', w.WORD), ('length', w.WORD)]


class DebugInfo(c.Union):
    _fields_ = [('exception', ExceptionInfo), ('created', CreateProcessInfo), ('dll', LoadDllInfo),
        ('string', DebugStringInfo), ('exitCode', DWORD)]


class DebugEvent(c.Structure):
    _fields_ = [('code', DWORD), ('pid', DWORD), ('tid', DWORD), ('info', DebugInfo)]


def collect_output_evidence(output, requested, player=False):
    report = {}
    combined = '\n'.join((output / name).read_text(encoding='utf-8', errors='replace')
        for name in ('stdout.log', 'stderr.log', 'debug_output.log') if (output / name).is_file())
    frame_slots = re.findall(r'Frame-context ring resources initialized\. framesInFlight=(\d+)', combined)
    async_modes = re.findall(r'Async compute requested=(true|false) enabled=(true|false)', combined)
    # 设备从 false 启动；状态未变化不打印。必须使用项目加载后的最后状态。
    actual = dict(framesInFlight=int(frame_slots[-1]) if frame_slots else None,
        asyncComputeEnabled=async_modes[-1][1] == 'true' if async_modes else False)
    report.update(observed=actual, configuration_matched=all(actual[key] == requested[key] for key in actual),
        async_observation='last transition' if async_modes else 'unchanged device initial false',
        transparency_observation='source configuration; this diagnostic does not read GPU records')
    report.update(vuids=sorted(set(re.findall(r'VUID-[A-Za-z0-9-]+', combined))),
        sync_hazards=sorted(set(re.findall(r'SYNC-HAZARD-[A-Za-z0-9-]+', combined)) |
            set(re.findall(r'([A-Z]+_(?:AFTER|RACING)_[A-Z]+) hazard detected', combined))),
        actual_play=('PROFILE_GAMEPLAY_READY Survival' if player else 'Automation Play confirmed') in combined,
        normal_shutdown=('Runtime handoff reached render-loop stage.' if player else 'Engine shutdown complete!') in combined,
        allocations_zero='allocations=0 allocBytes=0' in combined,
        errors=[line for line in combined.splitlines()
            if '[ERROR]' in line or '[VK ERROR]' in line or 'Validation Error:' in line
            or '[ProjectSettings] Cannot read render settings:' in line])
    return report


def request_owned_window_close(pid, title='ForestEngine'):
    """只关闭本次创建进程的唯一 GLFW 主窗口，保留原卸载路径。"""
    user = c.WinDLL('user32', use_last_error=True)
    callback_type = c.WINFUNCTYPE(w.BOOL, HANDLE, w.LPARAM)
    user.EnumWindows.argtypes = [callback_type, w.LPARAM]
    user.EnumWindows.restype = w.BOOL
    user.GetWindowThreadProcessId.argtypes = [HANDLE, c.POINTER(DWORD)]
    user.GetWindowThreadProcessId.restype = DWORD
    user.GetClassNameW.argtypes = [HANDLE, w.LPWSTR, c.c_int]
    user.GetClassNameW.restype = c.c_int
    user.GetWindowTextW.argtypes = [HANDLE, w.LPWSTR, c.c_int]
    user.GetWindowTextW.restype = c.c_int
    user.PostMessageW.argtypes = [HANDLE, w.UINT, w.WPARAM, w.LPARAM]
    user.PostMessageW.restype = w.BOOL
    windows = []

    @callback_type
    def visit(window, _):
        owner = DWORD()
        user.GetWindowThreadProcessId(window, c.byref(owner))
        if owner.value == pid:
            name = c.create_unicode_buffer(256)
            if user.GetClassNameW(window, name, len(name)) and name.value.startswith('GLFW'):
                title = c.create_unicode_buffer(1024)
                user.GetWindowTextW(window, title, len(title))
                windows.append(dict(hwnd=int(window), window_class=name.value, title=title.value))
        return True

    assert user.EnumWindows(visit, 0), c.WinError(c.get_last_error())
    # GLFW 自身还创建同类消息辅助窗口；主窗口标题由 VansEditorWindow 唯一定义。
    main = [window for window in windows if window['title'] == title]
    assert len(main) == 1, ('Owned process must have one matching main window', pid, title, windows)
    assert user.PostMessageW(main[0]['hwnd'], 0x0010, 0, 0), c.WinError(c.get_last_error())  # WM_CLOSE
    return dict(**main[0], pid=pid, observed_glfw_windows=windows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    executable = parser.add_mutually_exclusive_group(required=True)
    executable.add_argument('--editor', type=Path)
    executable.add_argument('--launcher', type=Path, help='Validate an existing packaged player; requires readiness observation')
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--project', type=Path, help='Required only for the editor')
    parser.add_argument('--width', type=int, default=3840)
    parser.add_argument('--height', type=int, default=2160)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--seconds', type=int, default=60)
    parser.add_argument('--play-seconds', type=int, default=30)
    parser.add_argument('--timeout', type=int, default=150)
    parser.add_argument('--sync', action='store_true', help='Enable SDK synchronization and submit-time validation')
    parser.add_argument('--performance', action='store_true',
        help='Disable the validation layer for timing/lifecycle measurement; this mode does not validate GPU correctness')
    parser.add_argument('--ready-marker', action='append', default=[],
        help='Require this exact owned-log marker before observation; may be repeated')
    parser.add_argument('--ready-observe-seconds', type=float, default=0,
        help='Observe after all ready markers, then close the owned main window normally; --timeout remains the total deadline')
    args = parser.parse_args()
    player = args.launcher is not None
    if player and (args.project is not None or not args.ready_marker or args.performance):
        parser.error('Player validation requires readiness markers and no --project or --performance')
    if not player and args.project is None:
        parser.error('Editor validation requires --project')
    if args.width <= 0 or args.height <= 0:
        parser.error('Output dimensions must be positive')
    if args.performance and args.sync:
        parser.error('--performance and --sync measure different scopes and cannot be combined')
    if bool(args.ready_marker) != (args.ready_observe_seconds > 0):
        parser.error('Readiness observation requires both --ready-marker and positive --ready-observe-seconds')
    if args.ready_marker and (args.performance or any(not value for value in args.ready_marker)):
        parser.error('Readiness markers are nonempty validation/lifecycle inputs, not performance sampling')
    assert c.sizeof(PTR) == 8 and c.sizeof(DebugEvent) == 176, 'Requires the current Windows x64 ABI'
    binary = args.launcher if player else args.editor
    for path in (binary, args.engine) + (() if player else (args.project,)):
        assert path.is_absolute() and path.exists(), str(path)
    # Never replace capture evidence or operate an existing editor/player.
    assert not args.output.exists(), 'Use a fresh output directory'
    active = subprocess.run(['powershell', '-NoProfile', '-Command',
        '@(Get-Process -Name ForestEditor,ForestGameLauncher -ErrorAction SilentlyContinue | Where-Object {-not $_.HasExited}).Count'],
        capture_output=True, text=True, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.stdout.strip() == '0', 'Existing editors/players are preserved; validation deferred'
    args.output.mkdir(parents=True, exist_ok=True)
    if player:
        working_directory = binary.parent.parent.parent
        content = working_directory / 'Content'
        manifest_path = content / 'ForestPackage.json'
        manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
        settings_path = content / 'ProjectSettings/RenderSettings.json'
        protected = [manifest_path, settings_path, content / manifest['scene'],
            binary, binary.parent / 'ForestRuntime.dll']
        command_args = [str(binary), '--width', str(args.width), '--height', str(args.height)]
    else:
        working_directory = args.engine
        manifest_path = args.project / 'ForestProject.json'
        manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
        settings_path = args.project / manifest['renderSettings']
        protected = [manifest_path, settings_path]
        command_args = [str(binary)]
    before = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in protected}
    settings_bytes = settings_path.read_bytes()
    settings = json.loads(settings_bytes.decode('utf-8-sig'))
    requested = {key: settings['commandRecording'][key] for key in ('framesInFlight', 'asyncComputeEnabled')}
    # 当前 codec 允许省略整块 transparency，并使用渲染配置的默认关闭值。
    requested['transparencyEnabled'] = settings['transparency']['enabled'] if 'transparency' in settings else False
    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.CreateProcessW.argtypes = [w.LPCWSTR, w.LPWSTR, PTR, PTR, w.BOOL, DWORD, PTR, w.LPCWSTR,
        c.POINTER(StartupInfo), c.POINTER(ProcessInfo)]
    kernel.CreateProcessW.restype = w.BOOL
    kernel.WaitForDebugEventEx.argtypes = [c.POINTER(DebugEvent), DWORD]
    kernel.WaitForDebugEventEx.restype = w.BOOL
    kernel.ContinueDebugEvent.argtypes = [DWORD, DWORD, DWORD]
    kernel.ContinueDebugEvent.restype = w.BOOL
    kernel.ReadProcessMemory.argtypes = [HANDLE, PTR, PTR, UPTR, c.POINTER(UPTR)]
    kernel.ReadProcessMemory.restype = w.BOOL
    kernel.CloseHandle.argtypes = [HANDLE]
    kernel.CloseHandle.restype = w.BOOL
    kernel.SetHandleInformation.argtypes = [HANDLE, DWORD, DWORD]
    kernel.SetHandleInformation.restype = w.BOOL
    kernel.GetFinalPathNameByHandleW.argtypes = [HANDLE, w.LPWSTR, DWORD, DWORD]
    kernel.GetFinalPathNameByHandleW.restype = DWORD
    kernel.GetExitCodeProcess.argtypes = [HANDLE, c.POINTER(DWORD)]
    kernel.GetExitCodeProcess.restype = w.BOOL
    kernel.TerminateProcess.argtypes = [HANDLE, w.UINT]
    kernel.TerminateProcess.restype = w.BOOL
    kernel.WaitForSingleObject.argtypes = [HANDLE, DWORD]
    kernel.WaitForSingleObject.restype = DWORD
    kernel.DebugActiveProcessStop.argtypes = [DWORD]
    kernel.DebugActiveProcessStop.restype = w.BOOL
    kernel.DebugSetProcessKillOnExit.argtypes = [w.BOOL]
    kernel.DebugSetProcessKillOnExit.restype = w.BOOL
    process = ProcessInfo()
    report = dict(passed=False, phase='starting', project=str(args.project), renderdoc_injected=False,
        log_scope='Owned stdout, stderr and all OutputDebugString events under DEBUG_ONLY_THIS_PROCESS',
        validation_layer_requested=not args.performance, loaded_validation_modules=[], debug_strings=0, unhandled_exceptions=[],
        measurement_scope='timing_and_lifecycle_without_validation' if args.performance else 'core_and_optional_sync_validation')
    report.update(host='player' if player else 'editor', command=command_args, before=before,
        working_directory=str(working_directory), normal_fps_eligible=False)
    if player:
        report['requested_output'] = [args.width, args.height]
    report.update(requested=requested, render_settings_sha256=hashlib.sha256(settings_bytes).hexdigest(),
        synchronization_validation_requested=args.sync,
        runner_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    report['readiness'] = dict(enabled=bool(args.ready_marker), required_markers=args.ready_marker,
        seen_markers=[], observation_seconds=args.ready_observe_seconds, completed=False, close_requested=False)
    status_file = args.output / 'validation.json'
    def publish():
        status_file.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    publish()
    import msvcrt
    start = time.monotonic()
    exited = False
    try:
        with (args.output / 'stdout.log').open('wb', buffering=0) as stdout, (
                args.output / 'stderr.log').open('wb', buffering=0) as stderr, (
                args.output / 'debug_output.log').open('w', encoding='utf-8', buffering=1) as debug:
            startup = StartupInfo()
            startup.cb = c.sizeof(startup)
            startup.flags = 0x101  # STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW
            startup.show = 0  # SW_HIDE
            startup.stdout = msvcrt.get_osfhandle(stdout.fileno())
            startup.stderr = msvcrt.get_osfhandle(stderr.fileno())
            for handle in (startup.stdout, startup.stderr):
                assert kernel.SetHandleInformation(handle, 1, 1), c.WinError(c.get_last_error())
            environment = dict(os.environ)
            environment['VK_INSTANCE_LAYERS'] = 'VK_LAYER_KHRONOS_validation'
            environment.pop('VK_LOADER_LAYERS_DISABLE', None)
            # 当前 SDK 1.4.321.1 的正式设置，仅作用于这个子进程。
            environment['VK_LAYER_VALIDATE_CORE'] = '1'
            environment['VK_LAYER_VALIDATE_SYNC'] = '1' if args.sync else '0'
            environment['VK_LAYER_SYNCVAL_SUBMIT_TIME_VALIDATION'] = '1'
            environment['VK_LAYER_ENABLE_MESSAGE_LIMIT'] = '0'
            environment['VK_LAYER_MESSAGE_ID_FILTER'] = ''
            environment['VK_LAYER_DISABLES'] = ''
            if args.performance:
                environment.pop('VK_INSTANCE_LAYERS', None)
                environment.pop('VK_LOADER_LAYERS_ENABLE', None)
                environment.pop('VK_LOADER_LAYERS_ALLOW', None)
                environment['VK_LOADER_LAYERS_DISABLE'] = 'VK_LAYER_KHRONOS_validation'
            for key in ('FORESTENGINE_AUTOPEN_PROJECT', 'FORESTENGINE_AUTOCLOSE_SECONDS',
                        'FORESTENGINE_AUTOPLAY_SECONDS', 'FORESTENGINE_GPU_PROFILE_DUMP_DIR',
                        'FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP', 'FORESTENGINE_DRAW_PACKET_PROFILE'):
                environment.pop(key, None)
            # 大场景以实际就绪为观察起点；总截止时间仍由本验证器约束。
            if not player:
                environment['FORESTENGINE_AUTOPEN_PROJECT'] = str(args.project)
                environment['FORESTENGINE_AUTOCLOSE_SECONDS'] = str(args.timeout if args.ready_marker else args.seconds)
                environment['FORESTENGINE_AUTOPLAY_SECONDS'] = str(args.timeout if args.ready_marker else args.play_seconds)
            environment_block = c.create_unicode_buffer('\0'.join(k + '=' + v for k, v in sorted(
                environment.items(), key=lambda item: item[0].casefold())) + '\0\0')
            command = c.create_unicode_buffer(subprocess.list2cmdline(command_args))
            flags = 0x2 | 0x400 | 0x08000000  # DEBUG_ONLY_THIS_PROCESS, Unicode environment, no console window
            assert kernel.CreateProcessW(str(binary), command, None, None, True, flags,
                environment_block, str(working_directory), c.byref(startup), c.byref(process)), c.WinError(c.get_last_error())
            kernel.DebugSetProcessKillOnExit(True)
            report.update(pid=process.pid, phase='running')
            publish()
            initial_break = False
            ready_at = None
            last_ready_check = 0.0
            window_worker = None
            window_result = queue.SimpleQueue()
            def configure_player_window():
                # Native window calls may wait for the target thread. Keep servicing
                # debug events on this thread while the UI request completes.
                try:
                    from RunStandaloneProfile import configure_owned_window
                    window_result.put((configure_owned_window(process.pid, args.width, args.height), None))
                except Exception:
                    window_result.put((None, traceback.format_exc()))
            while time.monotonic() - start < args.timeout:
                now = time.monotonic()
                if args.ready_marker and not report['readiness']['close_requested'] and now-last_ready_check >= .5:
                    last_ready_check = now
                    combined = '\n'.join((args.output/name).read_text(encoding='utf-8', errors='replace')
                        for name in ('stdout.log', 'stderr.log', 'debug_output.log'))
                    if player and window_worker is None and 'Runtime handoff reached render-loop stage.' in combined:
                        window_worker = threading.Thread(target=configure_player_window, daemon=True)
                        window_worker.start()
                    if not window_result.empty():
                        window, error = window_result.get_nowait()
                        assert window and not error, error or 'Owned player window unavailable'
                        report['window'] = window
                        publish()
                    seen = [value for value in args.ready_marker if value in combined]
                    if seen != report['readiness']['seen_markers']:
                        report['readiness']['seen_markers'] = seen
                        publish()
                    if ready_at is None and len(seen) == len(args.ready_marker) and (not player or report.get('window')):
                        ready_at = now
                        report['readiness']['ready_at_elapsed_seconds'] = now-start
                        publish()
                    if ready_at is not None and now-ready_at >= args.ready_observe_seconds:
                        report['readiness'].update(completed=True, close_requested=True,
                            observed_seconds=now-ready_at, window=request_owned_window_close(
                                process.pid, 'ForestGame' if player else 'ForestEngine'))
                        publish()
                event = DebugEvent()
                if not kernel.WaitForDebugEventEx(c.byref(event), 1000):
                    error = c.get_last_error()
                    assert error in (121, 258), c.WinError(error)
                    continue
                continuation = 0x00010002  # DBG_CONTINUE
                if event.code in (3, 6):  # CREATE_PROCESS / LOAD_DLL
                    handle = event.info.created.file if event.code == 3 else event.info.dll.file
                    if handle:
                        path = c.create_unicode_buffer(32768)
                        length = kernel.GetFinalPathNameByHandleW(handle, path, len(path), 0)
                        if length and 'vklayer_khronos_validation' in path.value.lower():
                            report['loaded_validation_modules'].append(Path(path.value).name)
                        kernel.CloseHandle(handle)
                elif event.code == 8:  # OUTPUT_DEBUG_STRING
                    info = event.info.string
                    size = int(info.length) * (2 if info.unicode else 1)
                    if size:
                        payload = c.create_string_buffer(size)
                        received = UPTR()
                        assert kernel.ReadProcessMemory(process.process, info.address, payload, size,
                            c.byref(received)), c.WinError(c.get_last_error())
                        message = payload.raw[:received.value].decode('utf-16-le' if info.unicode else 'utf-8',
                            errors='replace').rstrip('\0')
                        debug.write(message + ('' if message.endswith('\n') else '\n'))
                        report['debug_strings'] += 1
                elif event.code == 1:  # EXCEPTION
                    exception = event.info.exception
                    if exception.record.code == 0x80000003 and not initial_break:
                        initial_break = True
                    else:
                        continuation = 0x80010001  # DBG_EXCEPTION_NOT_HANDLED
                        if not exception.firstChance:
                            report['unhandled_exceptions'].append(hex(exception.record.code))
                elif event.code == 5:  # EXIT_PROCESS
                    report['exit_code'] = int(event.info.exitCode)
                    exited = True
                assert kernel.ContinueDebugEvent(event.pid, event.tid, continuation), c.WinError(c.get_last_error())
                if exited:
                    break
            assert exited, 'Owned validation process exceeded deadline'
        report.update(collect_output_evidence(args.output, requested, player))
        report.update(phase='checked', elapsed_seconds=time.monotonic()-start,
            validation_layer_loaded=bool(report['loaded_validation_modules']))
        if player:
            log = (args.output / 'stdout.log').read_text(encoding='utf-8', errors='replace')
            extents = re.findall(r'Swapchain created[^\n]*extent=(\d+)x(\d+)', log)
            report.update(swapchain_extents=extents,
                output_matched=bool(extents and tuple(map(int, extents[-1])) == (args.width, args.height)))
        layer_state_correct = not report['validation_layer_loaded'] if args.performance else report['validation_layer_loaded']
        report['passed'] = bool(report['exit_code'] == 0 and layer_state_correct
            and report['configuration_matched']
            and report['actual_play'] and report['normal_shutdown'] and report['allocations_zero']
            and not report['vuids'] and not report['sync_hazards'] and not report['errors']
            and not report['unhandled_exceptions']
            and (not player or bool(report.get('window')) and report['output_matched'])
            and (not args.ready_marker or report['readiness']['completed'] and report['readiness']['close_requested']))
    except Exception:
        report.update(phase='failed', error=traceback.format_exc())
    finally:
        if process.process:
            code = DWORD()
            if kernel.GetExitCodeProcess(process.process, c.byref(code)) and code.value == 259:
                kernel.TerminateProcess(process.process, 124)
                report['owned_process_terminated'] = True
                kernel.DebugActiveProcessStop(process.pid)
                kernel.WaitForSingleObject(process.process, 5000)
            kernel.CloseHandle(process.thread)
            kernel.CloseHandle(process.process)
        if report['phase'] == 'failed':
            report.update(collect_output_evidence(args.output, requested, player))
            report.update(elapsed_seconds=time.monotonic()-start,
                validation_layer_loaded=bool(report['loaded_validation_modules']))
        report['after'] = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in protected}
        report['inputs_preserved'] = before == report['after']
        report['passed'] = report['passed'] and report['inputs_preserved']
        publish()
    print(json.dumps({key: report.get(key) for key in (
        'passed', 'phase', 'pid', 'exit_code', 'validation_layer_loaded', 'debug_strings', 'vuids',
        'sync_hazards', 'actual_play', 'normal_shutdown', 'allocations_zero', 'measurement_scope', 'error')}, indent=2))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

