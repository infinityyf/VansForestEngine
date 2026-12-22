"""Compare full-resolution GI only on matching receiving surfaces; no quality/FPS acceptance."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np


def read_capture(path):
    metadata = json.loads(path.read_text(encoding='utf-8-sig'))
    images = {}
    for name in ('raw', 'position', 'normal', 'material'):
        description = metadata['images'][name]
        assert description['layers'] == 1, 'Expected one receiving image layer'
        data = np.fromfile(path.parent / (name + '.bin'), dtype=description['dtype'])
        images[name] = data.reshape(description['height'], description['width'], description['components']).astype(np.float32)
        assert np.isfinite(images[name]).all(), 'Nonfinite image: ' + name
    assert images['raw'].shape[:2] == images['position'].shape[:2], 'Comparison requires full-resolution Raw'
    return images


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', required=True, type=Path)
    parser.add_argument('--after', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    before, after = read_capture(args.before), read_capture(args.after)
    assert before['raw'].shape == after['raw'].shape, 'Receiving extents differ'
    p, q = before['position'], after['position']
    a, b = before['normal'][..., :3], after['normal'][..., :3]
    dot = np.sum(a * b, axis=-1) / np.maximum(np.linalg.norm(a, axis=-1) * np.linalg.norm(b, axis=-1), 1e-8)
    mask = ((p[..., 3] > 0) & (q[..., 3] > 0) & (np.linalg.norm(p[..., :3] - q[..., :3], axis=-1) < .003) &
            (dot > .98) & (np.rint(before['material'][..., 2]) == np.rint(after['material'][..., 2])))
    assert mask.any(), 'No matching receiving surfaces'
    rgb_before, rgb_after = before['raw'][mask, :3], after['raw'][mask, :3]
    coefficients = np.array([.2126, .7152, .0722], dtype=np.float32)
    l_before, l_after = rgb_before @ coefficients, rgb_after @ coefficients
    error = np.abs(l_after - l_before)
    report = dict(scope=__doc__, matchedPixels=int(mask.sum()), positionToleranceMeters=.003, normalDotMinimum=.98,
                  before=dict(path=str(args.before.resolve()), meanLuminance=float(l_before.mean()),
                              zeroPixels=int((l_before < 1e-5).sum())),
                  after=dict(path=str(args.after.resolve()), meanLuminance=float(l_after.mean()),
                             zeroPixels=int((l_after < 1e-5).sum())),
                  absoluteLuminanceError=dict(mean=float(error.mean()), p95=float(np.percentile(error, 95)),
                                              maximum=float(error.max())),
                  captureHashes={str(p.resolve()): hashlib.sha256(p.read_bytes()).hexdigest() for p in (args.before, args.after)})
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in report.items() if k != 'captureHashes'}))


if __name__ == '__main__':
    main()
