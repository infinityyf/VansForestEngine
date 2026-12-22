"""Validate normal-Editor same-input split/direct31 GI captures offline.

This reads captured images/buffers only. It does not launch the engine or GPU,
change scene/history state, or establish a performance acceptance. Cumulative
validation is limited to the current SSGI resource commit, when explicitly required.
"""
import os

for _key in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS', 'MKL_NUM_THREADS',
             'NUMEXPR_NUM_THREADS', 'VECLIB_MAXIMUM_THREADS'):
    os.environ[_key] = '1'

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np


def ordered_half(values):
    bits = np.asarray(values, dtype='<f2').view('<u2').astype(np.int32)
    magnitude = bits & 0x7fff
    return np.where((bits & 0x8000) != 0, 0x8000 - magnitude, 0x8000 + magnitude)


def image(capture, metadata, name):
    description = metadata['images'][name]
    shape = tuple(int(description[key]) for key in ('layers', 'height', 'width', 'components'))
    if any(value <= 0 for value in shape):
        raise ValueError('Image has a nonpositive extent/component count: ' + name)
    dtype = np.dtype(description['dtype']).newbyteorder('<')
    expected = int(np.prod(shape)) * dtype.itemsize
    path = capture.parent / (name + '.bin')
    if path.stat().st_size != expected or int(description['bytes']) != expected:
        raise ValueError('Image byte size differs from metadata: ' + name)
    return np.memmap(path, mode='r', dtype=dtype, shape=shape), description


def source(description):
    value = description['source']
    return int(value['frame']), int(value['slot'])


def cumulative_validation(selection, identity, width, height):
    """Validate final RT-owner totals; Python integers preserve the uint64 ABI."""
    totals = selection.get('FinalOwnerTotals')
    result = dict(available=totals is not None, passed=False, failures=[],
        scope='Successfully submitted and retired validation frames since the current SSGI resource commit; excludes earlier commits and cancelled/unsubmitted work',
        unknownComparison='Per-frame unknown-pixel totals only; no per-pixel unknown equivalence claim')
    failures = result['failures']

    def require(condition, message):
        if not condition:
            failures.append(message)

    if not isinstance(totals, dict):
        failures.append('FinalOwnerTotals from the current SSGI resource commit are unavailable')
        return result

    def unsigned(value, name):
        valid = type(value) is int and 0 <= value <= 0xffffffffffffffff
        require(valid, name + ' is not an exact uint64 JSON integer')
        return value if valid else 0

    def scalar(name):
        return unsigned(totals.get(name), 'FinalOwnerTotals.' + name)

    def vector(name):
        values = totals.get(name)
        if not isinstance(values, list) or len(values) != 4:
            failures.append('FinalOwnerTotals.' + name + ' is not a four-word uint64 vector')
            return [0] * 4
        return [unsigned(value, 'FinalOwnerTotals.' + name + '[' + str(index) + ']')
                for index, value in enumerate(values)]

    require(totals.get('scope') == 'since-current-SSGI-resource-commit', 'FinalOwnerTotals scope is not the current SSGI resource commit')
    require(totals.get('final') is True, 'FinalOwnerTotals were not captured after the final retirement drain')
    generation = scalar('resourceCommitGeneration')
    current_generation = unsigned(selection.get('resourceCommitGeneration'), 'splitReconstruction.resourceCommitGeneration')
    require(generation > 0 and generation == current_generation, 'FinalOwnerTotals resource commit identity differs from the current owner')
    frames, retired = (scalar(name) for name in ('frames', 'retiredFrames'))
    require(frames > 0, 'FinalOwnerTotals contain no compared frames')
    require(retired == frames, 'Expected retired/compared frame coverage is incomplete')
    first_serial, last_serial = scalar('firstFrameSerial'), scalar('lastFrameSerial')
    require(0 < first_serial <= last_serial == identity[0], 'FinalOwnerTotals source serial range does not end at the captured frame')
    require(frames <= max(0, last_serial - first_serial + 1), 'FinalOwnerTotals duplicate more frames than the source serial range permits')
    checks, statistics = vector('pixelChecks'), vector('statMismatch')
    expected_pixels = frames * width * height
    require(expected_pixels <= 0xffffffffffffffff and checks[0] == expected_pixels,
            'FinalOwnerTotals pixelChecks.x differs from frames*width*height')
    for index, name in enumerate(('rgbMismatchPixels', 'signalMismatchPixels', 'nonfinitePixels'), start=1):
        require(checks[index] == 0, 'FinalOwnerTotals.' + name + ' is nonzero')
    for index, name in enumerate(('Epi3', 'valid12', 'unknown13', 'fallback14')):
        require(statistics[index] == 0, 'FinalOwnerTotals reconstruction statistic mismatch is nonzero: ' + name)
    identity_failures, incomplete = scalar('identityMismatchFrames'), scalar('incompleteFrames')
    require(identity_failures == 0, 'FinalOwnerTotals.identityMismatchFrames is nonzero')
    require(incomplete == 0, 'FinalOwnerTotals.incompleteFrames is nonzero')
    require(retired == frames + incomplete, 'FinalOwnerTotals retiredFrames does not equal frames+incompleteFrames')
    absolute_error = totals.get('maximumRGBAbsoluteError')
    require(type(absolute_error) in (int, float) and np.isfinite(absolute_error) and absolute_error >= 0,
            'FinalOwnerTotals.maximumRGBAbsoluteError is not a finite nonnegative value')
    rgb_ulp = scalar('maximumRGBHalfUlp')
    alpha_ulp = scalar('maximumPositiveConfidenceHalfUlp')
    require(alpha_ulp <= 1, 'FinalOwnerTotals.maximumPositiveConfidenceHalfUlp exceeds one half ULP')
    result.update(resourceCommitGeneration=generation, frames=frames,
        retiredFrames=retired, firstFrameSerial=first_serial, lastFrameSerial=last_serial,
        pixelChecks=checks, expectedComparedPixels=expected_pixels, statMismatch=statistics,
        identityMismatchFrames=identity_failures, incompleteFrames=incomplete,
        maximumRGBAbsoluteError=absolute_error if type(absolute_error) in (int, float) and np.isfinite(absolute_error) else None,
        maximumRGBHalfUlp=rgb_ulp, maximumPositiveConfidenceHalfUlp=alpha_ulp, passed=not failures,
        hdrLimitation='A finite maximum absolute RGB error above .002 can pass when each such channel is within one half ULP; mismatch counters enforce the OR rule')
    return result


def reconstruct_support(metadata, capture, mask, far_plane, chunk_rows):
    """Independent float64 support classification; no tolerance is relaxed."""
    from AnalyzeBoundedScreenProbeIrradiance import derivative, normalize, smoothstep
    positions, _ = image(capture, metadata, 'position')
    normals, _ = image(capture, metadata, 'normal')
    surfaces, _ = image(capture, metadata, 'cacheSurface')
    p, n, cache = positions[0], normals[0], surfaces[0]
    height, width = p.shape[:2]
    mismatch = nonfinite = 0
    examples = []
    for first in range(0, height, chunk_rows):
        yy, xx = np.meshgrid(np.arange(first, min(first + chunk_rows, height)),
                             np.arange(width), indexing='ij')
        yy, xx = yy.ravel(), xx.ravel()
        center = p[yy, xx].astype(np.float64)
        valid = (center[:, 3] > 0) & (center[:, 3] < far_plane)
        yy, xx, center = yy[valid], xx[valid], center[valid]
        if not len(xx):
            continue
        shading = normalize(n[yy, xx, :3].astype(np.float64))
        xa, xb = np.maximum(xx - 1, 0), np.minimum(xx + 1, width - 1)
        ya, yb = np.maximum(yy - 1, 0), np.minimum(yy + 1, height - 1)
        dx = derivative(center, p[yy, xa].astype(np.float64), p[yy, xb].astype(np.float64),
                        shading, n[yy, xa, :3].astype(np.float64), n[yy, xb, :3].astype(np.float64))
        dy = derivative(center, p[ya, xx].astype(np.float64), p[yb, xx].astype(np.float64),
                        shading, n[ya, xx, :3].astype(np.float64), n[yb, xx, :3].astype(np.float64))
        geometry = np.cross(normalize(dx), normalize(dy))
        regular = ((dx * dx).sum(-1) > 1e-20) & ((dy * dy).sum(-1) > 1e-20) & ((geometry * geometry).sum(-1) > 1e-6)
        geometry = normalize(geometry)
        geometry = np.where(((geometry * shading).sum(-1) < 0)[:, None], -geometry, geometry)
        geometry = np.where(regular[:, None], geometry, shading)
        coordinate = (np.stack((xx, yy), -1) - 8) / 16
        base = np.floor(coordinate).astype(np.int32)
        fraction = coordinate - base
        taps = np.array([[0, 0], [1, 0], [0, 1], [1, 1]])
        anchors = base[:, None] + taps
        anchors[..., 0] = np.clip(anchors[..., 0], 0, cache.shape[1] - 1)
        anchors[..., 1] = np.clip(anchors[..., 1], 0, cache.shape[0] - 1)
        anchor_x = np.minimum(anchors[..., 0] * 16 + 8, width - 1)
        anchor_y = np.minimum(anchors[..., 1] * 16 + 8, height - 1)
        cp = p[anchor_y, anchor_x].astype(np.float64)
        cs = cache[anchors[..., 1], anchors[..., 0]].astype(np.float64)
        delta = cp[..., :3] - center[:, None, :3]
        tolerance = np.maximum(.005 + center[:, 3] * .002, np.abs(center[:, :3]).max(-1) * 2e-6)
        plane_a = 1 - smoothstep(tolerance[:, None] * .25, tolerance[:, None],
                                np.abs((delta * geometry[:, None]).sum(-1)))
        plane_b = 1 - smoothstep(tolerance[:, None] * .25, tolerance[:, None],
                                np.abs((delta * cs[..., :3]).sum(-1)))
        match = smoothstep(.85, .98, (geometry[:, None] * cs[..., :3]).sum(-1)) * np.minimum(plane_a, plane_b)
        match *= (cp[..., 3] > 0) & (cs[..., 3] < far_plane)
        blend = np.where(taps[None] != 0, fraction[:, None], 1 - fraction[:, None]).prod(-1)
        support = (match * blend).sum(-1)
        nonfinite += int((~np.isfinite(support)).sum())
        bad = (support <= .2) != mask[yy, xx]
        mismatch += int(bad.sum())
        for index in np.flatnonzero(bad)[:max(0, 16 - len(examples))]:
            value = float(support[index])
            examples.append(dict(x=int(xx[index]), y=int(yy[index]), support=value if np.isfinite(value) else str(value),
                                 capturedMask=bool(mask[yy[index], xx[index]])))
    return dict(checked=True, arithmetic='Independent float64 derivative/plane/spatial support; not a GPU compiler model',
                fallbackThreshold=.2, mismatches=mismatch, nonfiniteSupport=nonfinite, examples=examples)


def analyze(capture, check_support=False, chunk_rows=64, require_cumulative=False):
    metadata = json.loads(capture.read_text(encoding='utf-8-sig'))
    report = dict(scope='One captured normal-Editor frame: same input direct31 versus split raw reconstruction',
                  performanceAcceptance=False, wholeRunValidation=False, capture=str(capture), failures=[])
    failures = report['failures']

    def require(condition, message):
        if not condition:
            failures.append(message)

    selection = metadata['splitReconstruction']
    require(selection['enabled'] is True and selection['validationEnabled'] is True,
            'Capture was not made with split reconstruction and diagnostic validation enabled')
    require(selection['programIdentityAvailable'] is True and
            selection['program'] == 'SSGIPartitionScreenReconstruct',
            'Reconstruction program identity does not match the accepted raw writer')
    irradiance_policy = selection['irradianceWorldFallback']
    require(type(irradiance_policy) is bool, 'Prepared world-fallback policy is not a boolean')
    expected_reference = ('SSGIPartitionIrradianceReconstruct' if irradiance_policy else
                          'SSGIPartitionReconstruct')
    require(selection['referenceProgram'] == expected_reference,
            'Reference program differs from the prepared world-fallback policy')
    identity = (int(selection['frameSerial']), int(selection['frameSlot']))
    require(source(selection) == identity, 'Split owner source identity differs from the recorded frame')
    raw, raw_description = image(capture, metadata, 'raw')
    reference, reference_description = image(capture, metadata, 'splitReferenceRaw')
    require(raw.shape == reference.shape and raw.shape[0] == 1 and raw.shape[-1] == 4,
            'Raw/reference shapes are not matching single-layer RGBA')
    require(raw.dtype == np.dtype('<f2') and reference.dtype == np.dtype('<f2'), 'Raw/reference are not the production RGBA16F outputs')
    require(source(raw_description) == identity and source(reference_description) == identity,
            'Raw/reference do not belong to the same captured frame and slot')
    if raw.shape != reference.shape or raw.shape[0] != 1 or raw.shape[-1] != 4:
        raise ValueError('Cannot compare mismatching raw/reference shape')
    height, width = raw.shape[1:3]
    gx, gy = (width + 8 + 15) // 16, (height + 7) // 8
    mask_bytes = gx * gy * 16
    mask_description = metadata['buffers']['splitFallbackMask']
    require(list(selection['groups']) == [gx, gy] and list(mask_description['groups']) == [gx, gy], 'Split mask group geometry differs from shifted16x8 pixel coverage')
    require(int(selection['maskBytes']) == mask_bytes and int(mask_description['bytes']) == mask_bytes and int(mask_description['stride']) == 16,
            'Split mask size/stride differs from one128-bit mask per group')
    require(int(mask_description['frameSlot']) == identity[1] and source(mask_description) == identity,
            'Split mask belongs to a different source frame/slot')
    mask_path = capture.parent / 'splitFallbackMask.bin'
    if mask_path.stat().st_size != mask_bytes:
        raise ValueError('Split mask binary byte size differs from expected geometry')
    masks = np.memmap(mask_path, mode='r', dtype='<u4', shape=(gy, gx, 4))
    bits = np.unpackbits(masks.view(np.uint8), axis=-1, bitorder='little').reshape(gy, gx, 8, 16)
    canvas = bits.transpose(0, 2, 1, 3).reshape(gy * 8, gx * 16)
    mask = canvas[:height, 8:8 + width].astype(bool)
    popcount = int(np.count_nonzero(bits))
    outside_bits = popcount - int(np.count_nonzero(mask))
    require(outside_bits == 0, 'Split mask sets offscreen leading/trailing/tail-row bits')
    primary_stats = [int(value) for value in selection['primaryStatistics']]
    reference_stats = [int(value) for value in selection['referenceStatistics']]
    require(len(primary_stats) == len(reference_stats) == 16, 'Statistics are not the owned64-byte/16-word ABI')
    if len(primary_stats) != 16 or len(reference_stats) != 16:
        raise ValueError('Cannot compare malformed statistics ABI')
    for label, statistics in (('primary', primary_stats), ('reference', reference_stats)):
        require(all(0 <= value <= 0xffffffff for value in statistics), label + ' statistics contain a non-uint32 value')
        require((statistics[0] | (statistics[1] << 32)) == identity[0], label + ' statistics source serial differs')
        require(statistics[2] == 31, label + ' statistics do not identify the same31-direction source')
        require(0 < statistics[12] <= width * height and statistics[13] <= statistics[12] and statistics[14] <= statistics[12] and statistics[3] <= statistics[14],
                label + ' reconstruction statistics violate valid/unknown/fallback/Epi bounds')
    fields = {3: 'EpiFallback', 12: 'validPixels', 13: 'unknownPixels', 14: 'fallbackPixels'}
    report['statistics'] = {name: dict(primary=primary_stats[index], reference=reference_stats[index]) for index, name in fields.items()}
    for index, name in fields.items():
        require(primary_stats[index] == reference_stats[index], 'Primary/reference reconstruction statistic differs: ' + name)
    require(popcount == primary_stats[14], 'Mask popcount differs from the primary fallback-pixel count')
    report['statisticsNotCompared'] = dict(indices=[4, 5, 6, 7, 8, 9, 10, 11, 15], reason='Reference only reconstructs; it does not trace/cache directions')
    far_plane = float(selection['farPlane'])
    near_plane = float(selection['nearPlane'])
    require(np.isfinite(near_plane) and np.isfinite(far_plane) and 0 < near_plane < far_plane,
            'Captured same-frame near/far planes are invalid')
    positions, _ = image(capture, metadata, 'position')
    require(positions.shape[:3] == raw.shape[:3] and positions.shape[-1] == 4, 'Position image differs from the raw pixel domain')
    if positions.shape[:3] != raw.shape[:3] or positions.shape[-1] != 4:
        raise ValueError('Cannot classify the mask with a mismatching position domain')
    valid = (positions[0, ..., 3] > 0) & (positions[0, ..., 3] < far_plane)
    invalid_bits = int(np.count_nonzero(mask & ~valid))
    require(invalid_bits == 0, 'Split mask sets invalid-position/far-plane pixels')
    require(int(valid.sum()) == primary_stats[12], 'Valid-position domain differs from reconstructed valid-pixel count')
    invalid_raw_nonzero = int(np.count_nonzero(np.any(raw[0][~valid] != 0, axis=-1)))
    invalid_reference_nonzero = int(np.count_nonzero(np.any(reference[0][~valid] != 0, axis=-1)))
    require(invalid_raw_nonzero == invalid_reference_nonzero == 0, 'Invalid pixels were not cleared to zero')
    count = dict(nonfiniteValues=0, rgbMismatchPixels=0, negativeSignalBucketMismatchPixels=0,
                 positiveConfidenceMismatchPixels=0, rgbAcceptedOnlyByHalfUlpChannels=0)
    maximum_rgb = np.zeros(3, dtype=np.float64)
    maximum_rgb_ulp = maximum_positive_alpha_ulp = 0
    maximum_hdr_accepted_error = 0.0
    examples = []
    for first in range(0, height, chunk_rows):
        actual = np.asarray(raw[0, first:first + chunk_rows]).astype(np.float32)
        expected = np.asarray(reference[0, first:first + chunk_rows]).astype(np.float32)
        finite = np.isfinite(actual) & np.isfinite(expected)
        count['nonfiniteValues'] += int((~np.isfinite(actual)).sum() + (~np.isfinite(expected)).sum())
        delta = np.abs(actual[..., :3].astype(np.float64) - expected[..., :3].astype(np.float64))
        ulp = np.abs(ordered_half(actual) - ordered_half(expected))
        rgb_bad = finite[..., :3] & (delta > .002) & (ulp[..., :3] > 1)
        only_ulp = finite[..., :3] & (delta > .002) & (ulp[..., :3] <= 1)
        negative = (actual[..., 3] < 0) | (expected[..., 3] < 0)
        negative_bad = finite[..., 3] & negative & (actual[..., 3] != expected[..., 3])
        positive_bad = finite[..., 3] & ~negative & (ulp[..., 3] > 1)
        count['rgbMismatchPixels'] += int(np.any(rgb_bad, axis=-1).sum())
        count['negativeSignalBucketMismatchPixels'] += int(negative_bad.sum())
        count['positiveConfidenceMismatchPixels'] += int(positive_bad.sum())
        count['rgbAcceptedOnlyByHalfUlpChannels'] += int(only_ulp.sum())
        maximum_rgb = np.maximum(maximum_rgb, np.where(finite[..., :3], delta, 0).max(axis=(0, 1)))
        maximum_rgb_ulp = max(maximum_rgb_ulp, int(np.where(finite[..., :3], ulp[..., :3], 0).max()))
        maximum_positive_alpha_ulp = max(maximum_positive_alpha_ulp, int(np.where(finite[..., 3] & ~negative, ulp[..., 3], 0).max()))
        if only_ulp.any():
            maximum_hdr_accepted_error = max(maximum_hdr_accepted_error, float(delta[only_ulp].max()))
        bad = (~finite).any(-1) | rgb_bad.any(-1) | negative_bad | positive_bad
        for y, x in np.argwhere(bad)[:max(0, 16 - len(examples))]:
            def safe(values):
                return [float(value) if np.isfinite(value) else str(value) for value in values]
            examples.append(dict(x=int(x), y=int(y + first), actual=safe(actual[y, x]),
                                 reference=safe(expected[y, x]), halfUlp=ulp[y, x].tolist()))
    for name in ('nonfiniteValues', 'rgbMismatchPixels', 'negativeSignalBucketMismatchPixels', 'positiveConfidenceMismatchPixels'):
        require(count[name] == 0, name + ' is nonzero')
    report['numericalComparison'] = dict(**count, maximumRGBAbsoluteError=maximum_rgb.tolist(),
        maximumRGBHalfUlp=maximum_rgb_ulp, maximumPositiveConfidenceHalfUlp=maximum_positive_alpha_ulp,
        maximumAbsoluteErrorAcceptedOnlyByHalfUlp=maximum_hdr_accepted_error, examples=examples,
        thresholds=dict(rgb='absolute<=.002 OR float16ULP<=1', negativeSignal='exact bucket equality', positiveConfidence='float16ULP<=1', nonfinite=0),
        limitation='One FP16 ULP permits a larger absolute RGB difference at high HDR values; this is not an absolute .002 error bound against unquantized irradiance')
    sentinel = selection.get('rawInitializedWithNonfiniteSentinel') is True
    require(sentinel, 'Capture does not prove full current-frame raw writes: diagnostic NaN sentinel was not recorded')
    report['mask'] = dict(groups=[gx, gy], bytes=mask_bytes, popcount=popcount, outsideBits=outside_bits,
                          invalidPixelBits=invalid_bits, validPositionPixels=int(valid.sum()))
    report['rawCoverage'] = dict(fullImageCompared=True, invalidPixelsCleared=invalid_raw_nonzero == invalid_reference_nonzero == 0,
        nonfiniteSentinelInitialized=sentinel, currentFrameWriteCoverageProven=sentinel and count['nonfiniteValues'] == 0,
        scope='Finite full-image output after recorded NaN sentinel proves every pixel was overwritten' if sentinel else
              'Full-image numerical agreement/finite output only; capture without a sentinel cannot by itself prove write provenance')
    if check_support:
        report['supportClassification'] = reconstruct_support(metadata, capture, mask, far_plane, chunk_rows)
        require(report['supportClassification']['mismatches'] == 0 and report['supportClassification']['nonfiniteSupport'] == 0,
                'Independent float64 support classification differs from the captured mask')
    else:
        report['supportClassification'] = dict(checked=False, reason='Optional --check-support-classification adds independent float64 geometric/plane support reconstruction')
    report['cumulativeValidation'] = cumulative_validation(selection, identity, width, height)
    report['cumulativeRequired'] = require_cumulative
    if require_cumulative:
        failures.extend(report['cumulativeValidation']['failures'])
        report['wholeRunValidation'] = report['cumulativeValidation']['passed'] and not failures
        report['scope'] = 'Same-input reconstruction validation since the current SSGI resource commit only; includes the captured final frame'
    report.update(source=dict(frame=identity[0], slot=identity[1]), dimensions=[width, height], passed=not failures,
                  captureMetadataSha256=hashlib.sha256(capture.read_bytes()).hexdigest())
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', type=Path, required=True, help='Native GI views capture.json')
    parser.add_argument('--output', type=Path, required=True, help='Fresh JSON report under canonical EngineDoc/07_Evidence')
    parser.add_argument('--check-support-classification', action='store_true')
    parser.add_argument('--require-cumulative', action='store_true', help='Require final RT-owner totals covering every recorded frame since the current SSGI resource commit')
    parser.add_argument('--chunk-rows', type=int, default=64)
    args = parser.parse_args()
    capture, output = args.capture.resolve(strict=True), args.output.resolve()
    evidence = Path(__file__).resolve().parents[5] / 'EngineDoc' / '07_Evidence'
    if evidence not in output.parents or output.exists() or not 1 <= args.chunk_rows <= 256:
        parser.error('Use a fresh canonical evidence report and chunk-rows in1..256')
    try:
        report = analyze(capture, args.check_support_classification, args.chunk_rows, args.require_cumulative)
    except (KeyError, ValueError, OSError, TypeError) as error:
        report = dict(scope='One captured normal-Editor split/direct31 frame', capture=str(capture),
                      passed=False, failures=[str(error)], incomplete=True, wholeRunValidation=False,
                      performanceAcceptance=False, cumulativeRequired=args.require_cumulative)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, indent=2, ensure_ascii=False, allow_nan=False) + '\n', encoding='utf-8')
    print(json.dumps(dict(passed=report['passed'], report=str(output), failures=report['failures']), ensure_ascii=False))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
