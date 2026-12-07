"""Native Release Editor mountain locomotion with byte-exact temporary hook restoration."""
import argparse
import codecs
import csv
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import traceback


def sha(data):
    return hashlib.sha256(data).hexdigest()


def capture_reconstruction_artifacts(editor, output, log):
    # Built-ins register before opening the project: use the executable's shared
    # Library and the artifact key from this process, never an old project cache.
    programs = editor.parent.parent / 'Library/Artifacts/Shaders/Programs'
    names = {'SSGIPartitionReconstruct', 'SSGIPartitionIrradianceReconstruct',
             'SSGIPartitionScreenReconstruct', 'SSGIPartitionWorldFallbackReconstruct'}
    observed = dict(re.findall(r"\[ShaderArtifact\] (?:Hit|Compiled) '([^']+)' ([0-9a-f]+)", log))
    records = []
    for name in sorted(names & observed.keys()):
        key = observed[name]
        matches = list(programs.glob(name + '-*/Objects/' + key + '/manifest.json'))
        assert len(matches) == 1, ('Cannot identify actual built-in reconstruction artifact', name, key, matches)
        manifest = matches[0]
        destination = output / 'reconstruction_programs' / name / key
        destination.mkdir(parents=True)
        files = []
        for source in [manifest, *sorted(manifest.parent.glob('*.spv'))]:
            shutil.copyfile(source, destination / source.name)
            files.append({'path': str(source), 'sha256': sha(source.read_bytes())})
        records.append({'program': name, 'artifact_key_from_native_log': key, 'files': files})
    return records


class IncrementalLogReader:
    """只读本次启动后新增的日志字节，保留分块 UTF-8 和未完成行。"""

    def __init__(self, path, started_at):
        self.path = path
        self.started_at = started_at
        self.identity = None
        self.offset = 0
        self.remainder = ''
        self.decoder = None
        self.bytes_read = 0
        self.resets = 0

    def read_new_lines(self):
        try:
            stat = self.path.stat()
        except FileNotFoundError:
            return []
        # 新进程尚未打开日志时，不读上一次会话留下的内容。
        if stat.st_mtime < self.started_at:
            return []
        identity = (stat.st_dev, stat.st_ino)
        if identity != self.identity or stat.st_size < self.offset:
            self.identity = identity
            self.offset = 0
            self.remainder = ''
            self.decoder = codecs.getincrementaldecoder('utf-8-sig')(errors='replace')
            self.resets += 1
        if stat.st_size == self.offset:
            return []
        with self.path.open('rb') as stream:
            stream.seek(self.offset)
            data = stream.read()
            self.offset = stream.tell()
        self.bytes_read += len(data)
        parts = (self.remainder + self.decoder.decode(data)).split('\n')
        self.remainder = parts.pop()
        return [line.rstrip('\r') for line in parts]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--timeout', type=int, default=900)
    parser.add_argument('--phase-seconds', type=float,
        help='Optional fixed game seconds for each of idle_before/walk/jog; default keeps384-frame phases')
    parser.add_argument('--measurement-frames', type=int, default=1536,
        help='Native fixed capture window;2048 covers the timed route near60FPS; default1536')
    parser.add_argument('--driver-file', type=Path,
        help='Optional diagnostic input driver; default remains the normal mountain movement driver')
    parser.add_argument('--spawn', type=float, nargs=3, default=[-9.100452454955876, 82.97834723714541, 360.72776323382476],
        help='World XYZ on authored Main Road 04 point 30; ground ray validates the runtime surface')
    parser.add_argument('--yaw', type=float, default=-47.3219157682415,
        help='Production camera yaw; negative camera-back vector follows the authored road tangent')
    parser.add_argument('--spawn-authority', default='Assets/PCG/DemoHall2TownPavingSplines.vpcgspline Main Road 04 point 30; runtime downward ground ray validates height/normal',
        help='Authored source and point for the selected spawn; override when using a different road')
    parser.add_argument('--editor', type=Path, default=Path(
        'D:/WorkSpace/ForestEngine/ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'))
    parser.add_argument('--diagnostic-output-resolution', type=int, nargs=2, metavar=('WIDTH', 'HEIGHT'),
        help='Temporary output resolution for CPU/GPU limit diagnosis only; restores original setting bytes')
    parser.add_argument('--diagnostic-frame-wait-audit-frame', type=int,
        help='Emit existing native queue dependency requirements for one recording serial; not measured GPU stalls')
    args = parser.parse_args()
    if args.measurement_frames < 1 or (args.phase_seconds is not None and
            (not math.isfinite(args.phase_seconds) or args.phase_seconds <= 0)):
        parser.error('measurement-frames must be positive; phase-seconds must be finite and positive')
    engine = Path('D:/WorkSpace/ForestEngine/ForestEngine/ForestEngine')
    project = Path('D:/WorkSpace/ForestEngine/DemoHall2Project')
    editor = args.editor.resolve(strict=True)
    source = project / 'Scripts/forest_lua_behaviors.lua'
    fixture = (args.driver_file or Path(__file__).with_name('DemoHall2MountainProfileDriver.lua')).resolve(strict=True)
    aim_diagnostic = fixture.name == 'DemoHall2MountainAimProfileDriver.lua'
    if aim_diagnostic and args.phase_seconds is not None:
        parser.error('phase-seconds is supported only by the ordinary mountain movement driver')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    shutil.copyfile(fixture, out / 'fixture_driver.lua')
    shutil.copyfile(Path(__file__), out / 'fixture_runner.py')
    active = subprocess.run(['powershell', '-NoProfile', '-Command',
        '@(Get-Process ForestEditor* -ErrorAction SilentlyContinue).Count'],
        capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.returncode == 0 and active.stdout.strip() == '0', 'Another Editor is active'
    original = source.read_bytes()
    settings_path = project / 'ProjectSettings/RenderSettings.json'
    original_settings = settings_path.read_bytes()
    diagnostic_settings = original_settings
    if args.diagnostic_output_resolution:
        width, height = args.diagnostic_output_resolution
        if width < 320 or height < 180:
            parser.error('Diagnostic output resolution must be at least320x180')
        settings = json.loads(original_settings)
        settings['outputResolution'] = {'width': width, 'height': height}
        diagnostic_settings = (json.dumps(settings, ensure_ascii=False, indent=4)+'\n').encode('utf-8')
        (out / 'render_settings.original.json').write_bytes(original_settings)
        (out / 'render_settings.diagnostic.json').write_bytes(diagnostic_settings)
    assert b'FORESTENGINE_MOUNTAIN_PROFILE_DRIVER' not in original
    hook = (b"local mountainProfileDriver=os.getenv('FORESTENGINE_MOUNTAIN_PROFILE_DRIVER')\n"
            b"if mountainProfileDriver then dofile(mountainProfileDriver)(M) end\n")
    index = original.rfind(b'return M')
    assert index >= 0
    patched = original[:index] + hook + original[index:]
    (out / 'forest_lua_behaviors.original.lua').write_bytes(original)
    report = {'scope': ('Native Release Editor Play, single aim input diagnostic with production H/RIGHT/W/S; original render quality; not a code baseline/candidate A/B'
            if aim_diagnostic else 'Native Release Editor Play, explicit authored mountain road spawn, production LeonMove; '
                + ('temporary resolution diagnosis only' if args.diagnostic_output_resolution else 'original render quality')),
        'driver_file': str(fixture), 'aim_input_diagnostic': aim_diagnostic,
        'spawn': args.spawn, 'camera_yaw': args.yaw,
        'spawn_authority': args.spawn_authority,
        'source': str(source), 'source_before_sha256': sha(original),
        'source_hook_sha256': sha(patched), 'editor': str(editor),
        'editor_sha256': sha(editor.read_bytes()), 'fixture_sha256': sha(fixture.read_bytes()),
        'scene_sha256': sha((project / 'Scenes/DemoHall2.json').read_bytes()),
        'render_settings_sha256': sha((project / 'ProjectSettings/RenderSettings.json').read_bytes()),
        'diagnostic_output_resolution': args.diagnostic_output_resolution,
        'diagnostic_frame_wait_audit_frame': args.diagnostic_frame_wait_audit_frame,
        'render_settings_effective_sha256': sha(diagnostic_settings),
        'measurement_frames': args.measurement_frames,
        'phase_frames': 384 if args.phase_seconds is None else None,
        'phase_seconds': args.phase_seconds,
        'route_input_timing': '384 frames per phase; W/S reverses every96 frames' if args.phase_seconds is None
            else 'idle_before/walk/jog use fixed game seconds since capture trigger; W/S reverses every2 phase-local game seconds; then idle_after'}
    logpath = engine / 'LOG/ForestEngine.log'
    process = None
    def save():
        (out / 'run_report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    try:
        settings_path.write_bytes(diagnostic_settings)
        source.write_bytes(patched)
        env = {key: value for key, value in os.environ.items() if not key.startswith('FORESTENGINE_')}
        env.update(FORESTENGINE_AUTOPEN_PROJECT=str(project),
            FORESTENGINE_AUTOPLAY_SECONDS=str(args.timeout-20), FORESTENGINE_AUTOPLAY_UI_ACTION='ui.start_game',
            FORESTENGINE_AUTOCLOSE_SECONDS='0', FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(out),
            FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1', FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',
            FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES=str(args.measurement_frames), FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',
            FORESTENGINE_MOUNTAIN_PROFILE_DRIVER=str(fixture),
            FORESTENGINE_MOUNTAIN_PROFILE_SPAWN=','.join(map(str,args.spawn)),
            FORESTENGINE_MOUNTAIN_PROFILE_YAW=str(args.yaw),
            FORESTENGINE_MOUNTAIN_PROFILE_TRIGGER=str(out / 'capture.trigger'),
            FORESTENGINE_MOUNTAIN_PROFILE_TELEMETRY=str(out / 'fixture_telemetry.csv'),
            FORESTENGINE_DRAW_PACKET_PROFILE='1', FORESTENGINE_PROFILE_RAW_CAPTURE_RUNS='1',
            VK_LOADER_LAYERS_DISABLE='VK_LAYER_KHRONOS_validation')
        if args.phase_seconds is not None:
            env['FORESTENGINE_MOUNTAIN_PROFILE_PHASE_SECONDS'] = str(args.phase_seconds)
        if args.diagnostic_frame_wait_audit_frame is not None:
            env['FORESTENGINE_FRAME_WAIT_AUDIT_FRAME'] = str(args.diagnostic_frame_wait_audit_frame)
        report['overrides'] = {k: v for k, v in env.items() if k.startswith(('FORESTENGINE_', 'VK_'))}
        started = time.monotonic()
        wall_started = time.time()
        begun = False
        reader = IncrementalLogReader(logpath, wall_started)
        observed_resets = 0
        warmup_finished = False
        fixture_ready = False
        with (out / 'stdout.log').open('wb') as stdout, (out / 'stderr.log').open('wb') as stderr:
            process = subprocess.Popen([str(editor)], cwd=engine, env=env, stdout=stdout, stderr=stderr,
                creationflags=subprocess.CREATE_NO_WINDOW)
            report.update(pid=process.pid, phase='running')
            save()
            print(json.dumps({'pid': process.pid, 'output': str(out)}), flush=True)
            while process.poll() is None:
                if time.monotonic()-started > args.timeout:
                    raise TimeoutError('Mountain profile exceeded timeout')
                lines = reader.read_new_lines()
                if reader.resets != observed_resets:
                    observed_resets = reader.resets
                    warmup_finished = fixture_ready = False
                for line in lines:
                    warmup_finished |= '[Profiler] Warmup finished after' in line
                    fixture_ready |= '[MountainProfile] READY' in line
                    if '[MountainProfile]' in line or '[Profiler]' in line or 'Automation Play' in line or 'Automation triggering' in line:
                        print(line, flush=True)
                if not begun and warmup_finished and fixture_ready:
                    (out / 'capture.trigger').write_text('capture', encoding='ascii')
                    begun = True
                    report['trigger_after_launch_seconds'] = time.monotonic()-started
                    save()
                time.sleep(.05 if begun else .25)
        report.update(exit_code=process.returncode, elapsed_seconds=time.monotonic()-started, phase='completed')
        report['log_monitor'] = {'method': 'Incremental binary offset and UTF-8 decoder; ignore pre-launch stale log; reset on truncation/replacement',
            'bytes_read_during_polling': reader.bytes_read, 'reader_resets': reader.resets}
        process = None
        shutil.copyfile(logpath, out / 'ForestEngine.log')
        log = logpath.read_text(encoding='utf-8-sig', errors='replace')
        report['registered_reconstruction_artifacts'] = capture_reconstruction_artifacts(editor, out, log)
        report['fixture_events'] = [line for line in log.splitlines() if '[MountainProfile]' in line]
        report['errors'] = [line for line in log.splitlines() if '[error]' in line.lower() or 'VUID-' in line]
        report['normal_shutdown'] = 'Engine shutdown complete!' in log and '=== ForestEngine Exited ===' in log
        report['trace_exists'] = (out / 'profiler_trace.json').exists()
        report['capture_exists'] = (out / 'profile_capture.json').exists()
        if aim_diagnostic and (out / 'fixture_telemetry.csv').exists():
            with (out / 'fixture_telemetry.csv').open(encoding='utf-8-sig', newline='') as stream:
                telemetry = [row for row in csv.DictReader(stream) if int(row['capture_frame']) >= 0]
            observations = {}
            for phase in ('normal_idle_equipped', 'aim_idle', 'aim_walk', 'aim_idle_after'):
                rows = [row for row in telemetry if row['phase'] == phase]
                observations[phase] = {'frames': len(rows),
                    **{field + '_fraction': sum(row[field] == 'true' for row in rows) / len(rows) if rows else 0
                       for field in ('equipped', 'holding', 'aim_held', 'rmb_requested')},
                    'aiming_phase_fraction': sum(row['pistol_phase'] == 'Aiming' for row in rows) / len(rows) if rows else 0}
            report['aim_input_observation'] = {
                'scope': 'Read-only production state at the telemetry callback; boundary transitions retained; single diagnostic, not code A/B',
                'h_input_event_count': sum('INPUT H consumed_once=true' in line for line in report['fixture_events']),
                'phases': observations}
        save()
        assert report['exit_code'] == 0 and report['trace_exists'] and (out / 'fixture_telemetry.csv').exists(), report
        if aim_diagnostic:
            observation = report['aim_input_observation']
            assert observation['h_input_event_count'] == 1, 'Production H input was not consumed exactly once'
            for phase, row in observation['phases'].items():
                assert row['frames'] > 0 and row['equipped_fraction'] > .99, (phase, row)
                if phase != 'normal_idle_equipped':
                    assert row['rmb_requested_fraction'] == 1 and row['aiming_phase_fraction'] > .8, (phase, row)
        print(json.dumps({key: report[key] for key in ('exit_code', 'elapsed_seconds', 'trace_exists', 'normal_shutdown')}), flush=True)
    except Exception:
        report['failure'] = traceback.format_exc()
        save()
        raise
    finally:
        if process is not None and process.poll() is None:
            user32 = ctypes.windll.user32
            callback = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
            def close(hwnd, _):
                owner = ctypes.c_ulong()
                user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
                if owner.value == process.pid:
                    user32.PostMessageW(hwnd, 0x0010, 0, 0)
                return True
            user32.EnumWindows(callback(close), 0)
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=15)
        assert source.read_bytes() == patched, 'Concurrent source edit; refusing to overwrite it'
        source.write_bytes(original)
        assert settings_path.read_bytes() == diagnostic_settings, 'Concurrent render settings edit; refusing to overwrite it'
        settings_path.write_bytes(original_settings)
        report['render_settings_restored_exactly'] = settings_path.read_bytes() == original_settings
        report['source_after_sha256'] = sha(source.read_bytes())
        report['source_restored_exactly'] = source.read_bytes() == original
        report['scene_after_sha256'] = sha((project / 'Scenes/DemoHall2.json').read_bytes())
        report['render_settings_after_sha256'] = sha((project / 'ProjectSettings/RenderSettings.json').read_bytes())
        save()


if __name__ == '__main__':
    main()
