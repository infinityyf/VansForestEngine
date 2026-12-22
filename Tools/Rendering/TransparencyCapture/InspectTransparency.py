"""Read-only RenderDoc audit of the actual retained records and HDR resolve.

Run using qrenderdoc --python. TRANSPARENCY_CAPTURE_FILE and
TRANSPARENCY_AUDIT_OUTPUT are required. The validation fixture disables media.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import traceback
import renderdoc as rd
import sys
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from InspectTransparencyQueries import is_surface_resolve_resources
from CaptureOutput import attachment_events, output_after


output = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
report = {'status': 'opening'}
expected_path = os.environ.get('TRANSPARENCY_EXPECTED_SURFACES')
expected_surfaces = json.loads(Path(expected_path).read_text(encoding='utf-8-sig')) if expected_path else []
expected_counts = [0] * len(expected_surfaces)
capture = controller = None
exit_code = 1
targets=[]; replaced=None


def flatten(actions):
    result = []
    for action in actions:
        result.append(action)
        result.extend(flatten(action.children))
    return result


try:
    capture = rd.OpenCaptureFile()
    result = capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None)
    if result != rd.ResultCode.Succeeded:
        raise RuntimeError(str(result))
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    if result != rd.ResultCode.Succeeded:
        raise RuntimeError(str(result))
    actions = flatten(controller.GetRootActions())
    dispatches = [a for a in actions if a.flags & rd.ActionFlags.Dispatch]
    resolve_indices = []
    inspected = []
    for index, action in enumerate(dispatches):
        controller.SetFrameEvent(action.eventId, True)
        reflection = controller.GetPipelineState().GetShaderReflection(rd.ShaderStage.Compute)
        names = [r.name for r in list(reflection.readOnlyResources)+list(reflection.readWriteResources)]
        inspected.append({'event': action.eventId, 'outputs': names})
        if is_surface_resolve_resources(names):
            resolve_indices.append(index)
    report['inspected_dispatches'] = inspected
    assert resolve_indices and resolve_indices[0] > 0, 'No actual transparency resolve shader'
    batch_results = []
    seen = set()
    for batch_index, resolve_index in enumerate(resolve_indices):
        resolve = dispatches[resolve_index]
        sort = dispatches[resolve_index-1]
        report.update(resolve_event=resolve.eventId, sort_event=sort.eventId)
        controller.SetFrameEvent(resolve.eventId, True)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        descriptors = {}
        for definitions, used in [(reflection.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
                                 (reflection.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
            for item in used:
                if item.access.index < len(definitions):
                    descriptors[definitions[item.access.index].name] = item.descriptor
        report['resources'] = {name: str(value.resource) for name, value in descriptors.items()}
        def descriptor_with(fragment):
            return next(value for name, value in descriptors.items() if fragment.lower() in name.lower())
        meta = descriptor_with('Metadata')
        key = descriptor_with('FrontKeys')
        record = descriptor_with('SurfaceRecords')
        color = descriptor_with('SceneColor')
        frame = struct.unpack('<24I', bytes(controller.GetBufferData(meta.resource, 0, 96)))
        assert frame[12] == 0, 'Use a peeling-aware audit for streamed captures'
        assert frame[20] == frame[21] == 0, "Use InspectCloudCuts for Cloud-enabled fixtures"
        width, height, columns, tiles, capacity, front_capacity, protected_capacity, stats_offset, active_offset, mode, rank, count_offset = frame[:12]
        assert mode == 4 and rank == 0 and width and height, 'Unexpected final GPU parameter update'
        pixels = front_capacity // 3
        count, scratch = pixels, 0
        while count > 256:
            count = (count + 255) // 256
            scratch += count
        metadata_bytes = (count_offset + pixels * 3 + scratch) * 4
        metadata = struct.unpack('<' + str(metadata_bytes // 4) + 'I', bytes(controller.GetBufferData(meta.resource, 0, metadata_bytes)))
        stats = metadata[stats_offset:stats_offset + 8]
        report.update(width=width, height=height, active_pages=stats[0], overflow_pages=stats[1],
            capture_errors=stats[2], capture_writes=stats[3], protected_required=stats[4],
            protected_stored=stats[5], protected_overflow_pixels=stats[6], allocation_errors=stats[7])
        assert stats[1] == stats[2] == stats[6] == stats[7] == 0, 'Capture was incomplete'
        assert stats[4] == stats[5] == 0, 'The two-plane fixture unexpectedly required deeper records'
        keys = bytes(controller.GetBufferData(key.resource, 0, front_capacity * 8))
        records = bytes(controller.GetBufferData(record.resource, 0, front_capacity * 48))
        subresource = rd.Subresource()
        controller.SetFrameEvent(sort.eventId, True)
        before = bytes(controller.GetTextureData(color.resource, subresource))
        controller.SetFrameEvent(resolve.eventId, True)
        after = bytes(controller.GetTextureData(color.resource, subresource))
        assert len(before) == len(after) == width * height * 8, 'Unexpected HDR target extent/format'
        maximum_error = total_error = 0.0
        covered = overlap = 0
        front_groups = {}
        identities = set()
        background_maximum = 0.0
        for y in range(height):
            for x in range(width):
                pixel = y * width + x
                background = list(struct.unpack_from('<4e', before, pixel * 8))
                background_maximum = max(background_maximum, *map(abs, background[:3]))
                page = metadata[24 + (y // 16) * columns + x // 16]
                layers = []
                if page < capacity:
                    dense = page * 256 + (y % 16) * 16 + x % 16
                    previous = None
                    for layer in range(3):
                        slot = dense * 3 + layer
                        depth, token = struct.unpack_from('<2I', keys, slot * 8)
                        if depth == 0xffffffff: break
                        assert previous is None or previous < (depth, token), 'Front keys are not strictly ordered'
                        previous = depth, token
                        words = struct.unpack_from('<12I', records, slot * 48)
                        assert words[:2] == (depth, token), 'Key and payload identities were torn'
                        identities.add(token)
                        rg = struct.unpack('<2e', struct.pack('<I', words[4]))
                        ba = struct.unpack('<2e', struct.pack('<I', words[5]))
                        tr = struct.unpack('<2e', struct.pack('<I', words[6]))
                        tb = struct.unpack('<2e', struct.pack('<I', words[7]))
                        if expected_surfaces:
                            actual_surface = rg + (ba[0],) + tr + (tb[0], ba[1])
                            matches = [i for i, expected in enumerate(expected_surfaces)
                                if max(abs(a-b) for a,b in zip(actual_surface,
                                    tuple(expected['radiance'])+tuple(expected['transmittance'])+(expected['coverage'],))) <= 1.0/1024.0]
                            assert len(matches) == 1, 'Record does not match an expected authored surface: '+str(actual_surface)
                            expected_counts[matches[0]] += 1
                        layers.append((rg + (ba[0],), tr + (tb[0],), ba[1], token))
                if layers:
                    assert pixel not in seen, 'Spatial batches double-composited a pixel'
                    seen.add(pixel)
                    covered += 1
                if len(layers) == 2:
                    overlap += 1
                    group = layers[0][3] // 2
                    front_groups[group] = front_groups.get(group, 0) + 1
                for radiance, transmission, coverage, _ in reversed(layers):
                    background[:3] = [c + t * b for c, t, b in zip(radiance, transmission, background[:3])]
                    background[3] = coverage + (1.0 - coverage) * background[3]
                actual = struct.unpack_from('<4e', after, pixel * 8)
                assert all(math.isfinite(value) for value in actual), 'Nonfinite resolved color'
                error = max(abs(a - b) for a, b in zip(actual[:3], background[:3]))
                maximum_error = max(maximum_error, error)
                total_error += error
        report.update(covered_pixels=covered, overlap_pixels=overlap, front_groups=front_groups,
            primitive_tokens=sorted(identities), maximum_rgb_error=maximum_error,
            mean_rgb_error=total_error/(width*height), maximum_background=background_maximum)
        if batch_index == 0: assert background_maximum < 1.0e-4, 'Media-free fixture background is not black'
        assert maximum_error <= 1.0/1024.0, 'GPU resolve differs from the independent packed C/T oracle'
        batch_results.append(dict(report))
    groups = {}
    for batch in batch_results:
        for group, count in batch['front_groups'].items(): groups[group] = groups.get(group, 0)+count
    covered = sum(batch['covered_pixels'] for batch in batch_results)
    overlap = sum(batch['overlap_pixels'] for batch in batch_results)
    assert covered > 0 and overlap > 0 and len(groups) == 2, 'Crossing meshes did not exchange front order'
    final_hash = hashlib.sha256(after).hexdigest()
    if expected_surfaces:
        assert all(expected_counts), 'An authored surface produced no retained records'
        report['expected_surface_record_counts'] = expected_counts
    reference = os.environ.get('TRANSPARENCY_REFERENCE_AUDIT')
    if reference:
        expected_hash = json.loads(Path(reference).read_text(encoding='utf-8-sig'))['final_hdr_sha256']
        assert final_hash == expected_hash, 'Batched image differs from the complete reference capture'
        report['reference_final_hdr_sha256'] = expected_hash
    totals = {name: sum(batch[name] for batch in batch_results) for name in
        ['active_pages', 'overflow_pages', 'capture_errors', 'capture_writes', 'protected_required',
         'protected_stored', 'protected_overflow_pixels', 'allocation_errors']}
    report.update(totals)
    report.update(status='passed', passed=True, batch_count=len(batch_results), batches=batch_results,
        covered_pixels=covered, overlap_pixels=overlap, front_groups=groups,
        primitive_tokens=sorted({token for batch in batch_results for token in batch['primitive_tokens']}),
        maximum_rgb_error=max(batch['maximum_rgb_error'] for batch in batch_results),
        mean_rgb_error=sum(batch['mean_rgb_error'] for batch in batch_results)/len(batch_results),
        maximum_background=batch_results[0]['maximum_background'], final_hdr_sha256=final_hash)
    module=os.environ.get('TRANSPARENCY_REFERENCE_RESOLVE_MODULE')
    if module:
        controller.SetFrameEvent(resolve.eventId,False)
        original=controller.GetPipelineState().GetShader(rd.ShaderStage.Compute)
        binary=Path(module).read_bytes()
        target,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,
            binary,rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
        assert target!=rd.ResourceId.Null(),messages
        targets.append(target);controller.ReplaceResource(original,target);replaced=original
        controller.SetFrameEvent(resolve.eventId,True)
        assert bytes(controller.GetTextureData(color.resource,rd.Subresource()))==after,'Original no-Glass resolve changed complete HDR'
        controller.RemoveReplacement(original);replaced=None
        controller.SetFrameEvent(resolve.eventId,True)
        assert bytes(controller.GetTextureData(color.resource,rd.Subresource()))==after
        report.update(original_no_glass_resolve_hdr_byte_equal=True,
            original_resolve_module_sha256=hashlib.sha256(binary).hexdigest(),restored_hdr_exact=True)
    exit_code = 0
except Exception:
    report.update(status='failed', passed=False, error=traceback.format_exc())
finally:
    if controller is not None:
        if replaced is not None:controller.RemoveReplacement(replaced)
        for target in targets:controller.FreeTargetResource(target)
    (output / 'transparency-audit.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    if controller is not None: controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
