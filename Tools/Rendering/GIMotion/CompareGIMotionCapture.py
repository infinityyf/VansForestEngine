"""Compare GI at the same world surface, including a stable-surface ROI.

Usage: python CompareGIMotionCapture.py <moving-frame> <settled-frame> <output.json>
Requires the captures and analysis_masks.npz produced by AnalyzeGIMotionCapture.
Projection is checked against the current capture before evaluating a reference.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from AnalyzeGIMotionCapture import image, norm, sample_grid


def geometry(position, shading):
    padded = np.pad(position, ((1, 1), (1, 1), (0, 0)), mode='edge')
    def derivative(negative, positive):
        a, b = position[..., :3]-negative[..., :3], positive[..., :3]-position[..., :3]
        la, lb = np.sum(a*a, -1), np.sum(b*b, -1)
        va, vb = (negative[..., 3] > 0) & (la > 1e-20), (positive[..., 3] > 0) & (lb > 1e-20)
        return np.where((va & (~vb | (la < lb)))[..., None], a, np.where(vb[..., None], b, 0))
    dx = derivative(padded[1:-1, :-2], padded[1:-1, 2:])
    dy = derivative(padded[:-2, 1:-1], padded[2:, 1:-1])
    cr = np.cross(norm(dx), norm(dy))
    n = norm(cr)
    n *= np.where(np.sum(n*shading, -1) < 0, -1, 1)[..., None]
    n = np.where((np.sum(cr*cr, -1) > 1e-6)[..., None], n, shading)
    return n, np.maximum(np.linalg.norm(dx, axis=-1), np.linalg.norm(dy, axis=-1))


def project(position, capture):
    camera = np.fromfile(capture/'camera.bin', np.float32)
    # 绝对世界坐标在近距离投影中会相消；CPU 比较用双精度，避免额外的 float32 乘加误差。
    vp = camera[160//4:224//4].reshape(4, 4).T.astype(np.float64)
    clip = position[..., :3] @ vp[:, :3].T + vp[:, 3]
    denominator = np.where(np.abs(clip[..., 3:4]) > 1e-8, clip[..., 3:4], 1.0)
    uv = clip[..., :2] / denominator * [.5, -.5] + .5
    metadata = json.loads((capture/'capture.json').read_text(encoding='utf-8'))
    h, w = (metadata['images']['position'][key] for key in ['height', 'width'])
    return uv * [w, h] - .5, clip[..., 3] > 0


def largest_component(mask):
    h, w = mask.shape
    pending = set(np.flatnonzero(mask).tolist())
    largest = 0
    while pending:
        stack = [pending.pop()]
        count = 0
        while stack:
            i = stack.pop()
            count += 1
            y, x = divmod(i, w)
            for j in (i-1 if x else -1, i+1 if x+1 < w else -1,
                      i-w if y else -1, i+w if y+1 < h else -1):
                if j in pending:
                    pending.remove(j)
                    stack.append(j)
        largest = max(largest, count)
    return largest


def compare(current, reference, bounds=None, *, regions=None):
    current, reference = Path(current), Path(reference)
    cm = json.loads((current/'capture.json').read_text(encoding='utf-8'))
    rm = json.loads((reference/'capture.json').read_text(encoding='utf-8'))
    assert cm['images']['position'] == rm['images']['position'] or all(
        cm['images']['position'][k] == rm['images']['position'][k] for k in ['width', 'height', 'dtype', 'components'])
    p = image(current, cm, 'position')
    surface = image(current, cm, 'surface')
    shading = norm(image(current, cm, 'normal')[..., :3])
    n, footprint = geometry(p, shading)
    h, w = p.shape[:2]
    yy, xx = np.indices((h, w))
    visible = surface[..., 3] >= 65536
    own_pixel, _ = project(p, current)
    self_error = np.linalg.norm(own_pixel - np.stack((xx, yy), -1), axis=-1)
    assert np.median(self_error[visible]) < .05, 'Projection/viewport convention mismatch'
    rs = image(reference, rm, 'surface')
    reference_normal = norm(image(reference, rm, 'normal')[..., :3])
    stable = np.load(current/'analysis_masks.npz')['stable']
    result = dict(currentFrame=cm['frame'], referenceFrame=rm['frame'], bounds=bounds,
                  projectionSelfErrorMedianPixels=float(np.median(self_error[visible])), fields={})
    for key in ['raw', 'temporal', 'filtered']:
        # Raw 的四相位代表点必须各自重投影；不能复制成 2x2 块后按同一表面比较。
        cy, cx, _, _ = sample_grid(current, cm, key)
        ry, rx, step, offset = sample_grid(reference, rm, key)
        position, normal = p[cy, cx], n[cy, cx]
        values = image(reference, rm, key)[..., :3]
        rh, rw = values.shape[:2]
        pixel, front = project(position, reference)
        pixel = (pixel-offset)/step
        base = np.floor(pixel).astype(np.int32)
        fraction = pixel-base
        aligned = np.zeros(position.shape[:2]+(3,), np.float32)
        support = np.zeros(position.shape[:2], np.float32)
        tolerance = np.maximum(.005+position[..., 3]*.002, np.max(np.abs(position[..., :3]), -1)*2e-6)
        for oy in range(2):
            for ox in range(2):
                tx, ty = base[..., 0]+ox, base[..., 1]+oy
                inside = front & (tx >= 0) & (tx < rw) & (ty >= 0) & (ty < rh)
                tx, ty = np.clip(tx, 0, rw-1), np.clip(ty, 0, rh-1)
                sx, sy = rx[ty, tx], ry[ty, tx]
                old = rs[sy, sx]
                delta = old[..., :3]-position[..., :3]
                match = inside & visible[cy, cx] & (old[..., 3] >= 65536)
                match &= (old[..., 3].astype(np.uint32) >> 16) == (surface[cy, cx, 3].astype(np.uint32) >> 16)
                match &= np.sum(reference_normal[sy, sx]*shading[cy, cx], -1) >= .82
                match &= np.abs(np.sum(delta*normal, -1)) < tolerance
                match &= np.linalg.norm(delta, axis=-1) < np.maximum(footprint[cy, cx]*2.5, tolerance*4)
                weight = (fraction[..., 0] if ox else 1-fraction[..., 0]) * (fraction[..., 1] if oy else 1-fraction[..., 1]) * match
                support += weight
                aligned += values[ty, tx] * weight[..., None]
        valid = (support > .2) & stable[cy, cx]
        if bounds is not None:
            lo, hi = np.array(bounds[:3]), np.array(bounds[3:])
            valid &= np.all((position[..., :3] >= lo) & (position[..., :3] <= hi), -1)
        current_luma = image(current, cm, key)[..., :3] @ [.2126, .7152, .0722]
        reference_luma = (aligned/np.maximum(support[..., None], 1e-20)) @ [.2126, .7152, .0722]
        delta = current_luma-reference_luma
        bright = valid & (current_luma > reference_luma*1.5) & (delta > .01)
        dark = valid & (current_luma < reference_luma*.5) & (delta < -.01)
        def stats(mask):
            return dict(pixels=int(mask.sum()), bright=int((bright & mask).sum()), dark=int((dark & mask).sum()),
                        largestBrightComponent=largest_component(bright & mask),
                        largestDarkComponent=largest_component(dark & mask),
                        absoluteDeltaPercentiles=np.percentile(np.abs(delta[mask]), [50, 90, 99]).tolist() if mask.any() else [])
        result['fields'][key] = dict(extent=[current_luma.shape[1],current_luma.shape[0]],
                                    stable=stats(valid), stableHorizontal=stats(valid & (normal[..., 1] > .98)))
        if regions:
            result['fields'][key]['regions'] = {}
            for name, region_bounds in regions.items():
                lo, hi = np.asarray(region_bounds[:3]), np.asarray(region_bounds[3:])
                if np.any(lo > hi):
                    raise ValueError('Reversed world region bounds')
                mask = valid & np.all((position[..., :3] >= lo) & (position[..., :3] <= hi), -1)
                result['fields'][key]['regions'][name] = stats(mask)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('current', type=Path)
    parser.add_argument('reference', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--world-bounds', type=float, nargs=6)
    args = parser.parse_args()
    result = compare(args.current, args.reference, args.world_bounds)
    args.output.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result), flush=True)
