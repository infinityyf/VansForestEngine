"""Measure stationary-camera GI response to recorded in-memory light transforms.

Signal changes during motion are intentional, not a temporal-noise measurement.
The high-sample reference remains a measured, finite-window approximation.
"""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np

from AnalyzeClipmapDenoise import LUMA, load_region


def collect(root):
    run = json.loads((root / 'run.json').read_text(encoding='utf-8-sig'))
    region = run['config']['captureRegion']
    size = run['rendering']['renderWidth'], run['rendering']['renderHeight']
    captures = sorted(run['captures'], key=lambda row: row['frame'])
    events = run['config']['transformKeys']
    onset = min(row['frame'] for row in events)
    stop = max(row['frame'] for row in events)
    data, stable = [], None
    for row in captures:
        frame = row['frame']
        folder = root / str(frame)
        meta = json.loads((folder / 'capture.json').read_text(encoding='utf-8-sig'))
        read = lambda name: load_region(folder, meta, name, region, size)[0]
        position, normal, material = read('position'), read('normal'), read('material')
        if stable is None:
            initial = position.copy(), normal.copy(), material.copy()
            stable = (position[..., 3] > 0) & (position[..., 3] < run['baseLens']['farClip'] * .999)
        stable &= np.linalg.norm(position[..., :3] - initial[0][..., :3], axis=2) < .02
        stable &= (normal[..., :3] * initial[1][..., :3]).sum(2) > .95
        stable &= abs(material[..., 2] - initial[2][..., 2]) < .25
        assert np.allclose(row['position'], captures[0]['position'], atol=1e-6, rtol=0)
        assert np.allclose(row['rotation'], captures[0]['rotation'], atol=1e-6, rtol=0)
        history = np.fromfile(folder / 'historyParameters.bin', np.float32).reshape(-1, 4)
        data.append((frame, read('filtered')[..., :3] @ LUMA,
                     float((read('cacheBaseline') if 'cacheBaseline' in meta['images'] else read('cacheRadiance'))[..., :3].mean()),
                     float(history[1, 3]), float(history[2, 3])))
    stable[[0, -1], :] = False
    stable[:, [0, -1]] = False
    assert stable.mean() > .5
    frames = np.array([row[0] for row in data])
    means = np.array([row[1][stable].mean() for row in data], dtype=np.float64)
    before = frames < onset
    after = frames > stop + 128
    assert before.sum() >= 32 and after.sum() >= 32
    report = dict(source=str(root.resolve()), region=region, rendering=run['rendering'],
        scope='Measured response, not noise during intentionally varying lighting; no FPS claim',
        onset=int(onset), stop=int(stop), frames=frames.tolist(), stablePixels=int(stable.sum()),
        filteredMean=means.tolist(), baselineChannelMean=[row[2] for row in data],
        lightingScope=[row[3] for row in data], lightingWeight=[row[4] for row in data],
        initialMean=float(means[before].mean()), finalMean=float(means[after].mean()),
        measuredSignalRange=float(np.ptp(means[(frames >= onset) & (frames <= stop + 128)])),
        returnRelativeChange=float(means[after].mean() / means[before].mean() - 1),
        eventSHA256=hashlib.sha256(json.dumps(events, sort_keys=True).encode()).hexdigest())
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--reference', type=Path)
    args = parser.parse_args()
    report = collect(args.run)
    if args.reference:
        reference = json.loads(args.reference.read_text(encoding='utf-8'))
        assert report['eventSHA256'] == reference['eventSHA256']
        assert report['rendering'] == reference['rendering'] and report['region'] == reference['region']
        frames = np.array(report['frames'])
        values = dict(zip(frames.tolist(), np.array(report['filteredMean']) - report['initialMean']))
        truth = dict(zip(reference['frames'], np.array(reference['filteredMean']) - reference['initialMean']))
        results = []
        for lag in range(-32, 33):
            active = [int(frame) for frame in frames if report['onset'] <= frame <= report['stop'] + 96 and int(frame) - lag in truth]
            error = np.array([values[frame] - truth[frame - lag] for frame in active])
            results.append(dict(lagFrames=lag, rmse=float(np.sqrt(np.mean(error * error)))))
        report['referenceResponse'] = dict(scope='Initial means removed; positive lag means candidate responds later',
            reference=str(args.reference.resolve()), best=min(results, key=lambda row: row['rmse']),
            zeroLag=next(row for row in results if row['lagFrames'] == 0), lagSweep=results,
            referenceSignalRange=reference['measuredSignalRange'])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    summary = {key: report[key] for key in ('initialMean', 'finalMean', 'returnRelativeChange', 'measuredSignalRange')}
    if 'referenceResponse' in report:
        summary['referenceResponse'] = {key: report['referenceResponse'][key] for key in ('best', 'zeroLag')}
    print(json.dumps(summary))


if __name__ == '__main__':
    main()
