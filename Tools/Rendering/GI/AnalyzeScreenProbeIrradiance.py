"""Screen diffuse preintegration on an existing native directional-cache readback.

This is offline angular-error analysis, not a new runtime/fixture test, final
image comparison, or quality acceptance. Every anchor is evaluated independently
at normals read from its actual 16x16 receiving neighborhood, and their opposites.
"""
import argparse
import hashlib
import json
from pathlib import Path
import numpy as np


def oct_decode(uv):
    f = uv * 2 - 1
    n = np.stack((f[..., 0], 1 - np.abs(f).sum(axis=-1), f[..., 1]), axis=-1)
    folded = (1 - np.abs(f[..., ::-1])) * np.where(f >= 0, 1, -1)
    n[..., (0, 2)] = np.where((n[..., 1] < 0)[..., None], folded, f)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)


def oct_encode(n):
    n = n / np.maximum(np.abs(n).sum(axis=-1, keepdims=True), 1e-12)
    f = n[..., (0, 2)]
    return np.where((n[..., 1] < 0)[..., None],
                    (1 - np.abs(f[..., ::-1])) * np.where(f >= 0, 1, -1), f) * .5 + .5


def integrate(directions, area, radiance, normals, mode='exact'):
    dot = np.einsum('aqk,ark->aqr', normals, directions, optimize=False)
    if mode == 'exact':
        kernel = np.maximum(dot, 0)
    elif mode == 'sh3':
        # Three-band spherical-harmonic approximation of max(dot, 0).
        kernel = 3 / 32 + .5 * dot + 15 / 32 * dot * dot
    else:
        raise ValueError(mode)
    weights = kernel * area[:, None, :]
    numerator = np.einsum('aqr,arc->aqc', weights, radiance, optimize=False)
    return numerator / np.maximum(weights.sum(axis=-1, keepdims=True), 1e-8)


def fold_texel(x, y, size):
    outside_x = (x < 0) | (x >= size)
    x = np.where(x < 0, -x - 1, np.where(x >= size, 2 * size - 1 - x, x))
    y = np.where(outside_x, size - 1 - y, y)
    outside_y = (y < 0) | (y >= size)
    y = np.where(y < 0, -y - 1, np.where(y >= size, 2 * size - 1 - y, y))
    x = np.where(outside_y, size - 1 - x, x)
    assert ((x >= 0) & (x < size) & (y >= 0) & (y < size)).all()
    return x, y


def interpolate(table, normals, size):
    coordinate = oct_encode(normals) * size - .5
    base = np.floor(coordinate).astype(np.int32)
    fraction = coordinate - base
    result = np.zeros(normals.shape, dtype=np.float64)
    anchors = np.arange(normals.shape[0])[:, None]
    for y in range(2):
        for x in range(2):
            ix, iy = fold_texel(base[..., 0] + x, base[..., 1] + y, size)
            w = (fraction[..., 0] if x else 1 - fraction[..., 0]) * (fraction[..., 1] if y else 1 - fraction[..., 1])
            result += table[anchors, iy * size + ix] * w[..., None]
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    metadata = json.loads(args.capture.read_text(encoding='utf-8-sig'))
    root = args.capture.parent

    def load(name):
        d = metadata['images'][name]
        return np.fromfile(root / (name + '.bin'), dtype=d['dtype']).reshape(d['layers'], d['height'], d['width'], d['components'])

    leaf = load('partitionLeaves')[:31, ..., 0].transpose(1, 2, 0)
    values = load('partitionRadiance')[:31].transpose(1, 2, 0, 3).astype(np.float64)
    height, width = leaf.shape[:2]
    valid = np.all(leaf != 0xffffffff, axis=-1)
    packed = leaf[valid]
    radiance = values[valid, :, :3]
    resolution = np.where((packed & 127) < 16, 4, 8)
    index = (packed & 127) - np.where(resolution == 4, 0, 16)
    uv = (np.stack((index % resolution, index // resolution), axis=-1) +
          (np.stack(((packed >> 7) & 1023, (packed >> 17) & 1023), axis=-1) + .5) / 1024) / resolution[..., None]
    y = uv[..., 1] * 2 - 1
    phi = uv[..., 0] * 2 * np.pi
    radius = np.sqrt(np.maximum(1 - y * y, 0))
    directions = np.stack((radius * np.cos(phi), y, radius * np.sin(phi)), axis=-1)
    area = 4 * np.pi / (resolution * resolution)
    assert np.allclose(area.sum(axis=-1), 4 * np.pi)

    normal = load('normal')[0, ..., :3].astype(np.float64)
    queries = []
    for dy in (2, 6, 10, 14):
        for dx in (2, 6, 10, 14):
            xx = np.minimum(np.arange(width) * 16 + dx, normal.shape[1] - 1)
            yy = np.minimum(np.arange(height) * 16 + dy, normal.shape[0] - 1)
            n = normal[yy[:, None], xx[None, :]][valid]
            n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)
            queries.append(n)
    normals = np.stack(queries, axis=1)
    normals = np.concatenate((normals, -normals), axis=1)
    query_valid = np.linalg.norm(normals, axis=-1) > .5
    exact = integrate(directions, area, radiance, normals)
    candidates = {'sh3': integrate(directions, area, radiance, normals, 'sh3')}
    for size in (5, 8, 12, 16):
        uv_grid = np.stack(np.meshgrid((np.arange(size) + .5) / size, (np.arange(size) + .5) / size), axis=-1).reshape(-1, 2)
        grid = np.broadcast_to(oct_decode(uv_grid)[None], (len(packed), size * size, 3))
        table = integrate(directions, area, radiance, grid)
        candidates['octa' + str(size)] = interpolate(table, normals, size)
    coefficients = np.array([.2126, .7152, .0722])
    report = dict(scope=__doc__, anchors=len(packed), normalQueries=int(query_valid.sum()),
                  rejectedZeroNormals=int((~query_valid).sum()),
                  source=str(args.capture.resolve()), captureSha256=hashlib.sha256(args.capture.read_bytes()).hexdigest(), candidates={})
    for name, value in candidates.items():
        assert np.isfinite(value).all()
        error = np.abs((np.maximum(value, 0) - exact) @ coefficients)[query_valid]
        report['candidates'][name] = dict(meanAbsoluteLuminanceError=float(error.mean()),
            p95=float(np.percentile(error, 95)), maximum=float(error.max()),
            negativeRGBComponents=int((value[query_valid] < 0).sum()))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report))


if __name__ == '__main__':
    main()
