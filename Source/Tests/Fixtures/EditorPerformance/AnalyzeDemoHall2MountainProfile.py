"""Join native main-frame timing to gameplay telemetry and summarize mountain movement."""
import argparse
import csv
import json
import math
from pathlib import Path
from statistics import mean, median


def percentile(values, fraction):
    values = sorted(values)
    position = (len(values)-1)*fraction
    low = int(position)
    return values[low] + (values[min(low+1, len(values)-1)]-values[low])*(position-low)


def stats(values):
    return {'mean': mean(values), 'median': median(values), 'p95': percentile(values, .95),
            'p99': percentile(values, .99), 'maximum': max(values)} if values else None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--phases', nargs='+', default=['idle_before', 'walk', 'jog', 'idle_after'],
        help='Explicit diagnostic phase names; default preserves the normal movement phases')
    parser.add_argument('--phase-trim-seconds', type=float, default=0,
        help='Optional game-time margin removed from both observed phase edges; default0 retains all samples')
    args = parser.parse_args()
    if not math.isfinite(args.phase_trim_seconds) or args.phase_trim_seconds < 0:
        parser.error('phase-trim-seconds must be finite and nonnegative')
    directory = args.directory
    capture = json.loads((directory/'profile_capture.json').read_text(encoding='utf-8-sig'))
    series = json.loads((directory/capture['frameScopesFile']).read_text(encoding='utf-8-sig'))
    telemetry = list(csv.DictReader((directory/'fixture_telemetry.csv').open(encoding='utf-8-sig')))
    samples = capture['samples']
    count = len(samples)
    assert [s['frameIndex'] for s in samples] == series['frameIndices']
    # Timer::Update 与 Main Begin 使用同一单调时钟；原点不同，以序列拟合并报告误差。
    starts = [s['observedSeconds']-s['cpuUs']/1e6 for s in samples]
    times = [float(row['game_time_seconds']) for row in telemetry]
    candidates = []
    for offset in range(len(telemetry)-count+1):
        residuals = [start-times[index+offset] for index, start in enumerate(starts)]
        origin = median(residuals)
        errors = [abs(value-origin)*1000 for value in residuals]
        candidates.append({'telemetry_start_index': offset, 'origin_seconds': origin,
            'residual_p95_ms': percentile(errors, .95),
            'residual_rmse_ms': math.sqrt(mean(v*v for v in errors)),
            'residual_median_ms': median(errors), 'residual_max_ms': max(errors)})
    assert candidates, 'Not enough telemetry rows for sequence registration'
    candidates.sort(key=lambda value: value['residual_p95_ms'])
    alignment = candidates[0]
    offset = alignment['telemetry_start_index']
    registered = telemetry[offset:offset+count]
    report = {'capture_accepted': capture['accepted'], 'sample_count': count,
        'missing_frames': capture['missingFrames'], 'invalid_frames': capture['invalidFrames'],
        'restarts': capture['restarts'], 'metadata': capture.get('metadata'),
        'alignment': {'method': 'Main start host time versus accumulated gameplay Timer time; common monotonic clock, fitted constant origin',
            'best': alignment, 'next_best': candidates[1:5],
            'native_first_frame': samples[0]['frameIndex'],
            'fixture_first_capture_frame': int(registered[0]['capture_frame']),
            'fixture_last_capture_frame': int(registered[-1]['capture_frame'])},
        'phase_scope': 'All contiguous registered phase samples, including reversals/spikes; inclusive scopes overlap, worker totals are not frame time',
        'phases': {}}
    if args.phase_trim_seconds:
        report['phase_scope'] = 'Registered phase interiors after explicit game-time edge trimming; internal W/S reversals/spikes retained; inclusive scopes and concurrent tracks overlap'
        report['phase_trim_seconds'] = args.phase_trim_seconds
    assert alignment['residual_p95_ms'] < 2, 'Phase sequence alignment is too uncertain'
    for phase in args.phases:
        indices = [index for index, row in enumerate(registered) if row['phase'] == phase]
        if not indices:
            continue
        untrimmed_count = len(indices)
        trim_bounds = None
        if args.phase_trim_seconds:
            phase_times = [float(row['game_time_seconds']) for row in telemetry if row['phase'] == phase]
            lower = min(phase_times) + args.phase_trim_seconds
            upper = max(phase_times) - args.phase_trim_seconds
            indices = [i for i in indices if lower <= float(registered[i]['game_time_seconds']) <= upper]
            trim_bounds = [lower, upper]
            assert len(indices) > 1, f'Phase {phase} has too few samples after edge trimming'
        first, last = registered[indices[0]], registered[indices[-1]]
        points = [[float(row[key]) for key in ('x', 'y', 'z')] for row in [registered[i] for i in indices]]
        intervals = [(samples[b]['presentQueuedNs']-samples[a]['presentQueuedNs'])/1e6
            for a, b in zip(indices, indices[1:]) if b == a+1]
        cpu_scopes = []
        for scope in series['cpuScopes']:
            row = {key: scope[key] for key in ('track', 'trackId', 'name', 'category', 'wait')}
            for field in ('inclusiveUs', 'exclusiveUs', 'callsPerFrame'):
                row[field] = stats([scope[field][index] for index in indices])
            cpu_scopes.append(row)
        cpu_scopes.sort(key=lambda row: row['inclusiveUs']['mean'], reverse=True)
        gpu_scopes = {name: stats([values[i] for i in indices]) for name, values in series['gpuScopesUs'].items()}
        gpu_scopes = dict(sorted(gpu_scopes.items(), key=lambda entry: entry[1]['mean'], reverse=True))
        report['phases'][phase] = {'frames': len(indices),
            'first_native_frame': samples[indices[0]]['frameIndex'],
            'last_native_frame': samples[indices[-1]]['frameIndex'],
            'fixture_capture_frames': [int(first['capture_frame']), int(last['capture_frame'])],
            'present_ms': stats(intervals), 'present_fps': 1000/mean(intervals),
            'main_ms': stats([samples[i]['cpuUs']/1000 for i in indices]),
            'gpu_span_ms': stats([samples[i]['gpuUs']/1000 for i in indices]),
            'grounded_fraction': mean(registered[i]['grounded'] == 'true' for i in indices),
            'position_first': points[0], 'position_last': points[-1],
            'position_range': [[min(p[axis] for p in points), max(p[axis] for p in points)] for axis in range(3)],
            'distance_3d_m': sum(math.dist(a, b) for a, b in zip(points, points[1:])),
            'distance_horizontal_m': sum(math.hypot(b[0]-a[0], b[2]-a[2]) for a, b in zip(points, points[1:])),
            'cpu_scopes': cpu_scopes, 'gpu_scopes_us': gpu_scopes}
        if args.phase_trim_seconds:
            report['phases'][phase]['phase_trim'] = {
                'seconds_per_edge': args.phase_trim_seconds, 'untrimmed_registered_frames': untrimmed_count,
                'excluded_registered_frames': untrimmed_count-len(indices),
                'game_time_bounds_seconds': trim_bounds,
                'scope': 'Bounds use all recorded telemetry for this phase; only aligned native samples inside them are summarized; original capture files unchanged'}
        if 'route_elapsed_seconds' in first:
            report['phases'][phase]['route_time'] = {
                'elapsed_first_seconds': float(first['route_elapsed_seconds']),
                'elapsed_last_seconds': float(last['route_elapsed_seconds']),
                'phase_elapsed_first_seconds': float(first['phase_elapsed_seconds']),
                'phase_elapsed_last_seconds': float(last['phase_elapsed_seconds']),
                'requested_phase_seconds': float(first['phase_duration_seconds']) if first['phase_duration_seconds'] else None,
                'input_direction_counts': {value: sum(registered[i]['input_direction'] == value for i in indices)
                    for value in sorted({registered[i]['input_direction'] for i in indices})}}
        if 'pistol_phase' in first:
            report['phases'][phase]['aim_input_observation'] = {
                'scope': 'Read-only production controller state at the telemetry callback; input changes may precede observed state by one frame',
                'h_consumed': all(registered[i]['h_consumed'] == 'true' for i in indices),
                'equipped_fraction': mean(registered[i]['equipped'] == 'true' for i in indices),
                'rmb_requested_fraction': mean(registered[i]['rmb_requested'] == 'true' for i in indices),
                'aim_held_fraction': mean(registered[i]['aim_held'] == 'true' for i in indices),
                'holding_fraction': mean(registered[i]['holding'] == 'true' for i in indices),
                'aiming_phase_fraction': mean(registered[i]['pistol_phase'] == 'Aiming' for i in indices),
                'pistol_phase_counts': {value: sum(registered[i]['pistol_phase'] == value for i in indices)
                    for value in sorted({registered[i]['pistol_phase'] for i in indices})},
                'actor_yaw_range': [min(float(registered[i]['actor_yaw']) for i in indices),
                    max(float(registered[i]['actor_yaw']) for i in indices)],
                'control_yaw_range': [min(float(registered[i]['control_yaw']) for i in indices),
                    max(float(registered[i]['control_yaw']) for i in indices)]}
    (directory/'mountain_analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'alignment': report['alignment'], 'phases': {
        name: {key: value[key] for key in ('frames', 'present_fps', 'present_ms', 'main_ms',
            'gpu_span_ms', 'grounded_fraction', 'distance_horizontal_m', 'position_range')}
        for name, value in report['phases'].items()}}, indent=2))


if __name__ == '__main__':
    main()
