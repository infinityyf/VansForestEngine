"""Run the existing stable native CPU/GPU profiler without injection or a debugger.

The engine retains its 30-second warmup, three stable windows and 120 samples.
This runner never changes project settings or substitutes timing for validation.
The optional GI event plan observes runtime-only light edits with profiling closed.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import struct
import time
import traceback


def collect_profile_evidence(output, report):
    profile_path = output / 'data/profile_capture.json'
    memory_path = output / 'data/gpu_memory_snapshot.json'
    profile = json.loads(profile_path.read_text(encoding='utf-8-sig')) if profile_path.is_file() else None
    memory = json.loads(memory_path.read_text(encoding='utf-8-sig')) if memory_path.is_file() else None
    report['profile_available'] = profile is not None
    report['memory_snapshot_available'] = memory is not None
    if profile is not None:
        report.update(profile_accepted=profile['accepted'], profile_phase=profile['phase'],
            sample_count=profile['sampleCount'], stable_windows=profile['stableWindows'],
            comparable_gpu_samples=sum(bool(v['gpuTimelineComparable']) for v in profile['samples']),
            profile_sha256=hashlib.sha256(profile_path.read_bytes()).hexdigest())
    if memory is not None:
        report['memory_allocation_bytes'] = memory['allocationBytes']
    return profile, memory


def validate_route_window(output, profile, requested, route_source, route_bytes, mode):
    """仅核实际导出的窗口身份/序列，不将详细计时当60FPS接受。"""
    window_path = output / 'data/profile_input_window.json'
    assert window_path.stat().st_size <= 32 * 1024 * 1024, 'Window report exceeds diagnostic bound'
    window = json.loads(window_path.read_text(encoding='utf-8-sig'))
    assert window['configured'] and window['valid'] and not window['issues'], window.get('issues')
    assert window['requestedRawSeconds'] == list(requested) and window['scopeVectorsAligned']
    assert window['originalSampleCount'] == len(profile['samples']) and window['unjoinedOriginalSampleCount'] == 0
    assert profile['accepted'] and profile['phase'] == 'complete' and profile['settings']['requireStableMeasurement'] is False
    assert profile['missingFrames'] == profile['invalidFrames'] == profile['discardedMeasurementSamples'] == profile['captureContinuityBreaks'] == 0
    definition = json.loads(route_bytes.decode('utf-8-sig'))
    assert all(key['rotation'][2] == 0 for key in definition['keys']), 'Diagnostic pose contract is the existing zero-roll route'
    fingerprint = 14695981039346656037
    for value in route_bytes:
        fingerprint = ((fingerprint ^ value) * 1099511628211) & 0xffffffffffffffff
    metadata = profile['metadata']; route = metadata['cameraRoute']; camera = metadata['renderedCamera']
    assert metadata['play'] == (mode == 'play') and route['configured'] and route['phase'] in ('measuring', 'complete')
    assert Path(route['source']).resolve() == route_source and route['sourceFnv1a64'] == fingerprint
    assert route['durationSeconds'] == definition['keys'][-1]['seconds'] and route['measurementSecondsApplied'] >= route['durationSeconds']
    assert camera['available'] and camera['samplePoint'] == 'latestAcceptedFrameSubmission'
    assert camera['poseOverrideFrames'] > 0 and camera['poseMismatchFrames'] == 0
    rows = window['samples']; pairs = window['presentPairs']; original = profile['samples']
    assert len(rows) == window['rowCount'] >= 3 and len(pairs) == len(rows)
    assert window['routeSourceFnv1a64'] == fingerprint and window['routeEpoch'] > 0
    assert window['beforeBracket'] is not None and window['afterBracket'] is not None
    chain = [window['beforeBracket']] + rows + [window['afterBracket']]
    assert chain[0]['rawRouteElapsedSeconds'] < requested[0] and chain[-1]['rawRouteElapsedSeconds'] >= requested[1]
    epoch, capture_id = rows[0]['routeEpoch'], rows[0]['captureId']
    for row in chain:
        assert row['available'] and row['valid'] and row['submittedPoseMatched'] and not row['issue']
        assert row['phase'] == 'measuring' and row['routeEpoch'] == epoch == window['routeEpoch']
        assert row['captureId'] == capture_id and row['routeSourceFnv1a64'] == fingerprint
        assert row['backendSerialAvailable'] and not row['backendSerialConflict'] and row['gpuTimelineComparable']
        for key in ('sampleIndex', 'profilerFrameIndex', 'captureId', 'acceptedPacketId', 'backendRenderSerial'):
            assert type(row[key]) is int and row[key] >= 0, (key, row[key])
        assert math.isfinite(row['rawRouteElapsedSeconds'])
        index = row['sampleIndex']; assert index < len(original)
        sample = original[index]
        assert sample['frameIndex'] == row['profilerFrameIndex'] and sample['presentCount'] == row['presentCount'] == 1
        assert sample['presentQueuedNs'] == row['presentQueuedNs']
        assert sample['cpuUs'] == row['mainWorkUs'] and sample['gpuUs'] == row['gpuRecordedScopeEnvelopeUs']
        assert sample['observedSeconds'] == row['mainFrameEndSeconds']
        assert 0 < row['mainFrameStartNs'] <= row['evaluatedAtProfilerHostNs'] <= row['mainFrameEndNs']
        assert row['evaluatedAtProfilerHostNs'] <= row['presentQueuedNs']
    for a, b in zip(chain, chain[1:]):
        assert b['sampleIndex'] == a['sampleIndex'] + 1 and b['profilerFrameIndex'] == a['profilerFrameIndex'] + 1
        assert b['acceptedPacketId'] > a['acceptedPacketId'] and b['backendRenderSerial'] > a['backendRenderSerial']
        assert b['rawRouteElapsedSeconds'] > a['rawRouteElapsedSeconds'] and b['presentQueuedNs'] > a['presentQueuedNs']
    for previous, row, pair in zip(chain, rows, pairs):
        assert requested[0] <= row['rawRouteElapsedSeconds'] < requested[1]
        assert pair['valid'] and pair['sampleIndex'] == row['sampleIndex'] and pair['previousSampleIndex'] == previous['sampleIndex']
        assert pair['previousProfilerFrameIndex'] == previous['profilerFrameIndex']
        assert pair['presentIntervalNs'] == row['presentQueuedNs'] - previous['presentQueuedNs'] > 0
    def series(values):
        assert len(values) == len(rows) and all(type(v) in (int, float) and math.isfinite(v) and v >= 0 for v in values)
    for values in window['gpuScopesUs'].values(): series(values)
    for scope in window['cpuScopesUs']:
        assert type(scope['waitScopeAnyRecorded']) is bool
        for key in ('inclusiveUs', 'selfUs', 'calls'): series(scope[key])
    assert window['gpuScopesUs'] and window['cpuScopesUs']
    assert len(window['representatives']) == 3
    row_map = {row['sampleIndex']: row for row in rows}; seen = set(); representative_hashes = []
    for representative in window['representatives']:
        index = representative['sampleIndex']; assert index in row_map and index not in seen; seen.add(index)
        name = representative['file']; assert name in ('profile_window_frame_0.json', 'profile_window_frame_1.json', 'profile_window_frame_2.json')
        path = output / 'data' / name; assert path.stat().st_size <= 8 * 1024 * 1024
        frame = json.loads(path.read_text(encoding='utf-8-sig'))
        assert frame['sourceSample'] == row_map[index] and frame['frameIndex'] == representative['profilerFrameIndex'] == row_map[index]['profilerFrameIndex']
        assert frame['captureId'] == capture_id and frame['presentCount'] == 1 and frame['presentQueuedNs'] == row_map[index]['presentQueuedNs']
        assert frame['frameStartNs'] == row_map[index]['mainFrameStartNs'] and frame['frameEndNs'] == row_map[index]['mainFrameEndNs']
        assert frame['gpuStatus'] == 'Complete' and frame['gpuTimelineComparable'] and frame['cpuGpuTimelineCorrelated']
        assert not frame['overflow'] and frame['droppedCpuEvents'] == frame['droppedGpuEvents'] == 0
        assert frame['events'] and any(event['trackId'] >= 4294967280 for event in frame['events'])
        representative_hashes.append(dict(file=name, sampleIndex=index, sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
    return dict(passed=True, scope='Actual submitted raw-route window diagnostics only; no60FPS or full-quality acceptance',
                source=str(window_path), sha256=hashlib.sha256(window_path.read_bytes()).hexdigest(),
                requestedRawSeconds=list(requested), samples=len(rows), routeEpoch=epoch,
                routeSourceFnv1a64=fingerprint, representatives=representative_hashes,
                poseScope='Existing submitted position+forward zero-roll route contract, not complete matrix comparison')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--editor', type=Path, required=True)
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--mode', choices=('editor', 'play'), default='play')
    parser.add_argument('--timeout', type=int, default=300)
    parser.add_argument('--warmup-frames', type=int,
                        help='Optional minimum accepted warmup frames; retains the engine time/stability gates')
    parser.add_argument('--route-window', nargs=2, type=float, metavar=('BEGIN', 'END'),
                        help='Optional raw route elapsed window diagnostic; requires the existing mode route environment')
    parser.add_argument('--present-route', action='store_true',
                        help='Measure the existing Play route with detailed profiling closed')
    parser.add_argument('--gi-event-plan', type=Path,
                        help='Run the optional accepted-submission GI event observer; no timing acceptance')
    parser.add_argument('--gi-event-camera-route', type=Path,
                        help='Replay an explicit camera route during GI event observation')
    args = parser.parse_args()
    assert args.warmup_frames is None or 0 < args.warmup_frames <= 100000, 'Invalid minimum warmup frame count'
    assert not args.warmup_frames or not (args.present_route or args.gi_event_plan), 'Warmup frames require detailed profiling'
    assert not args.gi_event_camera_route or args.gi_event_plan, 'GI event camera route requires --gi-event-plan'
    assert not (args.gi_event_plan and args.present_route), 'GI event diagnostics and route timing require separate launches'
    if args.route_window:
        assert not (args.gi_event_plan or args.present_route), 'Route window requires detailed profiling'
        assert all(math.isfinite(v) for v in args.route_window) and 0 <= args.route_window[0] < args.route_window[1]
        assert args.route_window[1] - args.route_window[0] <= 30, 'Window exceeds30seconds'
    window_route = None; window_route_bytes = None
    window_scene = None; window_scene_bytes = None
    root, project, editor = (p.resolve(strict=True) for p in (args.engine, args.project, args.editor))
    output = args.output.resolve()
    evidence_root = root.parents[1] / 'EngineDoc' / '07_Evidence'
    assert (root in output.parents or evidence_root in output.parents) and not output.exists(), \
        'Use a fresh owned output inside the engine workspace or canonical EngineDoc evidence root'
    assert (project / 'ForestProject.json').is_file() and args.timeout >= 90
    active = subprocess.run(['powershell', '-NoProfile', '-Command',
        '@(Get-Process ForestEditor -ErrorAction SilentlyContinue | Where-Object {-not $_.HasExited}).Count'],
        capture_output=True, text=True, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.stdout.strip() == '0', 'Another Editor owns the shared engine log'
    event_bytes = None
    event_plan = None
    event_scene = None
    event_route_bytes = None
    if args.gi_event_plan:
        event_source = args.gi_event_plan.resolve(strict=True)
        assert event_source.stat().st_size <= 65536, 'GI event plan exceeds 64 KiB'
        event_bytes = event_source.read_bytes()
        event_plan = json.loads(event_bytes.decode('utf-8-sig'))
        assert event_plan['mode'] == ('play' if args.mode == 'play' else 'preview'), 'Event plan mode differs from runner mode'
        assert event_plan['giMode'] in ('fixedWorldDDGI', 'clipmapDDGI'), 'Unknown event GI mode'
        project_config = json.loads((project / 'ForestProject.json').read_text(encoding='utf-8-sig'))
        event_scene = (project / project_config['defaultScene']).resolve(strict=True)
        assert project in event_scene.parents, 'Event scene must be the selected project default scene'
        event_scene_bytes = event_scene.read_bytes()
        if args.gi_event_camera_route:
            event_route_source = args.gi_event_camera_route.resolve(strict=True)
            assert event_route_source.stat().st_size <= 65536, 'GI event camera route exceeds 64 KiB'
            event_route_bytes = event_route_source.read_bytes()
    output.mkdir(parents=True)
    settings = project / 'ProjectSettings/RenderSettings.json'
    original_settings = settings.read_bytes()
    report = dict(passed=False, phase='starting', scope='Native profiler; no debugger, RenderDoc or validation layer',
        project=str(project), editor=str(editor), requested_mode=args.mode,
        render_settings_sha256=hashlib.sha256(original_settings).hexdigest(),
        editor_sha256=hashlib.sha256(editor.read_bytes()).hexdigest(),
        runner_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    if event_plan is not None:
        report.update(scope='Native GI event execution and latest-retired observation; no timing or image-quality acceptance',
            event_plan_source=str(event_source), event_plan_sha256=hashlib.sha256(event_bytes).hexdigest(),
            scene=str(event_scene), scene_sha256=hashlib.sha256(event_scene_bytes).hexdigest())
    if event_route_bytes is not None:
        report.update(event_camera_route=str(event_route_source),
                       event_camera_route_sha256=hashlib.sha256(event_route_bytes).hexdigest())
    process = None
    source_log = output / 'stdout.log'
    started = time.monotonic()
    wall_started = time.time()

    def publish():
        (output / 'profile-validation.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')

    try:
        environment = os.environ.copy()
        environment.pop('FORESTENGINE_GPU_PROFILE_ROUTE_WINDOW', None)
        if args.route_window:
            route_key = 'FORESTENGINE_AUTOPLAY_CAMERA_ROUTE' if args.mode == 'play' else 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE'
            assert environment.get(route_key), 'Route-window diagnostic needs an actual route'
            window_route = Path(environment[route_key]).resolve(strict=True)
            assert window_route.stat().st_size <= 65536
            window_route_bytes = window_route.read_bytes()
            project_config = json.loads((project / 'ForestProject.json').read_text(encoding='utf-8-sig'))
            window_scene = (project / project_config['defaultScene']).resolve(strict=True)
            assert project in window_scene.parents, 'Window scene must be the project default scene'
            window_scene_bytes = window_scene.read_bytes()
            report.update(route_window_scene=str(window_scene),
                          route_window_scene_sha256=hashlib.sha256(window_scene_bytes).hexdigest())
            definition = json.loads(window_route_bytes.decode('utf-8-sig'))
            assert args.route_window[1] <= definition['keys'][-1]['seconds'] + 1.0
            environment['FORESTENGINE_GPU_PROFILE_ROUTE_WINDOW'] = ' '.join(format(v, '.17g') for v in args.route_window)
            report.update(requested_raw_route_window=args.route_window, route_window_source=str(window_route),
                          route_window_source_sha256=hashlib.sha256(window_route_bytes).hexdigest())
        for name in ['VK_INSTANCE_LAYERS', 'VK_LAYER_PATH', 'VK_LAYER_SETTINGS_PATH', 'VK_LOADER_LAYERS_ENABLE']:
            environment.pop(name, None)
        environment['VK_LOADER_LAYERS_DISABLE'] = 'VK_LAYER_KHRONOS_validation'
        environment['FORESTENGINE_AUTOPEN_PROJECT'] = str(project)
        # 此键是 Play 后的观察时长；提前退出会截断引擎既有的稳态采集。
        environment.pop('FORESTENGINE_AUTOPLAY_SECONDS', None)
        if args.mode == 'play':
            environment['FORESTENGINE_AUTOPLAY_SECONDS'] = str(args.timeout - 30)
        environment['FORESTENGINE_AUTOCLOSE_SECONDS'] = str(args.timeout - 30)
        for name in ('FORESTENGINE_PRESENT_TIMING_JSONL', 'FORESTENGINE_AUTOPLAY_ROUTE_CADENCE_REPORT',
                     'FORESTENGINE_AUTOMATION_GI_EVENT_PLAN', 'FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT'):
            environment.pop(name, None)
        if event_plan is not None:
            # 只读现项目默认场景；事件 QA 不重写作者 GI 配置。
            for name in ('FORESTENGINE_GPU_PROFILE_DUMP_DIR', 'FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP',
                         'FORESTENGINE_PROFILER_VERIFY_DIR', 'FORESTENGINE_AUTOMATION_SKIP_DEFAULT_SCENE',
                         'FORESTENGINE_AUTOOPEN_ASSET', 'FORESTENGINE_AUTOPLAY_CAMERA_ROUTE',
                         'FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE'):
                environment.pop(name, None)
            (output / 'data').mkdir()
            frozen_plan = output / 'data/gi_event_plan.json'
            frozen_plan.write_bytes(event_bytes)
            environment['FORESTENGINE_AUTOMATION_GI_EVENT_PLAN'] = str(frozen_plan)
            environment['FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT'] = str(output / 'data')
            if event_route_bytes is not None:
                frozen_route = output / 'data/gi_event_camera_route.json'
                frozen_route.write_bytes(event_route_bytes)
                for name in ('FORESTENGINE_AUTOPLAY_CAMERA_POSE', 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE'):
                    environment.pop(name, None)
                route_key = 'FORESTENGINE_AUTOPLAY_CAMERA_ROUTE' if args.mode == 'play' else 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE'
                environment[route_key] = str(frozen_route)
        elif args.present_route:
            route_key = 'FORESTENGINE_AUTOPLAY_CAMERA_ROUTE' if args.mode == 'play' else 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE'
            assert environment.get(route_key), 'Present cadence requires an explicit route in the requested Editor mode'
            (output / 'data').mkdir()
            for name in ('FORESTENGINE_GPU_PROFILE_DUMP_DIR', 'FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP', 'FORESTENGINE_PROFILER_VERIFY_DIR'):
                environment.pop(name, None)
            environment['FORESTENGINE_PRESENT_TIMING_JSONL'] = str(output / 'data/present-intervals.jsonl')
            environment['FORESTENGINE_AUTOPLAY_ROUTE_CADENCE_REPORT'] = str(output / 'data/route_cadence.json')
            report['scope'] = 'Native Editor ' + args.mode + ' route with detailed CPU/GPU profiler closed; successful present enqueue cadence'
        else:
            environment['FORESTENGINE_GPU_PROFILE_DUMP_DIR'] = str(output / 'data')
            environment['FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP'] = '1'
        environment.pop('FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES', None)
        if args.warmup_frames is not None:
            environment['FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES'] = str(args.warmup_frames)
            report['requested_warmup_frames'] = args.warmup_frames
        with source_log.open('wb') as stdout, (output / 'stderr.log').open('wb') as stderr:
            process = subprocess.Popen([str(editor)], cwd=root, env=environment, stdout=stdout, stderr=stderr,
                stdin=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
            report.update(phase='running', pid=process.pid)
            publish()
            modules = None
            last_log_check = 0.0
            while process.poll() is None:
                now = time.monotonic()
                if now - last_log_check >= 1.0 and source_log.is_file() and source_log.stat().st_mtime >= wall_started:
                    last_log_check = now
                    try:
                        log = source_log.read_text(encoding='utf-8-sig', errors='replace')
                    except OSError:
                        log = ''  # A transient writer lock is not a renderer failure.
                    rejected = [line for line in log.splitlines() if
                        '[Transparency] Frame preparation rejected:' in line or '[Transparency] GPU result rejected' in line]
                    if rejected:
                        report['native_rejections'] = rejected[:8]
                        publish()
                        raise AssertionError('Native renderer rejected this timing run: ' + repr(rejected[:1]))
                    mode_ready = ('Automation Play confirmed' in log if args.mode == 'play' else
                        '[GIEvents] Scene ready; accepted-submission event observation begins' in log if event_plan is not None else
                        '[Editor] Automation camera route phase=warmup' in log if args.present_route else
                        '[Profiler] Scene ready; starting warmup' in log)
                    if modules is None and mode_ready:
                        snapshot = subprocess.run(['powershell', '-NoProfile', '-Command',
                            '(Get-Process -Id ' + str(process.pid) + ').Modules | ForEach-Object {$_.ModuleName}'],
                            capture_output=True, text=True, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
                        modules = [line.strip() for line in snapshot.stdout.splitlines() if line.strip()]
                        assert modules, 'Native module enumeration returned no evidence'
                        forbidden = [name for name in modules if any(token in name.lower()
                            for token in ['renderdoc', 'khronos_validation', 'api_dump'])]
                        report.update(loaded_modules=modules, forbidden_injection_modules=forbidden)
                        publish()
                        assert not forbidden, forbidden
                assert time.monotonic() - started < args.timeout, 'Owned native profile exceeded its deadline'
                time.sleep(.25)
        report['exit_code'] = process.returncode
        assert source_log.is_file() and source_log.stat().st_mtime >= wall_started
        log = source_log.read_text(encoding='utf-8-sig', errors='replace')
        (output / 'engine.log').write_text(log, encoding='utf-8')
        report.update(actual_play='Automation Play confirmed' in log,
            normal_shutdown='Engine shutdown complete' in log,
            allocations_zero='allocations=0 allocBytes=0' in log,
            settings_preserved_exactly=settings.read_bytes() == original_settings,
            errors=[line for line in log.splitlines() if '[ERROR]' in line])
        profile, memory = collect_profile_evidence(output, report)
        assert process.returncode == 0 and report['actual_play'] == (args.mode == 'play') and report['normal_shutdown']
        assert report['allocations_zero'] and report['settings_preserved_exactly'] and modules
        assert not report['errors'], report['errors'][:8]
        if event_plan is not None:
            event_report_path = output / 'data/gi_event_report.json'
            event_report = json.loads(event_report_path.read_text(encoding='utf-8-sig'))
            assert event_report['complete'] and event_report['executionPassed'] and event_report['runtimeRestored'], 'GI event plan did not complete/restored runtime state'
            assert event_report['requiresPlay'] == (args.mode == 'play') and event_report['metadata']['play'] == (args.mode == 'play')
            assert event_report['expectedGIMode'] == event_plan['giMode'] == event_report['metadata']['gi']['requestedMode']
            assert Path(event_report['scenePath']).resolve() == event_scene, 'Actual scene differs from snapshotted default scene'
            assert event_report['detailedProfilerFrames'] == 0 and event_report['identityRegressions'] == 0
            assert event_report['retiredProbeSamples'] > 0 and event_report['retiredConsumerSamples'] > 0, 'No distinct retired GI producer/consumer observations'
            assert all(event['applied'] and event['firstAcceptedInputPacketId'] > 0 and
                event['firstRetiredProbeObservedAfterApplyAvailable'] is True and
                event['firstRetiredConsumerObservedAfterApplyAvailable'] is True and
                type(event['firstRetiredProbeObservedAfterApply']) is int and event['firstRetiredProbeObservedAfterApply'] >= 0 and
                type(event['firstRetiredConsumerObservedAfterApply']) is int and event['firstRetiredConsumerObservedAfterApply'] >= 0
                for event in event_report['events']), 'A light event lacks later accepted/retired observations'
            assert (output / 'data/gi_event_observations.jsonl').is_file()
            assert len(event_report['events']) == len(event_plan['events']), 'Event count differs from frozen plan'
            identities = {(light['entityGuid'], light['kind']): light for light in event_report['lights']}
            assert len(identities) == len(event_report['lights']), 'Duplicate controlled light identity'
            needed_packets = {event['firstAcceptedInputPacketId'] for event in event_report['events']}
            accepted_inputs = {}
            if needed_packets:
                with (output / 'data/gi_event_observations.jsonl').open(encoding='utf-8-sig') as rows:
                    for line in rows:
                        row = json.loads(line)
                        if row['kind'] == 'acceptedInput' and row['acceptedPacketId'] in needed_packets:
                            assert row['acceptedPacketId'] not in accepted_inputs, 'Duplicate accepted input packet'
                            accepted_inputs[row['acceptedPacketId']] = row['lightInputs']
                            if len(accepted_inputs) == len(needed_packets):
                                break
            for planned, event in zip(event_plan['events'], event_report['events']):
                key = (planned['entityGuid'], planned['kind'])
                assert planned['kind'] in ('point', 'spot') and key == (event['entityGuid'], event['kind'])
                assert planned['afterAcceptedFrames'] == event['afterAcceptedFrames'] and planned.get('restore', False) == event['restore']
                light = identities[key]
                assert light['stableLightId'] > 0 and event['stableLightId'] == light['stableLightId'], 'Controlled runtime light identity changed'
                if 'expectedOriginalIntensity' in planned:
                    assert struct.pack('<f', light['runtimeOriginalIntensity']) == struct.pack('<f', planned['expectedOriginalIntensity']), 'Actual runtime original intensity differs from plan'
                values = [value for value in accepted_inputs[event['firstAcceptedInputPacketId']]
                          if (value['entityGuid'], value['kind']) == key]
                assert len(values) == 1 and values[0]['stableLightId'] == light['stableLightId'] and values[0]['index'] >= 0, 'Accepted target identity missing/ambiguous'
                assert values[0]['intensity'] == event['resolvedIntensity'], 'Transition absent from later immutable accepted input'
                expected_value = light['runtimeOriginalIntensity'] if event['restore'] else planned['intensity']
                assert struct.pack('<f', event['resolvedIntensity']) == struct.pack('<f', expected_value), 'Native resolved transition differs from frozen plan'
                if event['restore']:
                    assert event['resolvedIntensity'] == light['runtimeOriginalIntensity'], 'Restore differs from actual runtime original'
            report.update(event_target_identities_confirmed=True, event_transition_inputs_confirmed=True)
            fingerprint = 14695981039346656037
            for byte in event_bytes:
                fingerprint = ((fingerprint ^ byte) * 1099511628211) & 0xffffffffffffffff
            assert event_report['planFnv1a64'] == fingerprint, 'Native event plan fingerprint differs from frozen input'
            if event_route_bytes is not None:
                route_fingerprint = 14695981039346656037
                for byte in event_route_bytes:
                    route_fingerprint = ((route_fingerprint ^ byte) * 1099511628211) & 0xffffffffffffffff
                native_route = event_report['metadata']['cameraRoute']
                assert native_route['sourceFnv1a64'] == route_fingerprint, 'Native event route differs from frozen input'
                assert event_route_source.read_bytes() == event_route_bytes, 'Event camera route changed during diagnostics'
                report.update(event_camera_route_confirmed=True, event_camera_route_fnv1a64=route_fingerprint)
            report.update(event_execution_completed=True, event_report_sha256=hashlib.sha256(event_report_path.read_bytes()).hexdigest(),
                scene_preserved_exactly=event_scene.read_bytes() == event_scene_bytes)
            assert report['scene_preserved_exactly'], 'Author scene changed during runtime-only event QA'
        elif args.present_route:
            cadence = json.loads((output / 'data/route_cadence.json').read_text(encoding='utf-8-sig'))
            assert cadence['complete'] and cadence['detailedProfilerFrames'] == 0, 'Lightweight route was incomplete or detailed profiling was active'
            assert cadence['metadata']['play'] == (args.mode == 'play') and (output / 'data/present-intervals.jsonl').is_file()
            report['cadence_completed'] = True
        else:
            assert profile is not None and profile['accepted'] and profile['phase'] == 'complete', 'Native timing capture did not complete'
            assert profile['sampleCount'] >= 120 and (profile['stableWindows'] >= 3 or not profile['settings']['requireStableMeasurement'])
            assert profile['settings']['minimumWindowSeconds'] >= 5 and memory is not None and memory['allocationBytes'] > 0
            assert all(sample['cpuUs'] > 0 and sample['gpuUs'] > 0 for sample in profile['samples'])
        if args.route_window:
            assert window_scene.read_bytes() == window_scene_bytes, 'Author scene changed during window diagnostics'
            report['route_window_scene_preserved_exactly'] = True
            report['route_window'] = validate_route_window(output, profile, args.route_window,
                                                          window_route, window_route_bytes, args.mode)
        report.update(passed=True, phase='checked')
    except Exception:
        report.update(phase='failed', error=traceback.format_exc())
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            process.wait(timeout=15)
            report['owned_process_terminated'] = True
        if source_log.is_file() and source_log.stat().st_mtime >= wall_started:
            (output / 'engine.log').write_text(source_log.read_text(encoding='utf-8-sig', errors='replace'), encoding='utf-8')
        report['elapsed_seconds'] = time.monotonic() - started
        report['settings_preserved_exactly'] = settings.read_bytes() == original_settings
        if event_scene is not None:
            report['scene_preserved_exactly'] = event_scene.read_bytes() == event_scene_bytes
        if window_scene is not None:
            report['route_window_scene_preserved_exactly'] = window_scene.read_bytes() == window_scene_bytes
            if not report['route_window_scene_preserved_exactly']:
                report.update(passed=False, route_window_scene_guard_error='Author scene changed; no file was overwritten or restored')
        try:
            collect_profile_evidence(output, report)
        except Exception:
            report['profile_output_error'] = traceback.format_exc()
        publish()
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
