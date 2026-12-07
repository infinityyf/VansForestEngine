"""Small CPU-only positive/negative contracts for the split GI capture analyzer.

Generated captures live in a temporary directory and contain no scene evidence.
Run with Python; this never creates a Vulkan instance or launches the Editor.
"""
import copy
import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

for key in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS', 'MKL_NUM_THREADS', 'NUMEXPR_NUM_THREADS'):
    os.environ[key] = '1'

import numpy as np

TOOLS = Path(__file__).resolve().parents[3] / 'Tools' / 'Rendering' / 'GI'
sys.path.insert(0, str(TOOLS))
SPEC = importlib.util.spec_from_file_location('split_analyzer', TOOLS / 'AnalyzeSplitSSGIReconstruction.py')
ANALYZER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ANALYZER)


class SplitCaptureContract(unittest.TestCase):
    def setUp(self):
        fixture_root = Path(__file__).resolve().parent
        self.temporary = tempfile.TemporaryDirectory(prefix='forest-split-capture-', dir=fixture_root)
        if Path(self.temporary.name).resolve().parent != fixture_root:
            raise RuntimeError('Synthetic capture directory escaped its owned fixture root')
        self.addCleanup(self.temporary.cleanup)
        self.capture = Path(self.temporary.name) / 'capture.json'
        self.width, self.height = 17, 13
        self.frame, self.slot = 0x12345678abcdef01, 1
        self.raw = np.full((1, self.height, self.width, 4), [.25, .5, 1, .75], dtype='<f2')
        self.reference = self.raw.copy()
        self.position = np.zeros(self.raw.shape, dtype='<f4')
        self.position[0, ..., 0] = np.arange(self.width)[None] * .01
        self.position[0, ..., 1] = np.arange(self.height)[:, None] * .01
        self.position[..., 3] = 1
        self.normal = np.zeros(self.raw.shape, dtype='<f2')
        self.normal[..., 2] = 1
        self.surface = np.full((1, 1, 2, 4), [0, 0, 1, 1], dtype='<f2')
        self.fallback = np.zeros((self.height, self.width), dtype=bool)

    def write(self, mutate=None):
        # Build the packed mask by independently addressing each pixel, rather
        # than reversing the analyzer's reshape/transposition operations.
        gx = (self.width + 23) // 16
        gy = (self.height + 7) // 8
        words = np.zeros((gy, gx, 4), dtype='<u4')
        for y, x in np.argwhere(self.fallback):
            group_x, lane_x = divmod(int(x) + 8, 16)
            group_y, lane_y = divmod(int(y), 8)
            word, bit = divmod(lane_y * 16 + lane_x, 32)
            words[group_y, group_x, word] |= np.uint32(1 << bit)
        stats = [0] * 16
        stats[:3] = [self.frame & 0xffffffff, self.frame >> 32, 31]
        stats[12] = int(((self.position[..., 3] > 0) & (self.position[..., 3] < 1000)).sum())
        stats[14] = int(self.fallback.sum())
        identity = dict(frame=self.frame, slot=self.slot)
        metadata = dict(images={}, buffers={'splitFallbackMask': dict(
            bytes=words.nbytes, stride=16, groups=[gx, gy], frameSlot=self.slot, source=identity)},
            splitReconstruction=dict(enabled=True, validationEnabled=True, groups=[gx, gy],
                maskBytes=words.nbytes, frameSerial=self.frame, frameSlot=self.slot, source=identity,
                nearPlane=.1, farPlane=1000, referenceProgram='SSGIPartitionReconstruct',
                programIdentityAvailable=True, program='SSGIPartitionScreenReconstruct',
                irradianceWorldFallback=False,
                rawInitializedWithNonfiniteSentinel=True,
                primaryStatistics=stats, referenceStatistics=copy.copy(stats)))
        for name, data in dict(raw=self.raw, splitReferenceRaw=self.reference,
                               position=self.position, normal=self.normal, cacheSurface=self.surface).items():
            data.tofile(self.capture.parent / (name + '.bin'))
            metadata['images'][name] = dict(layers=data.shape[0], height=data.shape[1],
                width=data.shape[2], components=data.shape[3], dtype=data.dtype.name,
                bytes=data.nbytes, source=copy.copy(identity))
        if mutate:
            mutate(metadata, words)
        words.tofile(self.capture.parent / 'splitFallbackMask.bin')
        self.capture.write_text(json.dumps(metadata), encoding='utf-8')

    def result(self, mutate=None, support=False, cumulative=False):
        self.write(mutate)
        return ANALYZER.analyze(self.capture, check_support=support, chunk_rows=3, require_cumulative=cumulative)

    def cumulative(self, mutate=None, frames=20000000):
        def add(metadata, words):
            selection = metadata['splitReconstruction']
            selection['resourceCommitGeneration'] = 42
            totals = dict(scope='since-current-SSGI-resource-commit', resourceCommitGeneration=42,
                frames=frames, retiredFrames=frames, firstFrameSerial=self.frame - frames + 1,
                lastFrameSerial=self.frame, pixelChecks=[frames * self.width * self.height, 0, 0, 0],
                statMismatch=[0, 0, 0, 0], identityMismatchFrames=0, incompleteFrames=0,
                maximumRGBAbsoluteError=0, maximumRGBHalfUlp=0, maximumPositiveConfidenceHalfUlp=0,
                final=True)
            selection['FinalOwnerTotals'] = totals
            if mutate:
                mutate(totals, selection)
        return self.result(add, cumulative=True)

    def reject_cumulative(self, text, mutate):
        report = self.cumulative(mutate)
        self.assertFalse(report['passed'])
        self.assertFalse(report['wholeRunValidation'])
        self.assertTrue(any(text in value for value in report['failures']), report['failures'])

    def reject(self, text, mutate=None):
        report = self.result(mutate)
        self.assertFalse(report['passed'])
        self.assertTrue(any(text in value for value in report['failures']), report['failures'])

    def test_all_screen_supported_and_full_write_coverage(self):
        report = self.result(support=True)
        self.assertTrue(report['passed'], report['failures'])
        self.assertTrue(report['rawCoverage']['currentFrameWriteCoverageProven'])
        self.assertEqual(report['mask']['popcount'], 0)

    def test_all_world_fallback_and_ignored_trace_statistics(self):
        self.fallback[:] = True
        self.surface[..., 3] = 1000
        def vary(metadata, _):
            selection = metadata['splitReconstruction']
            for name in ('primaryStatistics', 'referenceStatistics'):
                selection[name][3] = 17
                selection[name][13] = 9
            selection['primaryStatistics'][4:12] = [100] * 8
            selection['primaryStatistics'][15] = 77
        report = self.result(vary, support=True)
        self.assertTrue(report['passed'], report['failures'])
        self.assertEqual(report['mask']['popcount'], 221)

    def test_mixed_plane_support_and_invalid_corner(self):
        self.surface[0, 0, 0, 3] = 1000
        self.fallback[:, :12] = True
        self.position[0, 0, 0, 3] = 0
        self.fallback[0, 0] = False
        self.raw[0, 0, 0] = self.reference[0, 0, 0] = 0
        report = self.result(support=True)
        self.assertTrue(report['passed'], report['failures'])
        self.assertEqual(report['mask']['validPositionPixels'], 220)

    def test_prepared_irradiance_reference_program(self):
        def select(metadata, _):
            value = metadata['splitReconstruction']
            value['irradianceWorldFallback'] = True
            value['referenceProgram'] = 'SSGIPartitionIrradianceReconstruct'
        report = self.result(select)
        self.assertTrue(report['passed'], report['failures'])

    def test_reference_program_must_match_prepared_policy(self):
        self.reject('prepared world-fallback policy', lambda metadata, _:
            metadata['splitReconstruction'].__setitem__('irradianceWorldFallback', True))

    def test_unproven_program_identity_rejects_capture(self):
        self.reject('program identity', lambda metadata, _:
            metadata['splitReconstruction'].__setitem__('programIdentityAvailable', False))

    def test_one_half_ulp_hdr_is_reported_without_absolute_claim(self):
        self.reference[0, 2, 3, 0] = 1024
        self.raw[0, 2, 3, 0] = 1025
        report = self.result()
        self.assertTrue(report['passed'], report['failures'])
        self.assertEqual(report['numericalComparison']['maximumAbsoluteErrorAcceptedOnlyByHalfUlp'], 1)

    def test_negative_signal_buckets_are_strict(self):
        self.raw[0, 2, 3, 3], self.reference[0, 2, 3, 3] = -1024, -1023.5
        self.reject('negativeSignalBucketMismatchPixels')

    def test_two_half_ulp_positive_confidence_fails(self):
        value = np.float16(.75).view(np.uint16)
        self.raw[0, 2, 3, 3] = np.array(value + 2, dtype=np.uint16).view(np.float16)
        self.reject('positiveConfidenceMismatchPixels')

    def test_rgb_requires_both_bounds_to_fail(self):
        self.raw[0, 2, 3, 0] = .3
        self.reject('rgbMismatchPixels')

    def test_nonfinite_catches_unwritten_sentinel(self):
        self.raw[0, 2, 3, 0] = np.nan
        self.reject('nonfiniteValues')

    def test_padding_mask_bit_fails(self):
        self.reject('offscreen', lambda _, words: words.__setitem__((0, 0, 0), np.uint32(1)))

    def test_invalid_position_mask_bit_fails(self):
        self.position[0, 0, 0, 3] = 0
        self.raw[0, 0, 0] = self.reference[0, 0, 0] = 0
        self.fallback[0, 0] = True
        self.reject('invalid-position')

    def test_missing_fallback_mask_bit_fails_popcount(self):
        self.reject('popcount', lambda metadata, _: metadata['splitReconstruction']['primaryStatistics'].__setitem__(14, 1))

    def test_reference_statistic_mismatch_fails(self):
        self.reject('unknownPixels', lambda metadata, _: metadata['splitReconstruction']['referenceStatistics'].__setitem__(13, 1))

    def test_source_slot_mismatch_fails(self):
        self.reject('same captured frame', lambda metadata, _: metadata['images']['raw'].__setitem__('source', dict(frame=self.frame, slot=0)))

    def test_no_sentinel_cannot_claim_write_coverage(self):
        self.reject('full current-frame raw writes', lambda metadata, _: metadata['splitReconstruction'].__setitem__('rawInitializedWithNonfiniteSentinel', False))

    def test_old_single_frame_capture_keeps_limited_scope(self):
        report = self.result()
        self.assertTrue(report['passed'])
        self.assertFalse(report['wholeRunValidation'])
        self.assertFalse(report['cumulativeValidation']['available'])

    def test_cumulative_required_rejects_old_single_frame_evidence(self):
        report = self.result(cumulative=True)
        self.assertFalse(report['passed'])
        self.assertFalse(report['wholeRunValidation'])
        self.assertIn('unavailable', report['failures'][0])

    def test_cumulative_uint64_pixel_total_exceeds_uint32(self):
        report = self.cumulative()
        self.assertTrue(report['passed'], report['failures'])
        self.assertTrue(report['wholeRunValidation'])
        self.assertGreater(report['cumulativeValidation']['pixelChecks'][0], 0xffffffff)
        self.assertEqual(report['cumulativeValidation']['pixelChecks'][0], 4420000000)
        self.assertIn('current SSGI resource commit only', report['scope'])

    def test_earlier_rgb_error_is_not_hidden_by_perfect_last_frame(self):
        self.reject_cumulative('rgbMismatchPixels', lambda totals, _: totals['pixelChecks'].__setitem__(1, 1))

    def test_earlier_signal_error_is_not_hidden_by_perfect_last_frame(self):
        self.reject_cumulative('signalMismatchPixels', lambda totals, _: totals['pixelChecks'].__setitem__(2, 1))

    def test_earlier_nonfinite_error_is_not_hidden_by_perfect_last_frame(self):
        self.reject_cumulative('nonfinitePixels', lambda totals, _: totals['pixelChecks'].__setitem__(3, 1))

    def test_cumulative_incomplete_retired_frame_is_sticky(self):
        def incomplete(totals, _):
            totals['incompleteFrames'] = 1
            totals['retiredFrames'] += 1
        self.reject_cumulative('incompleteFrames', incomplete)

    def test_cumulative_bad_comparison_identity_is_sticky(self):
        self.reject_cumulative('identityMismatchFrames', lambda totals, _: totals.__setitem__('identityMismatchFrames', 1))

    def test_cumulative_missing_pixels_rejected(self):
        self.reject_cumulative('frames*width*height', lambda totals, _: totals['pixelChecks'].__setitem__(0, totals['pixelChecks'][0] - 1))

    def test_cumulative_late_retirement_serial_mismatch_rejected(self):
        self.reject_cumulative('source serial range', lambda totals, _: totals.__setitem__('lastFrameSerial', self.frame - 1))

    def test_cumulative_stale_owner_commit_rejected(self):
        self.reject_cumulative('resource commit identity', lambda totals, _: totals.__setitem__('resourceCommitGeneration', 41))

    def test_cumulative_all_four_reconstruction_statistics_are_checked(self):
        for index, field in enumerate(('Epi3', 'valid12', 'unknown13', 'fallback14')):
            with self.subTest(field=field):
                self.reject_cumulative(field, lambda totals, _, i=index: totals['statMismatch'].__setitem__(i, 1))

    def test_cumulative_float_counter_cannot_hide_uint64_precision_loss(self):
        self.reject_cumulative('exact uint64 JSON integer', lambda totals, _: totals['pixelChecks'].__setitem__(0, float(totals['pixelChecks'][0])))

    def test_cumulative_requires_final_drain_snapshot(self):
        self.reject_cumulative('final retirement drain', lambda totals, _: totals.__setitem__('final', False))

    def test_cumulative_does_not_cover_earlier_resource_commits(self):
        self.reject_cumulative('scope', lambda totals, _: totals.__setitem__('scope', 'whole-route-before-resource-commit'))

    def test_cumulative_hdr_maximum_does_not_override_or_threshold(self):
        def hdr(totals, _):
            totals['maximumRGBAbsoluteError'] = 1
            totals['maximumRGBHalfUlp'] = 1
        report = self.cumulative(hdr)
        self.assertTrue(report['passed'], report['failures'])

    def test_cumulative_positive_alpha_maximum_must_match_signal_policy(self):
        self.reject_cumulative('maximumPositiveConfidenceHalfUlp', lambda totals, _: totals.__setitem__('maximumPositiveConfidenceHalfUlp', 2))

    def test_cumulative_empty_owner_cannot_claim_validation(self):
        report = self.cumulative(frames=0)
        self.assertFalse(report['passed'])
        self.assertIn('no compared frames', ' '.join(report['failures']))


if __name__ == '__main__':
    unittest.main()
