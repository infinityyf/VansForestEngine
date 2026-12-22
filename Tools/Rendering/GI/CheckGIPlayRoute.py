"""Validate a contiguous native Play route and its actual present-enqueue cadence."""
import argparse
from bisect import bisect_right
import json
import math
from pathlib import Path


def cadence(samples):
    assert len(samples) >= 2, 'Insufficient presentation samples'
    frames = [int(s['frameIndex']) for s in samples]
    ticks = [int(s['presentQueuedNs']) for s in samples]
    assert all(s['presentCount'] == 1 for s in samples), 'Missing or multiple presents'
    assert all(b == a + 1 for a, b in zip(frames, frames[1:])), 'Noncontiguous render frames'
    assert all(b > a > 0 for a, b in zip(ticks, ticks[1:])), 'Nonmonotonic native present clock'
    times = [(t - ticks[0]) / 1e9 for t in ticks]
    duration = times[-1]
    assert duration >= 5, 'No complete five-second interval'

    def progress(t):
        index = min(max(bisect_right(times, t) - 1, 0), len(times) - 2)
        return index + (t - times[index]) / (times[index + 1] - times[index])

    # 分段线性帧进度之差的极值只出现在两端或任一时钟折点及其减五秒处。
    starts = {0.0, duration - 5}
    starts.update(t for t in times if t <= duration - 5)
    starts.update(t - 5 for t in times if 5 <= t <= duration)
    worst_time, worst = min(((t, (progress(t + 5) - progress(t)) / 5) for t in starts), key=lambda v: v[1])
    return dict(seconds=duration, intervals=len(samples)-1, meanFPS=(len(samples)-1)/duration,
                worstFiveSecondFPS=worst, worstFiveSecondStart=worst_time)


def fingerprint(data):
    result = 14695981039346656037
    for value in data:
        result = ((result ^ value) * 1099511628211) & 0xffffffffffffffff
    return result


def check(profile, route_path):
    assert profile['accepted'] and profile['phase'] == 'complete', 'Native collection did not complete'
    assert profile['missingFrames'] == 0 and profile['invalidFrames'] == 0, 'Invalid or missing native frames'
    assert profile['discardedMeasurementSamples'] == 0 and profile['captureContinuityBreaks'] == 0, 'Measurement was restarted or truncated'
    assert profile['settings']['requireStableMeasurement'] is False, 'Route spikes were subject to static stability filtering'
    assert profile['settings']['minimumMeasurementSeconds'] >= 60, 'Native owner did not require a full route'
    metadata = profile['metadata']
    assert metadata['play'] is True, 'Capture is not actual Editor Play'
    route = metadata['cameraRoute']
    assert route['configured'] and route['phase'] in ('measuring', 'complete'), 'Route was not applied during measurement'
    assert Path(route['source']).resolve() == route_path.resolve(), 'Different route was applied'
    assert route['sourceFnv1a64'] == fingerprint(route_path.read_bytes()), 'Applied route content differs'
    definition = json.loads(route_path.read_text(encoding='utf-8-sig'))
    duration = definition['keys'][-1]['seconds']
    assert math.isfinite(duration) and duration >= 60 and route['durationSeconds'] == duration, 'Route is shorter than 60 seconds'
    assert route['measurementSecondsApplied'] >= duration, 'Native camera did not traverse the complete route'
    result = cadence(profile['samples'])
    assert result['seconds'] >= duration, 'Presented measurement does not span the complete route'
    result['numericalToleranceFPS'] = 1e-10
    result['passed'] = result['meanFPS'] >= 60 - 1e-10 and result['worstFiveSecondFPS'] >= 60 - 1e-10
    result['scope'] = 'Successful native present enqueue cadence; not physical scanout timing'
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', type=Path, required=True)
    parser.add_argument('--route', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        result = check(json.loads(args.profile.read_text(encoding='utf-8-sig')), args.route)
    except Exception as error:
        result = dict(passed=False, error=str(error))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result))
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
