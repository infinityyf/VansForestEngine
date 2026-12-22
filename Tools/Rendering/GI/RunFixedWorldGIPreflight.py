"""Run the normal Editor profiler at a GI-controlled pose or explicit Play route.

Only the scene's globalIllumination object is temporarily rewritten. The existing
native profiler owns launch, Play, warmup, measurement, diagnostics and shutdown.
"""
import argparse
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check_rendered_pose(camera, pose):
    assert camera['available'] and camera['samplePoint'] == 'latestAcceptedFrameSubmission', 'Rendered camera snapshot is unavailable'
    assert camera['poseOverrideFrames'] > 0 and camera['poseMismatchFrames'] == 0, 'Static camera drifted during submitted frames'
    position, matrix = camera['position'], camera['viewColumnMajor']
    assert len(position) == 3 and len(matrix) == 16 and all(math.isfinite(v) for v in position + matrix)
    pitch, yaw = math.radians(pose[3]), math.radians(pose[4])
    expected_forward = [math.cos(yaw) * math.cos(pitch), math.sin(pitch), math.sin(yaw) * math.cos(pitch)]
    matrix_forward = [-matrix[2], -matrix[6], -matrix[10]]
    position_error = math.dist(position, pose[:3])
    forward_error = math.dist(matrix_forward, expected_forward)
    origin_error = math.sqrt(sum((sum(matrix[column * 4 + row] * position[column] for column in range(3)) + matrix[12 + row]) ** 2 for row in range(3)))
    assert position_error <= 0.001 and forward_error <= 0.0001 and origin_error <= 0.002, 'Submitted camera does not match the requested static pose'
    return dict(passed=True, frameId=camera['frameId'], positionErrorMeters=position_error,
                forwardVectorError=forward_error, viewOriginErrorMeters=origin_error,
                poseOverrideFrames=camera['poseOverrideFrames'], poseMismatchFrames=camera['poseMismatchFrames'])


def check_probe_support(work, observations=None):
    assert work.get('probeAvailable', work.get('available', False)), 'No retired probe batch is available'
    guard = work['probeSupportViewGuardNDC']
    assert len(guard) == 4 and all(math.isfinite(v) for v in guard), 'Retired probe support guard is unavailable or nonfinite'
    assert guard[0] >= 0 and guard[1] >= 0 and guard[2:] == [0, 0], 'Retired probe support guard is invalid'
    regions = work['regions']
    assert regions, 'No retired probe support region is available'
    for row in regions:
        assert row['probeSupportPolicyVersion'] == 2, 'Retired probe support policy differs from policy 2'
        assert row['supportEnvelopeViolations'] == 0, 'A completed probe was outside its support envelope'
        assert row['unrequestedPublications'] == 0, 'A completed probe had no current request'
    result = dict(passed=True, policyVersion=2, scope='Latest retired probe batch',
                  viewGuardNDC=guard, outsideStrictPublications=sum(row['offscreenPublications'] for row in regions),
                  primaryOutsideStrictEligibleCount=sum(row['primaryOutsideStrictEligibleCount'] for row in regions))
    if observations is not None:
        assert observations['probeSupportRegionSamples'] > 0, 'No retired support-policy batches were observed during the route'
        assert observations['probeSupportPolicyVersion'] == 2 and observations['probeSupportPolicyMismatches'] == 0, 'Route observed a different support policy'
        assert observations['supportEnvelopeViolations'] == 0 and observations['unrequestedPublications'] == 0, 'Route observed an invalid support publication'
        result.update(scope=observations['scope'], observedRetiredBatches=observations)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('editor', 'engine', 'project', 'scene', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--gi-mode', choices=('fixedWorldDDGI', 'clipmapDDGI'), required=True)
    parser.add_argument('--mode', choices=('preview', 'play'), default='play')
    parser.add_argument('--play-ui-action',
                        help='Dispatch an explicit project UI action after Play is ready, before camera/profile warmup')
    camera = parser.add_mutually_exclusive_group(required=True)
    camera.add_argument('--pose', nargs=6, type=float)
    camera.add_argument('--route', type=Path)
    parser.add_argument('--frames', type=int, default=600)
    parser.add_argument('--timeout', type=int, default=750)
    parser.add_argument('--lightweight-present', action='store_true',
                        help='Keep detailed CPU/GPU profiling closed during the complete Play route')
    parser.add_argument('--world-ray-budget', type=int,
                        help='Explicit GI-only screening budget; each selected probe still updates its complete 100/400-direction sphere')
    parser.add_argument('--capture-display', action='store_true',
                        help='Capture the actual final display after the existing native owner completes its static collection')
    parser.add_argument('--capture-gi-views', action='store_true', help='Read the actual SSGI stages and world atlases after static collection')
    parser.add_argument('--diagnostic-minimum-gi', action='store_true',
                        help='Disable world probes and ambient sky cache; never eligible for final acceptance')
    args = parser.parse_args()
    if args.play_ui_action is not None:
        if args.mode != 'play':
            parser.error('--play-ui-action requires --mode play')
        if not args.play_ui_action.strip():
            parser.error('--play-ui-action must not be empty')
    engine, project, scene, editor = (p.resolve(strict=True) for p in (args.engine, args.project, args.scene, args.editor))
    output = args.output.resolve()
    evidence = engine.parents[1] / 'EngineDoc' / '07_Evidence'
    assert evidence in output.parents and project in scene.parents, 'Use the canonical evidence root and an explicit project scene'
    assert not output.exists() and args.frames >= 120 and args.timeout >= 180
    if args.pose:
        assert all(math.isfinite(v) for v in args.pose), 'Camera pose is not finite'
    if args.route:
        assert args.mode == 'play' or args.lightweight_present, 'Preview routes use the lightweight native cadence owner'
        args.route = args.route.resolve(strict=True)
    assert not args.lightweight_present or args.route, 'Lightweight cadence requires an explicit route'
    assert not args.capture_display or not args.lightweight_present, 'Display inspection uses the native static capture owner'
    assert not args.capture_gi_views or not args.lightweight_present, 'GI inspection readback cannot run inside FPS route measurement'
    guard = output.with_name(output.name + '-authoring-guard')
    assert not guard.exists(), 'Use a fresh authoring guard'
    guard.mkdir(parents=True)
    original = scene.read_bytes()
    source = original.decode('utf-8-sig')
    document = json.loads(source)
    gi = copy.deepcopy(document['settings']['globalIllumination'])
    gi['mode'] = args.gi_mode
    if args.world_ray_budget is not None:
        assert args.gi_mode == 'fixedWorldDDGI' and 400 <= args.world_ray_budget <= 1048576
        gi['placement']['maxRaysPerFrame'] = args.world_ray_budget
    if args.diagnostic_minimum_gi:
        assert args.gi_mode == 'clipmapDDGI', 'Minimum-GI diagnostic uses the existing empty-region path'
        gi['world']['enabled'] = False
        gi['ambientSkyCache']['enabled'] = False
        for region in gi['regions']:
            region['enabled'] = False
    matches = list(re.finditer(r'"globalIllumination"\s*:\s*\{', source))
    assert len(matches) == 1, 'Scene GI object is not unambiguous'
    start = matches[0].end() - 1
    old_gi, length = json.JSONDecoder().raw_decode(source[start:])
    assert old_gi == document['settings']['globalIllumination']
    replacement = json.dumps(gi, ensure_ascii=False, indent=4).replace('\n', '\n        ')
    patched_text = source[:start] + replacement + source[start + length:]
    expected = dict(document)
    expected['settings'] = dict(document['settings'])
    expected['settings']['globalIllumination'] = gi
    assert json.loads(patched_text) == expected, 'Scene patch changed something outside GI'
    patched = (b'\xef\xbb\xbf' if original.startswith(b'\xef\xbb\xbf') else b'') + patched_text.encode('utf-8')
    (guard / 'scene-original.json').write_bytes(original)
    report = dict(scope=__doc__, scene=str(scene), originalSha256=digest(original), patchedSha256=digest(patched),
                  requestedMode=args.mode, giMode=args.gi_mode, requestedWorldRayBudget=args.world_ray_budget,
                  requestedPlayUIAction=args.play_ui_action,
                  requestedDisplayCapture=args.capture_display,
                  requestedGIViews=args.capture_gi_views,
                  restored=False, passed=False)

    def publish():
        (guard / 'guard.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')

    environment = os.environ.copy()
    split_environment = {key: environment.get(key, '') for key in
                         ('FORESTENGINE_SSGI_SPLIT_RECONSTRUCT', 'FORESTENGINE_SSGI_SPLIT_VALIDATE')}
    def requested_flag(value):
        return False if value in ('', '0') else True if value == '1' else None
    requested_split, requested_validate = (requested_flag(value) for value in split_environment.values())
    assert requested_validate is not True or args.capture_gi_views, 'Split validation requires --capture-gi-views for final owner totals'
    report.update(requestedSplitEnvironment=split_environment, requestedSplitReconstruction=requested_split,
                  requestedSplitValidate=requested_validate)
    environment.pop('FORESTENGINE_AUTOPLAY_UI_ACTION', None)
    if args.play_ui_action is not None:
        environment['FORESTENGINE_AUTOPLAY_UI_ACTION'] = args.play_ui_action
    environment['FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES'] = str(args.frames)
    environment['FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY'] = '1' if args.capture_display else '0'
    environment['FORESTENGINE_GPU_PROFILE_CAPTURE_GI_VIEWS'] = '1' if args.capture_gi_views else '0'
    pose_key = 'FORESTENGINE_AUTOPLAY_CAMERA_POSE' if args.mode == 'play' else 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE'
    for key in ('FORESTENGINE_AUTOPLAY_CAMERA_POSE', 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE',
                'FORESTENGINE_AUTOPLAY_CAMERA_ROUTE', 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE'):
        environment.pop(key, None)
    if args.pose:
        environment[pose_key] = ' '.join(str(v) for v in args.pose)
    else:
        route_key = 'FORESTENGINE_AUTOPLAY_CAMERA_ROUTE' if args.mode == 'play' else 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE'
        environment[route_key] = str(args.route)
    native = engine / 'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'
    publish()
    try:
        assert scene.read_bytes() == original, 'Scene changed before the GI patch'
        scene.write_bytes(patched)
        command = [sys.executable, str(native), '--editor', str(editor), '--engine', str(engine), '--project', str(project),
                   '--output', str(output), '--mode', 'play' if args.mode == 'play' else 'editor', '--timeout', str(args.timeout)]
        if args.lightweight_present:
            command.append('--present-route')
        child = subprocess.run(command, cwd=engine, env=environment, timeout=args.timeout + 30, check=False)
        report['nativeExitCode'] = child.returncode
        assert child.returncode == 0, 'Native Editor profiler failed'
        if args.play_ui_action is not None:
            log = (output / 'engine.log').read_text(encoding='utf-8-sig', errors='replace')
            action_message = '[Editor] Automation dispatched Play UI action: ' + args.play_ui_action
            report['playUIActionDispatched'] = any(line.endswith(action_message) for line in log.splitlines())
            assert report['playUIActionDispatched'], 'Requested Play UI action was not dispatched by the native Editor'
        profile = json.loads((output / ('data/route_cadence.json' if args.lightweight_present else 'data/profile_capture.json')).read_text(encoding='utf-8-sig'))
        metadata = profile['metadata']
        report['actualRenderedCamera'] = metadata.get('renderedCamera')
        if args.pose:
            report['cameraPoseValidation'] = check_rendered_pose(metadata['renderedCamera'], args.pose)
        else:
            camera = metadata['renderedCamera']
            assert camera['available'] and camera['poseOverrideFrames'] > 0 and camera['poseMismatchFrames'] == 0, 'Submitted camera drifted from the evaluated route'
        gi_work, rendering = metadata['gi'], metadata['rendering']
        report.update(actualGI=gi_work, actualRendering=rendering)
        assert requested_split is not None and requested_validate is not None, 'Invalid split diagnostic environment was not rejected by the native Editor'
        actual_split, actual_validate = gi_work['splitReconstruction'], gi_work['splitValidationEnabled']
        report.update(actualSplitReconstruction=actual_split, actualSplitValidate=actual_validate)
        assert actual_split is requested_split and actual_validate is requested_validate, 'Actual retired SSGI split policy differs from the requested startup environment'
        if args.capture_display:
            display = output / 'data/final_display.png'
            assert display.is_file(), 'Native final-display capture was not produced'
            report['displayCapture'] = dict(path=str(display), sha256=digest(display.read_bytes()))
        if args.capture_gi_views:
            views = output / 'data/gi_views/capture.json'
            assert views.is_file(), 'Native GI diagnostic capture was not produced'
            report['giViews'] = dict(path=str(views), sha256=digest(views.read_bytes()))
            view_metadata = json.loads(views.read_text(encoding='utf-8-sig'))
            split_capture = view_metadata['splitReconstruction']
            assert split_capture['enabled'] is actual_split and split_capture['validationEnabled'] is actual_validate
            if actual_split:
                source = split_capture['source']
                assert source == dict(frame=split_capture['frameSerial'], slot=split_capture['frameSlot'])
                assert view_metadata['images']['raw']['source'] == source
                mask = view_metadata['buffers']['splitFallbackMask']
                assert mask['source'] == source and mask['frameSlot'] == source['slot']
                assert mask['groups'] == split_capture['groups'] and mask['bytes'] == split_capture['maskBytes']
                primary = split_capture['primaryStatistics']
                assert len(primary) == 16 and primary[0] + (primary[1] << 32) == source['frame'] and primary[2] == 31 and primary[12] > 0
                if actual_validate:
                    assert view_metadata['images']['splitReferenceRaw']['source'] == source
                    reference = split_capture['referenceStatistics']
                    assert len(reference) == 16 and reference[0] + (reference[1] << 32) == source['frame'] and reference[2] == 31 and reference[12] > 0
                    assert split_capture['rawInitializedWithNonfiniteSentinel'] is True
                    totals = split_capture['FinalOwnerTotals']
                    assert totals['final'] is True and totals['scope'] == 'since-current-SSGI-resource-commit'
                    assert totals['resourceCommitGeneration'] > 0 and totals['resourceCommitGeneration'] == split_capture['resourceCommitGeneration']
                    assert totals['frames'] > 0 and totals['retiredFrames'] == totals['frames'] and totals['incompleteFrames'] == 0
                    assert totals['identityMismatchFrames'] == 0 and totals['lastFrameSerial'] == source['frame']
                    assert 0 < totals['firstFrameSerial'] <= totals['lastFrameSerial']
                    assert len(totals['pixelChecks']) == 4 and totals['pixelChecks'][0] == totals['frames'] * rendering['renderWidth'] * rendering['renderHeight']
                    assert all(value == 0 for value in totals['pixelChecks'][1:]) and len(totals['statMismatch']) == 4 and all(value == 0 for value in totals['statMismatch'])
                    assert math.isfinite(totals['maximumRGBAbsoluteError']) and totals['maximumRGBAbsoluteError'] >= 0
                    comparison = split_capture['comparisonStatistics']
                    assert len(comparison) == 16 and comparison[:2] == primary[:2]
                    assert comparison[2:4] == [rendering['renderWidth'], rendering['renderHeight']]
                    assert comparison[4] == rendering['renderWidth'] * rendering['renderHeight'] and all(value == 0 for value in comparison[5:8] + comparison[11:16])
                    report['giViews']['FinalOwnerTotals'] = totals
                report['giViews']['splitSourceIdentity'] = source
            if args.gi_mode == 'fixedWorldDDGI':
                report['giViews']['probeSupportValidation'] = check_probe_support(
                    json.loads(views.read_text(encoding='utf-8-sig'))['probeSupport'])
        fixed = args.gi_mode == 'fixedWorldDDGI'
        assert gi_work['requestedMode'] == args.gi_mode
        if args.world_ray_budget is not None:
            assert gi_work['maxWorldRaysPerFrame'] == args.world_ray_budget, 'Requested ray budget was not applied by the existing GI owner'
        if args.diagnostic_minimum_gi:
            assert gi_work['worldEnabled'] is False and gi_work['activeConfiguredRegions'] == 0 and not gi_work['regions'], \
                'Minimum-GI diagnostic did not disable actual world-probe work'
            report['ineligibleReason'] = 'World probes and ambient sky cache disabled; no lighting-quality or final FPS acceptance'
        else:
            assert gi_work['probeAvailable'] and gi_work['consumerAvailable']
            assert gi_work['regions'] and all(row['fixedWorld'] == fixed for row in gi_work['regions']), 'Retired work belongs to another GI mode'
        if fixed:
            assert gi_work['directions'] == 31 and gi_work['screenRays'] > 0 and gi_work['irradianceFallbackPixels'] > 0
            observations = metadata['cameraRoute']['giObservations'] if args.route else None
            report['probeSupportValidation'] = check_probe_support(gi_work, observations)
        expected_rendering = dict(backend=2, quality=3, renderWidth=1920, renderHeight=1080,
                                  outputWidth=3840, outputHeight=2160, fallback='',
                                  configuredFramesInFlight=2, effectiveFramesInFlight=2)
        assert all(rendering.get(key) == value for key, value in expected_rendering.items()), 'Actual rendering differs from current DemoHall2 acceptance settings'
        if args.route:
            if args.lightweight_present:
                from CheckGIPresentRoute import check
                report['routePerformance'] = check(profile, output / 'data/present-intervals.jsonl', args.route, args.mode == 'play')
            else:
                from CheckGIPlayRoute import check
                report['routePerformance'] = check(profile, args.route)
            if args.diagnostic_minimum_gi:
                report['routePerformance']['meets60FPS'] = report['routePerformance']['passed']
                report['routePerformance']['passed'] = False
                report['routePerformance']['scope'] = report['ineligibleReason']
            (output / 'route-performance.json').write_text(json.dumps(report['routePerformance'], indent=2) + '\n', encoding='utf-8')
            if not args.diagnostic_minimum_gi:
                assert report['routePerformance']['passed'], 'Route did not meet both 60-FPS criteria'
        report['diagnosticComplete'] = bool(args.diagnostic_minimum_gi)
        report['passed'] = not args.diagnostic_minimum_gi
    except Exception as error:
        report.update(passed=False, error=str(error))
    finally:
        if scene.read_bytes() == patched:
            scene.write_bytes(original)
            report['restored'] = scene.read_bytes() == original
        else:
            report['restoreConflict'] = 'Scene changed during the run; preserved concurrent changes and the original backup'
        report['passed'] = report['passed'] and report['restored']
        publish()
    print(json.dumps(dict(passed=report['passed'], restored=report['restored'], diagnosticComplete=report.get('diagnosticComplete',False),
                         scope='Minimum-GI diagnostic only' if args.diagnostic_minimum_gi else 'Native Editor ' + args.mode + ' route' if args.route else 'Static native Editor preflight, no route acceptance')))
    completed = report.get('diagnosticComplete',False) if args.diagnostic_minimum_gi else report['passed']
    return 0 if completed and report['restored'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
