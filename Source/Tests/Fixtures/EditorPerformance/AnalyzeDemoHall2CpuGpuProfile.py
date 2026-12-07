"""Separate CPU wall scopes, GPU queue scopes, retained timelines and sampled CPU stacks."""
import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path

from bs4 import BeautifulSoup
import numpy as np


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def stats(values):
    a = np.asarray(values, dtype=float)
    return dict(samples=len(a), mean=float(a.mean()), p95=float(np.percentile(a, 95)),
                p99=float(np.percentile(a, 99)), maximum=float(a.max()))


def union_length(intervals):
    end, total = float('-inf'), 0.0
    for begin, finish in sorted(intervals):
        total += max(0.0, finish - max(begin, end))
        end = max(end, finish)
    return total


def capture(profile):
    c = read(profile / 'profile_capture.json')
    assert c['accepted'] and not c['invalidFrames'] and not c['missingFrames']
    series = read(profile / c['frameScopesFile'])
    assert series['frameIndices'] == [row['frameIndex'] for row in c['samples']]
    cpu = {row['track'] + '/' + row['name']: dict(
        inclusiveMs=stats(np.asarray(row['inclusiveUs']) / 1000),
        selfMs=stats(np.asarray(row['exclusiveUs']) / 1000),
        callsPerFrame=float(np.mean(row['callsPerFrame']))) for row in series['cpuScopes']}
    gpu = {name: stats(np.asarray(values) / 1000) for name, values in series['gpuScopesUs'].items()}
    # 独立 RT 范围；新 caster/World owner 成本一并计入，旧捕获缺少的范围按零处理。
    shadow_roots = {'Vulkan::RecordShadowMaps', 'Shadow::PrepareCascadeVisibility',
                    'Shadow::SelectCascadeCandidates', 'Shadow::PrepareFrame',
                    'Shadow::ResolveCandidates', 'Shadow::PreparePublishedResources',
                    'Shadow::PublishCasters', 'WorldShadow::PrepareFrame'}
    shadow_cpu = sum((np.asarray(row['inclusiveUs']) for row in series['cpuScopes']
                      if row['track'] == 'Render Thread' and row['name'] in shadow_roots)) / 1000
    t = read(profile / 'profiler_trace.json')
    cutoff = max(t['retainedStartNs'], t['lossMetadataBeforeNs'])
    frames = {f['frameIndex']: f for f in t['frames'] if f['frameStartNs'] > cutoff and
              f['gpuStatus'] == 'Complete' and f['cpuGpuTimelineCorrelated'] and not f['overflow'] and
              not f['droppedCpuEvents'] and not f['droppedGpuEvents']}
    # VansProfiler.h：GPU 本身是合法的 bit 1；仅排除 overflow/open/truncated。
    invalid_flags = (1 << 2) | (1 << 3) | (1 << 4)
    events = [e for e in t['events'] if e['logicalFrameIndex'] in frames and
              e['clockDomain'] == 'Host' and e['flags'] & invalid_flags == 0]
    tracks = {row['trackId']: row['name'] for row in t['tracks']}
    children, by_frame = defaultdict(list), defaultdict(list)
    for e in events:
        children[e['parentEventId']].append(e)
        by_frame[e['logicalFrameIndex']].append(e)
    cascade_gpu, cascade_cpu = defaultdict(list), defaultdict(list)
    for index, rows in by_frame.items():
        cs = sorted((e for e in rows if e['name'] == 'RenderRecord::CascadeShadow' and
                     tracks[e['trackId']] == 'Render Thread'), key=lambda e: e['startUs'])
        if len(cs) == 3:
            for ordinal, e in enumerate(cs, 1):
                cascade_cpu[str(ordinal)].append(e['durationUs'] / 1000)
        for e in rows:
            if e['name'].startswith('CSM.Cascade ') and tracks[e['trackId']] == 'GPU Graphics Queue':
                values = defaultdict(float)
                for child in children[e['eventId']]:
                    values[child['name']] += child['durationUs'] / 1000
                cascade_gpu[e['name']].append(dict(durationMs=e['durationUs'] / 1000,
                    directChildrenMs=dict(values)))
    # 保存保留尾段的逐帧同步观察，不将它伪装为完整 21 秒的覆盖。
    ordering = []
    for index, rows in by_frame.items():
        named = defaultdict(list)
        for e in rows:
            if tracks[e['trackId']].startswith('GPU '):
                named[e['name']].append(e)
        if not all(named[n] for n in ['GI Data', 'Cascade Shadow', 'Raw Opaque Lighting Pass']):
            continue
        gi_end = max(e['endUs'] for e in named['GI Data'])
        light_start = min(e['startUs'] for e in named['Raw Opaque Lighting Pass'])
        ordering.append(dict(frame=index, lightingStartMinusGiDataEndMs=(light_start - gi_end) / 1000,
            calibrationUncertaintyNs=frames[index]['gpuCalibrationMaxDeviationNs']))
    retained = dict(frameCount=len(frames), firstFrame=min(frames), lastFrame=max(frames),
        scope='Retained complete tail only; CPU per-cascade ordinal is not the full measurement window.',
        cpuCascadeMs={k: stats(v) for k, v in cascade_cpu.items()}, gpuCascades={})
    for name, rows in cascade_gpu.items():
        keys = sorted({key for row in rows for key in row['directChildrenMs']})
        retained['gpuCascades'][name] = dict(durationMs=stats([r['durationMs'] for r in rows]),
            directChildrenMs={key: stats([r['directChildrenMs'].get(key, 0) for r in rows]) for key in keys})
    retained['giToLightingOrder'] = ordering
    # 代表帧仅用于图示，不以单帧替换整段分布。
    median = np.median([(f['renderEndNs'] - f['renderStartNs']) / 1e6 for f in frames.values()])
    representative = min(frames, key=lambda i: abs((frames[i]['renderEndNs'] - frames[i]['renderStartNs']) / 1e6 - median))
    origin = frames[representative]['renderStartNs'] / 1000
    selected_cpu = {'Render::ExecuteFrame', 'Render::PrepareSubmission', 'Vulkan::RecordGITrace',
        'Vulkan::RecordShadowMaps', 'Vulkan::RecordGIProbeUpdate', 'Vulkan::RecordGIData',
        'Vulkan::SubmitRecordedGeometry', 'Vulkan::SubmitRecordedShadows'}
    timeline = []
    for e in by_frame[representative]:
        track = tracks[e['trackId']]
        if track == 'Render Thread' and e['name'] in selected_cpu or track.startswith('GPU ') and e['parentEventId'] == 0:
            timeline.append(dict(frame=representative, track=track, name=e['name'],
                beginMs=(e['startUs'] - origin) / 1000, endMs=(e['endUs'] - origin) / 1000,
                calibrationUncertaintyNs=frames[representative]['gpuCalibrationMaxDeviationNs']))
    return dict(directory=str(profile), sampleCount=c['sampleCount'],
        rendering=c['metadata']['rendering'], cpuScopes=cpu, gpuScopes=gpu,
        shadowCpuRootScopes=sorted(shadow_roots), shadowCpuNonoverlappingMs=stats(shadow_cpu), retainedTrace=retained,
        representativeTimeline=timeline,
        scope='CPU wall time includes scheduling/waits. GPU timestamps are elapsed scoped queue intervals; nested scopes overlap.')


def sampled_stacks(path):
    soup = BeautifulSoup(path.read_text(encoding='utf-8'), 'html.parser')
    result = {}
    for name in ['TblP', 'TblSI', 'TblSE']:
        table = soup.find(id=name).find_next('table')
        result[name] = [[cell.get_text(' ', strip=True) for cell in row.find_all('td', recursive=False)]
                        for row in table.find_all('tr') if row.find_all('td', recursive=False)]
    table = soup.find(id='TblSN').find_next('table')
    butterflies = {}
    for body in table.find_all('tbody', recursive=False):
        rows = [r for r in body.find_all('tr') if r.find_all('td', recursive=False)]
        if not rows:
            continue
        header = [c.get_text(' ', strip=True) for c in rows[0].find_all('td', recursive=False)]
        if not header or not any(key in header[0] for key in ['BuildPublishedShadowPacket',
                'GetGraphicsPipeline', 'MatchesVariant', 'PrepareShadowDrawSubmission', 'RecordCascadeShadowLayer']):
            continue
        butterflies[header[0]] = dict(header=header, rows=[dict(kind=r.get('class', []),
            values=[c.get_text(' ', strip=True) for c in r.find_all('td', recursive=False)]) for r in rows[1:]])
    result['butterflies'] = butterflies
    result['scope'] = 'Render TID only, Sampled Profile only, ETW-relative central 2-18 seconds. Counts are samples, not wall milliseconds.'
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', type=Path, action='append', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--stacks', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    report = {str(path): capture(path) for path in args.profile}
    (args.output / 'cpu_gpu_breakdown.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    for i, row in enumerate(report.values()):
        assert row['retainedTrace']['gpuCascades'] and row['retainedTrace']['giToLightingOrder']
        with (args.output / f'timeline_{i}.csv').open('w', newline='', encoding='utf-8') as stream:
            writer = csv.DictWriter(stream, fieldnames=list(row['representativeTimeline'][0]))
            writer.writeheader()
            writer.writerows(row['representativeTimeline'])
    if args.stacks:
        (args.output / 'sampled_cpu_stacks.json').write_text(json.dumps(sampled_stacks(args.stacks), indent=2) + '\n', encoding='utf-8')
    print(json.dumps({str(path): dict(sampleCount=row['sampleCount'], shadowCpuMs=row['shadowCpuNonoverlappingMs']['mean'],
          retainedFrames=row['retainedTrace']['frameCount']) for path, row in zip(args.profile, report.values())}))


if __name__ == '__main__':
    main()
