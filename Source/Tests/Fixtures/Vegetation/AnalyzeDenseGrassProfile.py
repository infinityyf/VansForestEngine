"""Analyze complete Release Editor windows against the dense-grass 55 FPS target."""
import argparse
import json
from pathlib import Path
import re

import numpy as np

from AnalyzeDemoHall2TileAudit import summarize, stats


def analyze(directory):
    result = summarize(directory)
    capture = json.loads((directory / 'profile/profile_capture.json').read_text(encoding='utf-8-sig'))
    scopes = json.loads((directory / 'profile' / capture['frameScopesFile']).read_text(encoding='utf-8-sig'))
    launch = json.loads((directory / 'launch.json').read_text(encoding='utf-8-sig'))
    assert launch['exit_code'] == 0
    times = np.asarray([s['presentQueuedNs'] for s in capture['samples']], dtype=np.int64)
    intervals = np.diff(times) / 1e6
    budget = 1000 / 55
    result['target55'] = dict(budgetMs=budget, meanPass=result['fps'] >= 55,
        p99Pass=float(np.percentile(intervals, 99)) <= budget,
        overBudgetPercent=float(np.mean(intervals > budget) * 100),
        worstFiveSecondPass=bool(result['worstFiveSecondFps'] is not None and result['worstFiveSecondFps'] >= 55))
    gpu = scopes['gpuScopesUs']
    grass_sim = np.asarray(gpu.get('GPU Compute Queue/Vegetation Grass Simulation', []), dtype=float)
    separate_tree_phase = any(s['name'] == 'Vegetation::TreeWindSimulation' for s in scopes['cpuScopes'])
    if not separate_tree_phase:
        # 旧 Update 把树风场包在 Grass Simulation 计时内；父子范围不能重复相加。
        grass_sim = grass_sim - np.asarray(gpu.get('GPU Compute Queue/Vegetation Tree Wind', []), dtype=float)
    result['grassSimulationExcludingTreeWindMs'] = stats(np.maximum(grass_sim, 0) / 1000)
    result['treeWindWasNestedInGrassSimulation'] = not separate_tree_phase
    log = (directory / 'stdout.log').read_text(encoding='utf-8-sig', errors='replace')
    result['loggedErrors'] = [line for line in log.splitlines() if '[ERROR]' in line or 'VUID-' in line]
    result['driverVramBudgetWarnings'] = [line for line in log.splitlines() if 'Exceeded VRAM budget' in line]
    measured_log = log.split('[Profiler] Warmup finished', 1)[-1].split('[Profiler] Final display captured', 1)[0]
    result['driverVramBudgetWarningsDuringMeasurement'] = [line for line in measured_log.splitlines()
        if 'Exceeded VRAM budget' in line]
    result['streaming'] = [dict((k, int(v)) for k, v in re.findall(r'(\w+)=(\d+)', row))
        for row in re.findall(r'\[GrassTileStream\] ([^\r\n]+)', log)]
    assert result['streaming'], 'Capture is missing its streaming diagnostics'
    result['streamingPass'] = all(r['failures'] == 0 and r['lateTiles'] == 0 for r in result['streaming'])
    result['poolRebuilds'] = {}
    for phase, text in [('wholeRun', log), ('measurement', log.split('[Profiler] Warmup finished', 1)[-1])]:
        rows = [dict((k, int(v)) for k, v in re.findall(r'(\w+)=(\d+)', row))
            for row in re.findall(r'\[GrassPool\] ([^\r\n]+)', text)]
        result['poolRebuilds'][phase] = dict(publications=len(rows),
            replaced=sum(r['replaced'] for r in rows),
            uploadInstances=sum(r.get('uploadInstances', 0) for r in rows))
    result['launch'] = launch
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', type=Path, action='append', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    report = {p.name: analyze(p) for p in args.capture}
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    for name, result in report.items():
        print(json.dumps(dict(capture=name, fps=result['fps'], p99Ms=result['presentIntervalMs']['p99'],
            worstFiveSecondFps=result['worstFiveSecondFps'], target55=result['target55'],
            poolRebuilds=result['poolRebuilds']), ensure_ascii=False))


if __name__ == '__main__':
    main()
