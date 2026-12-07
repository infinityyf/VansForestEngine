"""Explicit serial Release crowd QA. Temporary Lua hook is restored byte-for-byte.

Timing modes use the existing native default stable profiler at a fixed plaza pose.
Activity modes record project purposes and immediate native state; those samples
and optional GPU-draining screenshots are excluded from performance acceptance.
"""
import argparse
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback

from AnalyzeDemoHall2CrowdRuntimeQA import CROWD_ACTIVITIES, analyze


def sha(data):
    return hashlib.sha256(data).hexdigest()


def lua_data(value):
    """只编码本轮冻结的几何值；生命周期仍由既有临时hook恢复链拥有。"""
    if isinstance(value, dict):
        return '{'+','.join('['+json.dumps(key)+']='+lua_data(item) for key,item in value.items())+'}'
    if isinstance(value, list):
        return '{'+','.join(lua_data(item) for item in value)+'}'
    return json.dumps(value, ensure_ascii=False)


def assert_no_editor():
    # Query the machine-wide CIM inventory. Get-Process may silently expose only
    # the sandbox's process view, which cannot establish exclusive Editor ownership.
    query = r"""
$ErrorActionPreference = 'Stop'
try {
    $inventory = @(Get-CimInstance -ClassName Win32_Process -ErrorAction Stop)
    $ownVisible = @($inventory | Where-Object { $_.ProcessId -eq $PID }).Count -eq 1
    $systemVisible = @($inventory | Where-Object { $_.ProcessId -eq 4 -and $_.Name -eq 'System' }).Count -eq 1
    if (-not $ownVisible -or -not $systemVisible) {
        throw 'Machine-wide process inventory could not be verified (current shell or System process absent).'
    }
    $editors = @($inventory | Where-Object {
        $_.Name -like 'ForestEditor*.exe' -or $_.Name -eq 'blender.exe' -or
        (($_.Name -like 'UnrealEditor*.exe' -or $_.Name -like 'UE4Editor*.exe') -and
         $_.CommandLine -notmatch '(?:^|\s)-NullRHI(?:\s|$)')
    } |
        ForEach-Object { [pscustomobject]@{ name = [string]$_.Name; pid = [uint32]$_.ProcessId } })
    [pscustomobject]@{
        scope = 'Win32_Process'; own_process_visible = $ownVisible; system_process_visible = $systemVisible
        enumerated_count = $inventory.Count; editors = $editors
    } | ConvertTo-Json -Depth 3 -Compress
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
"""
    result = subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command', query],
        capture_output=True, text=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        raise RuntimeError('Cannot verify global Editor ownership; refusing to launch: ' + result.stderr.strip())
    try:
        inventory = json.loads(result.stdout)
    except (ValueError, TypeError) as error:
        raise RuntimeError('Global process inventory returned invalid evidence; refusing to launch') from error
    if (not isinstance(inventory, dict) or inventory.get('scope') != 'Win32_Process' or
        inventory.get('own_process_visible') is not True or inventory.get('system_process_visible') is not True or
        type(inventory.get('enumerated_count')) is not int or inventory['enumerated_count'] < 2 or
        not isinstance(inventory.get('editors'), list)):
        raise RuntimeError('Global process visibility is unverified; refusing to launch')
    if inventory['editors']:
        raise RuntimeError('A competing graphics editor is active; runs must be serial: ' +
                           json.dumps(inventory['editors']))


def close_owned(process):
    if process.poll() is not None:
        return
    user32 = ctypes.windll.user32
    callback = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    def close(hwnd, _):
        pid = ctypes.c_ulong()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if pid.value == process.pid:
            user32.PostMessageW(hwnd, 0x0010, 0, 0)
        return True
    user32.EnumWindows(callback(close), 0)


def read_rows(path):
    assert path.is_file(), 'Lua QA did not publish evidence: ' + str(path)
    assert path.stat().st_size <= 256 * 1024 * 1024, 'QA evidence exceeds bounded input size'
    with path.open(encoding='utf-8-sig') as stream:
        return [json.loads(line) for line in stream if line.strip()]


def summarize(path, mode, expected_activities=CROWD_ACTIVITIES):
    rows = read_rows(path)
    ready = [row for row in rows if row['kind'] == 'ready']
    complete = [row for row in rows if row['kind'] == 'complete']
    assert ready and complete, 'QA did not reach ready and complete lifecycle states'
    result = dict(rows=len(rows), ready=ready[-1]['data'], complete=complete[-1]['data'],
                  observed_game_seconds=complete[-1]['elapsedGameSeconds'])
    result['resident_change_count'] = sum(row['kind'] == 'resident_change' for row in rows)
    if mode.startswith('timing_'):
        result['timing_hot_loop_state_sampling'] = False
        assert result['resident_change_count'] == 0, 'Timing run accidentally sampled full crowd state'
        assert ready[-1]['data']['populationDisabled'] == (mode == 'timing_disabled')
        if mode == 'timing_disabled':
            assert not ready[-1]['data'].get('project'), 'Baseline unexpectedly created the project manager'
    else:
        coverage = result['complete']['coverage']
        result['observed_activities'] = sorted(coverage)
        result['missing_activities'] = sorted(set(('bus', 'sit', 'chat', 'sweep', 'jog')) - set(coverage))
        result['all_five_activities_observed'] = not result['missing_activities']
        result['expected_activities'] = list(expected_activities)
        result['missing_expected_activities'] = sorted(set(expected_activities) - set(coverage))
        result['requested_game_duration_reached'] = result['complete']['reason'] == 'requested_game_duration'
        if mode == 'safe_exit':
            result['safe_exit_passed'] = all(result['complete']['safeExit'].get(kind, {}).get('passed') is True
                                              for kind in ('sit', 'sweep'))
        result['scope'] = 'Runtime state evidence; image review and independent timing remain separate'
        if set(expected_activities) != set(CROWD_ACTIVITIES):
            result['scope'] = 'Targeted native visual state evidence; no five-activity or timing acceptance'
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--editor', type=Path, required=True)
    parser.add_argument('--engine', type=Path, default=Path(__file__).resolve().parents[4])
    parser.add_argument('--project', type=Path, default=Path('D:/WorkSpace/ForestEngine/DemoHall2Project'))
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--modes', nargs='+', choices=('geometry', 'activities', 'safe_exit', 'timing_disabled', 'timing_enabled'),
                        default=('activities', 'safe_exit'))
    parser.add_argument('--candidate-queries', type=Path, help='QA-only frozen route candidates; native queries never publish scene edits')
    parser.add_argument('--expected-activities', nargs='+', choices=CROWD_ACTIVITIES+('cashier','office','reception'), default=CROWD_ACTIVITIES,
                        help='Explicit activity acceptance scope; default retains all11 full-suite gates. Timing is unchanged.')
    parser.add_argument('--seconds', type=float, default=180, help='Activity game seconds; native timing ignores this limit')
    parser.add_argument('--timeout', type=int, default=900, help='Per launch wall-clock safety deadline')
    parser.add_argument('--camera-route', type=Path, default=Path(__file__).with_name('DemoHall2CrowdTour.json'))
    parser.add_argument('--player-route', type=Path,
                        help='Optional independent activation/player tour; close render cameras must not place the player in activity corridors.')
    parser.add_argument('--plaza-pose', default='739.5 39 58 -10 180 0', help='Fixed native timing camera XYZ + rotation degrees')
    parser.add_argument('--capture-display', action='store_true', help='Activity runs only: use empty native GI event capture plan')
    parser.add_argument('--exercise-dialogue',action='store_true',help='Exercise actual nearby worker dialogue action/slots and return-to-work')
    parser.add_argument('--capture-end-frames', type=int, default=14000)
    parser.add_argument('--capture-frames', nargs='+', type=int, default=(600, 1500, 3300, 3600, 6600, 7600, 8600, 9600))
    args = parser.parse_args()
    assert 1 <= args.seconds <= 3600 and args.timeout >= 90
    assert len(set(args.modes)) == len(args.modes), 'Duplicate modes would overwrite evidence'
    assert len(set(args.expected_activities)) == len(args.expected_activities), 'Expected activities must be unique'
    assert 2 <= args.capture_end_frames <= 20000
    assert 1 <= len(args.capture_frames) <= 8 and sorted(set(args.capture_frames)) == list(args.capture_frames)
    assert all(0 < frame <= args.capture_end_frames for frame in args.capture_frames)
    engine, project, editor = (path.resolve(strict=True) for path in (args.engine, args.project, args.editor))
    fixture = Path(__file__).resolve().with_name('DemoHall2CrowdRuntimeQADriver.lua')
    native = engine / 'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'
    route = args.camera_route.resolve(strict=True)
    route_data = json.loads(route.read_text(encoding='utf-8-sig'))
    route_keys = route_data['keys']
    player_route = args.player_route.resolve(strict=True) if args.player_route else route
    player_keys = json.loads(player_route.read_text(encoding='utf-8-sig'))['keys']
    tour_visits = [(key['seconds'], *key['position']) for key,following in zip(player_keys, player_keys[1:])
                   if key['position'] == following['position']]
    assert tour_visits and tour_visits[0][0] == 0, 'Crowd tour requires an initial camera hold'
    plaza_pose = [float(value) for value in args.plaza_pose.split()]
    assert len(plaza_pose) == 6 and all(math.isfinite(value) for value in plaza_pose)
    output = args.output.resolve()
    evidence = engine.parents[1] / 'EngineDoc/07_Evidence'
    assert evidence in output.parents and not output.exists(), 'Use a fresh canonical EngineDoc/07_Evidence output'
    assert (project / 'ForestProject.json').is_file() and native.is_file()
    assert_no_editor()
    output.mkdir(parents=True)
    source = project / 'Scripts/forest_lua_behaviors.lua'
    scene_config = json.loads((project / 'ForestProject.json').read_text(encoding='utf-8-sig'))
    scene = (project / scene_config['defaultScene']).resolve(strict=True)
    assert project in scene.parents
    settings = project / 'ProjectSettings/RenderSettings.json'
    original, scene_before, settings_before = source.read_bytes(), scene.read_bytes(), settings.read_bytes()
    assert b'FORESTENGINE_CROWD_QA_DRIVER' not in original, 'An owned QA hook already exists'
    anchor = original.rfind(b'\nreturn M')
    assert anchor >= 0, 'Behavior module final return was not found'
    if anchor > 0 and original[anchor-1:anchor] == b'\r':
        anchor -= 1
    geometry = None
    if any(not mode.startswith('timing_') for mode in args.modes):
        geometry = {'routes': [{key:route[key] for key in ('name','points','halfWidth','closed')}
                               for route in json.loads(scene_before)['settings']['crowd']['routes']]}
        if args.candidate_queries:
            candidate_bytes=args.candidate_queries.read_bytes()
            assert len(candidate_bytes)<=8*1024*1024 and args.modes==['geometry']
            candidates=json.loads(candidate_bytes)
            assert 0<len(candidates)<=10000
            assert sum(len(item['points']) for item in candidates)<=75000
            for item in candidates:
                assert isinstance(item['name'],str) and 0.32<=item['halfWidth']<=1
                assert 2<=len(item['points'])<=128
                assert all(len(p)==3 and all(math.isfinite(v) for v in p) for p in item['points'])
            geometry['candidates']=candidates
    arguments = b'M' if geometry is None else b'M,'+lua_data(geometry).encode('utf-8')
    hook = (b"\nlocal crowdQADriver = os.getenv('FORESTENGINE_CROWD_QA_DRIVER')\n"
            b"if crowdQADriver and crowdQADriver ~= '' then dofile(crowdQADriver)("+arguments+b") end\n")
    if b'\r\n' in original:
        hook = hook.replace(b'\n', b'\r\n')
    patched = original[:anchor] + hook + original[anchor:]
    (output / 'original-forest_lua_behaviors.lua').write_bytes(original)
    report = dict(passed=False, phase='starting', editor=str(editor), editor_sha256=sha(editor.read_bytes()),
        source_sha256=sha(original), scene_sha256=sha(scene_before), render_settings_sha256=sha(settings_before),
        driver_sha256=sha(fixture.read_bytes()), runner_sha256=sha(Path(__file__).read_bytes()),
        analyzer_sha256=sha(Path(__file__).with_name('AnalyzeDemoHall2CrowdRuntimeQA.py').read_bytes()),
        camera_route=str(route), camera_route_sha256=sha(route.read_bytes()), plaza_pose=args.plaza_pose,
        player_route=str(player_route), player_route_sha256=sha(player_route.read_bytes()),
        expected_activities=list(args.expected_activities), runs=[])
    process = None
    def publish():
        (output / 'run_report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    try:
        source.write_bytes(patched)
        for mode in args.modes:
            assert_no_editor()
            dest = output / mode
            dest.mkdir()
            telemetry = dest / 'crowd-runtime.jsonl'
            row = dict(mode=mode, phase='starting', screenshots=args.capture_display and not mode.startswith('timing_'))
            report['runs'].append(row);publish()
            environment = {key:value for key,value in os.environ.items() if not key.startswith('FORESTENGINE_')}
            for name in ('VK_INSTANCE_LAYERS', 'VK_LAYER_PATH', 'VK_LAYER_SETTINGS_PATH', 'VK_LOADER_LAYERS_ENABLE'):
                environment.pop(name, None)
            environment.update(FORESTENGINE_CROWD_QA_DRIVER=str(fixture), FORESTENGINE_CROWD_QA_RUN_MODE=mode,
                FORESTENGINE_CROWD_QA_EVIDENCE=str(telemetry), FORESTENGINE_CROWD_QA_SECONDS=str(args.seconds),
                FORESTENGINE_AUTOPLAY_UI_ACTION='ui.start_game', VK_LOADER_LAYERS_DISABLE='VK_LAYER_KHRONOS_validation')
            environment['FORESTENGINE_CROWD_QA_DIALOGUE']='1' if args.exercise_dialogue else '0'
            player_definition=json.loads(player_route.read_text(encoding='utf-8-sig'))
            environment['FORESTENGINE_CROWD_QA_GROUND_SEARCH']=str(player_definition.get('groundSearchMeters',20))
            visits = [(0, *plaza_pose[:3])] if mode.startswith('timing_') else tour_visits
            environment['FORESTENGINE_CROWD_QA_VISITS'] = ';'.join(','.join(format(value, '.17g') for value in visit) for visit in visits)
            environment['FORESTENGINE_CROWD_QA_ROUTE_SECONDS'] = '0' if mode.startswith('timing_') else str(player_keys[-1]['seconds'])
            started = time.monotonic()
            if mode.startswith('timing_') or args.capture_display:
                command = [sys.executable, str(native), '--editor', str(editor), '--engine', str(engine),
                    '--project', str(project), '--output', str(dest / 'native'), '--mode', 'play', '--timeout', str(args.timeout)]
                if mode.startswith('timing_'):
                    environment['FORESTENGINE_AUTOPLAY_CAMERA_POSE'] = args.plaza_pose
                    row['scope'] = 'Native default30-second warmup/stable profiler; two warmup-only native motion probes, no measurement-period crowd QA sampling or screenshots'
                else:
                    plan = dict(mode='play', giMode='fixedWorldDDGI', endAfterAcceptedFrames=args.capture_end_frames,
                        events=[], captures=[dict(afterAcceptedFrames=frame, display=True, giViews=False) for frame in args.capture_frames])
                    plan_path = dest / 'empty-event-captures.json'
                    plan_path.write_text(json.dumps(plan, indent=2) + '\n', encoding='utf-8')
                    command += ['--gi-event-plan', str(plan_path), '--gi-event-camera-route', str(route)]
                    row['scope'] = 'Native accepted-frame screenshots and activity telemetry; no FPS acceptance'
                with (dest / 'runner.stdout.log').open('wb') as stdout, (dest / 'runner.stderr.log').open('wb') as stderr:
                    result = subprocess.run(command, cwd=engine, env=environment, stdout=stdout, stderr=stderr)
                row['exit_code'] = result.returncode
                row['native_report'] = json.loads((dest / 'native/profile-validation.json').read_text(encoding='utf-8-sig'))
                assert result.returncode == 0, 'Native runner failed; inspect native/profile-validation.json'
            else:
                environment.update(FORESTENGINE_AUTOPEN_PROJECT=str(project),
                    FORESTENGINE_AUTOPLAY_SECONDS=str(args.timeout-30), FORESTENGINE_AUTOCLOSE_SECONDS='0',
                    FORESTENGINE_AUTOPLAY_CAMERA_ROUTE=str(route))
                wall_started = time.time()
                logpath = engine / 'LOG/ForestEngine.log'
                requested_close = False
                with (dest / 'stdout.log').open('wb') as stdout, (dest / 'stderr.log').open('wb') as stderr:
                    process = subprocess.Popen([str(editor)], cwd=engine, env=environment, stdout=stdout, stderr=stderr,
                        stdin=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
                    row.update(pid=process.pid, phase='running');publish()
                    while process.poll() is None:
                        assert time.monotonic()-started < args.timeout, 'Owned activity QA exceeded its wall deadline'
                        if logpath.is_file() and logpath.stat().st_mtime >= wall_started:
                            try: log = logpath.read_text(encoding='utf-8-sig', errors='replace')
                            except OSError: log = ''
                            if not requested_close and '[CrowdRuntimeQA] '+mode+' COMPLETE' in log:
                                close_owned(process);requested_close=True
                        time.sleep(.2)
                row['exit_code'] = process.returncode
                process = None
                assert logpath.is_file() and logpath.stat().st_mtime >= wall_started
                shutil.copyfile(logpath, dest / 'engine.log')
                log = (dest / 'engine.log').read_text(encoding='utf-8-sig', errors='replace')
                row.update(actual_play='Automation Play confirmed' in log,
                    normal_shutdown='Engine shutdown complete' in log,
                    errors=[line for line in log.splitlines() if '[ERROR]' in line])
                assert row['exit_code'] == 0 and row['actual_play'] and row['normal_shutdown']
                assert not row['errors'], row['errors'][:8]
            row.update(phase='completed', elapsed_wall_seconds=time.monotonic()-started,
                       telemetry=summarize(telemetry, mode, args.expected_activities))
            row['analysis'] = analyze(telemetry, args.expected_activities,args.exercise_dialogue)
            row['validation_passed'] = row['analysis']['validation_passed']
            (dest / 'runtime-summary.json').write_text(json.dumps(row['analysis'], ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
            publish()
            print(json.dumps(dict(mode=mode, exit_code=row['exit_code'], telemetry=row['telemetry']), ensure_ascii=False), flush=True)
        report.update(passed=all(row['validation_passed'] for row in report['runs']), phase='completed')
        if not report['passed']:
            report['validation_incomplete'] = [row['mode'] for row in report['runs'] if not row['validation_passed']]
    except BaseException:
        report.update(phase='failed', failure=traceback.format_exc());publish();raise
    finally:
        if process is not None and process.poll() is None:
            close_owned(process)
            try: process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.terminate();process.wait(timeout=15)
                report['owned_process_forced_termination'] = True
        # Never overwrite a simultaneous user/agent edit to the production module.
        if source.read_bytes() == patched:
            source.write_bytes(original)
        else:
            report.update(passed=False, restore_conflict='Concurrent behavior source edit; original backup retained; no overwrite')
        report.update(source_restored_exactly=source.read_bytes() == original,
            scene_preserved_exactly=scene.read_bytes() == scene_before,
            render_settings_preserved_exactly=settings.read_bytes() == settings_before)
        report['passed'] = report['passed'] and all(report[key] for key in
            ('source_restored_exactly', 'scene_preserved_exactly', 'render_settings_preserved_exactly'))
        publish()
        assert report['source_restored_exactly'], 'QA hook restoration conflict; see run_report.json and original backup'
        assert report['scene_preserved_exactly'] and report['render_settings_preserved_exactly'], 'Project authoring inputs changed during QA'
    return 0 if report['passed'] else 2


if __name__ == '__main__':
    sys.exit(main())
