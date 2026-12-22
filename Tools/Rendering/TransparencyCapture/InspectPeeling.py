"""只读审计完整保留/压力剥离的实际窗口、统计、FP32 延迟写回与最终 HDR。

qrenderdoc --python；必需 TRANSPARENCY_CAPTURE_FILE、TRANSPARENCY_AUDIT_OUTPUT、
TRANSPARENCY_EXPECT_PEELING(0/1)、TRANSPARENCY_CAPTURE_BUDGET_MIB。
可选 TRANSPARENCY_REFERENCE_PEEL_AUDIT 指定同一静态场景的已通过完整容量报告。
"""
import hashlib
import json
import math
import os
import re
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
capture = controller = None
exit_code = 1


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def descriptors(pipeline, reflection):
    result = {}
    for definitions, used in [(reflection.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
                             (reflection.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
        for item in used:
            if item.access.index < len(definitions):
                result[definitions[item.access.index].name] = item.descriptor
    return result


try:
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    actions = flatten(controller.GetRootActions())
    debug_messages = controller.GetDebugMessages()
    report['captured_debug_message_count'] = len(debug_messages)
    report['captured_vuid_types'] = sorted({vuid for message in debug_messages
        for vuid in re.findall(r'VUID-[A-Za-z0-9-]+', message.description)})
    dispatches = [a for a in actions if a.flags & rd.ActionFlags.Dispatch]
    groups, previous = [], None
    color = meta = None
    for action in dispatches:
        controller.SetFrameEvent(action.eventId, False)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        if reflection is None or not is_surface_resolve_resources(r.name for r in list(reflection.readOnlyResources)+list(reflection.readWriteResources)):
            previous = action.eventId
            continue
        bound = descriptors(pipeline, reflection)
        color = bound['transparencySceneColor']
        meta = next(value for name, value in bound.items() if 'metadata' in name.lower())
        region = struct.unpack_from('<4I', bytes(controller.GetVulkanPipelineState().pushconsts))
        if not groups or groups[-1]['region'] != region:
            groups.append({'region': region, 'events': [], 'before': previous})
        groups[-1]['events'].append(action.eventId)
        previous = action.eventId
    assert groups and color is not None and meta is not None, 'No real unified surface resolve'
    peeling = os.environ['TRANSPARENCY_EXPECT_PEELING'] == '1'
    total_writes = 0
    delayed = []
    regions = []
    width = height = 0
    for group in groups:
        controller.SetFrameEvent(group['events'][-1], True)
        frame = struct.unpack('<24I', bytes(controller.GetBufferData(meta.resource, 0, 96)))
        width, height, columns, tiles, pages, front, protected, stats_offset, active_offset, mode, rank, count_offset, state, peel, peels, payload, suffix, suffix_count, zero0, zero1, media, reserved0, reserved1, reserved2 = frame
        assert bool(state) == peeling and mode == 4 and rank == 0 and payload == suffix == suffix_count == zero0 == zero1 == media == reserved0 == reserved1 == reserved2 == 0
        assert len(group['events']) == peels and peel+1 == peels
        stats = struct.unpack('<8I', bytes(controller.GetBufferData(meta.resource, stats_offset*4, 32)))
        assert stats[1] == stats[2] == stats[6] == stats[7] == 0, 'Incomplete capture: '+str(stats)
        assert stats[4] == stats[5], 'Protected capture was truncated'
        if peeling: assert protected == stats[4] == stats[5] == 0
        pixels = front//3
        scratch, count = 0, pixels
        while count > 256:
            count = (count+255)//256
            scratch += count
        state_start = count_offset+3*pixels+scratch
        if peeling: assert state == state_start
        metadata_bytes = next(buffer.length for buffer in controller.GetBuffers() if buffer.resourceId==meta.resource)
        logical_bytes = metadata_bytes+(front+protected)*(8+48)
        assert logical_bytes <= int(os.environ['TRANSPARENCY_CAPTURE_BUDGET_MIB'])*1024*1024
        total_writes += stats[3]
        regions.append(dict(region=group['region'], peels=peels, capture_writes=stats[3],
            logical_bytes_per_slot=logical_bytes, stats=stats))
        if peeling and peels > 1 and stats[3] and len(delayed) < 2:
            controller.SetFrameEvent(group['before'], True)
            before = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
            controller.SetFrameEvent(group['events'][0], True)
            first = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
            initial_stats = struct.unpack('<8I', bytes(controller.GetBufferData(meta.resource, stats_offset*4, 32)))
            assert initial_stats[3] > 0, 'Delay check did not process real surface records'
            assert before == first, 'An intermediate peel rounded or published SceneColor'
            controller.SetFrameEvent(output_after(attachment_events(controller,rd,actions),group['events'][-1]),True)
            final = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
            changed = sum(before[i:i+8] != final[i:i+8] for i in range(0, len(before), 8))
            assert changed > 0, 'Final peel did not publish real surface contributions'
            delayed.append(dict(region=group['region'], first_peel_writes=initial_stats[3],
                hdr_unchanged=True, final_changed_pixels=changed))
    assert total_writes > 3 and (not peeling or delayed), 'Blank frame cannot establish peeling equivalence'
    visits = bytearray(width*height)
    for group in groups:
        x, y, w, h = group['region']
        assert w and h and x+w <= width and y+h <= height
        for row in range(y, y+h):
            for col in range(x, x+w): visits[row*width+col] += 1
    assert all(v <= 1 for v in visits), 'Resolve windows repeated a pixel'
    cropped = any(v == 0 for v in visits)
    controller.SetFrameEvent(groups[0]['before'], True)
    background = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
    controller.SetFrameEvent(attachment_events(controller,rd,actions)[-1],True)
    hdr = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
    assert len(hdr) == width*height*8, 'Expected full RGBA16F output'
    values = list(struct.iter_unpack('<4e', hdr))
    assert all(math.isfinite(v) for pixel in values for v in pixel)
    active_pixels = sum(max(abs(v-b) for v, b in zip(pixel[:3], values[0][:3])) > 0.001 for pixel in values)
    assert active_pixels > 0, 'Uniform fog image cannot establish surface equivalence'
    final_hash = hashlib.sha256(hdr).hexdigest()
    reference_path = os.environ.get('TRANSPARENCY_REFERENCE_PEEL_AUDIT')
    if reference_path:
        reference = json.loads(Path(reference_path).read_text(encoding='utf-8'))
        assert reference['passed'] and reference['total_capture_writes'] == total_writes
        assert reference['width'] == width and reference['height'] == height
        assert reference['final_hdr_sha256'] == final_hash, 'Pressure output differs from complete retention'
    if cropped:
        # Cropping needs a previous complete-view oracle, including the exact
        # record count and whole HDR. A cropped image alone cannot prove that
        # the geometry coverage producer did not omit a surface.
        assert reference_path and all(v['region'] for v in reference['windows'])
        reference_visits = bytearray(width*height)
        for window in reference['windows']:
            x, y, w, h = window['region']
            for row in range(y, y+h):
                for col in range(x, x+w): reference_visits[row*width+col] += 1
        assert all(v == 1 for v in reference_visits), 'Coverage oracle was itself cropped'
        assert len(background) == len(hdr)
        assert all(visits[i] or background[i*8:(i+1)*8] == hdr[i*8:(i+1)*8]
                   for i in range(width*height)), 'Resolve modified a pixel outside its windows'
    report.update(status='audited', passed=True, peeling=peeling, width=width, height=height,
        windows=regions, resolve_dispatches=sum(len(g['events']) for g in groups),
        total_capture_writes=total_writes, nonuniform_pixels_vs_corner=active_pixels,
        delayed_hdr_checks=delayed, final_hdr_sha256=final_hash,
        reference_matched=bool(reference_path), cropped=cropped, resolved_pixels=sum(v != 0 for v in visits),
        outside_coverage_unchanged=True if cropped else None)
    exit_code = 0
except Exception:
    report.update(status='failed', passed=False, error=traceback.format_exc())
finally:
    (output/'peel-audit.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    if controller is not None: controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
