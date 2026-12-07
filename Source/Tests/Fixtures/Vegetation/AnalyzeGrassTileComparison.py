"""Compare accepted native grass Tile runs without substituting profiling for visual acceptance."""
import argparse
import json
import re
from pathlib import Path
from statistics import mean
import numpy as np
from PIL import Image, ImageDraw


def stats(values):
    a = np.asarray(values, dtype=np.float64)
    return {'samples': len(values), 'mean': float(a.mean()), 'p50': float(np.percentile(a, 50)),
            'p95': float(np.percentile(a, 95)), 'p99': float(np.percentile(a, 99)), 'max': float(a.max())}


def performance(directory):
    capture = json.loads((directory/'profile/profile_capture.json').read_text(encoding='utf-8-sig'))
    launch = json.loads((directory/'launch.json').read_text(encoding='utf-8-sig'))
    assert capture['accepted'] and not capture['invalidFrames'] and not capture['missingFrames']
    assert capture['presentQueueTiming']['comparable'] and launch['exit_code'] == 0
    samples = capture['samples']
    intervals = [(b['presentQueuedNs']-a['presentQueuedNs'])/1e6 for a, b in zip(samples, samples[1:])]
    series = json.loads((directory/'profile'/capture['frameScopesFile']).read_text(encoding='utf-8-sig'))
    runtime_log = (directory/'stdout.log').read_text(encoding='utf-8-sig', errors='replace')
    streaming = [{key: int(value) for key, value in re.findall(r'(\w+)=(\d+)', line)}
                 for line in re.findall(r'\[GrassTileStream\] ([^\r\n]+)', runtime_log)]
    scopes = {}
    for row in series['cpuScopes']:
        if 'Vegetation' in row['name']:
            scopes[row['track']+'/'+row['name']] = stats([v/1000 for v in row['inclusiveUs']])
    memory = None
    if (directory/'process_memory.jsonl').is_file():
        rows = [json.loads(line) for line in (directory/'process_memory.jsonl').read_text(encoding='utf-8').splitlines()]
        measured = [row for row in rows if samples[0]['presentQueuedNs'] <= row['perfCounterNs'] <= samples[-1]['presentQueuedNs']]
        memory = {'clockComparable': bool(measured), 'wholeRunPeakCommitBytes': max(row['peakCommitBytes'] for row in rows),
                  'wholeRunPeakWorkingSetBytes': max(row['peakWorkingSetBytes'] for row in rows)}
        if measured:
            memory.update(privateBytes=stats([row['privateBytes'] for row in measured]), workingSetBytes=stats([row['workingSetBytes'] for row in measured]))
    return {'accepted': True, 'rendering': capture['metadata']['rendering'], 'routeSha256': launch['route_sha256'], 'processMemory': memory,
            'streaming': streaming, 'loggedErrors': [line for line in runtime_log.splitlines() if '[ERROR]' in line],
            'binarySha256': launch['binary_sha256'], 'presentIntervalMs': stats(intervals),
            'renderedFPS': 1000/mean(intervals), 'cpuFrameMs': stats([s['cpuUs']/1000 for s in samples]),
            'gpuSpanMs': stats([s['gpuUs']/1000 for s in samples]), 'vegetationCPUms': scopes,
            'grassGPUms': {k: stats([v/1000 for v in values]) for k, values in series['gpuScopesUs'].items() if 'Grass' in k},
            'gpuScopeMs': {k: stats([v/1000 for v in values]) for k, values in series['gpuScopesUs'].items()},
            'routeMeasurement': {k: v for k, v in capture['metadata']['cameraRoute'].items() if k != 'giObservations'}}


def compare_performance(before, after):
    a, b = performance(before), performance(after)
    assert a['rendering'] == b['rendering'] and a['routeSha256'] == b['routeSha256']
    assert b['streaming'] and all(row['failures'] == 0 and row['lateTiles'] == 0 for row in b['streaming'])
    delta = {metric: {field: (b[metric][field]/a[metric][field]-1)*100 for field in ('mean', 'p50', 'p95', 'p99', 'max')}
             for metric in ('presentIntervalMs', 'cpuFrameMs', 'gpuSpanMs')}
    return {'baseline': a, 'candidate': b, 'deltaPercent': delta}


def summarize_runs(pairs):
    # 每次完整相同路线为一个样本，保留全部首轮和复跑，不以最快一次替代验收。
    result = {'pairs': len(pairs), 'metrics': {}}
    for metric in ('presentIntervalMs', 'cpuFrameMs', 'gpuSpanMs'):
        result['metrics'][metric] = {}
        for field in ('mean', 'p50', 'p95', 'p99', 'max'):
            summary = {}
            for side in ('baseline', 'candidate'):
                values = [pair[side][metric][field] for pair in pairs]
                summary[side] = {'runMean': mean(values), 'runMinimum': min(values), 'runMaximum': max(values)}
            summary['deltaOfRunMeansPercent'] = (summary['candidate']['runMean']/summary['baseline']['runMean']-1)*100
            summary['pairedDeltasPercent'] = [pair['deltaPercent'][metric][field] for pair in pairs]
            result['metrics'][metric][field] = summary
    return result


def visuals(before, after, output):
    baseline = json.loads((before/'run.json').read_text(encoding='utf-8'))
    candidate = json.loads((after/'run.json').read_text(encoding='utf-8'))
    assert baseline['guardsUnchanged'] and candidate['guardsUnchanged']
    assert baseline['guards'] == candidate['guards'] and baseline['fixtureSha256'] == candidate['fixtureSha256']
    frames = baseline['config']['captureFrames']
    report = []
    sheet = Image.new('RGB', (1440, 296*len(frames)), '#202020')
    draw = ImageDraw.Draw(sheet)
    for index, frame in enumerate(frames):
        a, b = (np.asarray(Image.open(path/(str(frame)+'.ppm')).convert('RGB')) for path in (before, after))
        assert a.shape == b.shape
        delta = np.abs(a.astype(np.int16)-b.astype(np.int16))
        maximum = delta.max(axis=2)
        row = {'frame': frame, 'width': a.shape[1], 'height': a.shape[0], 'mae8bit': float(delta.mean()),
               'rmse8bit': float(np.sqrt(np.mean(delta.astype(np.float64)**2))), 'maximum8bit': int(delta.max()),
               'exactPixelFraction': float((maximum == 0).mean()), 'pixelsOver8Fraction': float((maximum > 8).mean()),
               'pixelsOver32Fraction': float((maximum > 32).mean())}
        report.append(row)
        heat = np.zeros_like(a)
        heat[:, :, 0] = np.minimum(maximum*8, 255).astype(np.uint8)
        heat[:, :, 1] = np.minimum(maximum*2, 255).astype(np.uint8)
        Image.fromarray(heat).save(output/(str(frame)+'_difference.png'))
        for column, (pixels, label) in enumerate(((a, 'Baseline'), (b, 'Candidate'), (heat, 'Difference x8'))):
            preview = Image.fromarray(pixels);preview.thumbnail((480, 270))
            sheet.paste(preview, (column*480, index*296+26))
            draw.text((column*480+8, index*296+7), f'{label} / frame {frame}', fill='white')
    sheet.save(output/'visual_comparison.png')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--evidence', type=Path, required=True)
    args = parser.parse_args()
    root = args.evidence.resolve()
    report = {'date': '2026-11-26', 'scope': 'Native current-worktree A/B; identical authoring guards and project rendering',
              'performance': {}, 'performanceRepeats': {}, 'performanceAcrossRuns': {}, 'visuals': None}
    for name in ('Stationary', 'Movement', 'Play', 'StationaryLong'):
        if not (root/('Candidate'+name)/'profile/profile_capture.json').is_file():
            continue
        first = compare_performance(root/('Baseline'+name), root/('Candidate'+name))
        report['performance'][name] = first
        pairs = [first]
        repeat_names = sorted(path.name for path in root.glob('Candidate'+name+'Repeat*') if (path/'profile/profile_capture.json').is_file())
        for candidate_name in repeat_names:
            suffix = candidate_name.removeprefix('Candidate'+name)
            repeat = compare_performance(root/('Baseline'+name+suffix), root/candidate_name)
            assert repeat['baseline']['binarySha256'] == first['baseline']['binarySha256']
            assert repeat['candidate']['binarySha256'] == first['candidate']['binarySha256']
            report['performanceRepeats'][name+suffix] = repeat
            pairs.append(repeat)
        report['performanceAcrossRuns'][name] = summarize_runs(pairs)
    if (root/'CandidateVegetationVisual/run.json').is_file():
        report['visuals'] = visuals(root/'BaselineVegetationVisual', root/'CandidateVegetationVisual', root)
    if (root/'BaselineVegetationVisualRepeat/run.json').is_file():
        destination=root/'VisualSelfRepeat';destination.mkdir(exist_ok=True)
        report['baselineSelfRepeatVisuals'] = visuals(root/'BaselineVegetationVisual',root/'BaselineVegetationVisualRepeat',destination)
    (root/'comparison.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'performanceCases': list(report['performance']), 'visualCaptures': len(report['visuals'] or [])}))


if __name__ == '__main__':
    main()
