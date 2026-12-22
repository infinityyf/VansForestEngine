"""Compare DDGI at fixed world points, independently of screen reconstruction.

Requires captures from --gi-receiver-motion-editor with captureProbeAtlases=true.
Supports the static regular indoor region only and fails on other layouts. The
query defaults to an upward normal; callers may supply a fixed wall normal.
It excludes receiver RT corrections, screen-measured bias limits and volume fading.
Use equal-frame static/moving runs to separate camera effects from convergence.
"""
import argparse
import json
from pathlib import Path

import numpy as np


def load(path):
    meta = json.loads((path/'capture.json').read_text(encoding='utf-8'))
    layout = np.fromfile(path/'probeLayout.bin', np.uint32).reshape(-1, 4)
    if layout[0, 0] & 1 or (layout[3, 3] and layout[int(layout[3, 3]), 3]):
        raise ValueError('Fixed regular indoor layout required')
    states = np.fromfile(path/'probeState.bin', np.dtype([
        ('next', '<f4', 4), ('actual', '<f4', 4), ('metadata', '<u4', 4)]))
    images = {}
    for key in ['probeIrradiance', 'probeVisibility']:
        info = meta['images'][key]
        images[key] = np.fromfile(path/(key+'.bin'), info['dtype']).reshape(
            info['height'], info['width'], info['components']).astype(np.float64)
    return meta, states, images


def octahedral(direction):
    n = direction/np.maximum(np.sum(np.abs(direction), -1, keepdims=True), 1e-20)
    xz = n[..., [0, 2]]
    folded = (1-np.abs(xz[..., ::-1]))*np.where(xz >= 0, 1, -1)
    return np.where((n[..., 1] < 0)[..., None], folded, xz)*.5+.5


def sample(atlas, probe, direction, tile_size):
    columns = atlas.shape[1]//tile_size
    uv = octahedral(direction)*(tile_size-2)+1
    xy = np.stack((probe % columns, probe//columns), -1)*tile_size+uv-.5
    base = np.floor(xy).astype(np.int64)
    fraction = xy-base
    value = np.zeros((*probe.shape, atlas.shape[-1]), np.float64)
    for y in range(2):
        for x in range(2):
            weight = (fraction[..., 0] if x else 1-fraction[..., 0]) * (
                fraction[..., 1] if y else 1-fraction[..., 1])
            value += atlas[base[..., 1]+y, base[..., 0]+x]*weight[..., None]
    return value


def query(capture, points, normal=(0, 1, 0)):
    meta, states, images = capture
    region = meta['giRegion']
    minimum, size, counts = (np.array(region[k]) for k in ['minimum', 'size', 'counts'])
    spacing = size/counts
    normal = np.broadcast_to(np.asarray(normal, dtype=np.float64), points.shape)
    normal = normal/np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-20)
    position = np.clip(points+normal*region['normalBias'],
                       minimum+spacing*.5, minimum+size-spacing*.5)
    coordinate = (position-minimum)/spacing-.5
    base = np.floor(coordinate).astype(np.int64)
    fraction = coordinate-base
    total = np.zeros((len(points), 3), np.float64)
    support = np.zeros(len(points), np.float64)
    for i in range(8):
        corner = np.array([i & 1, (i >> 1) & 1, i >> 2])
        tap = np.clip(base+corner, 0, counts-1)
        probe = (tap[:, 2]*counts[1]+tap[:, 1])*counts[0]+tap[:, 0]
        state = states[probe]
        delta = position-(minimum+(tap+.5)*spacing+state['actual'][:, :3])
        distance = np.linalg.norm(delta, axis=-1)
        direction = delta/np.maximum(distance[:, None], 1e-20)
        direction[distance == 0] = -normal[distance == 0]
        moments = sample(images['probeVisibility'], probe, direction, 16)
        variance = np.maximum(moments[:, 1]-moments[:, 0]**2,
                              np.maximum(moments[:, 1], moments[:, 0]**2)*1e-6)
        d = np.maximum(distance-moments[:, 0], 0)
        probability = variance/np.maximum(variance+d*d, 1e-30)
        visibility = np.where(d > 0, probability**2, 1)
        facing = np.clip(-np.sum(direction*normal, axis=-1)*.5+.5, 0, 1)
        spatial = np.prod(np.where(corner, fraction, 1-fraction), axis=-1)
        weight = facing*facing*visibility
        weight = np.maximum(weight, 1e-6)*(weight > 0)
        weight *= np.minimum(1, weight*weight*25)
        weight *= spatial
        weight *= (state['metadata'][:, 0] == 1) & (state['next'][:, 3] > 0)
        radiance = sample(images['probeIrradiance'], probe, normal, 8)[:, :3]
        total += np.maximum(radiance, 0)*weight[:, None]
        support += weight
    value = total/np.maximum(support[:, None], 1e-30)/np.pi
    if not np.isfinite(value).all():
        raise ValueError('Nonfinite fixed-world DDGI result')
    return value, support


def compare(first, second, bounds, grid_size):
    if grid_size < 2 or grid_size > 128:
        raise ValueError('grid-size must be 2..128')
    lo, hi = np.array(bounds[:3]), np.array(bounds[3:])
    if np.any(lo > hi):
        raise ValueError('Reversed sample bounds')
    axes = [np.linspace(a, b, grid_size if b > a else 1) for a, b in zip(lo, hi)]
    points = np.stack(np.meshgrid(*axes, indexing='ij'), -1).reshape(-1, 3)
    a, b = load(first), load(second)
    if a[0]['giRegion'] != b[0]['giRegion']:
        raise ValueError('Compared region identities/bounds differ')
    va, sa = query(a, points)
    vb, sb = query(b, points)
    la, lb = va@[.2126, .7152, .0722], vb@[.2126, .7152, .0722]
    delta = la-lb
    return dict(firstFrame=a[0]['frame'], secondFrame=b[0]['frame'], samples=len(points),
                bounds=bounds, firstMean=float(la.mean()), secondMean=float(lb.mean()),
                firstUnsupported=int((sa == 0).sum()), secondUnsupported=int((sb == 0).sum()),
                bright=int(((delta > .01) & (la > lb*1.5)).sum()),
                dark=int(((delta < -.01) & (la < lb*.5)).sum()),
                absoluteDeltaPercentiles=np.percentile(np.abs(delta), [50, 90, 99, 100]).tolist())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('first', type=Path)
    parser.add_argument('second', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--sample-bounds', type=float, nargs=6, required=True)
    parser.add_argument('--grid-size', type=int, default=32)
    args = parser.parse_args()
    result = compare(args.first, args.second, args.sample_bounds, args.grid_size)
    args.output.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result))
