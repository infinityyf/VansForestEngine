"""Measure consecutive native GI captures, including selective region readbacks.

Capture waits are diagnostic: this report does not measure continuous FPS.
Spatial peaks and temporal variation are descriptive, not ground-truth error.
"""
import argparse
import hashlib
import gzip
import json
from pathlib import Path

import numpy as np

LUMA = np.array([.2126, .7152, .0722], dtype=np.float32)


def load_region(folder, metadata, name, region, render_size):
    info = metadata['images'][name]
    p = folder / (name + '.bin')
    if p.exists():
        data = np.fromfile(p, dtype=info['dtype'])
    else:
        with gzip.open(str(p) + '.gz', 'rb') as compressed:
            data = np.frombuffer(compressed.read(), dtype=info['dtype'])
    assert data.nbytes == info['bytes'], f'Truncated image: {p}'
    data = data.reshape(info['layers'], info['height'], info['width'], info['components'])
    source = info.get('sourceRegion', dict(width=info['width'], height=info['height'], x=0, y=0))
    x, y, width, height = region
    rw, rh = render_size
    x0, y0 = x * source['width'] // rw, y * source['height'] // rh
    x1 = ((x + width) * source['width'] + rw - 1) // rw
    y1 = ((y + height) * source['height'] + rh - 1) // rh
    x0 -= source['x']; x1 -= source['x']; y0 -= source['y']; y1 -= source['y']
    assert 0 <= x0 < x1 <= info['width'] and 0 <= y0 < y1 <= info['height'], p
    data = data[:, y0:y1, x0:x1].astype(np.float32)
    assert np.isfinite(data).all(), f'Nonfinite image: {p}'
    return data


def box_mean(a, radius=8):
    p = np.pad(a, ((radius, radius), (radius, radius)), mode='reflect')
    s = np.pad(p, ((1, 0), (1, 0))).cumsum(0, dtype=np.float64).cumsum(1)
    k = 2 * radius + 1
    return (s[k:, k:] - s[:-k, k:] - s[k:, :-k] + s[:-k, :-k]) / (k * k)


def metrics(values, stable):
    samples = values[:, stable]
    mean = samples.mean(0)
    temporal_std = samples.std(0)
    baseline = np.median(values, axis=0)
    temporal_spikes = values > baseline * 2 + .02
    spatial_peaks = np.stack([a > box_mean(a) * 2 + .02 for a in values])
    duration = np.zeros(stable.shape, dtype=np.int32)
    maximum_duration = duration.copy()
    for mask in spatial_peaks:
        duration = np.where(mask & stable, duration + 1, 0)
        maximum_duration = np.maximum(maximum_duration, duration)
    return dict(mean=float(mean.mean()), meanTemporalStd=float(temporal_std.mean()),
                p95TemporalStd=float(np.percentile(temporal_std, 95)),
                p999=float(np.percentile(samples, 99.9)), maximum=float(samples.max()),
                temporalSpikeSamples=int(temporal_spikes[:, stable].sum()),
                spatialPeakSamples=int(spatial_peaks[:, stable].sum()),
                maximumSpatialPeakLifetimeFrames=int(maximum_duration[stable].max()),
                meanSpatialHighPassStd=float(np.mean([(a - box_mean(a))[stable].std() for a in values])))


def reduced_surface_mask(stable, region, source_size, render_size, shape):
    # 区域起点可能在半分辨率格子中间；不能直接用 stable[::2,::2]。
    x, y, _, _ = region
    sw, sh = source_size
    rw, rh = render_size
    gx = np.arange(shape[1]) + x * sw // rw
    gy = np.arange(shape[0]) + y * sh // rh
    bx = np.floor(gx * rw / sw).astype(int) - x
    by = np.floor(gy * rh / sh).astype(int) - y
    ex = np.ceil((gx + 1) * rw / sw).astype(int) - x
    ey = np.ceil((gy + 1) * rh / sh).astype(int) - y
    result = np.ones(shape, dtype=bool)
    for dy in range(int(np.ceil(rh / sh)) + 1):
        for dx in range(int(np.ceil(rw / sw)) + 1):
            xx, yy = bx + dx, by + dy
            active = (yy < ey)[:, None] & (xx < ex)[None, :]
            inside = (yy >= 0)[:, None] & (yy < stable.shape[0])[:, None] & \
                (xx >= 0)[None, :] & (xx < stable.shape[1])[None, :]
            value = stable[np.clip(yy, 0, stable.shape[0]-1)[:, None], np.clip(xx, 0, stable.shape[1]-1)[None, :]]
            result &= ~active | (inside & value)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--first-frame', type=int, required=True)
    parser.add_argument('--count', type=int, default=64)
    parser.add_argument('--baseline', type=Path)
    parser.add_argument('--reference', type=Path,
                        help='High-sample stationary report; its finite-window mean is a measured reference')
    args = parser.parse_args()
    assert args.count >= 2
    run = json.loads((args.run / 'run.json').read_text(encoding='utf-8-sig'))
    config = run['config']
    rendering = run['rendering']
    render_size = rendering['renderWidth'], rendering['renderHeight']
    region = config.get('captureRegion', [0, 0, *render_size])
    captures = {row['frame']: row for row in run['captures']}
    frames = list(range(args.first_frame, args.first_frame + args.count))
    first = captures[frames[0]]
    first_meta = json.loads((args.run / str(frames[0]) / 'capture.json').read_text(encoding='utf-8-sig'))
    raw_source = first_meta['images']['raw'].get('sourceRegion', first_meta['images']['raw'])
    series = {name: [] for name in ('raw', 'temporal', 'filtered')}
    known, confidence, response, age, history = [], [], [], [], []
    direction_state = []
    stable = None
    for frame in frames:
        row = captures[frame]
        for key in ('position', 'rotation'):
            assert np.allclose(row[key], first[key], atol=1e-6, rtol=0), 'Selected interval is not stationary'
        folder = args.run / str(frame)
        metadata = json.loads((folder / 'capture.json').read_text(encoding='utf-8-sig'))
        read = lambda name: load_region(folder, metadata, name, region, render_size)
        position, normal, material = read('position')[0], read('normal')[0], read('material')[0]
        if stable is None:
            initial_position, initial_normal, initial_material = position.copy(), normal.copy(), material.copy()
            stable = np.ones(position.shape[:2], dtype=bool)
        stable &= (position[..., 3] > 0) & (position[..., 3] < run['baseLens']['farClip'] * .999)
        stable &= np.linalg.norm(position[..., :3] - initial_position[..., :3], axis=2) < .02
        stable &= (normal[..., :3] * initial_normal[..., :3]).sum(2) > .95
        stable &= np.abs(material[..., 2] - initial_material[..., 2]) < .25
        for name in series:
            series[name].append(read(name)[0, ..., :3] @ LUMA)
        temporal = read('temporal')[0]
        alpha = temporal[..., 3]
        packed = np.maximum(-alpha - 1, 0)
        age.append(float(np.median(np.where(alpha > 0, np.rint(alpha * 255),
                             np.where(alpha <= -1, np.floor(packed / 8) + 1, 0)))))
        if 'clipmapDirections' in metadata['images']:
            state = read('clipmapDirections')
            target = 'previousClipmapDirections' if 'previousClipmapDirections' in metadata['images'] else 'clipmapFilteredDirections'
            assert metadata['images']['clipmapDirections']['nativeImage'] != metadata['images'][target]['nativeImage']
            assert len(state) in (18, 20, 32)
            if len(state) != 32:
                codes = state[16:].transpose(0, 3, 1, 2)
                if len(state) == 18:
                    pairs = codes.astype(np.float16).view(np.uint16).astype(np.int32) - 1024
                    codes = np.stack((pairs % 85, pairs // 85), axis=2)
                codes = codes.reshape(state[:16, ..., 0].shape)
                assert ((codes >= 0) & (codes <= 84) & (codes == np.floor(codes))).all()
                observations, elapsed = np.divmod(codes, 17)
            else:
                observations, elapsed = state[16:, ..., 1], state[16:, ..., 2]
            valid = (observations >= 1) & (observations <= 4) & (elapsed >= 0) & (elapsed <= 16)
            assert (state[:16] >= 0).all() and (state[:16, ..., 3] <= 1).all()
            known.append(float(valid.mean()))
            direction_state.append(dict(frame=frame, knownFraction=float(valid.mean()),
                meanObservations=float(observations[valid].mean()) if valid.any() else 0,
                meanAge=float(elapsed[valid].mean()) if valid.any() else 0,
                maximumAge=float(elapsed[valid].max()) if valid.any() else 0))
            confidence.append(float(read('clipmapFilteredDirections')[:16, ..., 3].mean()))
            signal = read('cacheBaseline')[0, ..., 3]
        else:
            # 只用于读取已归档的旧算法证据；引擎不保留旧资源或双读接口。
            guide = read('clipmapGuide')
            previous = read('previousClipmapGuide')
            assert metadata['images']['clipmapGuide']['nativeImage'] != metadata['images']['previousClipmapGuide']['nativeImage']
            assert guide.shape == previous.shape
            known.append(float((guide >= 0).mean()))
            signal = read('cacheRadiance')[0, ..., 3]
            p = np.maximum(np.rint(-signal).astype(np.int32) - 1, 0)
            confidence.append(float(np.where(signal < 0, (p & 63) / 63, np.clip(signal - 1, 0, 1)).mean()))
        response.append(float((signal < 0).mean()))
        parameters = np.fromfile(folder / 'historyParameters.bin', dtype=np.float32).reshape(-1, 4)
        assert len(parameters) in (4, 5), 'Unexpected history parameter payload'
        item = dict(frame=frame, valid=float(parameters[1, 0]), scope=float(parameters[1, 3]),
                            weight=float(parameters[2, 3]), minimum=parameters[2, :3].tolist(),
                            maximum=parameters[3, :3].tolist(), phase=float(parameters[3, 3]))
        if len(parameters) == 5:
            item['minimumTemporalWeight'] = float(parameters[4, 0])
        history.append(item)
    stable[[0, -1], :] = False
    stable[:, [0, -1]] = False
    assert stable.sum() > stable.size * .5, 'Too few stable surface pixels'
    series = {name: np.stack(values) for name, values in series.items()}
    raw_mask = reduced_surface_mask(stable, region, (raw_source['width'], raw_source['height']),
                                    render_size, series['raw'].shape[1:])
    report = dict(scope='Stationary region, diagnostic waits; no FPS or reference-error acceptance',
                  source=str(args.run.resolve()), frames=frames, region=region, rendering=rendering,
                  stablePixels=int(stable.sum()), stableFraction=float(stable.mean()),
                  metrics={name: metrics(values, raw_mask if name == 'raw' else stable) for name, values in series.items()},
                  guideKnownFraction=known, cacheScreenConfidence=confidence, cacheResponseFraction=response,
                  temporalMedianAge=age, history=history,
                  captureMetadataSHA256={str(f): hashlib.sha256((args.run / str(f) / 'capture.json').read_bytes()).hexdigest() for f in frames})
    if direction_state:
        report['directionState'] = direction_state
        report['retiredClipmapWork'] = run.get('clipmapWork', [])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    arrays_path = args.output.with_suffix('.npz')
    np.savez_compressed(arrays_path, stable=stable, position=initial_position, normal=initial_normal,
                        material=initial_material, **series)
    report['arrays'] = str(arrays_path.resolve())
    if args.baseline:
        base = json.loads(args.baseline.read_text(encoding='utf-8-sig'))
        old = np.load(base['arrays'])
        common = stable & old['stable']
        common &= np.linalg.norm(initial_position[..., :3] - old['position'][..., :3], axis=2) < .02
        common &= (initial_normal[..., :3] * old['normal'][..., :3]).sum(2) > .95
        common &= np.abs(initial_material[..., 2] - old['material'][..., 2]) < .25
        assert common.sum() > common.size * .5
        before, after = metrics(old['filtered'], common), metrics(series['filtered'], common)
        report['comparison'] = dict(commonPixels=int(common.sum()), before=before, after=after,
            meanRelativeChange=after['mean'] / before['mean'] - 1,
            temporalStdRatio=after['meanTemporalStd'] / before['meanTemporalStd'])
    if args.reference:
        reference_report = json.loads(args.reference.read_text(encoding='utf-8'))
        assert reference_report['region'] == region and reference_report['rendering'] == rendering
        reference = np.load(args.reference.with_suffix('.npz'))
        common = stable & reference['stable']
        common &= np.linalg.norm(initial_position[..., :3] - reference['position'][..., :3], axis=2) < .02
        common &= (initial_normal[..., :3] * reference['normal'][..., :3]).sum(2) > .95
        common &= np.abs(initial_material[..., 2] - reference['material'][..., 2]) < .25
        assert common.sum() > common.size * .5, 'Reference surface mismatch'
        truth = reference['filtered'].mean(0)
        error = series['filtered'][:, common] - truth[common]
        mean_error = series['filtered'].mean(0)[common] - truth[common]
        report['referenceError'] = dict(
            scope='Error to measured high-sample finite-window mean; reference retains sampling error',
            report=str(args.reference.resolve()), commonPixels=int(common.sum()),
            meanBias=float(error.mean()), relativeMeanBias=float(error.mean() / truth[common].mean()),
            rmse=float(np.sqrt(np.mean(error ** 2))),
            meanImageRMSE=float(np.sqrt(np.mean(mean_error ** 2))),
            p95AbsoluteError=float(np.percentile(np.abs(error), 95)),
            referenceMeanTemporalStd=float(reference['filtered'][:, common].std(0).mean()),
            referenceReportSHA256=hashlib.sha256(args.reference.read_bytes()).hexdigest())
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: report[k] for k in ('stablePixels', 'metrics', 'comparison', 'referenceError') if k in report}))


if __name__ == '__main__':
    main()
