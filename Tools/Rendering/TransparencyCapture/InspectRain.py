"""Audit the current Rain source/prefix transport using one frozen RenderDoc frame.

Required environment: TRANSPARENCY_CAPTURE_FILE, TRANSPARENCY_AUDIT_OUTPUT,
TRANSPARENCY_AUDIT_SOURCE_ROOT. Supports the owned scalar-fog ordinary-plane
fixtures, with original DOF enabled or disabled. Controls are replay-only shader
replacements; all replacements, temporary modules and targets are released.
"""
import collections
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import traceback
import renderdoc as rd
import sys
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import attachment_events, output_after

root = Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
output = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
report = dict(passed=False, phase='opening', batches=[], controls={})
report['audit_source_sha256'] = hashlib.sha256(
    (root / 'Tools/Rendering/TransparencyCapture/InspectRain.py').read_bytes()).hexdigest()
capture = controller = None
targets, replacements, temporaries = [], set(), []
EMPTY = 0xffffffff
exit_code = 1


def progress(phase):
    report['phase'] = phase
    (output / 'rain-audit-progress.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def bindings(pipeline, reflection):
    result = {}
    for definitions, used in [
        (reflection.readOnlyResources, pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
        (reflection.readWriteResources, pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
        for item in used:
            if item.access.index < len(definitions):
                result[definitions[item.access.index].name] = item.descriptor
    return result


def find(bound, name):
    return next(d for n, d in bound.items() if name.lower() in n.lower())


def data(descriptor, offset, size):
    return bytes(controller.GetBufferData(descriptor.resource, offset, size))


def texture(resource):
    return bytes(controller.GetTextureData(resource, rd.Subresource()))


def half_ulp(value):
    return 2.0 ** max(-24, math.frexp(abs(value))[1] - 11) if value else 2.0 ** -24


def compile_target(name, text=None, path=None, defines=()):
    if text is not None:
        path = output / (name + '.comp')
        path.write_text(text, encoding='utf-8')
        temporaries.append(path)
    module = output / (name + '.spv')
    temporaries.append(module)
    args = [r'C:/VulkanSDK/1.4.321.1/Bin/glslangValidator.exe', '-V',
        '-I' + str(root / 'EngineAssets/Shaders'),
        '-I' + str(root / 'EngineAssets/Shaders/Transparency')]
    args += ['-D' + item for item in defines] + [str(path), '-o', str(module)]
    compiled = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    return target_from_bytes(name, module.read_bytes())


def target_from_bytes(name, binary):
    target, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV, binary,
        rd.ShaderCompileFlags(), rd.ShaderStage.Compute)
    assert target != rd.ResourceId.Null(), messages
    targets.append(target)
    report['controls'][name + '_module_sha256'] = hashlib.sha256(binary).hexdigest()
    return target


def replace(original, target):
    controller.ReplaceResource(original, target)
    replacements.add(original)


def remove(original):
    controller.RemoveReplacement(original)
    replacements.remove(original)


def rain_header(bound):
    descriptor = find(bound, 'RainTransport')
    raw = data(descriptor, descriptor.byteOffset, 96)
    header = struct.unpack_from('<16I', raw)
    assert header[0] == 1 and header[9] == 4 and header[14] in (1, 65)
    return header, raw, descriptor.byteOffset


def snapshot(event):
    controller.SetFrameEvent(event, True)
    pipeline = controller.GetPipelineState()
    reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
    assert reflection is not None, 'Missing compute state at event ' + str(event)
    bound = bindings(pipeline, reflection)
    meta, keys, records = [find(bound, s) for s in ('Metadata', 'FrontKeys', 'SurfaceRecords')]
    header, raw, byte_offset = rain_header(bound)
    frame = struct.unpack('<24I', data(meta, 0, 96))
    width, height, columns, _, capacity, front_capacity, protected_capacity, stats_offset = frame[:8]
    assert frame[9] == 4 and frame[10] == 0 and frame[12] == 0 and frame[20] == 0, 'Fixture requires complete world retention without Cloud'
    pixel_capacity, count_offset = front_capacity // 3, frame[11]
    metadata = struct.unpack('<' + str(count_offset + pixel_capacity * 3) + 'I',
        data(meta, 0, (count_offset + pixel_capacity * 3) * 4))
    stats = metadata[stats_offset:stats_offset + 8]
    assert stats[1] == stats[2] == stats[6] == stats[7] == 0, str(stats)
    assert stats[4] == stats[5] <= protected_capacity
    front_keys = data(keys, 0, stats[0] * 256 * 3 * 8)
    front_records = data(records, 0, stats[0] * 256 * 3 * 48)
    deep_keys = data(keys, front_capacity * 8, stats[4] * 8) if stats[4] else b''
    deep_records = data(records, front_capacity * 48, stats[4] * 48) if stats[4] else b''
    prefixes = data(meta, header[8] * 4, (front_capacity + protected_capacity) * 16)
    layers = {}
    for y in range(height):
        for x in range(width):
            page = metadata[24 + (y // 16) * columns + x // 16]
            if page == EMPTY:
                continue
            assert page < stats[0] <= capacity
            dense = page * 256 + y % 16 * 16 + x % 16
            values = []
            for i in range(3):
                slot = dense * 3 + i
                key = struct.unpack_from('<2I', front_keys, slot * 8)
                if key[0] == EMPTY:
                    break
                words = struct.unpack_from('<12I', front_records, slot * 48)
                assert words[:2] == key
                values.append((slot, words, struct.unpack_from('<4f', prefixes, slot * 16)))
            count, offset, written = [metadata[count_offset + k * pixel_capacity + dense] for k in range(3)]
            assert written == count and offset + count <= stats[4]
            for i in range(count):
                slot = front_capacity + offset + i
                words = struct.unpack_from('<12I', deep_records, (offset + i) * 48)
                assert words[:2] == struct.unpack_from('<2I', deep_keys, (offset + i) * 8)
                values.append((slot, words, struct.unpack_from('<4f', prefixes, slot * 16)))
            if values:
                assert all(a[1][:2] < b[1][:2] for a, b in zip(values, values[1:]))
                assert all(v[1][2] & 0xffff == 1 for v in values), 'Owned fixture only contains ordinary world planes'
                layers[y * width + x] = values
    return dict(event=event, bound=bound, header=header, header_raw=raw, header_byte_offset=byte_offset,
        frame=frame, stats=stats, layers=layers, color=find(bound, 'SceneColor').resource,
        shader=pipeline.GetShader(rd.ShaderStage.Compute))


try:
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    actions = flatten(controller.GetRootActions())
    report['frame_events'] = len(actions)
    report['captured_vuid_types'] = sorted({v for message in controller.GetDebugMessages()
        for v in re.findall(r'VUID-[A-Za-z0-9-]+', message.description)})
    progress('locating source, kernel and world resolve events')
    init = background = dof = None
    resolves, rain_prefixes = [], []
    previous = None
    for action in actions:
        if not action.flags & rd.ActionFlags.Dispatch:
            continue
        controller.SetFrameEvent(action.eventId, False)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        if reflection is None:
            continue
        bound = bindings(pipeline, reflection)
        names = ' '.join(bound).lower()
        shader = pipeline.GetShader(rd.ShaderStage.Compute)
        if 'raintransport' in names and 'frontkeys' in names and 'scenecolor' not in names and init is None:
            init = (action.eventId, shader)
        if 'transparencyscenecolor' in names:
            if 'surfacerecords' in names:
                resolves.append((previous, action.eventId))
            elif 'raintransport' in names:
                phase = struct.unpack_from('<5I', bytes(controller.GetVulkanPipelineState().pushconsts))[4]
                if phase == 0:
                    assert background is None
                    background = (action.eventId, shader, find(bound, 'SceneColor').resource)
        if 'rainkernelposition' in names:
            rain_prefixes.append(action.eventId)
        if all(n in bound for n in ('srcColor', 'gbuffer2', 'dstColor')):
            assert dof is None
            dof = (action.eventId, shader, bound['dstColor'].resource)
        previous = action.eventId
    assert init and background and resolves and len(rain_prefixes) == len(resolves)
    first, last = resolves[0][1], attachment_events(controller,rd,actions)[-1]
    batches = [snapshot(event) for _, event in resolves]
    head = batches[0]['header']
    width, height, count = head[1], head[2], head[1] * head[2]
    assert bool(dof) == (head[14] == 65)
    report.update(width=width, height=height, dof_enabled=bool(dof), source_init_event=init[0],
        source_background_event=background[0], world_resolve_events=[b['event'] for b in batches],
        prefix_events=rain_prefixes, rain_header=list(head), world_batches=len(batches))
    color = batches[0]['color']
    controller.SetFrameEvent(background[0], True)
    pipeline = controller.GetPipelineState()
    bound = bindings(pipeline, pipeline.GetShaderReflection(rd.ShaderStage.Compute))
    meta, keys = find(bound, 'Metadata'), find(bound, 'FrontKeys')
    state = struct.unpack('<4I', data(meta, head[7] * 4, 16))
    assert state[0] > 32 and state[1] == state[2] == 0 and state[3] > 0, str(state)
    streak_bytes = data(keys, head[3] * 8, count * 16)
    heads = struct.unpack('<' + str(count) + 'I', data(meta, head[4] * 4, count * 4))
    nodes = data(meta, head[5] * 4, state[0] * 20)
    source = []
    assigned, instances = set(), set()
    reverse_links = streaks = 0
    for pixel in range(count):
        depth, token = struct.unpack_from('<2I', streak_bytes, pixel * 16)
        c = struct.unpack_from('<4e', streak_bytes, pixel * 16 + 8)
        if depth == EMPTY:
            c = (0, 0, 0, 1)
        else:
            assert 0 <= struct.unpack('<f', struct.pack('<I', depth))[0] <= 1
            assert head[12] <= token < head[12] + 128
            streaks += 1
        assert all(math.isfinite(v) for v in c) and min(c) >= 0 and c[3] <= 1
        splash, entries, node = [0.0] * 3, [], heads[pixel]
        while node != EMPTY:
            assert node < state[0] and node not in assigned
            assigned.add(node)
            d, t, _, _, next_node = struct.unpack_from('<5I', nodes, node * 20)
            rgba = struct.unpack_from('<4e', nodes, node * 20 + 8)
            assert head[12] + 128 <= t < head[12] + 1152
            assert 0 <= struct.unpack('<f', struct.pack('<I', d))[0] <= 1
            assert all(math.isfinite(v) and v >= 0 for v in rgba)
            instances.add((t - head[12] - 128) // 2)
            entries.append(((d, t), rgba[:3]))
            splash = [a + b for a, b in zip(splash, rgba)]
            reverse_links += next_node != EMPTY and next_node > node
            node = next_node
            assert len(entries) <= 512
        source.append(((depth, token), c, splash, entries))
    assert len(assigned) == state[0] and len(instances) > 1 and streaks > 0
    baseline = texture(color)
    controller.SetFrameEvent(init[0], True)
    before = texture(color)
    error_max = ratio_max = 0.0
    additive_counterexamples = 0
    for pixel, (_, streak, splash, _) in enumerate(source):
        b = struct.unpack_from('<4e', before, pixel * 8)
        a = struct.unpack_from('<4e', baseline, pixel * 8)
        expected = [streak[i] + splash[i] + streak[3] * b[i] for i in range(3)]
        expected += [1 - streak[3] + streak[3] * b[3]]
        additive_counterexamples += max(abs(s * (1 - streak[3])) for s in splash) > 1e-5
        for actual, value in zip(a, expected):
            error, limit = abs(actual - value), 1.5 * half_ulp(value) + 1e-5
            error_max, ratio_max = max(error_max, error), max(ratio_max, error / limit)
            assert error <= limit, 'Original additive Rain baseline changed'
    assert additive_counterexamples > 0
    report.update(source_state=list(state), streak_pixels=streaks, splash_nodes=len(assigned),
        visible_splash_instances=len(instances), nonmonotonic_cache_links=reverse_links,
        additive_splash_counterexamples=additive_counterexamples, baseline_maximum_error=error_max,
        baseline_predeclared_bound_ratio=ratio_max)

    progress('checking world composition against packed source factors and native media queries')
    media_targets = {}
    seen, record_count = set(), 0
    max_error = max_ratio = 0.0
    for (before_event, _), batch in zip(resolves, batches):
        event, layers = batch['event'], batch['layers']
        controller.SetFrameEvent(before_event, True)
        b = texture(color)
        controller.SetFrameEvent(event, True)
        a = texture(color)
        assert data(find(batch['bound'], 'FrontKeys'), head[3] * 8, count * 16) == streak_bytes
        depth = max((len(values) for values in layers.values()), default=0)
        media = {}
        for layer in range(depth):
            if layer not in media_targets:
                media_targets[layer] = compile_target('inspect_media_' + str(layer),
                    path=root / 'Tools/Rendering/TransparencyCapture/InspectSurfacePrefix.comp',
                    defines=('TRANSPARENCY_INSPECT_LAYER=' + str(layer),))
            replace(batch['shader'], media_targets[layer])
            controller.SetFrameEvent(event, True)
            media[layer] = texture(color)
            remove(batch['shader'])
        for pixel in range(count):
            expected = list(struct.unpack_from('<4e', b, pixel * 8))
            propagated = [0.0] * 3
            values = layers.get(pixel, [])
            if values:
                assert pixel not in seen
                seen.add(pixel)
            for layer, (slot, words, rain) in reversed(list(enumerate(values))):
                packed = struct.unpack('<8e', struct.pack('<4I', *words[4:8]))
                c, t, alpha = packed[:3], packed[4:7], packed[7]
                prefix = struct.unpack_from('<4e', media[layer], pixel * 8)
                assert all(math.isfinite(v) and v >= 0 for v in prefix) and prefix[3] <= 1
                assert all(math.isfinite(v) for v in rain) and 0 <= rain[3] <= 1.000001
                for channel in range(3):
                    cam = prefix[3] * c[channel] + (1 - t[channel]) * prefix[channel]
                    expected[channel] = rain[3] * cam + (1 - t[channel]) * rain[channel] + t[channel] * expected[channel]
                    propagated[channel] = abs(t[channel]) * propagated[channel] + abs(rain[3]) * 0.5 * (
                        abs(c[channel]) * half_ulp(prefix[3]) + abs(1 - t[channel]) * half_ulp(prefix[channel]))
                expected[3] = alpha + (1 - alpha) * expected[3]
                record_count += 1
            actual = struct.unpack_from('<4e', a, pixel * 8)
            if not values:
                assert tuple(expected) == actual
            for channel in range(4):
                error = abs(actual[channel] - expected[channel])
                limit = 2 * half_ulp(expected[channel]) + (propagated[channel] if channel < 3 else 0) + 1e-5
                max_error, max_ratio = max(max_error, error), max(max_ratio, error / limit)
                assert error <= limit, 'World/source factor composition differs'
        report['batches'].append(dict(event=event, records=sum(map(len, layers.values())),
            protected_records=batch['stats'][4], active_pages=batch['stats'][0]))
    controller.SetFrameEvent(last, True)
    final = texture(color)
    report.update(world_records=record_count, covered_pixels=len(seen), maximum_error=max_error,
        maximum_predeclared_bound_ratio=max_ratio, final_hdr_sha256=hashlib.sha256(final).hexdigest())

    progress('measuring actual Splash participation in world-depth prefixes')
    prefix_source = (root / 'EngineAssets/Shaders/Transparency/TransparencyRainPrefix.comp').read_text(encoding='utf-8')
    query = 'RainReadSourcePrefix(samples[i].pixel,key,!RainSourceOverflow())'
    assert query in prefix_source
    streak_only = compile_target('streak_only_world_prefix', text=prefix_source.replace(
        query, 'RainReadSourcePrefix(samples[i].pixel,key,false)', 1))
    controller.SetFrameEvent(rain_prefixes[0], False)
    prefix_shader = controller.GetPipelineState().GetShader(rd.ShaderStage.Compute)
    replace(prefix_shader, streak_only)
    splash_records = 0
    splash_delta = 0.0
    for native in batches:
        alternate = snapshot(native['event'])
        for pixel, values in native['layers'].items():
            for original, alt in zip(values, alternate['layers'][pixel]):
                assert abs(original[2][3] - alt[2][3]) < 1e-6
                delta = max(abs(a-b) for a,b in zip(original[2][:3],alt[2][:3]))
                splash_records += delta > 1e-8
                splash_delta = max(splash_delta, delta)
    controller.SetFrameEvent(last, True)
    without_splash_prefix = texture(color)
    splash_hdr_delta = max(abs(a[0]-b[0]) for a,b in zip(
        struct.iter_unpack('<e',final),struct.iter_unpack('<e',without_splash_prefix)))
    remove(prefix_shader)
    report['controls']['splash_world_participation'] = dict(records=splash_records,
        maximum_prefix_delta=splash_delta,maximum_hdr_delta=splash_hdr_delta)
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_SPLASH_INTERLEAVING') == '1':
        assert splash_records > 0 and splash_hdr_delta > 0, 'Fixture does not exercise Splash/world-depth interleaving'

    progress('forcing a 32-node cache and auditing exact source rerasterization')
    init_source = (root / 'EngineAssets/Shaders/Transparency/TransparencyRainSourceInit.comp').read_text(encoding='utf-8')
    needle = 'if (pixel>=rainTransport.header.width*rainTransport.header.height) return;'
    assert needle in init_source
    init_source = init_source.replace(needle, needle + '\n    if(pixel==0u) transparencyMetadata[' +
        str(batches[0]['header_byte_offset'] // 4 + 6) + 'u]=32u;', 1)
    forced = compile_target('force_32_source_nodes', text=init_source)
    controller.SetFrameEvent(init[0], True)
    replace(init[1], forced)
    controller.SetFrameEvent(background[0], True)
    source_pipeline=controller.GetPipelineState()
    source_reflection=source_pipeline.GetShaderReflection(rd.ShaderStage.Compute)
    assert source_reflection is not None, 'Overflow source background has no compute state'
    source_bound=bindings(source_pipeline,source_reflection)
    source_header,_,_=rain_header(source_bound)
    report['controls']['overflow_source_checkpoint']=dict(header=list(source_header),state=list(struct.unpack(
        '<4I',data(find(source_bound,'Metadata'),source_header[7]*4,16))))
    progress('validating overflow inverse kernel support')
    overflow_prefix_error = overflow_prefix_ratio = 0.0
    for native_index, native in enumerate(batches):
        controller.SetFrameEvent(rain_prefixes[native_index], True)
        checkpoint_pipeline=controller.GetPipelineState()
        checkpoint_reflection=checkpoint_pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        assert checkpoint_reflection is not None, 'Overflow prefix dispatch has no compute state'
        checkpoint_bound=bindings(checkpoint_pipeline,checkpoint_reflection)
        checkpoint_header, _, _=rain_header(checkpoint_bound)
        checkpoint_meta=find(checkpoint_bound,'Metadata')
        checkpoint_heads=struct.unpack('<'+str(count)+'I',data(checkpoint_meta,head[4]*4,count*4))
        checkpoint_nodes=data(checkpoint_meta,head[10]*4,head[11]*12)
        visited_nodes=set()
        longest=0
        for node in checkpoint_heads:
            chain=0
            while node!=EMPTY:
                assert node<head[11] and node not in visited_nodes, 'Inverse support has a cyclic/shared node'
                visited_nodes.add(node)
                center,weight,next_node=struct.unpack_from('<IfI',checkpoint_nodes,node*12)
                assert center<count and math.isfinite(weight) and 0<weight<=1
                node=next_node
                chain+=1
            longest=max(longest,chain)
        report['controls'].setdefault('inverse_support_checks',[]).append(dict(
            event=rain_prefixes[native_index],nodes=len(visited_nodes),maximum_chain=longest,
            state=list(struct.unpack('<4I',data(checkpoint_meta,head[7]*4,16)))))
        progress('validating overflow retained prefixes after Splash rerasterization')
        alternate = snapshot(native['event'])
        alt_head = alternate['header']
        alt_meta = find(alternate['bound'], 'Metadata')
        alt_state = struct.unpack('<4I', data(alt_meta, alt_head[7] * 4, 16))
        assert alt_head[6] == 32 and alt_state[0] == 32 and alt_state[1] == 1 and alt_state[2] == 0, str(alt_state)
        assert set(alternate['layers']) == set(native['layers'])
        for pixel, values in native['layers'].items():
            for original, alt in zip(values, alternate['layers'][pixel]):
                assert original[:2] == alt[:2]
                for expected, actual in zip(original[2], alt[2]):
                    error, limit = abs(actual - expected), 2e-6 + 2e-5 * abs(expected)
                    overflow_prefix_error = max(overflow_prefix_error, error)
                    overflow_prefix_ratio = max(overflow_prefix_ratio, error / limit)
                    assert error <= limit, 'Overflow rerasterization changed an FP32 Rain prefix: '+str(dict(
                        event=native['event'],pixel=pixel,key=original[1][:2],expected=original[2],actual=alt[2],error=error,limit=limit))
    controller.SetFrameEvent(last, True)
    alternate = texture(color)
    overflow_error = overflow_ratio = 0.0
    for expected, actual in zip(struct.iter_unpack('<e', final), struct.iter_unpack('<e', alternate)):
        error, limit = abs(actual[0] - expected[0]), 2 * half_ulp(expected[0]) + 1e-5
        overflow_error, overflow_ratio = max(overflow_error, error), max(overflow_ratio, error / limit)
        assert error <= limit, 'Overflow rerasterization changed final HDR'
    remove(init[1])
    report['controls']['forced_overflow'] = dict(node_capacity=32, state=list(alt_state),
        maximum_prefix_error=overflow_prefix_error, maximum_prefix_bound_ratio=overflow_prefix_ratio,
        maximum_hdr_error=overflow_error, maximum_hdr_bound_ratio=overflow_ratio)

    progress('checking filtered prefixes with the original native DOF and sampler')
    common_keys = collections.Counter(v[1][:2] for batch in batches for values in batch['layers'].values() for v in values)
    selected = [key for key, _ in common_keys.most_common(2)]
    controls = []
    for index, key in enumerate(selected):
        for attenuation in (False, True):
            body = """#version 450
#extension GL_GOOGLE_include_directive : require
#include "TransparencyRainData.glsl"
layout(local_size_x=8,local_size_y=8) in;
layout(rgba16f,set=1,binding=0) uniform image2D transparencySceneColor;
layout(push_constant) uniform Region { VansTransparencyResolveParamsGPU region; };
void main() {
 if(region.phase!=0u || gl_GlobalInvocationID.x>=region.width || gl_GlobalInvocationID.y>=region.height) return;
 uvec2 p=gl_GlobalInvocationID.xy+uvec2(region.x,region.y);
 if(p.x>=rainTransport.header.width || p.y>=rainTransport.header.height) return;
 TransparencyTransport v=RainReadSourcePrefix(p.y*rainTransport.header.width+p.x,uvec2(KEY_DEPTH,KEY_TOKEN),true);
 imageStore(transparencySceneColor,ivec2(p),vec4(OUTPUT_VALUE,1.0));
}
""".replace('KEY_DEPTH', str(key[0]) + 'u').replace('KEY_TOKEN', str(key[1]) + 'u').replace(
                'OUTPUT_VALUE', 'v.transmittance' if attenuation else 'v.radiance')
            target = compile_target('native_kernel_' + str(index) + '_' + str(int(attenuation)), text=body)
            replace(background[1], target)
            controller.SetFrameEvent(dof[0] if dof else background[0], True)
            filtered = texture(dof[2] if dof else background[2])
            remove(background[1])
            maximum = ratio = 0.0
            checked = 0
            for batch in batches:
                for pixel, values in batch['layers'].items():
                    for _, words, prefix in values:
                        if words[:2] != key:
                            continue
                        native = struct.unpack_from('<4e', filtered, pixel * 8)
                        expected = (prefix[3],) if attenuation else prefix[:3]
                        for actual, value in zip(native, expected):
                            # Input/output RGBA16F rounding plus one device sampler
                            # subtexel quantum; declared before reading the control.
                            limit = 2 * half_ulp(value) + 1.0 / (1 << head[13]) * max(1e-4, abs(value)) + 1e-5
                            error = abs(actual - value)
                            maximum, ratio = max(maximum, error), max(ratio, error / limit)
                            assert error <= limit, 'Manual source kernel differs from the original native DOF'
                        checked += 1
            assert checked > 0
            controls.append(dict(key=list(key), attenuation=attenuation, checked_records=checked,
                maximum_error=maximum, maximum_predeclared_bound_ratio=ratio))
    report['controls']['native_kernel'] = controls
    if dof:
        original_path = root.parent.parent / 'EngineDoc/07_Evidence/Rendering/TransparencyEvidence_20261018/RainDofReferences/DepthOfField.reference.runtime.spv'
        original_target = target_from_bytes('original_dof', original_path.read_bytes())
        replace(dof[1], original_target)
        controller.SetFrameEvent(last, True)
        original_hdr = texture(color)
        remove(dof[1])
        assert original_hdr == final, 'Extracting shared kernel changed original DOF instructions/output'
        report['controls']['original_dof_hdr_byte_equal'] = True
    report.update(passed=True, phase='audited',
        error_bound='HDR: 2 half ULP + propagated native media-prefix quantization + 1e-5; source baseline: 1.5 half ULP + 1e-5',
        overflow_prefix_bound='2e-6 + 2e-5*abs(prefix)',
        native_kernel_bound='2 half ULP + one physical sampler subtexel quantum*abs(value) + 1e-5')
    exit_code = 0
except Exception:
    report.update(passed=False, error=traceback.format_exc())
    log_path=Path(rd.GetLogFile())
    if log_path.is_file():
        report['replay_error_log_tail']=log_path.read_text(encoding='utf-8',errors='replace')[-8000:]
finally:
    if controller is not None:
        for original in list(replacements):
            controller.RemoveReplacement(original)
        for target in targets:
            controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    report['temporary_cleanup'] = []
    for path in temporaries:
        if path.exists():
            size = path.stat().st_size
            path.unlink()
            report['temporary_cleanup'].append(dict(name=path.name, bytes=size))
    (output / 'rain-audit.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    os._exit(exit_code)
