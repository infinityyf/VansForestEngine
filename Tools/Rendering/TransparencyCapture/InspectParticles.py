"""Read-only audit of the actual particle records, media prefix and HDR resolve.

Run with qrenderdoc --python, TRANSPARENCY_CAPTURE_FILE,
TRANSPARENCY_AUDIT_OUTPUT and TRANSPARENCY_PREFIX_SHADER_DIR. The static grid
created by CreateValidationProject.py --particles has scalar fog extinction.
Diagnostic shaders use the production media-owner query; Python independently
composes the packed affine surface operators over the captured background.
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
report = {'status': 'opening', 'batches': []}
capture = controller = None
targets = {}
replacement = None
exit_code = 1


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def family(reflection):
    names = {r.name for r in reflection.readOnlyResources}
    if 'positiveAxesTex' in names: return 'SixWay'
    if 'ribbonTexture' in names: return 'RibbonSoft' if 'sceneDepth' in names else 'Ribbon'
    if 'colorTexture' in names: return 'CardSoft' if 'sceneDepth' in names else 'Card'
    if 'particleTex' in names: return 'Billboard'
    raise AssertionError('Unexpected captured material: '+str(names))


def descriptors(pipeline, reflection):
    result = {}
    for definitions, used in [(reflection.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
                             (reflection.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
        for item in used:
            if item.access.index < len(definitions):
                result[definitions[item.access.index].name] = item.descriptor
    return result


def unpack_record(words):
    rg = struct.unpack('<2e', struct.pack('<I', words[4]))
    ba = struct.unpack('<2e', struct.pack('<I', words[5]))
    tr = struct.unpack('<2e', struct.pack('<I', words[6]))
    tb = struct.unpack('<2e', struct.pack('<I', words[7]))
    return rg+(ba[0],), tr+(tb[0],), ba[1], tb[1]


try:
    capture = rd.OpenCaptureFile()
    result = capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None)
    assert result == rd.ResultCode.Succeeded, str(result)
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    actions = flatten(controller.GetRootActions())
    draws = []
    capture_stages = []
    for action in actions:
        if not action.flags & rd.ActionFlags.Drawcall: continue
        controller.SetFrameEvent(action.eventId, False)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Pixel)
        if reflection is None or not any('SurfaceRecords' in r.name for r in reflection.readWriteResources): continue
        kind = family(reflection)
        push = bytes(controller.GetVulkanPipelineState().pushconsts)
        base, per_instance, motion_offset, motion_available = struct.unpack_from('<4I', push, 80)
        assert action.numIndices%3 == 0 and per_instance == action.numIndices//3
        assert motion_available == 1 and action.numInstances > 0
        vertex = pipeline.GetShaderReflection(rd.ShaderStage.Vertex)
        histories = [item.descriptor
            for definitions, used in [(vertex.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Vertex)),
                                     (vertex.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Vertex))]
            for item in used if item.access.index < len(definitions)
            and definitions[item.access.index].name.startswith('ParticleRenderHistory')]
        assert len(histories) == 1, 'Actual particle history descriptor is missing'
        history = histories[0]
        assert motion_offset >= 4 and history.byteSize >= (motion_offset+4)*4
        parameters = [item.descriptor
            for definitions, used in [(vertex.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Vertex)),
                                     (vertex.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Vertex))]
            for item in used if item.access.index < len(definitions)
            and definitions[item.access.index].name.startswith('TransparencyParameters')]
        assert len(parameters) == 1
        parameter = parameters[0]
        frame = struct.unpack('<24I', bytes(controller.GetBufferData(parameter.resource, parameter.byteOffset, 96)))
        assert 1 <= frame[9] <= 5 and frame[10] < 3
        capture_stages.append({'event': action.eventId, 'mode': frame[9], 'rank': frame[10], 'base': base})
        if any(d['base'] == base for d in draws): continue
        draws.append({'event': action.eventId, 'family': kind, 'base': base,
                      'triangles_per_instance': per_instance, 'instances': action.numInstances,
                      'motion_offset_words': motion_offset, 'history_bytes': history.byteSize,
                      'end': base+per_instance*action.numInstances})
    assert len(draws) == 10, 'Static grid must draw all ten particle operators'
    ordered = sorted(draws, key=lambda d: d['base'])
    cursor = 0
    for draw in ordered:
        assert draw['base'] == cursor, 'Frozen primitive intervals overlap or have gaps'
        cursor = draw['end']
    assert {d['family'] for d in draws} == {'Billboard', 'Card', 'CardSoft', 'SixWay', 'Ribbon', 'RibbonSoft'}
    assert next(d for d in draws if d['family'] == 'Billboard')['instances'] == 2
    report.update(draws=draws, primitive_count=cursor)
    dispatches = [a for a in actions if a.flags & rd.ActionFlags.Dispatch]
    resolves = []
    for index, action in enumerate(dispatches):
        controller.SetFrameEvent(action.eventId, False)
        reflection = controller.GetPipelineState().GetShaderReflection(rd.ShaderStage.Compute)
        if is_surface_resolve_resources(r.name for r in list(reflection.readOnlyResources)+list(reflection.readWriteResources)):
            assert index > 0
            resolves.append((dispatches[index-1], action))
    assert resolves, 'No production surface resolve'
    report['capture_draw_count'] = len(capture_stages)
    report['capture_stages'] = capture_stages
    assert all(any(stage['mode'] == 4 and stage['base'] == draw['base'] for stage in capture_stages)
        for draw in draws), 'A particle operator never reached the actual capture stage'
    seen = set()
    token_pixels = {}
    operator_pixels = {}
    motion_by_family = {}
    maximum_error = maximum_alpha_error = maximum_scattering = 0.0
    minimum_transmission = 1.0
    for batch_index, (sort, resolve) in enumerate(resolves):
        controller.SetFrameEvent(resolve.eventId, True)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        bound = descriptors(pipeline, reflection)
        find = lambda fragment: next(d for n, d in bound.items() if fragment.lower() in n.lower())
        meta, key, record, color = [find(s) for s in ('Metadata', 'FrontKeys', 'SurfaceRecords', 'SceneColor')]
        frame = struct.unpack('<24I', bytes(controller.GetBufferData(meta.resource, 0, 96)))
        assert frame[12] == 0, 'Use a peeling-aware audit for streamed captures'
        assert frame[20] == frame[21] == 0, "Use InspectCloudCuts for Cloud-enabled fixtures"
        width, height, columns, tiles, capacity, front_capacity, protected_capacity, stats_offset, active_offset, mode, rank, count_offset = frame[:12]
        assert mode == 4 and rank == 0 and width and height
        pixels = front_capacity//3
        count, scratch = pixels, 0
        while count > 256:
            count = (count+255)//256
            scratch += count
        byte_count = (count_offset+pixels*3+scratch)*4
        metadata = struct.unpack('<'+str(byte_count//4)+'I', bytes(controller.GetBufferData(meta.resource, 0, byte_count)))
        stats = metadata[stats_offset:stats_offset+8]
        assert stats[1] == stats[2] == stats[6] == stats[7] == 0, 'Capture incomplete: '+str(stats)
        assert stats[4] == stats[5] <= protected_capacity
        used_front = stats[0]*256*3
        keys = bytes(controller.GetBufferData(key.resource, 0, used_front*8))
        records = bytes(controller.GetBufferData(record.resource, 0, used_front*48))
        deep_keys = bytes(controller.GetBufferData(key.resource, front_capacity*8, stats[4]*8)) if stats[4] else b''
        deep_records = bytes(controller.GetBufferData(record.resource, front_capacity*48, stats[4]*48)) if stats[4] else b''
        layers_by_pixel = {}
        deep_intervals = []
        fronts = deeps = max_layers = 0
        for y in range(height):
            for x in range(width):
                page = metadata[24+(y//16)*columns+x//16]
                if page == 0xffffffff: continue
                assert page < stats[0] <= capacity, 'Invalid page'
                dense = page*256+(y%16)*16+x%16
                front = []
                for layer in range(3):
                    slot = dense*3+layer
                    identity = struct.unpack_from('<2I', keys, slot*8)
                    if identity[0] == 0xffffffff: break
                    words = struct.unpack_from('<12I', records, slot*48)
                    assert words[:2] == identity, 'Front key/payload identity torn'
                    front.append(words)
                deep_count = metadata[count_offset+dense]
                offset = metadata[count_offset+pixels+dense]
                assert metadata[count_offset+2*pixels+dense] == deep_count
                assert offset+deep_count <= stats[4]
                if deep_count:
                    assert len(front) == 3
                    deep_intervals.append((offset, offset+deep_count))
                deep = []
                for layer in range(deep_count):
                    slot = offset+layer
                    identity = struct.unpack_from('<2I', deep_keys, slot*8)
                    words = struct.unpack_from('<12I', deep_records, slot*48)
                    assert words[:2] == identity, 'Protected key/payload identity torn'
                    deep.append(words)
                layers = front+deep
                if not layers: continue
                pixel = y*width+x
                assert pixel not in seen, 'Spatial batches composed the same pixel twice'
                seen.add(pixel)
                identities = [w[:2] for w in layers]
                assert all(a < b for a, b in zip(identities, identities[1:])), 'Retained order is not strict'
                assert len(set(identities)) == len(identities)
                for words in layers:
                    token = words[1]
                    assert token < cursor and words[2]&0x00ffffff == 2
                    assert words[2]&0x01000000 and words[11] == 0
                    assert math.isfinite(struct.unpack('<f', struct.pack('<I', words[0]))[0])
                    assert struct.unpack('<f', struct.pack('<I', words[9]))[0] > 0
                    motion = struct.unpack('<2e', struct.pack('<I', words[8]))
                    assert all(math.isfinite(v) for v in motion)
                    kind = next(d['family'] for d in draws if d['base'] <= token < d['end'])
                    counts = motion_by_family.setdefault(kind, {'records': 0, 'valid': 0, 'nonzero': 0, 'unstable': 0})
                    counts['records'] += 1
                    counts['valid'] += bool(words[10]&1)
                    counts['nonzero'] += bool(words[10]&1 and any(v != 0 for v in motion))
                    counts['unstable'] += bool(words[10]&4)
                    c, t, coverage, alpha = unpack_record(words)
                    assert all(math.isfinite(v) for v in c+t+(coverage, alpha)) and 0 <= coverage <= 1
                    assert max(t)-min(t) == 0
                    if words[2]&0x02000000:
                        operator = 'additive' if alpha == 0 else 'gain' if alpha < 0 else 'half'
                        expected_alpha = {'additive': 0, 'gain': -coverage, 'half': .5*coverage}[operator]
                    else:
                        operator, expected_alpha = 'alpha', coverage
                    assert abs(alpha-expected_alpha) < .001
                    assert abs(t[0]-(1-alpha)) < .001
                    token_pixels[token] = token_pixels.get(token, 0)+1
                    operator_pixels[operator] = operator_pixels.get(operator, 0)+1
                layers_by_pixel[pixel] = layers
                fronts += len(front)
                deeps += len(deep)
                max_layers = max(max_layers, len(layers))
        assert fronts+deeps == stats[3] and deeps == stats[4], 'Lost captured records'
        end = 0
        for begin, next_end in sorted(deep_intervals):
            assert begin == end, 'Protected allocations overlap or have holes'
            end = next_end
        assert end == stats[4]
        original = pipeline.GetShader(rd.ShaderStage.Compute)
        controller.SetFrameEvent(sort.eventId, True)
        before = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
        controller.SetFrameEvent(resolve.eventId, True)
        controller.SetFrameEvent(output_after(attachment_events(controller,rd,actions),resolve.eventId),True)
        after = bytes(controller.GetTextureData(color.resource, rd.Subresource()))
        assert len(before) == len(after) == width*height*8
        prefixes = []
        for layer in range(max_layers):
            if layer not in targets:
                source = (Path(os.environ['TRANSPARENCY_PREFIX_SHADER_DIR'])/('prefix_'+str(layer)+'.spv')).read_bytes()
                target, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV, source,
                    rd.ShaderCompileFlags(), rd.ShaderStage.Compute)
                assert target != rd.ResourceId.Null(), messages
                targets[layer] = target
            controller.ReplaceResource(original, targets[layer])
            replacement = original
            controller.SetFrameEvent(resolve.eventId, True)
            prefixes.append(bytes(controller.GetTextureData(color.resource, rd.Subresource())))
            controller.RemoveReplacement(original)
            replacement = None
        batch_error = batch_alpha = 0.0
        for pixel in range(width*height):
            background = list(struct.unpack_from('<4e', before, pixel*8))
            layers = layers_by_pixel.get(pixel, [])
            for layer in range(len(layers)-1, -1, -1):
                words = layers[layer]
                c, t, coverage, alpha = unpack_record(words)
                prefix = struct.unpack_from('<4e', prefixes[layer], pixel*8)
                assert all(math.isfinite(v) and v >= 0 for v in prefix) and prefix[3] <= 1
                maximum_scattering = max(maximum_scattering, *prefix[:3])
                minimum_transmission = min(minimum_transmission, prefix[3])
                background[:3] = [prefix[3]*c[i]+(0 if words[2]&0x02000000 else (1-t[i])*prefix[i])+t[i]*background[i] for i in range(3)]
                background[3] = alpha+(1-alpha)*background[3]
            actual = struct.unpack_from('<4e', after, pixel*8)
            assert all(math.isfinite(v) for v in actual), 'Nonfinite HDR resolve'
            if not layers:
                assert tuple(background) == actual, 'Resolve changed an empty pixel'
            batch_error = max(batch_error, *(abs(a-b) for a, b in zip(actual[:3], background[:3])))
            batch_alpha = max(batch_alpha, abs(actual[3]-background[3]))
        maximum_error = max(maximum_error, batch_error)
        maximum_alpha_error = max(maximum_alpha_error, batch_alpha)
        batch = {'index': batch_index, 'resolve_event': resolve.eventId, 'covered_pixels': len(layers_by_pixel),
                 'front_records': fronts, 'protected_records': deeps, 'maximum_layers': max_layers,
                 'active_tile_capacity': capacity, 'protected_record_capacity': protected_capacity,
                 'pool_bytes_one_slot': byte_count+(front_capacity+protected_capacity)*56,
                 'statistics': stats, 'maximum_rgb_error': batch_error, 'maximum_alpha_error': batch_alpha}
        report['batches'].append(batch)
        (output/'particle-audit-progress.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
        assert batch_error <= .002 and batch_alpha <= .002, 'GPU differs from independent packed/prefix oracle'
    assert len(seen) > 0 and all(v > 0 for v in operator_pixels.values())
    assert set(operator_pixels) == {'alpha', 'additive', 'half', 'gain'}
    assert maximum_scattering > 0 and minimum_transmission < 1, 'Fog policy was not exercised'
    if os.environ.get('TRANSPARENCY_EXPECT_MOVING_PARTICLES') == '1':
        assert all(v['valid'] == v['records'] and v['nonzero'] > 0 for v in motion_by_family.values()), 'Moving particle history did not reach actual records'
    assert all(any(token in token_pixels for token in range(d['base'], d['end'])) for d in draws), 'A particle cell was invisible'
    billboard = next(d for d in draws if d['family'] == 'Billboard')
    assert all(token in token_pixels for token in range(billboard['base'], billboard['end'])), 'Per-instance primitive identity missing'
    report.update(status='audited', passed=True, covered_pixels=len(seen), token_pixels=token_pixels,
        operator_pixels=operator_pixels, motion_by_family=motion_by_family, maximum_rgb_error=maximum_error,
        maximum_alpha_error=maximum_alpha_error, maximum_prefix_scattering=maximum_scattering,
        minimum_prefix_transmission=minimum_transmission, final_hdr_sha256=hashlib.sha256(after).hexdigest(),
        prefix_readback_format='RGBA16F, RGB=S and A=scalar T', tolerance=.002)
    reference_path = os.environ.get('TRANSPARENCY_REFERENCE_PARTICLE_AUDIT')
    if reference_path:
        reference = json.loads(Path(reference_path).read_text(encoding='utf-8-sig'))
        assert reference['passed'], 'Reference particle capture did not pass its audit'
        report['reference_final_hdr_sha256'] = reference['final_hdr_sha256']
        report['reference_batch_count'] = len(reference['batches'])
        assert report['final_hdr_sha256'] == reference['final_hdr_sha256'], 'Capacity change altered the complete particle HDR'
    exit_code = 0
except Exception:
    report.update(status='failed', passed=False, error=traceback.format_exc())
finally:
    (output/'particle-audit.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    if controller is not None:
        if replacement is not None: controller.RemoveReplacement(replacement)
        for target in targets.values(): controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
