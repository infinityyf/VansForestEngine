"""Offline Jensen-bounded screen-probe preintegration on an existing readback.

No engine, GPU, scene mutation, or performance acceptance. The direct 31-leaf
oracle is independent of the normal-domain vertex interpolation. FP32 here
models vertex storage and a declared arithmetic allowance, not a GPU compiler.
"""
import os

for _variable in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS', 'MKL_NUM_THREADS',
                  'NUMEXPR_NUM_THREADS', 'VECLIB_MAXIMUM_THREADS'):
    os.environ[_variable] = '1'

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np


def oct_raw(uv):
    f = np.asarray(uv) * 2 - 1
    q = np.stack((f[..., 0], 1 - np.abs(f).sum(axis=-1), f[..., 1]), axis=-1)
    folded = (1 - np.abs(f[..., ::-1])) * np.where(f >= 0, 1., -1.)
    q[..., (0, 2)] = np.where((q[..., 1] < 0)[..., None], folded, f)
    return q


def oct_encode(n):
    n = n / np.maximum(np.abs(n).sum(axis=-1, keepdims=True), 1e-30)
    f = n[..., (0, 2)]
    f = np.where((n[..., 1] < 0)[..., None],
                 (1 - np.abs(f[..., ::-1])) * np.where(f >= 0, 1., -1.), f)
    return f * .5 + .5


def normalize(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-30)


def smoothstep(lo, hi, x):
    t = np.clip((x - lo) / (hi - lo), 0, 1)
    return t * t * (3 - 2 * t)


def triangulation(resolution):
    """Select a diagonal whose triangles never cross an octahedral affine facet."""
    grid = np.stack(np.meshgrid(np.arange(resolution + 1) / resolution,
                               np.arange(resolution + 1) / resolution), axis=-1)
    vertices = oct_raw(grid).reshape(-1, 3)
    # Corner order: 00, 10, 01, 11. Each diagonal has two counter-clockwise triangles.
    patterns = np.array([[[0, 1, 3], [0, 3, 2]], [[0, 1, 2], [1, 3, 2]]])
    diagonals = np.zeros((resolution, resolution), dtype=np.int32)
    triangles = np.empty((resolution, resolution, 2, 3), dtype=np.int32)
    maximum_affine_error = 0.
    barycentric_probes = np.array([[1 / 3] * 3, [.5, .5, 0], [.5, 0, .5],
                                  [0, .5, .5], [.17, .31, .52]])
    for y in range(resolution):
        for x in range(resolution):
            ids = np.array([y * (resolution + 1) + x, y * (resolution + 1) + x + 1,
                            (y + 1) * (resolution + 1) + x,
                            (y + 1) * (resolution + 1) + x + 1])
            uv = grid.reshape(-1, 2)[ids]
            errors = []
            for pattern in patterns:
                error = 0.
                for triangle in pattern:
                    sampled_uv = barycentric_probes @ uv[triangle]
                    expected_q = barycentric_probes @ vertices[ids[triangle]]
                    error = max(error, float(np.max(np.abs(oct_raw(sampled_uv) - expected_q))))
                errors.append(error)
            choice = int(np.argmin(errors))
            if errors[choice] > 2e-14:
                raise AssertionError(('Triangle crosses octahedral affine facet', resolution, x, y, errors))
            diagonals[y, x] = choice
            triangles[y, x] = ids[patterns[choice]]
            maximum_affine_error = max(maximum_affine_error, errors[choice])
    return vertices, diagonals, triangles, maximum_affine_error


def locate_triangles(normals, resolution, diagonals, triangles):
    coordinate = np.clip(oct_encode(normals), 0, 1) * resolution
    cell = np.minimum(np.floor(coordinate).astype(np.int32), resolution - 1)
    f = coordinate - cell
    x, y = f[:, 0], f[:, 1]
    slash = diagonals[cell[:, 1], cell[:, 0]] != 0
    second = np.where(slash, x + y > 1, y > x).astype(np.int32)
    back_weights = np.where((second == 0)[:, None],
                            np.stack((1 - x, x - y, y), axis=-1),
                            np.stack((1 - y, x, y - x), axis=-1))
    slash_weights = np.where((second == 0)[:, None],
                             np.stack((1 - x - y, x, y), axis=-1),
                             np.stack((1 - y, x + y - 1, 1 - x), axis=-1))
    weights = np.where(slash[:, None], slash_weights, back_weights)
    if np.min(weights) < -2e-14 or np.max(np.abs(weights.sum(axis=-1) - 1)) > 2e-14:
        raise AssertionError('Invalid barycentric weights')
    return triangles[cell[:, 1], cell[:, 0], second], weights


def derivative(center, negative, positive, normal, negative_normal, positive_normal):
    a, b = center[:, :3] - negative[:, :3], positive[:, :3] - center[:, :3]
    la, lb = (a * a).sum(axis=-1), (b * b).sum(axis=-1)
    na, nb = (negative_normal * negative_normal).sum(axis=-1), (positive_normal * positive_normal).sum(axis=-1)
    va, vb = (negative[:, 3] > 0) & (la > 1e-20), (positive[:, 3] > 0) & (lb > 1e-20)
    same_a = va & (na > 1e-6) & ((normal * negative_normal).sum(axis=-1) / np.sqrt(np.maximum(na, 1e-30)) >= .82)
    same_b = vb & (nb > 1e-6) & ((normal * positive_normal).sum(axis=-1) / np.sqrt(np.maximum(nb, 1e-30)) >= .82)
    any_same = same_a | same_b
    va, vb = np.where(any_same, same_a, va), np.where(any_same, same_b, vb)
    return np.where((va & (~vb | (la < lb)))[:, None], a, np.where(vb[:, None], b, 0))


def load_capture(path):
    metadata = json.loads(path.read_text(encoding='utf-8-sig'))
    arrays = {}
    for name in ('partitionLeaves', 'partitionRadiance', 'cacheSurface', 'position', 'normal', 'material'):
        d = metadata['images'][name]
        arrays[name] = np.memmap(path.parent / (name + '.bin'), mode='r', dtype=d['dtype'],
                                shape=(d['layers'], d['height'], d['width'], d['components']))
    if arrays['partitionLeaves'].shape[0] != 32:
        raise ValueError('This offline reader expects the current 32-layer compact representation')
    leaf = np.asarray(arrays['partitionLeaves'][:31, ..., 0]).transpose(1, 2, 0).reshape(-1, 31)
    radiance = np.asarray(arrays['partitionRadiance'][:31]).transpose(1, 2, 0, 3).reshape(-1, 31, 4).astype(np.float64)
    resolution = np.where((leaf & 127) < 16, 4, 8)
    index = (leaf & 127) - np.where(resolution == 4, 0, 16)
    uv = (np.stack((index % resolution, index // resolution), axis=-1) +
          (np.stack(((leaf >> 7) & 1023, (leaf >> 17) & 1023), axis=-1) + .5) / 1024) / resolution[..., None]
    y = uv[..., 1] * 2 - 1
    phi = uv[..., 0] * 2 * np.pi
    radius = np.sqrt(np.maximum(1 - y * y, 0))
    directions = np.stack((radius * np.cos(phi), y, radius * np.sin(phi)), axis=-1)
    area = 4 * np.pi / (resolution * resolution)
    alpha = radiance[..., 3]
    packed_signal = np.rint(-alpha).astype(np.int64) - 1
    confidence = np.where(alpha >= 0, np.clip(alpha - 1, 0, 1), (packed_signal & 63) / 63)
    response = np.where(alpha >= 0, 0, (packed_signal >> 6) / 15)
    unknown = np.abs(alpha) < .5
    fields = np.concatenate((radiance[..., :3], confidence[..., None], response[..., None], unknown[..., None]), axis=-1)
    return metadata, arrays, leaf, directions, area, fields


def build_queries(arrays, leaf, step, offset, tree_id):
    positions, normals, materials = arrays['position'][0], arrays['normal'][0], arrays['material'][0]
    h, w = positions.shape[:2]
    yy, xx = np.meshgrid(np.arange(offset, h, step), np.arange(offset, w, step), indexing='ij')
    yy, xx = yy.ravel(), xx.ravel()
    p = positions[yy, xx].astype(np.float64)
    raw_n = normals[yy, xx].astype(np.float64)
    valid = (p[:, 3] > 0) & (np.linalg.norm(raw_n[:, :3], axis=-1) > .5)
    yy, xx, p, raw_n = yy[valid], xx[valid], p[valid], raw_n[valid]
    n = normalize(raw_n[:, :3])
    xa, xb, ya, yb = np.maximum(xx - 1, 0), np.minimum(xx + 1, w - 1), np.maximum(yy - 1, 0), np.minimum(yy + 1, h - 1)
    dx = derivative(p, positions[yy, xa].astype(np.float64), positions[yy, xb].astype(np.float64), n,
                    normals[yy, xa, :3].astype(np.float64), normals[yy, xb, :3].astype(np.float64))
    dy = derivative(p, positions[ya, xx].astype(np.float64), positions[yb, xx].astype(np.float64), n,
                    normals[ya, xx, :3].astype(np.float64), normals[yb, xx, :3].astype(np.float64))
    geom = np.cross(normalize(dx), normalize(dy))
    regular = ((dx * dx).sum(axis=-1) > 1e-20) & ((dy * dy).sum(axis=-1) > 1e-20) & ((geom * geom).sum(axis=-1) > 1e-6)
    geom = normalize(geom)
    geom = np.where(((geom * n).sum(axis=-1) < 0)[:, None], -geom, geom)
    geom = np.where(regular[:, None], geom, n)
    cache_h, cache_w = arrays['cacheSurface'].shape[1:3]
    base = np.floor((np.stack((xx, yy), axis=-1) - 8) / 16).astype(np.int32)
    fraction = (np.stack((xx, yy), axis=-1) - 8) / 16 - base
    coordinate = base[:, None, :] + np.array([[0, 0], [1, 0], [0, 1], [1, 1]])[None]
    coordinate[..., 0] = np.clip(coordinate[..., 0], 0, cache_w - 1)
    coordinate[..., 1] = np.clip(coordinate[..., 1], 0, cache_h - 1)
    anchors = coordinate[..., 1] * cache_w + coordinate[..., 0]
    anchor_x, anchor_y = np.minimum(coordinate[..., 0] * 16 + 8, w - 1), np.minimum(coordinate[..., 1] * 16 + 8, h - 1)
    cp = positions[anchor_y, anchor_x].astype(np.float64)
    cs = arrays['cacheSurface'][0, coordinate[..., 1], coordinate[..., 0]].astype(np.float64)
    delta = cp[..., :3] - p[:, None, :3]
    tolerance = np.maximum(.005 + p[:, 3] * .002, np.abs(p[:, :3]).max(axis=-1) * 2e-6)
    plane_a = 1 - smoothstep(tolerance[:, None] * .25, tolerance[:, None], np.abs((delta * geom[:, None]).sum(axis=-1)))
    plane_b = 1 - smoothstep(tolerance[:, None] * .25, tolerance[:, None], np.abs((delta * cs[..., :3]).sum(axis=-1)))
    match = smoothstep(.85, .98, (geom[:, None] * cs[..., :3]).sum(axis=-1)) * np.minimum(plane_a, plane_b)
    anchor_valid = (cp[..., 3] > 0) & (leaf[anchors, 0] != np.uint32(0xffffffff))
    match *= anchor_valid
    taps = np.array([[0, 0], [1, 0], [0, 1], [1, 1]])
    blend = np.where(taps[None] != 0, fraction[:, None], 1 - fraction[:, None]).prod(axis=-1)
    weights = match * blend
    support = weights.sum(axis=-1)
    supported = support > .2
    initial_valid = len(p)
    anchors, weights, n = anchors[supported], weights[supported], n[supported]
    weights /= support[supported, None]
    material = np.rint(materials[yy[supported], xx[supported], 2])
    transmission = np.where(material == tree_id, np.clip(raw_n[supported, 3], 0, 1) * .7, 0)
    ids = np.broadcast_to(np.arange(len(n))[:, None], anchors.shape)
    positive = weights > 0
    qa, qp, qw = anchors[positive], ids[positive], weights[positive]
    qn = np.broadcast_to(n[:, None], anchors.shape + (3,))[positive]
    back_mask = transmission[qp] > 0
    count_front = len(qa)
    qa, qp, qw, qn = np.concatenate((qa, qa[back_mask])), np.concatenate((qp, qp[back_mask])), np.concatenate((qw, qw[back_mask])), np.concatenate((qn, -qn[back_mask]))
    back = np.r_[np.zeros(count_front, dtype=bool), np.ones(back_mask.sum(), dtype=bool)]
    order = np.argsort(qa, kind='stable')
    return dict(anchor=qa[order], pixel=qp[order], weight=qw[order], normal=qn[order], back=back[order],
                transmission=transmission, pixelCount=len(n), initiallyValidPixels=initial_valid,
                unsupportedPixels=int((~supported).sum()))


def summarize(values):
    return dict(mean=float(np.mean(values)), p95=float(np.percentile(values, 95)), maximum=float(np.max(values))) if len(values) else None


def evaluate(resolution, directions, area, fields, queries, block_size, thresholds):
    vertices, diagonals, triangles, affine_error = triangulation(resolution)
    qnormals = queries['normal']
    triangle_ids, barycentric = locate_triangles(qnormals, resolution, diagonals, triangles)
    q = oct_raw(oct_encode(qnormals))
    reconstructed_q = (vertices[triangle_ids] * barycentric[..., None]).sum(axis=1)
    facet_error = float(np.max(np.abs(reconstructed_q - q)))
    if facet_error > 5e-14:
        raise AssertionError(('Query affine-facet identity failed', resolution, facet_error))
    count = len(q)
    approx, reference, bounds = np.zeros((count, 5)), np.zeros((count, 5)), np.zeros((count, 5))
    unknown_lo, unknown_hi, unknown_reference = np.zeros(count), np.zeros(count), np.zeros(count)
    unique = np.unique(queries['anchor'])
    delta_min, delta_min_quantized, delta_max = 0., 0., 0.
    strict_negative_count = math_bound_violations = practical_violations = unknown_violations = 0
    # Declared FP32 operation allowance, separate from the exact Jensen proof.
    unit_roundoff = np.finfo(np.float32).eps / 2
    gamma = 128 * unit_roundoff / (1 - 128 * unit_roundoff)
    for first in range(0, len(unique), block_size):
        selected = unique[first:first + block_size]
        begin, end = np.searchsorted(queries['anchor'], selected[0]), np.searchsorted(queries['anchor'], selected[-1], side='right')
        local_anchor = np.searchsorted(selected, queries['anchor'][begin:end])
        d, a, f = directions[selected], area[selected], fields[selected]
        vertex_weights = np.maximum(np.einsum('vk,ark->avr', vertices, d, optimize=False), 0) * a[:, None]
        vertex_mass = vertex_weights.sum(axis=-1)
        vertex_numerator = np.einsum('avr,arc->avc', vertex_weights, f, optimize=False)
        vertex_fields = np.concatenate((vertex_numerator, vertex_mass[..., None]), axis=-1)
        ids, b = triangle_ids[begin:end], barycentric[begin:end]
        linear = (vertex_fields[local_anchor[:, None], ids] * b[..., None]).sum(axis=1)
        quantized = (vertex_fields.astype(np.float32).astype(np.float64)[local_anchor[:, None], ids] * b[..., None]).sum(axis=1)
        # Independent direct angular oracle: does not reuse triangle raw values.
        direct_weights = np.maximum(np.einsum('qk,qrk->qr', qnormals[begin:end], d[local_anchor], optimize=False), 0) * a[local_anchor]
        direct_mass = direct_weights.sum(axis=-1)
        direct_num = np.einsum('qr,qrc->qc', direct_weights, f[local_anchor], optimize=False)
        length = np.linalg.norm(q[begin:end], axis=-1)
        mass_exact_q = direct_mass * length
        delta = linear[:, 6] - mass_exact_q
        delta_quantized = quantized[:, 6] - mass_exact_q
        delta_min, delta_min_quantized = min(delta_min, float(delta.min())), min(delta_min_quantized, float(delta_quantized.min()))
        delta_max = max(delta_max, float(delta.max()))
        strict_tolerance = 2e-13 * np.maximum(a[local_anchor].sum(axis=-1), 1)
        strict_negative_count += int((delta < -strict_tolerance).sum())
        minimum, maximum = f.min(axis=1)[local_anchor], f.max(axis=1)[local_anchor]
        ideal_value = linear[:, :5] / linear[:, 6, None]
        expected = direct_num[:, :5] / direct_mass[:, None]
        mathematical_bound = np.maximum(delta, 0)[:, None] / mass_exact_q[:, None] * np.maximum(
            np.abs(ideal_value - minimum[:, :5]), np.abs(maximum[:, :5] - ideal_value))
        math_bound_violations += int(np.any(np.abs(ideal_value - expected) > mathematical_bound + 2e-11, axis=-1).sum())
        value = quantized[:, :5] / quantized[:, 6, None]
        mass_roundoff = gamma * a[local_anchor].sum(axis=-1)
        num_roundoff = gamma * (np.abs(f) * a[..., None]).sum(axis=1)[local_anchor]
        delta_guard = np.maximum(delta_quantized, 0) + mass_roundoff
        value_bound = delta_guard[:, None] / mass_exact_q[:, None] * np.maximum(
            np.abs(value - minimum[:, :5]), np.abs(maximum[:, :5] - value))
        value_bound += 2 * (num_roundoff[:, :5] + np.abs(value) * mass_roundoff[:, None]) / mass_exact_q[:, None]
        practical_violations += int(np.any(np.abs(value - expected) > value_bound + 2e-11, axis=-1).sum())
        delta_lo = np.maximum(delta_quantized - mass_roundoff, 0)
        delta_hi = np.maximum(delta_quantized + mass_roundoff, 0)
        lo = np.maximum(quantized[:, 5] - num_roundoff[:, 5] - maximum[:, 5] * delta_hi, 0) / length
        hi = (quantized[:, 5] + num_roundoff[:, 5] - minimum[:, 5] * delta_lo) / length
        expected_unknown = direct_num[:, 5]
        unknown_violations += int(((expected_unknown < lo - 2e-11) | (expected_unknown > hi + 2e-11)).sum())
        approx[begin:end], reference[begin:end], bounds[begin:end] = value, expected, value_bound
        unknown_lo[begin:end], unknown_hi[begin:end], unknown_reference[begin:end] = lo, hi, expected_unknown
    pcount = queries['pixelCount']
    front, back = np.zeros((pcount, 5)), np.zeros((pcount, 5))
    front_ref, back_ref = np.zeros((pcount, 5)), np.zeros((pcount, 5))
    front_bound, back_bound = np.zeros((pcount, 5)), np.zeros((pcount, 5))
    for is_back, destination, destination_ref, destination_bound in ((False, front, front_ref, front_bound), (True, back, back_ref, back_bound)):
        take = queries['back'] == is_back
        pix, weight = queries['pixel'][take], queries['weight'][take, None]
        np.add.at(destination, pix, approx[take] * weight)
        np.add.at(destination_ref, pix, reference[take] * weight)
        np.add.at(destination_bound, pix, bounds[take] * weight)
    t = queries['transmission'][:, None]
    result = front[:, :3] * (1 - t) + np.maximum(front[:, :3], back[:, :3]) * t
    expected_result = front_ref[:, :3] * (1 - t) + np.maximum(front_ref[:, :3], back_ref[:, :3]) * t
    result_bound = front_bound[:, :3] * (1 - t) + np.maximum(front_bound[:, :3], back_bound[:, :3]) * t
    low, high, exact_unknown = np.zeros(pcount), np.zeros(pcount), np.zeros(pcount)
    weight = queries['weight'] * np.where(queries['back'], queries['transmission'][queries['pixel']], 1)
    for destination, values in ((low, unknown_lo), (high, unknown_hi), (exact_unknown, unknown_reference)):
        np.add.at(destination, queries['pixel'], values * weight)
    certain_unknown = (high <= .001) | (low > .001)
    classification = low > .001
    incorrect_classification = int((certain_unknown & (classification != (exact_unknown > .001))).sum())
    rgb_error = np.max(np.abs(result - expected_result), axis=-1)
    rgb_bound = np.max(result_bound, axis=-1)
    signal_bound = np.max(front_bound[:, 3:5], axis=-1)
    per_threshold = {}
    for threshold in thresholds:
        rgb_ok, signal_ok = rgb_bound <= threshold, signal_bound <= threshold
        fast = rgb_ok & signal_ok & certain_unknown
        per_threshold[str(threshold)] = dict(fastPixelFraction=float(fast.mean()), rgbGuardFraction=float(rgb_ok.mean()),
            signalGuardFraction=float(signal_ok.mean()), unknownCertainFraction=float(certain_unknown.mean()),
            fastPixelCount=int(fast.sum()), fastRGBError=summarize(rgb_error[fast]),
            fastSignalError=summarize(np.max(np.abs(front[:, 3:5] - front_ref[:, 3:5]), axis=-1)[fast]),
            fastRGBBoundViolations=int((rgb_error[fast] > rgb_bound[fast] + 2e-11).sum()),
            perAnchorQueryFastFraction=float((np.max(bounds[:, :3], axis=-1) <= threshold).mean()))
    return dict(resolution=resolution, gridVertices=(resolution + 1) ** 2, affineFacetMaximumError=max(affine_error, facet_error),
                minimumDeltaM=delta_min, minimumDeltaMWithFP32VertexStorage=delta_min_quantized, maximumDeltaM=delta_max,
                strictNegativeDeltaMCount=strict_negative_count, mathematicalRGBAndSignalBoundViolationQueries=math_bound_violations,
                practicalRGBAndSignalBoundViolationQueries=practical_violations, unknownIntervalViolationQueries=unknown_violations,
                incorrectCertainUnknownPixelClassifications=incorrect_classification,
                allPixelRGBError=summarize(rgb_error), allPixelRGBBound=summarize(rgb_bound), thresholds=per_threshold,
                fp32ArithmeticAllowanceGamma128=float(gamma),
                arithmeticModel='Float64 independent angular oracle; FP32 vertex storage; explicit gamma(128) allowance. Not actual GPU arithmetic acceptance.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', required=True, type=Path)
    default = Path(__file__).resolve().parents[5] / 'EngineDoc/07_Evidence/GI/GIPerformance_20261106/preintegration-bounds'
    parser.add_argument('--output', type=Path)
    parser.add_argument('--output-dir', type=Path, default=default)
    parser.add_argument('--resolutions', nargs='+', type=int, default=[4, 8, 12, 16])
    parser.add_argument('--thresholds', nargs='+', type=float, default=[.002, .004, .008])
    parser.add_argument('--sample-step', type=int, default=8)
    parser.add_argument('--sample-offset', type=int, default=4)
    parser.add_argument('--anchor-block', type=int, default=64)
    parser.add_argument('--tree-material-id', type=int, default=10)
    args = parser.parse_args()
    if any(n <= 0 or n % 2 for n in args.resolutions) or args.sample_step <= 0 or args.anchor_block <= 0:
        parser.error('Resolutions must be positive even integers; step and anchor block must be positive')
    metadata, arrays, leaf, directions, area, fields = load_capture(args.capture)
    queries = build_queries(arrays, leaf, args.sample_step, args.sample_offset, args.tree_material_id)
    if queries['pixelCount'] == 0:
        raise ValueError('No supported sampled receiver pixels')
    digest = hashlib.sha256(args.capture.read_bytes()).hexdigest()
    report = dict(date='2026-11-06', type='Offline bounded angular-preintegration analysis',
        status='Analysis only; no GPU or native image/performance acceptance', source=str(args.capture.resolve()), captureSha256=digest,
        scope=__doc__, sourceRenderFrame=metadata.get('renderFrame'), sampleStep=args.sample_step, sampleOffset=args.sample_offset,
        initiallyValidPixels=queries['initiallyValidPixels'], unsupportedPixels=queries['unsupportedPixels'],
        supportedPixels=queries['pixelCount'], anchorsQueried=int(len(np.unique(queries['anchor']))),
        weightedAnchorQueries=len(queries['anchor']), reverseHemisphereQueries=int(queries['back'].sum()),
        representation='Unnormalized octahedral q, facet-aligned vertex-grid triangles, raw RGB/confidence/response/unknown numerators and raw mass',
        notes=['Actual 2x2 anchor support, plane/normal rejection, separate per-anchor normalization and thin-leaf max-after-spatial-blend are retained.',
               'Existing world-only/E-pi fallback pixels are counted but excluded from this cache-domain replacement analysis.',
               'The all-pixel candidate error is before the exact reference fallback. Fast-pixel bounds decide which pixels may use it.',
               'FP32 arithmetic allowance is an analytic screening model; GPU contracts must independently verify compiled arithmetic.',
               'No historical evidence or authoring inputs are modified.'], candidates=[])
    for resolution in args.resolutions:
        result = evaluate(resolution, directions, area, fields, queries, args.anchor_block, args.thresholds)
        report['candidates'].append(result)
        print(json.dumps({'resolution':resolution, 'thresholds':result['thresholds'],
                          'boundViolations':result['practicalRGBAndSignalBoundViolationQueries']}, ensure_ascii=False), flush=True)
    output = args.output or args.output_dir / (args.capture.parent.parent.name + '_' + args.capture.parent.name + '_' + digest[:8] + '.json')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({'output':str(output), 'supportedPixels':queries['pixelCount']}), flush=True)


if __name__ == '__main__':
    main()
