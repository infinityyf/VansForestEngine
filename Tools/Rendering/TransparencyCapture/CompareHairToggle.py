"""Compare frozen real-Hair frames with only the transparency switch changed.

Run with qrenderdoc --python, TRANSPARENCY_ENABLED_CAPTURE_FILE,
TRANSPARENCY_DISABLED_CAPTURE_FILE and TRANSPARENCY_AUDIT_OUTPUT.
The existing two-half-ULP Hair-only bound applies to the complete HDR image.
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

out = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
out.mkdir(parents=True, exist_ok=True)
report = {'passed': False, 'scope': 'Static real Hair, identical camera/materials/light/media; no motion or Glass/Water acceptance'}


def flatten(actions):
    return [v for a in actions for v in [a] + flatten(a.children)]


def sampled(pipe):
    reflection = pipe.GetShaderReflection(rd.ShaderStage.Fragment)
    if reflection is None:
        return {}
    return {reflection.readOnlyResources[item.access.index].name: item.descriptor.resource
        for item in pipe.GetReadOnlyResources(rd.ShaderStage.Fragment)
        if item.access.index < len(reflection.readOnlyResources)}


def inspect(path, capture_background=False):
    capture = controller = None
    try:
        capture = rd.OpenCaptureFile()
        assert capture.OpenFile(str(path), '', None) == rd.ResultCode.Succeeded
        status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
        assert status == rd.ResultCode.Succeeded, str(status)
        textures = {r.resourceId: r for r in controller.GetTextures()}
        actions = [a for a in flatten(controller.GetRootActions()) if a.flags & rd.ActionFlags.Drawcall]
        hair_draws, accumulations, opticals, displays = [], set(), set(), []
        camera_pose = None
        for action in actions:
            if not action.flags & rd.ActionFlags.Drawcall:
                continue
            controller.SetFrameEvent(action.eventId, False)
            pipe = controller.GetPipelineState()
            resources = sampled(pipe)
            if 'hairAlbedo' in resources and 'hairRoughness' in resources:
                if camera_pose is None:
                    vertex = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
                    blocks = [index for index, block in enumerate(vertex.constantBlocks)
                        if block.name.startswith('CameraUniformBuffer')]
                    assert len(blocks) == 1, 'Actual Hair camera constant block is missing'
                    binding = pipe.GetConstantBlock(rd.ShaderStage.Vertex, blocks[0], 0).descriptor
                    values = struct.unpack('<8f', bytes(controller.GetBufferData(binding.resource, binding.byteOffset, 32)))
                    camera_pose = {'position': values[:3], 'forward': values[4:7]}
                hair_draws.append({'event': action.eventId, 'indices': action.numIndices, 'instances': action.numInstances})
                accumulations.add(pipe.GetOutputTargets()[0].resource)
            for target in pipe.GetOutputTargets():
                texture = textures.get(target.resource)
                if 'hairAlpha' in resources and 'hairAlbedo' not in resources and texture and \
                        texture.format.compType == rd.CompType.Float and texture.format.compCount == 1 and \
                        texture.format.compByteWidth == 4:
                    opticals.add(target.resource)
            if sum(v['instances'] for v in hair_draws) == 2 and opticals:
                break
        for action in reversed(actions):
            controller.SetFrameEvent(action.eventId, False)
            resources = sampled(controller.GetPipelineState())
            if 'colorInput' in resources and 'bloomResult' in resources:
                displays.append((action.eventId, resources['colorInput']))
                break
        assert hair_draws and len(accumulations) == len(opticals) == len(displays) == 1, \
            (hair_draws, len(accumulations), len(opticals), len(displays))
        assert all(v['indices'] == 38428 * 3 for v in hair_draws), hair_draws
        assert sum(v['instances'] for v in hair_draws) == 2, hair_draws
        background = None
        if capture_background:
            for action in actions:
                if action.eventId <= hair_draws[-1]['event']:
                    continue
                controller.SetFrameEvent(action.eventId, False)
                pipe = controller.GetPipelineState()
                if 'hairColor' in sampled(pipe):
                    target = pipe.GetOutputTargets()[0].resource
                    controller.SetFrameEvent(action.eventId - 1, True)
                    background = bytes(controller.GetTextureData(target, rd.Subresource()))
                    break
            assert background is not None, 'Missing original Hair Composite background'
        controller.SetFrameEvent(displays[0][0], True)
        ids = {'hdr': displays[0][1], 'accumulation': next(iter(accumulations)), 'optical_depth': next(iter(opticals))}
        result = {'capture_sha256': hashlib.sha256(path.read_bytes()).hexdigest(), 'hair_draws': hair_draws,
            'camera_pose': camera_pose,
            'textures': {}, 'bytes': {}}
        for name, resource in ids.items():
            texture = textures[resource]
            data = bytes(controller.GetTextureData(resource, rd.Subresource()))
            result['textures'][name] = {'size': [texture.width, texture.height], 'format': texture.format.Name(),
                'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
            result['bytes'][name] = data
        if background is not None:
            result['bytes']['background'] = background
        return result
    finally:
        if controller:
            controller.Shutdown()
        if capture:
            capture.Shutdown()


def half_ulp(value):
    value = abs(value)
    return max(2.0 ** -24, 2.0 ** (math.floor(math.log2(value)) - 10)) if value else 2.0 ** -24


code = 1
try:
    enabled = inspect(Path(os.environ['TRANSPARENCY_ENABLED_CAPTURE_FILE']))
    disabled = inspect(Path(os.environ['TRANSPARENCY_DISABLED_CAPTURE_FILE']), True)
    assert enabled['camera_pose'] == disabled['camera_pose'], 'The switch captures used different actual cameras'
    if os.environ.get('TRANSPARENCY_EXPECTED_CAMERA_POSE'):
        expected = json.loads(os.environ['TRANSPARENCY_EXPECTED_CAMERA_POSE'])
        for key in ['position', 'forward']:
            assert len(expected[key]) == 3 and all(math.isfinite(a) and abs(a-b) <= 1.0e-5
                for a,b in zip(enabled['camera_pose'][key], expected[key])), 'Captured Hair camera differs from the authored test direction'
        report['expected_camera_pose_verified'] = True
    for name in ['accumulation', 'optical_depth']:
        assert enabled['textures'][name] == disabled['textures'][name], ('Hair frontend changed', name)
    assert enabled['textures']['hdr']['size'] == disabled['textures']['hdr']['size']
    assert enabled['textures']['hdr']['format'] == disabled['textures']['hdr']['format'] == 'R16G16B16A16_FLOAT'
    width, height = enabled['textures']['hdr']['size']
    actual, reference = enabled['bytes']['hdr'], disabled['bytes']['hdr']
    optical = enabled['bytes']['optical_depth']
    assert len(actual) == len(reference) == width * height * 8 and len(optical) == width * height * 4
    maximum_ulps = maximum_absolute = 0.0
    maximum_original_analytic_ulps = 0.0
    covered = changed = empty_unchanged = nonzero = 0
    worst = []
    for pixel in range(width * height):
        a = struct.unpack_from('<4e', actual, pixel * 8)
        b = struct.unpack_from('<4e', reference, pixel * 8)
        assert all(math.isfinite(v) for v in a + b), 'Nonfinite HDR'
        covered_here = struct.unpack_from('<f', optical, pixel * 4)[0] > 0
        covered += covered_here
        if covered_here:
            acc = struct.unpack_from('<4e',disabled['bytes']['accumulation'],pixel*8)
            background = struct.unpack_from('<4e',disabled['bytes']['background'],pixel*8)
            tau = struct.unpack_from('<f',optical,pixel*4)[0]
            t = math.exp(-tau) if acc[3] > 0.0001 else 1.0
            mean = [v/acc[3] for v in acc[:3]] if acc[3] > 0.0001 else [0.0]*3
            analytic = [mean[i]*(1-t)+background[i]*t for i in range(3)]+[1-t+background[3]*t]
            maximum_original_analytic_ulps = max(maximum_original_analytic_ulps,
                max(abs(observed-expected)/half_ulp(expected) for observed,expected in zip(b,analytic)))
        changed += a != b
        nonzero += any(v != 0 for v in a[:3])
        if not covered_here:
            assert a == b, ('Background changed outside Hair', pixel)
            empty_unchanged += 1
        pixel_ulps = max(abs(observed - expected) / half_ulp(expected) for observed, expected in zip(a, b))
        if pixel_ulps > 2:
            worst.append({'pixel': pixel, 'xy': [pixel % width, pixel // width],
                'half_ulps': pixel_ulps, 'enabled': a, 'disabled': b,
                'optical_depth': struct.unpack_from('<f', optical, pixel * 4)[0]})
        for observed, expected in zip(a, b):
            maximum_ulps = max(maximum_ulps, abs(observed - expected) / half_ulp(expected))
            maximum_absolute = max(maximum_absolute, abs(observed - expected))
    report.update(width=width, height=height, covered_pixels=covered, changed_pixels=changed,
        empty_unchanged_pixels=empty_unchanged, nonzero_rgb_pixels=nonzero,
        maximum_hdr_half_ulps=maximum_ulps, maximum_hdr_absolute_error=maximum_absolute,
        maximum_original_vs_analytic_half_ulps=maximum_original_analytic_ulps,
        analytic_comparison_is_diagnostic=True,
        hair_frontend_exact=True, enabled={k: v for k, v in enabled.items() if k != 'bytes'},
        disabled={k: v for k, v in disabled.items() if k != 'bytes'},
        pixels_over_two_half_ulps=len(worst), worst_pixels=sorted(worst, key=lambda v: v['half_ulps'], reverse=True)[:12])
    for item in report['worst_pixels']:
        pixel = item['pixel']
        acc = struct.unpack_from('<4e', disabled['bytes']['accumulation'], pixel * 8)
        background = struct.unpack_from('<4e', disabled['bytes']['background'], pixel * 8)
        t = math.exp(-item['optical_depth']) if acc[3] > 0.0001 else 1.0
        mean = [v / acc[3] for v in acc[:3]] if acc[3] > 0.0001 else [0.0] * 3
        item.update(accumulation=acc, background=background,
            analytic_hdr=[mean[i] * (1 - t) + background[i] * t for i in range(3)] + [1 - t + background[3] * t])
    if os.environ.get('TRANSPARENCY_HAIR_EXPORT_IMAGES') == '1':
        report['exports'] = {}
        for name,data in {'enabled_hdr.rgba16f':actual,'disabled_hdr.rgba16f':reference,
                'background.rgba16f':disabled['bytes']['background'],
                'accumulation.rgba16f':disabled['bytes']['accumulation'],'optical.r32f':optical}.items():
            destination=out/(name+'.bin.gz')
            packed=gzip.compress(data)
            destination.write_bytes(packed)
            report['exports'][name]={'path':destination.name,'raw_bytes':len(data),
                'raw_sha256':hashlib.sha256(data).hexdigest(),'gzip_bytes':len(packed),
                'gzip_sha256':hashlib.sha256(packed).hexdigest()}
    assert covered > 100 and empty_unchanged > 100 and nonzero > 0, 'Insufficient actual Hair/background coverage'
    assert maximum_ulps <= 2.0, 'Hair-only toggle exceeds the existing two-half-ULP bound'
    report['passed'] = True
    code = 0
except BaseException:
    report['error'] = traceback.format_exc()
finally:
    (out / 'hair-toggle-comparison.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
os._exit(code)
