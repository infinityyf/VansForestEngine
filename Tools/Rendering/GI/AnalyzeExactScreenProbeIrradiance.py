"""Offline exact crossing-hinge correction of screen-probe raw preintegration.

Float64 algebra and ordered CPU float32 models only. No GPU, build, scene
mutation, performance claim, or GPU arithmetic acceptance.
"""
import argparse
import json
from pathlib import Path

# This module sets BLAS/OMP limits before importing NumPy.
import AnalyzeBoundedScreenProbeIrradiance as bounded

np = bounded.np


def dot3(a, b):
    return (a[..., 0] * b[..., 0] + a[..., 1] * b[..., 1]) + a[..., 2] * b[..., 2]


def popcount(mask):
    return np.unpackbits(np.ascontiguousarray(mask, dtype=np.uint32).view(np.uint8)).reshape(-1, 32).sum(axis=-1)


def integer_grid_vertices(resolution):
    # 整数先构造八面体格点分子，最后一次除法；折线精确为零，对向顶点保持位对称。
    x, z = np.meshgrid(np.arange(resolution + 1) * 2 - resolution,
                       np.arange(resolution + 1) * 2 - resolution)
    y = resolution - np.abs(x) - np.abs(z)
    fx = (resolution - np.abs(z)) * np.where(x >= 0, 1, -1)
    fz = (resolution - np.abs(x)) * np.where(z >= 0, 1, -1)
    return np.stack((np.where(y < 0, fx, x), y, np.where(y < 0, fz, z)), axis=-1).reshape(-1, 3) / resolution


def antipodes(vertices, resolution):
    coordinate = bounded.oct_encode(-vertices) * resolution
    rounded = np.rint(coordinate).astype(np.int32)
    error = float(np.max(np.abs(coordinate - rounded)))
    if error > 2e-13:
        raise AssertionError(('Antipodal vertex is off grid', error))
    ids = rounded[:, 1] * (resolution + 1) + rounded[:, 0]
    qerror = float(np.max(np.abs(vertices[ids] + vertices)))
    if qerror > 2e-13 or not np.array_equal(vertices[ids].astype(np.float32), -vertices.astype(np.float32)):
        raise AssertionError(('Antipodal raw q mismatch', qerror))
    return ids, max(error, qerror)


def prepare_query_geometry(normals, back, resolution, vertices, diagonals, triangles, antipodal, dtype):
    n = normals.astype(dtype)
    forward = np.where(back[:, None], -n, n)
    front_ids, weights = bounded.locate_triangles(forward, resolution, diagonals, triangles)
    weights = weights.astype(dtype)
    ids = np.where(back[:, None], antipodal[front_ids], front_ids)
    front_q = bounded.oct_raw(bounded.oct_encode(forward)).astype(dtype)
    q = np.where(back[:, None], -front_q, front_q)
    facet_error = float(np.max(np.abs((vertices.astype(dtype)[ids] * weights[..., None]).sum(axis=1) - q)))
    return n, front_q, q, front_ids, ids, weights, facet_error


def evaluate(resolution, directions, area, fields, queries, block_size):
    vertices, diagonals, triangles, facet_error = bounded.triangulation(resolution)
    vertices = integer_grid_vertices(resolution)
    antipodal, anti_error = antipodes(vertices, resolution)
    geometry64 = prepare_query_geometry(queries['normal'], queries['back'], resolution, vertices,
                                        diagonals, triangles, antipodal, np.float64)
    geometry32 = prepare_query_geometry(queries['normal'], queries['back'], resolution, vertices,
                                        diagonals, triangles, antipodal, np.float32)
    count = len(queries['anchor'])
    expected64, restored64, direct32, restored32 = [np.zeros((count, 7)) for _ in range(4)]
    mask_result = np.zeros(count, dtype=np.uint32)
    min_gap64 = min_gap32 = 0.
    meaningful_negative64 = meaningful_negative32 = near_zero32 = 0
    min_mass32 = np.inf
    unique = np.unique(queries['anchor'])
    for first in range(0, len(unique), block_size):
        selected = unique[first:first + block_size]
        begin = np.searchsorted(queries['anchor'], selected[0])
        end = np.searchsorted(queries['anchor'], selected[-1], side='right')
        local = np.searchsorted(selected, queries['anchor'][begin:end])
        d64, a64, f64 = directions[selected], area[selected], fields[selected]
        for dtype, geometry, d, a, f, expected, restored in (
                (np.float64, geometry64, d64, a64, f64, expected64, restored64),
                (np.float32, geometry32, d64.astype(np.float32), a64.astype(np.float32),
                 f64.astype(np.float32), direct32, restored32)):
            n, front_q, q, front_ids, ids, weights, _ = geometry
            n, front_q, q = n[begin:end], front_q[begin:end], q[begin:end]
            front_ids, ids, weights = front_ids[begin:end], ids[begin:end], weights[begin:end]
            v = vertices.astype(dtype)
            # One explicit 31-leaf accumulation order for the proposed vertex producer.
            table = np.zeros((len(selected), len(vertices), 7), dtype=dtype)
            for ray in range(31):
                cosine = dot3(v[None], d[:, ray, None])
                weight = np.maximum(cosine, dtype(0)) * a[:, ray, None]
                table[..., :6] += weight[..., None] * f[:, ray, None]
                table[..., 6] += weight
            three = table[local[:, None], ids]
            corrected = (three[:, 0] * weights[:, 0, None] + three[:, 1] * weights[:, 1, None]) + three[:, 2] * weights[:, 2, None]
            reference = np.zeros((end - begin, 7), dtype=dtype)
            masks = np.zeros(end - begin, dtype=np.uint32)
            for ray in range(31):
                source_d, source_a, source_f = d[local, ray], a[local, ray], f[local, ray]
                measured = np.maximum(dot3(n, source_d), dtype(0)) * source_a
                reference[:, :6] += measured[:, None] * source_f
                reference[:, 6] += measured
                # For a backface, use the forward triangle and its same gap. H(-x)=H(x)-x.
                corner_dot = dot3(v[front_ids], source_d[:, None])
                positive = corner_dot > 0
                positive_count = positive.sum(axis=-1)
                crossing = (positive_count > 0) & (positive_count < 3)
                masks |= crossing.astype(np.uint32) << np.uint32(ray)
                positive_odd = np.where(positive[:, 0], 0, np.where(positive[:, 1], 1, 2))
                negative_odd = np.where(~positive[:, 0], 0, np.where(~positive[:, 1], 1, 2))
                odd = np.where(positive_count == 1, positive_odd, negative_odd)
                odd_dot = corner_dot[np.arange(end - begin), odd]
                odd_weight = weights[np.arange(end - begin), odd]
                current_dot = dot3(front_q, source_d)
                gap = np.where(positive_count == 1,
                               odd_weight * odd_dot - np.maximum(current_dot, dtype(0)),
                               np.minimum(current_dot, dtype(0)) - odd_weight * odd_dot)
                gap = np.where(crossing, gap, dtype(0))
                if dtype == np.float64:
                    min_gap64 = min(min_gap64, float(gap.min()))
                    meaningful_negative64 += int((gap < -2e-13).sum())
                else:
                    min_gap32 = min(min_gap32, float(gap.min()))
                    meaningful_negative32 += int((gap < -2e-6).sum())
                    near_zero32 += int((np.abs(corner_dot) <= 1e-7).sum())
                # A theoretically non-negative hinge gap may round below zero.
                correction = np.maximum(gap, dtype(0)) * source_a
                corrected[:, :6] -= correction[:, None] * source_f
                corrected[:, 6] -= correction
            corrected_mass = corrected[:, 6].copy()
            qlength = np.sqrt(dot3(q, q))
            restored[begin:end, :5] = corrected[:, :5] / corrected_mass[:, None]
            restored[begin:end, 5] = corrected[:, 5] / qlength
            restored[begin:end, 6] = corrected_mass / qlength
            expected[begin:end, :5] = reference[:, :5] / reference[:, 6, None]
            expected[begin:end, 5:] = reference[:, 5:]
            if dtype == np.float32:
                min_mass32 = min(min_mass32, float(corrected_mass.min()))
                mask_result[begin:end] = masks
    error64, error32 = np.abs(restored64 - expected64), np.abs(restored32 - direct32)
    pixel = queries['pixel']
    pcount = queries['pixelCount']
    union = np.zeros(pcount, dtype=np.uint32)
    front = ~queries['back']
    np.bitwise_or.at(union, pixel[front], mask_result[front])
    pixel_reference64 = mix_pixels(expected64, queries)
    pixel_restored64 = mix_pixels(restored64, queries)
    pixel_direct32 = mix_pixels(direct32.astype(np.float32), queries, np.float32)
    pixel_restored32 = mix_pixels(restored32.astype(np.float32), queries, np.float32)
    pixel_error32 = np.abs(pixel_restored32 - pixel_direct32)
    encoding, encoding_details = {}, {}
    # GLSL round ties are not promised to match the CPU. Report both ordinary conventions.
    for rounding_name, rounding in (('nearestEven', np.rint), ('positiveHalfUp', lambda x: np.floor(x + np.float32(.5)))):
        def encode(value):
            c = np.clip(value[:, 3], 0, 1)
            r = rounding(np.clip(value[:, 4], 0, 1) * np.float32(15))
            return np.where(r == 0, c, -(1 + rounding(c * np.float32(63)) + r * 64)).astype(np.float16)
        encoded_new, encoded_old = encode(pixel_restored32), encode(pixel_direct32)
        different = encoded_new != encoded_old
        encoding[rounding_name] = int(different.sum())
        correction_new = rounding(np.clip(pixel_restored32[:, 4], 0, 1) * np.float32(15))
        correction_old = rounding(np.clip(pixel_direct32[:, 4], 0, 1) * np.float32(15))
        encoding_details[rounding_name] = dict(
            correctionBucketDifferences=int((correction_new != correction_old).sum()),
            maximumEncodedDifference=float(np.abs(encoded_new.astype(np.float32) - encoded_old.astype(np.float32)).max()),
            firstDifferences=[dict(pixel=int(i), oldConfidence=float(pixel_direct32[i, 3]),
                newConfidence=float(pixel_restored32[i, 3]), oldResponse=float(pixel_direct32[i, 4]),
                newResponse=float(pixel_restored32[i, 4]), oldEncoded=float(encoded_old[i]),
                newEncoded=float(encoded_new[i])) for i in np.flatnonzero(different)[:8]])
    query_fields = ['r', 'g', 'b', 'confidence', 'response', 'unknownRawMass', 'mass']
    pixel_fields = ['r', 'g', 'b', 'confidence', 'response', 'unknownRawMass']
    return dict(resolution=resolution, vertexCount=(resolution + 1) ** 2,
        facetError64=max(facet_error, geometry64[-1]), facetError32=geometry32[-1], antipodalVertexError=anti_error,
        float64MaximumErrors=dict(zip(query_fields, error64.max(axis=0).tolist())),
        float64FieldViolationQueries=int(np.any(error64 > 2e-10 * np.maximum(1, np.abs(expected64)), axis=-1).sum()),
        float32MaximumErrorsAgainstOrderedFloat32Direct=dict(zip(query_fields, error32.max(axis=0).tolist())),
        float32PixelMaximumErrors=dict(zip(pixel_fields, pixel_error32.max(axis=0).tolist())),
        float32PixelRGBError=bounded.summarize(pixel_error32[:, :3].max(axis=-1)),
        float64MixedPixelMaximumError=float(np.abs(pixel_restored64 - pixel_reference64).max()),
        float32UnknownClassificationDifferences=int(((pixel_restored32[:, 5] > .001) != (pixel_direct32[:, 5] > .001)).sum()),
        float32LightingSignalEncodingDifferences=encoding,
        float32LightingSignalEncodingDetails=encoding_details,
        float32Nonfinite=int((~np.isfinite(restored32)).sum()), minimumCorrectedRawMass32=min_mass32,
        minimumUnclampedHingeGap64=min_gap64, minimumUnclampedHingeGap32=min_gap32,
        negativeGapOutsideRoundoffCount64=meaningful_negative64, negativeGapOutsideRoundoffCount32=meaningful_negative32,
        negativeGapTolerance64=2e-13, negativeGapTolerance32=2e-6,
        vertexDirectionDotsWithin1e7=near_zero32,
        perAnchorCrossingDirections=bounded.summarize(popcount(mask_result)),
        fourAnchorUnionDirections=bounded.summarize(popcount(union)),
        numericModel='Ordered CPU FP32 products/additions, FP32 vertex storage and sequential ray correction; no FMA contraction or GPU transcendental equivalence claimed.')


def mix_pixels(values, queries, dtype=np.float64):
    count = queries['pixelCount']
    front, back = np.zeros((count, 6), dtype=dtype), np.zeros((count, 6), dtype=dtype)
    for reverse, target in ((False, front), (True, back)):
        take = queries['back'] == reverse
        np.add.at(target, queries['pixel'][take], values[take, :6].astype(dtype) * queries['weight'][take, None].astype(dtype))
    t = queries['transmission'].astype(dtype)
    result = front.copy()
    result[:, :3] = front[:, :3] * (1 - t[:, None]) + np.maximum(front[:, :3], back[:, :3]) * t[:, None]
    result[:, 5] += t * back[:, 5]
    return result


def synthetic_cases(directions, area, fields):
    selected = np.arange(min(6, len(directions)))
    d, a, f = directions[selected].copy(), area[selected].copy(), fields[selected].copy()
    d[:, :5] = bounded.normalize(np.array([[1., 0, 0], [0, 1., 0], [0, 0, 1.], [1., 1e-8, 0], [1., -1e-8, 0]]))
    f[0, :, :3] = np.array([.25, .5, 1.]); f[0, :, 3:] = np.array([1., 0, 0])
    f[1, :, :3] = 0; f[1, :, 3:] = np.array([0, 0, 1.])
    f[2, :, :3] = .001; f[2, 3, :3] = [1000., 100., 10.]
    for j in range(2, len(f)):
        f[j, :, 3] = np.arange(31) % 2
        f[j, :, 4] = (np.arange(31) % 16) / 15
        f[j, :, 5] = np.arange(31) % 3 == 0
    f[-1, :, 5] = 0
    f[-1, 0, 5] = 1
    uv = np.stack(np.meshgrid(np.linspace(0, 1, 25), np.linspace(0, 1, 25)), axis=-1).reshape(-1, 2)
    # Exact axes/fold lines plus perturbations around both sign and facet boundaries.
    extras = []
    for epsilon in (0., 1e-12, -1e-12, 1e-8, -1e-8, 1e-6, -1e-6):
        t = np.linspace(0, 1, 41)
        extras.extend((np.stack((t, np.clip(.5 + epsilon + t * 0, 0, 1)), axis=-1),
                       np.stack((t * .5, np.clip(.5 - t * .5 + epsilon, 0, 1)), axis=-1)))
    normals = bounded.normalize(bounded.oct_raw(np.concatenate((uv, *extras))))
    # 分类阈值本身也要测：只含一条未知方向，令其余弦质量落在 .001 的相邻 FP32 值。
    cosine = np.float32(.001 / a[-1, 0])
    threshold_normals = []
    for shift in range(-4, 5):
        value = cosine
        for _ in range(abs(shift)):
            value = np.nextafter(value, np.float32(np.inf if shift > 0 else -np.inf))
        threshold_normals.append([float(value), np.sqrt(1 - float(value) ** 2), 0])
    normals = np.concatenate((normals, np.asarray(threshold_normals)))
    pixels = len(normals) * len(d)
    qa = np.repeat(np.arange(len(d)), len(normals))
    qn = np.tile(normals, (len(d), 1))
    qp = np.arange(pixels)
    queries = dict(anchor=np.repeat(qa, 2), pixel=np.repeat(qp, 2), normal=np.stack((qn, -qn), axis=1).reshape(-1, 3),
                   back=np.tile([False, True], pixels), weight=np.ones(pixels * 2),
                   transmission=np.full(pixels, .7), pixelCount=pixels)
    return d, a, f, queries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--resolutions', nargs='+', type=int, default=[4, 8, 12])
    parser.add_argument('--anchor-block', type=int, default=64)
    parser.add_argument('--sample-step', type=int, default=8)
    parser.add_argument('--sample-offset', type=int, default=4)
    parser.add_argument('--skip-synthetic', action='store_true')
    args = parser.parse_args()
    if any(n <= 0 or n % 2 for n in args.resolutions):
        parser.error('Resolutions must be positive even integers')
    metadata, arrays, leaf, directions, area, fields = bounded.load_capture(args.capture)
    queries = bounded.build_queries(arrays, leaf, args.sample_step, args.sample_offset, 10)
    report = dict(date='2026-11-06', type='Offline exact finite-direction preintegration analysis',
        status='Readback algebra and CPU numeric models only; no GPU implementation or acceptance',
        source=str(args.capture.resolve()), supportedPixels=queries['pixelCount'], weightedQueries=len(queries['anchor']),
        scope=__doc__, sourceRenderFrame=metadata.get('renderFrame'), candidates=[], synthetic=[])
    for resolution in args.resolutions:
        result = evaluate(resolution, directions, area, fields, queries, args.anchor_block)
        report['candidates'].append(result)
        print(json.dumps(dict(scope='native', result=result)), flush=True)
    if not args.skip_synthetic:
        first_valid = np.flatnonzero(leaf[:, 0] != np.uint32(0xffffffff))[:6]
        d, a, f, synthetic = synthetic_cases(directions[first_valid], area[first_valid], fields[first_valid])
        report['syntheticDescription'] = 'Axes/tangent directions, perturbed near-zero signs and octa folds, full forward/reverse queries, constant/black/small HDR source, mixed confidence/response, and unknown mass at .001 plus/minus neighboring FP32 values'
        report['syntheticPixels'] = synthetic['pixelCount']
        for resolution in args.resolutions:
            result = evaluate(resolution, d, a, f, synthetic, args.anchor_block)
            report['synthetic'].append(result)
            print(json.dumps(dict(scope='synthetic', result=result)), flush=True)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({'output':str(args.output)}), flush=True)


if __name__ == '__main__':
    main()
