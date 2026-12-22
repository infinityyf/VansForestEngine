"""Read-only native Hair capture audit, run with qrenderdoc --python.

Checks real retained identities/tau, complete full/peeled collection, the old
ShortCut mean/coverage equation and the independent ordered event equation.
The isolated fixture contains Hair and an opaque background; media may be on.
"""
import hashlib
import gzip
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
from CaptureOutput import attachment_events, surface_transmission, resolve_state_words


output = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
report = {'status': 'opening', 'passed': False,
    'audit_sha256': hashlib.sha256((Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT']) /
        'Tools/Rendering/TransparencyCapture/InspectHairEvents.py').read_bytes()).hexdigest()}
capture = controller = None
replacements = {}
replaced = None
exit_code = 1
EMPTY = 0xffffffff
STATE_WORDS = resolve_state_words(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def fp32(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def draw_instances(pipeline, action):
    # 读取实际提交的公共 16 B 实例记录；不能假定 token 顺序就是原 blend 顺序。
    reflection = pipeline.GetShaderReflection(rd.ShaderStage.Vertex)
    for definitions, used in [(reflection.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Vertex)),
            (reflection.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Vertex))]:
        for item in used:
            if item.access.index >= len(definitions) or 'drawinstance' not in definitions[item.access.index].name.lower():
                continue
            descriptor = item.descriptor
            data = bytes(controller.GetBufferData(descriptor.resource,
                descriptor.byteOffset + action.instanceOffset * 16, action.numInstances * 16))
            assert len(data) == action.numInstances * 16, 'Incomplete original draw instances'
            return list(struct.iter_unpack('<4I', data))
    raise AssertionError('Missing public draw-instance data')


def half_ulp(value):
    # The production target is RGBA16F. Permit two representable steps for
    # FP32 sum/product ordering and the final device float-to-half conversion.
    value = abs(value)
    return max(2.0**-24, 2.0**(math.floor(math.log2(value))-10)) if value else 2.0**-24


try:
    capture = rd.OpenCaptureFile()
    result = capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None)
    assert result == rd.ResultCode.Succeeded, str(result)
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    textures = {r.resourceId: r for r in controller.GetTextures()}
    actions = flatten(controller.GetRootActions())
    resolves = []
    optical = None
    hair_lighting_draws = []
    visibility_instances, capture_instances = [], {}
    for action in actions:
        if action.flags & rd.ActionFlags.Drawcall:
            controller.SetFrameEvent(action.eventId, False)
            pipeline = controller.GetPipelineState()
            reflection = pipeline.GetShaderReflection(rd.ShaderStage.Pixel)
            sampled = {r.name for r in reflection.readOnlyResources} if reflection else set()
            if 'hairAlpha' in sampled and any('metadata' in r.name.lower() for r in reflection.readWriteResources):
                for row in draw_instances(pipeline, action):
                    key = (*row[:3], action.numIndices // 3)
                    assert key not in capture_instances or capture_instances[key] == row[3], 'Capture token base changed'
                    capture_instances[key] = row[3]
            if 'hairAlbedo' in sampled and 'hairRoughness' in sampled:
                if not resolves: hair_lighting_draws.append(action.eventId)
            for target in pipeline.GetOutputTargets():
                texture = textures.get(target.resource)
                if 'hairAlpha' in sampled and 'hairAlbedo' not in sampled and texture and \
                        texture.format.compType == rd.CompType.Float and texture.format.compCount == 1 and \
                        texture.format.compByteWidth == 4:
                    optical = target.resource
                    visibility_instances.extend((*row[:3], action.numIndices // 3)
                        for row in draw_instances(pipeline, action))
        if action.flags & rd.ActionFlags.Dispatch:
            controller.SetFrameEvent(action.eventId, False)
            pipeline = controller.GetPipelineState()
            reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
            if reflection and is_surface_resolve_resources(r.name for r in list(reflection.readOnlyResources)+list(reflection.readWriteResources)):
                resolves.append(action)
    assert resolves and optical is not None and hair_lighting_draws, 'Missing real Hair frontend/resolve'
    assert visibility_instances and len(set(visibility_instances)) == len(visibility_instances), 'Ambiguous original Hair instance identity'
    assert all(key in capture_instances for key in visibility_instances), 'Original Hair instance missing from capture'
    tau_ranges = [(capture_instances[key], key[3], order) for order, key in enumerate(visibility_instances)]
    def tau_order(record):
        found = [(order, record[1]-base) for base, count, order in tau_ranges if base <= record[1] < base+count]
        assert len(found) == 1, 'Hair token has no unique original draw/instance/primitive order'
        return found[0]
    windows, unique, background, prefixes = {}, {}, None, {}
    linear_states, state_flags = {}, {}
    accumulation = optical_depth = None
    writes = 0
    for action in resolves:
        controller.SetFrameEvent(action.eventId, True)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        descriptors = {}
        for definitions, used in [(reflection.readOnlyResources,pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
                                 (reflection.readWriteResources,pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
            for item in used:
                if item.access.index < len(definitions):
                    descriptors[definitions[item.access.index].name] = item.descriptor
        def resource(fragment):
            matches = [value for name,value in descriptors.items() if fragment.lower() in name.lower()]
            assert len(matches) == 1, (fragment,list(descriptors))
            return matches[0]
        meta = resource('Metadata')
        keys = resource('FrontKeys')
        records = resource('SurfaceRecords')
        color = descriptors['transparencySceneColor']
        hair = descriptors['transparencyHairLighting']
        data = bytes(controller.GetBufferData(meta.resource,0,0))
        words = struct.unpack('<'+str(len(data)//4)+'I',data)
        frame = words[:24]
        width,height,columns,tiles,capacity,front,protected,stats_offset,active,mode,rank,counts = frame[:12]
        assert mode == 4 and not frame[15], 'This oracle expects Hair-only (no Glass) capture'
        stats = words[stats_offset:stats_offset+8]
        assert stats[1] == stats[2] == stats[6] == stats[7] == 0, 'Incomplete collection'
        assert stats[4] == stats[5], 'Missing protected Hair records'
        raw_keys = bytes(controller.GetBufferData(keys.resource,0,0))
        raw_records = bytes(controller.GetBufferData(records.resource,0,0))
        # Push constants are reflected separately from descriptor constant blocks.
        vk = controller.GetVulkanPipelineState()
        push_data = bytes(vk.pushconsts)
        x,y,w,h,phase,_,state_offset,_ = struct.unpack_from('<8I',push_data)
        assert phase == 0 and x+w <= width and y+h <= height
        key = x,y,w,h
        if key not in windows:
            windows[key] = {'rounds':0,'peel_count':frame[14],'writes':0}
        if background is None:
            controller.SetFrameEvent(action.eventId-1,True)
            background = bytes(controller.GetTextureData(color.resource,rd.Subresource()))
            controller.SetFrameEvent(action.eventId,True)
        windows[key]['rounds'] += 1
        round_writes = stats[3]-windows[key]['writes']
        windows[key]['writes'] = stats[3]
        writes += round_writes
        if accumulation is None:
            accumulation = bytes(controller.GetTextureData(hair.resource,rd.Subresource()))
            optical_depth = bytes(controller.GetTextureData(optical,rd.Subresource()))
        pixels = front//3
        found = deep_found = 0
        for py in range(y,y+h):
            for px in range(x,x+w):
                page = words[24+(py//16)*columns+px//16]
                if page == EMPTY: continue
                assert page < capacity, 'Invalid active page'
                dense = page*256+(py%16)*16+px%16
                state_base = state_offset+dense*STATE_WORDS
                if not frame[12] or frame[13]+1 == frame[14]:
                    state_flags[py*width+px] = words[state_base+4]
                    linear_states[py*width+px] = tuple(fp32(v) for v in words[state_base+5:state_base+9])
                slots = []
                for layer in range(3):
                    slot = dense*3+layer
                    if struct.unpack_from('<I',raw_keys,slot*8)[0] == EMPTY: break
                    slots.append(slot)
                if not frame[12]:
                    count, offset = words[counts+dense],words[counts+pixels+dense]
                    assert count <= protected and offset <= protected-count
                    assert words[counts+pixels*2+dense] == count
                    slots.extend(range(front+offset,front+offset+count))
                    deep_found += count
                for slot in slots:
                    record = struct.unpack_from('<12I',raw_records,slot*48)
                    stored_key = struct.unpack_from('<2I',raw_keys,slot*8)
                    if frame[12]: stored_key = 0x3f800000-stored_key[0],0xfffffffe-stored_key[1]
                    assert record[:2] == stored_key, 'Torn record identity'
                    assert record[2] in (1,4), 'Unexpected feature in Hair/surface fixture'
                    if (record[2] & 0xffff) == 4:
                        tau = fp32(record[3])
                        assert math.isfinite(tau) and 0 < tau <= -math.log(1e-7)+1e-5
                    identity = py*width+px,record[1]
                    assert identity not in unique, 'Hair fragment replayed twice'
                    unique[identity] = record
                    found += 1
        assert found == round_writes and deep_found == stats[4], 'Lost retained records'
        ordinary = [(identity,record) for identity,record in unique.items()
            if (record[2] & 0xffff) == 1 and x <= identity[0]%width < x+w and y <= identity[0]//width < y+h]
        if ordinary:
            assert frame[12] == 0, 'Prefix replacement oracle requires full-retention windows'
            if frame[20]:
                assert words[-1] == 0, 'Media query or Hair fragment prefix failed'
                for identity,record in ordinary:
                    assert record[11] != EMPTY
                    offset = frame[20]+record[11]*12
                    value = tuple(fp32(v) for v in words[offset:offset+6])
                    assert all(math.isfinite(v) and v >= 0 for v in value) and max(value[3:]) <= 1
                    prefixes[identity] = value
                continue
            layer_map = {}
            pixel_records = {}
            for identity,record in unique.items():
                pixel = identity[0]
                if x <= pixel%width < x+w and y <= pixel//width < y+h:
                    pixel_records.setdefault(pixel,[]).append(record)
            for pixel,values in pixel_records.items():
                for layer,record in enumerate(sorted(values,key=lambda v:v[:2])):
                    if (record[2] & 0xffff) == 1: layer_map.setdefault(layer,[]).append((pixel,record[1]))
            original = pipeline.GetShader(rd.ShaderStage.Compute)
            for layer,identities in layer_map.items():
                if layer not in replacements:
                    source = Path(os.environ['TRANSPARENCY_HAIR_PREFIX_SHADER_DIR'])/('prefix_'+str(layer)+'.spv')
                    target,messages = controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,source.read_bytes(),
                        rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
                    assert target != rd.ResourceId.Null(), messages
                    replacements[layer] = target
                controller.ReplaceResource(original,replacements[layer])
                replaced = original
                controller.SetFrameEvent(action.eventId,True)
                prefix_image = bytes(controller.GetTextureData(color.resource,rd.Subresource()))
                controller.RemoveReplacement(original)
                replaced = None
                for identity in identities:
                    value = struct.unpack_from('<4e',prefix_image,identity[0]*8)
                    assert all(math.isfinite(v) and v >= 0 for v in value) and value[3] <= 1
                    prefixes[identity] = value[:3]+(value[3],)*3
    controller.SetFrameEvent(attachment_events(controller,rd,actions)[-1],True)
    after = bytes(controller.GetTextureData(color.resource,rd.Subresource()))
    assert all(v['rounds'] == v['peel_count'] for v in windows.values()), 'Incomplete peel/window traversal'
    assert len(unique) == writes > 0
    assert len(background) == len(after) == len(accumulation) == width*height*8
    assert len(optical_depth) == width*height*4
    by_pixel = {}
    for (pixel,token), record in unique.items():
        by_pixel.setdefault(pixel,[]).append(record)
    maximum_event_ulps = maximum_baseline_ulps = maximum_tau_error = maximum_tau_fp64_error = 0.0
    maximum_linear_event_ulps = maximum_linear_baseline_ulps = maximum_general_attachment_ulps = 0.0
    changed = deep_pixels = empty_unchanged = interleaved_pixels = old_order_differs = 0
    mixed = bool(prefixes)
    for pixel in range(width*height):
        original = struct.unpack_from('<4e',background,pixel*8)
        actual = struct.unpack_from('<4e',after,pixel*8)
        assert all(math.isfinite(v) for v in actual), 'Nonfinite HDR'
        layers = sorted(by_pixel.get(pixel,[]),key=lambda v:v[:2],reverse=True)
        if not layers:
            assert actual == original, 'Empty pixel changed'
            empty_unchanged += 1
            continue
        acc = struct.unpack_from('<4e',accumulation,pixel*8)
        total_tau = struct.unpack_from('<f',optical_depth,pixel*4)[0]
        hair_layers = sorted((v for v in layers if (v[2] & 0xffff) == 4), key=tau_order)
        assert state_flags[pixel] & 3 == 3, 'Missing completed active resolve state'
        linear = linear_states[pixel]
        assert all(math.isfinite(v) for v in linear), 'Nonfinite linear resolve state'
        reference_tau = 0.0
        for record in hair_layers:
            reference_tau = struct.unpack('<f', struct.pack('<f', reference_tau + fp32(record[3])))[0]
        maximum_tau_error = max(maximum_tau_error,abs(total_tau-reference_tau))
        maximum_tau_fp64_error = max(maximum_tau_fp64_error,abs(total_tau-sum(fp32(v[3]) for v in hair_layers)))
        mean = [v/acc[3] for v in acc[:3]] if acc[3] > 0.0001 else [0.0]*3
        expected = list(original)
        for record in layers:
            if (record[2] & 0xffff) == 4:
                t = math.exp(-fp32(record[3])) if acc[3] > 0.0001 else 1.0
                expected[:3] = [mean[i]*(1-t)+t*expected[i] for i in range(3)]
                expected[3] = (1-t)+t*expected[3]
            else:
                rg = struct.unpack('<2e',struct.pack('<I',record[4]))
                ba = struct.unpack('<2e',struct.pack('<I',record[5]))
                tr = struct.unpack('<2e',struct.pack('<I',record[6]))
                tb = struct.unpack('<2e',struct.pack('<I',record[7]))
                c,t = rg+(ba[0],),surface_transmission(record)
                prefix = prefixes[pixel,record[1]]
                expected[:3] = [prefix[3+i]*c[i]+(1-t[i])*prefix[i]+t[i]*expected[i] for i in range(3)]
                expected[3] = tb[1]+(1-tb[1])*expected[3]
        t = math.exp(-total_tau) if acc[3] > 0.0001 else 1.0
        baseline = [mean[i]*(1-t)+t*original[i] for i in range(3)]+[(1-t)+t*original[3]]
        for record in layers:
            if (record[2] & 0xffff) != 1: continue
            rg = struct.unpack('<2e',struct.pack('<I',record[4]))
            ba = struct.unpack('<2e',struct.pack('<I',record[5]))
            tr = struct.unpack('<2e',struct.pack('<I',record[6]))
            tb = struct.unpack('<2e',struct.pack('<I',record[7]))
            c,t = rg+(ba[0],),surface_transmission(record)
            prefix = prefixes[pixel,record[1]]
            baseline[:3] = [prefix[3+i]*c[i]+(1-t[i])*prefix[i]+t[i]*baseline[i] for i in range(3)]
            baseline[3] = tb[1]+(1-tb[1])*baseline[3]
            near = any((v[2] & 0xffff) == 4 and v[:2] < record[:2] for v in layers)
            far = any((v[2] & 0xffff) == 4 and v[:2] > record[:2] for v in layers)
            interleaved_pixels += near and far
        for observed,ref,old in zip(actual,expected,baseline):
            maximum_event_ulps = max(maximum_event_ulps,abs(observed-ref)/half_ulp(ref))
            maximum_baseline_ulps = max(maximum_baseline_ulps,abs(observed-old)/half_ulp(old))
        for observed,ref,old in zip(linear,expected,baseline):
            maximum_linear_event_ulps = max(maximum_linear_event_ulps,abs(observed-ref)/half_ulp(ref))
            maximum_linear_baseline_ulps = max(maximum_linear_baseline_ulps,abs(observed-old)/half_ulp(old))
        if state_flags[pixel] & 4:
            maximum_general_attachment_ulps = max(maximum_general_attachment_ulps,
                max(abs(a-b)/half_ulp(b) for a,b in zip(actual,linear)))
        old_order_differs += any(abs(a-b)>2*half_ulp(b) for a,b in zip(expected[:3],baseline[:3]))
        changed += actual != original
        deep_pixels += len(layers)>3
    reference = os.environ.get('TRANSPARENCY_REFERENCE_HAIR_EVENTS_AUDIT')
    final_hash = hashlib.sha256(after).hexdigest()
    canonical = hashlib.sha256()
    for identity,record in sorted(unique.items()):
        canonical.update(struct.pack('<2I12I',*identity,*record))
    report.update(final_hdr_sha256=final_hash,records=writes,width=width,height=height,
        hair_statistics_sha256=hashlib.sha256(accumulation).hexdigest(),
        hair_optical_depth_sha256=hashlib.sha256(optical_depth).hexdigest(),
        background_sha256=hashlib.sha256(background).hexdigest(),
        canonical_record_sha256=canonical.hexdigest(),maximum_event_half_ulps=maximum_event_ulps,
        maximum_baseline_half_ulps=maximum_baseline_ulps,maximum_tau_error=maximum_tau_error,
        maximum_tau_fp64_diagnostic_error=maximum_tau_fp64_error,
        tau_reference='Actual original draw/instance/primitive order with an FP32 store after each R32 blend addition',
        tau_original_instance_ranges=[dict(first_token=base,primitive_count=count,draw_instance_order=order)
            for base,count,order in tau_ranges],
        window_count=len(windows),resolve_count=len(resolves),covered_pixels=len(by_pixel),
        deep_pixels=deep_pixels,changed_pixels=changed,empty_unchanged=empty_unchanged,
        maximum_retained_layers=max(len(v) for v in by_pixel.values()),
        complete_identity_collection=True,original_tau_gate_passed=maximum_tau_error < 1e-4,
        maximum_linear_event_half_ulps=maximum_linear_event_ulps,
        maximum_linear_baseline_half_ulps=maximum_linear_baseline_ulps,
        maximum_general_attachment_half_ulps=maximum_general_attachment_ulps,
        ordered_hdr_gate_passed=maximum_linear_event_ulps <= 2.0 and maximum_general_attachment_ulps <= 2.0,
        analytic_baseline_hdr_gate_passed=not mixed and maximum_linear_baseline_ulps <= 2.0,
        hdr_reference='FP32 ordered state against analytic events; native attachment against actual frozen disabled frame, both bounded at two half steps',
        capture_sha256=hashlib.sha256(Path(os.environ['TRANSPARENCY_CAPTURE_FILE']).read_bytes()).hexdigest())
    if os.environ.get('TRANSPARENCY_HAIR_EXPORT_RECORDS') == '1':
        retained = bytearray()
        for (pixel,token),record in sorted(unique.items()):
            retained.extend(struct.pack('<13I',pixel,*record))
        exports = {'records.uint32x13':bytes(retained), 'background.rgba16f':background,
            'resolved.rgba16f':after, 'accumulation.rgba16f':accumulation, 'optical.r32f':optical_depth}
        report['exports'] = {}
        for name,data in exports.items():
            destination=output/(name+'.bin.gz')
            packed=gzip.compress(data)
            destination.write_bytes(packed)
            report['exports'][name]={'path':destination.name,'raw_bytes':len(data),
                'raw_sha256':hashlib.sha256(data).hexdigest(),'gzip_bytes':len(packed),
                'gzip_sha256':hashlib.sha256(packed).hexdigest()}
    assert changed > 0 and deep_pixels > 0, 'Blank or shallow proof'
    assert maximum_linear_event_ulps <= 2.0, 'Ordered linear events differ by more than two RGBA16F steps'
    assert maximum_general_attachment_ulps <= 2.0, 'General attachment differs from ordered linear state'
    if mixed: assert interleaved_pixels > 0 and old_order_differs > 0, 'No causal cross-feature depth proof'
    else:
        assert maximum_linear_baseline_ulps <= 2.0, 'Linear Hair baseline differs by more than two RGBA16F steps'
        # 原固定混合允许目的格式精度；实际原帧门槛与线性方程门槛分别验证。
        toggle_path = Path(os.environ['TRANSPARENCY_HAIR_TOGGLE_PROOF'])
        toggle = json.loads(toggle_path.read_text(encoding='utf-8-sig'))
        assert toggle['passed'] and toggle['maximum_hdr_half_ulps'] <= 2.0
        assert toggle['enabled']['capture_sha256'] == report['capture_sha256']
        assert toggle['enabled']['textures']['hdr']['sha256'] == final_hash
        assert toggle['enabled']['textures']['accumulation']['sha256'] == report['hair_statistics_sha256']
        assert toggle['enabled']['textures']['optical_depth']['sha256'] == report['hair_optical_depth_sha256']
        report['native_attachment_equivalence'] = dict(passed=True,report=str(toggle_path),
            sha256=hashlib.sha256(toggle_path.read_bytes()).hexdigest(),maximum_half_ulps=toggle['maximum_hdr_half_ulps'])
    assert maximum_tau_error < 1e-4, 'Hair optical depth not conserved'
    if reference:
        earlier = json.loads(Path(reference).read_text(encoding='utf-8-sig'))
        assert earlier['records'] == writes and earlier['width'] == width and earlier['height'] == height
        assert final_hash == earlier['final_hdr_sha256'], 'Budget/slot change altered complete HDR image'
    report.update(status='passed',passed=True,width=width,height=height,window_count=len(windows),resolve_count=len(resolves),
        records=writes,covered_pixels=len(by_pixel),deep_pixels=deep_pixels,changed_pixels=changed,empty_unchanged=empty_unchanged,
        maximum_event_half_ulps=maximum_event_ulps,maximum_baseline_half_ulps=maximum_baseline_ulps,
        maximum_tau_error=maximum_tau_error,final_hdr_sha256=final_hash,hair_lighting_draws=hair_lighting_draws,
        interleaved_pixels=interleaved_pixels,old_fixed_order_differs_pixels=old_order_differs,
        baseline_equivalence_applicable=not mixed,
        scope='Native Hair statistics and ordered events; no motion/Glass acceptance; mixed fixture intentionally differs from fixed pass order')
    exit_code = 0
except Exception:
    report.update(status='failed',passed=False,error=traceback.format_exc())
finally:
    (output/'hair-events-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if controller is not None:
        if replaced is not None: controller.RemoveReplacement(replaced)
        for target in replacements.values(): controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
