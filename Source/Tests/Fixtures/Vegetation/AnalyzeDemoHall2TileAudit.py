"""Summarize contiguous native captures and keep nested CPU/GPU scopes separate."""
import argparse
import json
from pathlib import Path

import numpy as np


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def stats(values):
    values = np.asarray(values, dtype=float)
    return dict(samples=len(values), mean=float(values.mean()),
                p50=float(np.percentile(values, 50)), p95=float(np.percentile(values, 95)),
                p99=float(np.percentile(values, 99)), maximum=float(values.max()))


def summarize(directory):
    profile = directory / 'profile'
    if not (profile / 'profile_capture.json').exists():
        profile = directory
    capture = read(profile / 'profile_capture.json')
    assert capture['accepted'] and not capture['invalidFrames'] and not capture['missingFrames']
    assert capture['presentQueueTiming']['comparable']
    samples = capture['samples']
    frame_scopes = read(profile / capture['frameScopesFile'])
    assert frame_scopes['frameIndices'] == [row['frameIndex'] for row in samples]
    times = np.asarray([row['presentQueuedNs'] for row in samples], dtype=np.int64)
    intervals = np.diff(times) / 1e6
    assert len(intervals) > 1 and (intervals > 0).all()
    budget = 1000 / 60
    cpu = []
    for row in frame_scopes['cpuScopes']:
        cpu.append(dict(track=row['track'], trackId=row['trackId'], name=row['name'],
                        wait=row['wait'], inclusiveMs=stats(np.asarray(row['inclusiveUs']) / 1000),
                        exclusiveMs=stats(np.asarray(row['exclusiveUs']) / 1000),
                        callsPerFrame=stats(row['callsPerFrame'])))
    gpu = {key: stats(np.asarray(values) / 1000) for key, values in frame_scopes['gpuScopesUs'].items()}
    five_second_fps = []
    for i in range(len(times) - 1):
        if times[i] + 5_000_000_000 > times[-1]:
            break
        j = np.searchsorted(times, times[i] + 5_000_000_000, side='right') - 1
        five_second_fps.append((j - i) * 1e9 / (int(times[j]) - int(times[i])))
    return dict(directory=str(directory), sampleCount=len(samples),
                presentIntervalMs=stats(intervals), fps=1000 / float(intervals.mean()),
                over16_67msPercent=100 * float((intervals > budget).mean()),
                worstFiveSecondFps=min(five_second_fps) if five_second_fps else None,
                passesMean60AndP99=bool(intervals.mean() <= budget and np.percentile(intervals, 99) <= budget),
                cpuFrameMs=stats([row['cpuUs'] / 1000 for row in samples]),
                gpuSpanMs=stats([row['gpuUs'] / 1000 for row in samples]),
                cpuScopes=cpu, gpuScopes=gpu,
                gpuCrossFrameTiming=capture.get('gpuCrossFrameTiming'),
                metadata=capture['metadata'],
                scope='Present enqueue intervals, not physical display scanout. CPU/GPU scopes are nested and may overlap.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--capture', type=Path, action='append', required=True)
    args = parser.parse_args()
    report = {str(path): summarize(path) for path in args.capture}
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    for path, row in report.items():
        print(json.dumps(dict(capture=Path(path).name, fps=row['fps'],
                             presentIntervalMs=row['presentIntervalMs'],
                             over16_67msPercent=row['over16_67msPercent'],
                             worstFiveSecondFps=row['worstFiveSecondFps']), ensure_ascii=False))


if __name__ == '__main__':
    main()
