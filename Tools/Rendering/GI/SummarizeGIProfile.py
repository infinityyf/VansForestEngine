"""Summarize retired GI scopes from native Editor captures without adding nested costs.

Stage names and labels come from the production GI catalog. GPU timestamp ranges
can include dependencies; neither their sum nor a replay is native frame time.
"""
import argparse
import json
import math
from pathlib import Path
import re
import statistics


def distribution(values, scale=1.0):
    values = sorted(float(value) * scale for value in values)
    assert values and all(math.isfinite(value) for value in values)

    def percentile(fraction):
        index = fraction * (len(values) - 1)
        low = int(index)
        return values[low] + (values[min(low + 1, len(values) - 1)] - values[low]) * (index - low)

    return dict(frameCount=len(values), meanMs=statistics.fmean(values),
                p50Ms=percentile(.5), p95Ms=percentile(.95), maximumMs=values[-1])


def summarize(directory, catalog):
    profile = directory / 'profile'
    capture = json.loads((profile / 'profile_capture.json').read_text(encoding='utf-8-sig'))
    scopes = json.loads((profile / capture['frameScopesFile']).read_text(encoding='utf-8-sig'))
    assert scopes['units'] == 'microseconds'
    launch = json.loads((directory / 'launch.json').read_text(encoding='utf-8-sig'))
    assert launch['exit_code'] == 0, 'Native capture did not exit successfully'
    present = [sample['presentQueuedNs'] for sample in capture['samples']]
    intervals = [(b - a) / 1e6 for a, b in zip(present, present[1:])]
    result = dict(directory=str(directory), fps=1000 / statistics.fmean(intervals),
                  presentInterval=distribution(intervals), stages=[])
    result['captureHealth'] = {key: capture[key] for key in (
        'accepted', 'phase', 'sampleCount', 'observedFrames', 'invalidFrames',
        'missingFrames', 'captureContinuityBreaks', 'discardedMeasurementSamples')}
    for name, label, gpu in catalog:
        row = dict(scope=name, label=label.strip(), gpu=gpu, tracks=[])
        if gpu:
            for path, values in scopes['gpuScopesUs'].items():
                if path == name or path.endswith('/' + name):
                    row['tracks'].append(dict(path=path, inclusive=distribution(values, .001)))
        else:
            for source in scopes['cpuScopes']:
                if source['name'] == name:
                    row['tracks'].append(dict(track=source['track'], trackId=source['trackId'],
                        calls=sum(source['callsPerFrame']),
                        inclusive=distribution(source['inclusiveUs'], .001),
                        exclusive=distribution(source['exclusiveUs'], .001)))
        row['observed'] = bool(row['tracks'])
        result['stages'].append(row)
    # Preserve a representative calibrated timeline independently of window means.
    frames = sorted(profile.glob('profiler_frame_*.json'))
    if frames:
        frame = json.loads(frames[-1].read_text(encoding='utf-8-sig'))
        assert frame['gpuStatus'] == 'Complete' and not frame['overflow']
        assert frame['droppedGpuEvents'] == 0 and frame['droppedCpuEvents'] == 0
        gpu_events = [event for event in frame['events'] if event['category'] == 'GPU']
        origin = min((event['startUs'] for event in gpu_events), default=0)
        names = {name for name, _, gpu in catalog if gpu}
        events = [dict(name=event['name'], eventId=event['eventId'],
                       parentEventId=event['parentEventId'], trackId=event['trackId'],
                       startMs=(event['startUs'] - origin) / 1000,
                       endMs=(event['endUs'] - origin) / 1000)
                  for event in sorted(gpu_events, key=lambda item: item['startUs'])
                  if event['name'] in names]
        result['representativeFrame'] = dict(file=str(frames[-1]), frameIndex=frame['frameIndex'],
            gpuStatus=frame['gpuStatus'], gpuTimelineComparable=frame['gpuTimelineComparable'],
            events=events)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--capture', type=Path, action='append', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    header = args.engine / 'Source/EngineCore/RenderCore/GICore/VansGIFrameCost.h'
    catalog = [(name, label, gpu == 'true') for name, label, gpu in re.findall(
        r'\{"([^"]+)",\s*"([^"]+)",\s*(true|false)\}', header.read_text(encoding='utf-8-sig'))]
    assert catalog and len({name for name, _, _ in catalog}) == len(catalog)
    report = dict(scope='Full native windows; independent stage ranges, not additive frame cost',
        notes=['GPU ranges may include dependency waits and pipeline tails.',
               'Parent ranges include their children; queues can overlap.',
               'Absent rows are unobserved, not measured zero cost.',
               'The representative timeline is one frame, separate from window averages.'],
        captures={path.name: summarize(path, catalog) for path in args.capture})
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    for name, capture in report['captures'].items():
        print(json.dumps(dict(capture=name, fps=capture['fps'],
            observedStages=sum(stage['observed'] for stage in capture['stages'])), ensure_ascii=False))


if __name__ == '__main__':
    main()
