"""Measure the normal packaged launcher loop with the shared opt-in profiler.

No per-frame GPU waits, debugger, capture injection, or project-setting edits.
The launcher and package are caller-owned diagnostic outputs, never an existing editor.
"""
import argparse
import ctypes
from ctypes import wintypes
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

from RunNativeProfile import collect_profile_evidence


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def isolate_owned_window_input(pid, stop, result):
    """Disable only this capture's window; keep rendering and simulation running."""
    try:
        user32 = ctypes.WinDLL('user32', use_last_error=True)
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        user32.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
        user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        user32.EnableWindow.argtypes = [wintypes.HWND, wintypes.BOOL]
        user32.IsWindow.argtypes = [wintypes.HWND]
        user32.IsWindowEnabled.argtypes = [wintypes.HWND]
        while not stop.is_set():
            windows = []

            @callback_type
            def inspect(hwnd, _):
                owner = wintypes.DWORD()
                user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
                if owner.value == pid:
                    title = ctypes.create_unicode_buffer(256)
                    user32.GetWindowTextW(hwnd, title, len(title))
                    if title.value == 'ForestGame':
                        windows.append(hwnd)
                return True

            assert user32.EnumWindows(inspect, 0), ctypes.WinError(ctypes.get_last_error())
            if windows:
                assert len(windows) == 1, windows
                hwnd = windows[0]
                # EnableWindow can wait for the target's window thread during load.
                # This worker leaves the capture deadline/exit monitor responsive.
                user32.EnableWindow(hwnd, False)
                assert user32.IsWindow(hwnd) and not user32.IsWindowEnabled(hwnd)
                result.put((dict(pid=pid, hwnd=int(hwnd), disabled=True,
                    completed_at=time.time(), mode='Owned window input disabled; simulation unchanged'), None))
                return
            stop.wait(.05)
    except Exception:
        result.put((None, traceback.format_exc()))


def check_isolated_window(window):
    user32 = ctypes.WinDLL('user32', use_last_error=True)
    user32.IsWindow.argtypes = [wintypes.HWND]
    user32.IsWindowEnabled.argtypes = [wintypes.HWND]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    if not user32.IsWindow(window['hwnd']):
        return False  # Normal shutdown can destroy the window before process exit.
    owner = wintypes.DWORD()
    user32.GetWindowThreadProcessId(window['hwnd'], ctypes.byref(owner))
    assert owner.value == window['pid'], 'Capture window identity changed'
    assert not user32.IsWindowEnabled(window['hwnd']), 'Capture window input was re-enabled'
    return True


def configure_owned_window(pid, width, height):
    # 仅调整本 runner 的 ForestGame 窗口。Windows 会把带标题栏的 4K 窗口压到工作区，
    # 因而在预热前使用无边框客户区；不改显示模式、项目设置或正常渲染循环。
    user32 = ctypes.WinDLL('user32', use_last_error=True)
    # 使用物理像素，避免工具自身的 DPI 虚拟化把 3840x2160 放大为逻辑窗口尺寸。
    user32.SetThreadDpiAwarenessContext.argtypes = [wintypes.HANDLE]
    user32.SetThreadDpiAwarenessContext.restype = wintypes.HANDLE
    assert user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4)), ctypes.WinError(ctypes.get_last_error())
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.GetWindowLongPtrW.restype = ctypes.c_ssize_t
    user32.SetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_ssize_t]
    user32.SetWindowLongPtrW.restype = ctypes.c_ssize_t
    user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                  ctypes.c_int, ctypes.c_int, wintypes.UINT]
    user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    windows = []

    @callback_type
    def inspect(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        title = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(hwnd, title, len(title))
        if owner.value == pid and title.value == 'ForestGame':
            windows.append(hwnd)
        return True

    assert user32.EnumWindows(inspect, 0), ctypes.WinError(ctypes.get_last_error())
    if not windows:
        return None
    assert len(windows) == 1, windows
    hwnd = windows[0]
    previous_style = user32.GetWindowLongPtrW(hwnd, -16)
    ctypes.set_last_error(0)
    old = user32.SetWindowLongPtrW(hwnd, -16, (previous_style & ~0x00CF0000) | 0x80000000)
    assert old or not ctypes.get_last_error(), ctypes.WinError(ctypes.get_last_error())
    # SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED，保持其他窗口的顺序与焦点。
    assert user32.SetWindowPos(hwnd, None, 0, 0, width, height, 0x0034), ctypes.WinError(ctypes.get_last_error())
    rect = wintypes.RECT()
    assert user32.GetClientRect(hwnd, ctypes.byref(rect)), ctypes.WinError(ctypes.get_last_error())
    actual = [rect.right - rect.left, rect.bottom - rect.top]
    assert actual == [width, height], actual
    return dict(pid=pid, hwnd=int(hwnd), previous_style=previous_style, client_extent=actual,
                mode='owned borderless window; display mode unchanged', configured_at=time.time())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--launcher', type=Path, required=True)
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--width', type=int, default=3840)
    parser.add_argument('--height', type=int, default=2160)
    parser.add_argument('--timeout', type=int, default=360)
    parser.add_argument('--draw-packet-profile', action='store_true',
                        help='Enable sampled packet diagnostics; excludes this run from normal FPS acceptance')
    parser.add_argument('--isolate-input', action='store_true',
                        help='Disable only the owned player window input and require stationary Survival observations')
    args = parser.parse_args()
    launcher, engine = (p.resolve(strict=True) for p in (args.launcher, args.engine))
    package = launcher.parent.parent.parent
    content = package / 'Content'
    manifest = json.loads((content / 'ForestPackage.json').read_text(encoding='utf-8-sig'))
    output = args.output.resolve()
    assert engine in output.parents and not output.exists(), 'Use a fresh output in the engine workspace'
    assert args.timeout >= 90 and args.width > 0 and args.height > 0
    active = subprocess.run(['powershell', '-NoProfile', '-Command',
        '@(Get-Process -Name ForestEditor,ForestGameLauncher -ErrorAction SilentlyContinue | Where-Object {-not $_.HasExited}).Count'],
        capture_output=True, text=True, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.stdout.strip() == '0', 'Existing editors/launchers are preserved; native timing deferred'
    output.mkdir(parents=True)
    settings = content / 'ProjectSettings/RenderSettings.json'
    frozen = [content / 'ForestPackage.json', settings, content / manifest['scene'],
              content / 'Scripts/forest_lua_behaviors.lua', launcher, launcher.parent / 'ForestRuntime.dll']
    before = {str(path): digest(path) for path in frozen}
    source_log = output / 'stdout.log'
    report = dict(passed=False, phase='starting', package=str(package), launcher=str(launcher),
        requested_output=[args.width, args.height], before=before, runner_sha256=digest(Path(__file__)),
        normal_fps_eligible=not args.draw_packet_profile,
        draw_packet_profile=args.draw_packet_profile,
        input_isolation_requested=args.isolate_input, input_isolation_checks=0,
        scope=('Sampled draw packet diagnostics; not normal FPS acceptance.' if args.draw_packet_profile else
               'Normal standalone loop; successful Present submission cadence, not physical display scanout.'))
    started, wall_started = time.monotonic(), time.time()
    process, modules, window = None, None, None
    isolation_stop = threading.Event()
    isolation_result = queue.SimpleQueue()

    def publish():
        (output / 'profile-validation.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')

    try:
        environment = os.environ.copy()
        # 正常验收不能继承调用 shell 的细分诊断开关。
        environment.pop('FORESTENGINE_DRAW_PACKET_PROFILE', None)
        if args.draw_packet_profile:
            environment['FORESTENGINE_DRAW_PACKET_PROFILE'] = '1'
        for name in ('VK_INSTANCE_LAYERS', 'VK_LAYER_PATH', 'VK_LAYER_SETTINGS_PATH', 'VK_LOADER_LAYERS_ENABLE',
                     'FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES'):
            environment.pop(name, None)
        environment['VK_LOADER_LAYERS_DISABLE'] = 'VK_LAYER_KHRONOS_validation'
        environment['FORESTENGINE_GPU_PROFILE_DUMP_DIR'] = str(output / 'data')
        environment['FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP'] = '1'
        command = [str(launcher), '--width', str(args.width), '--height', str(args.height), '--max-frames', '20000']
        with source_log.open('wb') as stdout, (output / 'stderr.log').open('wb') as stderr:
            process = subprocess.Popen(command, cwd=package, env=environment, stdout=stdout, stderr=stderr,
                stdin=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
            report.update(phase='running', pid=process.pid, command=command)
            publish()
            if args.isolate_input:
                threading.Thread(target=isolate_owned_window_input,
                    args=(process.pid, isolation_stop, isolation_result), daemon=True).start()
            last_read = 0.0
            while process.poll() is None:
                now = time.monotonic()
                if now - last_read >= 1 and source_log.is_file():
                    last_read = now
                    if not isolation_result.empty():
                        isolation, error = isolation_result.get_nowait()
                        assert isolation and not error, error or 'Input isolation failed'
                        report['input_isolation'] = isolation
                        publish()
                    if report.get('input_isolation'):
                        report['input_isolation_checks'] += int(check_isolated_window(report['input_isolation']))
                    try:
                        log = source_log.read_text(encoding='utf-8-sig', errors='replace')
                    except OSError:
                        log = ''
                    # 完成长时间 Scene 加载后窗口线程才开始 PollEvents，避免跨线程窗口调用
                    # 等待整个资源加载阶段；这里仍处于固定 30 秒预热窗口内。
                    if window is None and '[Profiler] Scene ready; starting warmup' in log:
                        window = configure_owned_window(process.pid, args.width, args.height)
                        if window:
                            report['window'] = window
                            publish()
                    if modules is None and '[Profiler] Scene ready; starting warmup' in log:
                        snapshot = subprocess.run(['powershell', '-NoProfile', '-Command',
                            '(Get-Process -Id ' + str(process.pid) + ').Modules | ForEach-Object {$_.ModuleName}'],
                            capture_output=True, text=True, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
                        modules = [s.strip() for s in snapshot.stdout.splitlines() if s.strip()]
                        forbidden = [name for name in modules if any(token in name.lower()
                                     for token in ('renderdoc', 'khronos_validation', 'api_dump'))]
                        report.update(loaded_modules=modules, forbidden_injection_modules=forbidden)
                        publish()
                        assert modules and not forbidden, forbidden
                assert now - started < args.timeout, 'Owned standalone capture exceeded its deadline'
                time.sleep(.25)
        report['exit_code'] = process.returncode
        assert source_log.is_file() and source_log.stat().st_mtime >= wall_started, 'Runtime log missing'
        log = source_log.read_text(encoding='utf-8-sig', errors='replace')
        (output / 'engine.log').write_text(log, encoding='utf-8')
        extents = re.findall(r'Swapchain created[^\n]*extent=(\d+)x(\d+)', log)
        upscalers = re.findall(r'\[Upscaler\] desired=(\w+) effective=(\w+) quality=(\w+) output=(\d+)x(\d+) render=(\d+)x(\d+)', log)
        releases = re.findall(r'\[DLSS\] Releasing context: successfulDispatches=(\d+) failedDispatches=(\d+)', log)
        report.update(actual_gameplay='PROFILE_GAMEPLAY_READY Survival' in log,
            normal_shutdown=process.returncode == 0 and 'Runtime handoff reached render-loop stage.' in log,
            allocations_zero='allocations=0 allocBytes=0' in log,
            errors=[line for line in log.splitlines() if '[ERROR]' in line],
            swapchain_extents=extents, upscalers=upscalers, dlss_releases=releases)
        if args.isolate_input:
            survival_speeds = [float(value) for value in re.findall(
                r'\[RetargetMM\] Survival:[^\n]*querySpeed=([0-9.eE+\-]+)', log)]
            report['stationary_input_observation'] = dict(samples=len(survival_speeds),
                maximum_query_speed=max(survival_speeds) if survival_speeds else None)
            assert report.get('input_isolation') and report['input_isolation_checks'] > 0
            assert survival_speeds and all(abs(speed) <= 1e-6 for speed in survival_speeds), 'Survival moved during stationary capture'
        profile, memory = collect_profile_evidence(output, report)
        assert report['normal_shutdown'] and report['actual_gameplay'] and report['allocations_zero'] and modules
        assert not report['errors'], report['errors'][:8]
        assert window and extents and tuple(map(int, extents[-1])) == (args.width, args.height), extents
        # 初始带边框 surface 可先创建；稳定采样开始后不允许再重建 swapchain。
        stable_log = log.split('[Profiler] Warmup finished', 1)
        assert len(stable_log) == 2 and 'Swapchain created' not in stable_log[1], 'Surface changed during measurement'
        assert upscalers and upscalers[-1][1] == 'DLSS' and tuple(map(int, upscalers[-1][3:5])) == (args.width, args.height), upscalers
        assert releases and all(int(success) > 0 and int(failed) == 0 for success, failed in releases), releases
        assert profile and profile['accepted'] and profile['phase'] == 'complete'
        assert profile['sampleCount'] >= 120 and profile['stableWindows'] >= 3
        assert profile['settings']['minimumWindowSeconds'] >= 5 and memory and memory['allocationBytes'] > 0
        assert profile['invalidFrames'] == 0 and profile['missingFrames'] == 0
        packet_scopes = {s['name'] for s in profile['cpuScopes']
                         if s['name'].startswith('DrawPacketSample::')}
        report['draw_packet_scopes'] = sorted(packet_scopes)
        if args.draw_packet_profile:
            expected = {'DrawPacketSample::' + name for name in
                        ('Geometry', 'ValidateBindings', 'Pipeline', 'GeometryParameters',
                         'ResetAndCopyBindings', 'DescriptorHash')}
            assert packet_scopes == expected, packet_scopes
            assert '[DrawPacketProfile] Sampling one geometry packet per 127 calls per thread' in log
        else:
            assert not packet_scopes and '[DrawPacketProfile]' not in log
        assert profile['presentQueueTiming']['comparable'] and profile['presentQueueTiming']['pairCount'] >= 119
        required = ['Temporal Upscale', 'Exposure', 'Display PostProcess', 'Runtime UI', 'Graphics Frame Tail', 'Final Display Blit']
        missing = [name for name in required if 'GPU Graphics Queue/' + name not in profile['gpuScopesUs']]
        report['missing_required_gpu_scopes'] = missing
        assert not missing, missing
        assert 'GPU Graphics Queue/Editor Overlay' not in profile['gpuScopesUs']
        report.update(passed=True, phase='checked')
    except Exception:
        report.update(phase='failed', error=traceback.format_exc())
    finally:
        isolation_stop.set()
        if process is not None and process.poll() is None:
            process.terminate()
            process.wait(timeout=15)
            report['owned_process_terminated'] = True
        if source_log.is_file() and source_log.stat().st_mtime >= wall_started:
            (output / 'engine.log').write_text(source_log.read_text(encoding='utf-8-sig', errors='replace'), encoding='utf-8')
        report['after'] = {str(path): digest(path) for path in frozen}
        report['inputs_preserved_exactly'] = report['before'] == report['after']
        report['passed'] = report['passed'] and report['inputs_preserved_exactly']
        report['elapsed_seconds'] = time.monotonic() - started
        try:
            collect_profile_evidence(output, report)
        except Exception:
            report['profile_output_error'] = traceback.format_exc()
        publish()
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
