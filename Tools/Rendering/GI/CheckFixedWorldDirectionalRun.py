"""Check native directional-GI smoke evidence, independently of the capture PASS marker.

This checks initialization, executed query accounting, image representation and
Vulkan diagnostics. It does not accept image quality or the final 60-FPS route.
"""
import argparse
import json
from pathlib import Path
import re

import numpy as np


def check_guide_luminance(guide, values, records):
    """Verify one accepted partition capture against its actual half-float leaves."""
    if records.shape[0] != 32 or values.shape != records.shape + (4,) or guide.shape != (16,) + records.shape[1:]:
        raise ValueError('Invalid partition guide readback shape')
    active = records[0] != np.uint32(0xffffffff)
    if not np.isfinite(guide).all() or not (guide[:, ~active] == -1).all():
        raise ValueError('Nonfinite luminance or a guide on an inactive anchor')
    ids = records[:31, active] & 127
    if not (ids < 80).all():
        raise ValueError('Invalid angular leaf in the guide capture')
    leaves = values[:31, active].astype(np.float32)
    anchors = np.arange(ids.shape[1])
    fine = np.zeros((64, ids.shape[1], 4), dtype=np.float32)
    for row, rgb in zip(ids, leaves):
        coarse = row < 16
        for child in range(4):
            cell = np.where(coarse, (row // 4 * 2 + child // 2) * 8 + row % 4 * 2 + child % 2, row - 16)
            mask = coarse if child else np.ones_like(coarse)
            fine[cell[mask], anchors[mask]] = rgb[mask]
    expected = guide[:, active]
    luma = np.array([.2126, .7152, .0722], dtype=np.float32)
    known_count = 0
    maximum_mean_error = 0.0
    for root in range(16):
        u, v = 2 * (root % 4), 2 * (root // 4)
        samples = fine[[v * 8 + u, v * 8 + u + 1, (v + 1) * 8 + u, (v + 1) * 8 + u + 1]]
        known = (np.abs(samples[..., 3]) >= .5).all(axis=0) & np.isfinite(samples[..., :3]).all(axis=(0, 2))
        if not (expected[root, ~known] == -1).all() or not (expected[root, known] >= 0).all():
            raise ValueError(f'Wrong known/unknown guide token in root {root}')
        rgb = np.maximum(samples[:, known, :3], 0)
        mean = (rgb.sum(axis=0) * .25) @ luma
        mean_error = np.abs(expected[root, known] - mean)
        if (mean_error > 2e-6 * np.maximum(mean, 1e-4)).any():
            raise ValueError(f'Guide root {root} differs from its current half-float leaves')
        known_count += int(known.sum())
        maximum_mean_error = max(maximum_mean_error, float(mean_error.max(initial=0)))
    return dict(knownRoots=known_count, unknownActiveRoots=16 * int(active.sum()) - known_count,
                maximumMeanError=maximum_mean_error)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--log', type=Path, required=True)
    parser.add_argument('--run', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--minimum-frames', type=int, required=True)
    parser.add_argument('--mode',choices=('preview','play'),default='play')
    args = parser.parse_args()
    errors = []
    report = dict(passed=False, scope='Native directional GI smoke; no image-quality or FPS acceptance',
                  log=str(args.log.resolve()), run=str(args.run.resolve()))

    def check(condition, message):
        if not condition:
            errors.append(message)

    try:
        log = args.log.read_text(encoding='utf-8-sig', errors='replace')
        run = json.loads(args.run.read_text(encoding='utf-8-sig'))
        diagnostics = [line for line in log.splitlines() if '[ERROR]' in line or 'VUID-' in line]
        report['diagnostics'] = diagnostics
        check(not diagnostics, 'Vulkan or engine errors were reported')
        check('GI_EDITOR_MOTION_CAPTURE_PASS' in log and 'GI_EDITOR_MOTION_CAPTURE_FAIL' not in log,
              'Native capture did not complete')
        check('allocations=0 allocBytes=0' in log, 'Native shutdown retained Vulkan allocations')
        check(run['presentedFrames'] >= args.minimum_frames, 'Insufficient presented frames')
        rendering = run['rendering']
        config = run['config']
        check(config['giOverride']['mode'] == 'fixedWorldDDGI', 'Wrong GI mode was requested')
        check(bool(config.get('play',False)) == (args.mode=='play'), 'Wrong Editor preview / Play loading mode')
        report['mode']=args.mode
        completed = [row for row in run.get('directionalWork', []) if row['available']]
        expected_directions = 64 if config.get('fullAngularScreenReference', False) else 31
        check(bool(completed), 'No retired directional GPU statistics')
        for row in completed:
            check(row['directions'] == expected_directions and row['anchors'] > 0 and row['rays'] == expected_directions * row['anchors'],
                  'Executed angular query count is inconsistent')
            check(row['screenHits'] + row['worldFallbacks'] == row['rays'], 'Direction source counts do not sum to executed rays')
            check(row['unknownDirections'] <= row['worldFallbacks'], 'Unknown directions exceed world queries')
            check(0 < row['validPixels'] <= rendering['renderWidth'] * rendering['renderHeight'], 'Invalid receiving-pixel count')
            check(0 <= row.get('irradianceFallbackPixels',0) <= row['fallbackPixels'], 'Invalid explicit E/pi fallback count')
        report['lastCompletedWork'] = completed[-1] if completed else None
        if config.get('fullAngularWorldFallbackReference',False):
            check(all(row.get('irradianceFallbackPixels',0)==0 for row in completed), 'Full-angular reference used direct E/pi fallback')
        if config.get('requireIrradianceFallback',False):
            check(any(row.get('irradianceFallbackPixels',0)>0 for row in completed), 'Explicit unsupported-pixel E/pi fallback was never executed')
        probe_work = run.get('probeWork', [])
        check(bool(probe_work), 'No retired world-probe residency/update statistics')
        for frame in probe_work:
            check(len(frame['regions']) == 1, 'Fixed-world GI has more than one directory owner')
            for row in frame['regions']:
                check(row['fixedWorld'], 'Probe statistics belong to another GI mode')
                check(0 <= row['publishedEligible'] <= row['eligible'] <= row['resident'] <= row['capacity'] <=
                      ((row['logical'] + 255) // 256) * 256,
                      'Invalid world-probe residency/publication counts')
                check(row['completed'] + row['failed'] == row['attempted'], 'Probe completion accounting is inconsistent')
                check(row['probeSupportPolicyVersion'] == 2, 'World-probe work belongs to another support policy')
                check(row['supportEnvelopeViolations'] == 0, 'World-probe lighting was published outside its support envelope')
                check(row['unrequestedPublications'] == 0, 'World-probe lighting was published without a current request')
                if 'transportRequests' in row:
                    registered, admitted, overflow, outside = row['transportRequests']
                    check(registered == admitted + overflow + outside, 'Transport dependency admission accounting is inconsistent')
        report['lastProbeWork'] = probe_work[-1] if probe_work else None
        if config.get('requireTransportWork', False):
            check(any(row.get('transportRequests', [0])[0] > 0 for frame in probe_work for row in frame['regions']),
                  'Production transport support registration was never observed')
        report['memory'] = run.get('giMemory', [])
        report['captures'] = []
        for capture in run['captures']:
            directory = args.run.parent / str(capture['frame'])
            images = capture['images']
            cache_name = 'guideLuminance' if expected_directions == 31 else 'cacheRadiance'
            cache = images[cache_name]
            representation = (16, 1, 'float32') if expected_directions == 31 else (64, 4, 'float16')
            check((cache['layers'], cache['components'], cache['dtype']) == representation and
                  cache['width'] == (rendering['renderWidth'] + 15) // 16 and
                  cache['height'] == (rendering['renderHeight'] + 15) // 16, 'Wrong directional cache representation')
            raw = images['raw']
            check(raw['width'] == rendering['renderWidth'] and raw['height'] == rendering['renderHeight'],
                  'Directional integration does not cover every receiving pixel')
            measured = dict(frame=capture['frame'], images={})
            if expected_directions == 31:
                compact, leaves = images['partitionRadiance'], images['partitionLeaves']
                check(compact['layers'] == 32 and leaves['layers'] == 32 and leaves['dtype'] == 'uint32',
                      'Missing compact angular leaves')
                check(all(compact[k] == cache[k] and leaves[k] == cache[k] for k in ('width', 'height')),
                      'Partition and guide extents differ')
                shape = (32, cache['height'], cache['width'])
                records = np.fromfile(directory / 'partitionLeaves.bin', dtype=np.uint32).reshape(shape)
                values = np.fromfile(directory / 'partitionRadiance.bin', dtype=np.float16).reshape(shape + (4,))
                active = records[0] != np.uint32(0xffffffff)
                check(bool(active.any()) and bool(np.isfinite(values).all()), 'No finite active partition')
                check(bool((records[31] == np.uint32(0xffffffff)).all()), 'Partition padding contains a sample')
                ids = records[:31, active] & 127
                check(bool((ids < 80).all()), 'Invalid angular leaf ID')
                coverage = np.zeros((64, ids.shape[1]), dtype=np.uint8)
                area = np.zeros(ids.shape[1], dtype=np.float64)
                columns = np.arange(ids.shape[1])
                for row in ids:
                    coarse = row < 16
                    area += 4 * np.pi / np.where(coarse, 16, 64)
                    for child in range(4):
                        cell = (row // 4 * 2 + child // 2) * 8 + row % 4 * 2 + child % 2
                        selected = coarse if child else np.ones_like(coarse)
                        cell = np.where(coarse, cell, row - 16)
                        np.add.at(coverage, (cell[selected], columns[selected]), 1)
                check(bool((coverage == 1).all()) and bool(np.allclose(area, 4*np.pi)),
                      'Current production leaves overlap or lose sphere solid angle')
                measured['partition'] = dict(activeAnchors=int(active.sum()), leaves=31, sphereCoverage=True)
                guide = np.fromfile(directory / 'guideLuminance.bin', dtype=np.float32).reshape((16,) + shape[1:])
                measured['guideLuminance'] = check_guide_luminance(guide, values, records)
            for name in (cache_name, 'raw', 'filtered', 'display'):
                description = images[name]
                data = np.fromfile(directory / (name + '.bin'), dtype=description['dtype'])
                expected = description['width'] * description['height'] * description['layers'] * description['components']
                check(data.size == expected and data.nbytes == description['bytes'], 'Truncated image: ' + name)
                check(bool(np.isfinite(data).all()), 'Nonfinite image: ' + name)
                measured['images'][name] = dict(bytes=data.nbytes, finite=bool(np.isfinite(data).all()))
            report['captures'].append(measured)
        check(len(report['captures']) >= 1, 'No directional image readback')
        report['layoutBuilds'] = len(re.findall(r'\[GILayout\] leaves=', log))
        check(report['layoutBuilds'] == 1, 'Static smoke run rebuilt its fixed position hierarchy')
    except Exception as error:
        errors.append(str(error))
    report['errors'] = errors
    report['passed'] = not errors
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(passed=report['passed'], errors=errors), ensure_ascii=False))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
