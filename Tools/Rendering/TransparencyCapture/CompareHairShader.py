"""Read-only Hair replay; compare current raw-lighting extraction with original SPIR-V.

Run with qrenderdoc --python, TRANSPARENCY_CAPTURE_FILE, TRANSPARENCY_AUDIT_OUTPUT,
TRANSPARENCY_REFERENCE_HAIR_DIR, TRANSPARENCY_CURRENT_HAIR_DIR (production shaders)
and TRANSPARENCY_AUDIT_SOURCE_ROOT.
"""
import hashlib
import json
import math
import os
import sys
from pathlib import Path
import struct
import traceback
import renderdoc as rd

output = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
report = {'status': 'opening'}
capture = controller = None
replacements, replaced = [], []
exit_code = 1


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def compare(before, after):
    assert len(before) == len(after) and len(before) % 8 == 0, 'Unexpected RGBA16F data'
    changed = covered = 0
    rgb = alpha = 0.0
    for a, b in zip(struct.iter_unpack('<4e', before), struct.iter_unpack('<4e', after)):
        assert all(math.isfinite(v) for v in a+b), 'Nonfinite Hair output'
        changed += a != b
        covered += max(a[:3]) > 0
        rgb = max(rgb, *(abs(x-y) for x, y in zip(a[:3], b[:3])))
        alpha = max(alpha, abs(a[3]-b[3]))
    assert covered > 0, 'Blank output cannot establish equivalence'
    return dict(passed=before == after, pixels=len(before)//8, covered_pixels=covered,
        changed_pixels=changed, maximum_rgb_error=rgb, maximum_alpha_error=alpha,
        current_sha256=hashlib.sha256(before).hexdigest(), reference_sha256=hashlib.sha256(after).hexdigest())


try:
    sys.path.insert(0, str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
    from CaptureOutput import pipeline_bindings
    capture = rd.OpenCaptureFile()
    result = capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None)
    assert result == rd.ResultCode.Succeeded, str(result)
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    textures = {r.resourceId: r for r in controller.GetTextures()}
    references, draws, outputs, current_programs = {}, [], {}, {}
    native_programs = {hashlib.sha256(p.read_bytes()).hexdigest(): p
        for p in Path(os.environ['TRANSPARENCY_CURRENT_HAIR_DIR']).rglob('*.spv')}
    accumulation_targets, composite_inputs = set(), set()
    def color_target(pipeline):
        targets = [t.resource for t in pipeline.GetOutputTargets() if t.resource != rd.ResourceId.Null()]
        assert len(targets) == 1, 'Expected one real Hair color attachment'
        texture = textures[targets[0]]
        assert texture.format.compType == rd.CompType.Float and texture.format.compCount == 4 and \
            texture.format.compByteWidth == 2, 'Expected RGBA16F Hair attachment'
        return targets[0]
    actions = flatten(controller.GetRootActions())
    keys, metadata = pipeline_bindings(controller, rd, actions)
    for program in metadata['graphics'].values():
        native = native_programs.get(program['module_sha256'])
        if native is None: continue
        reference = Path(os.environ['TRANSPARENCY_REFERENCE_HAIR_DIR'])/(native.name[:-len('frag.spv')]+'.reference.native.spv')
        if reference.is_file():
            references[program['shader']] = reference
            current_programs[str(program['shader'])] = program['module_sha256']
    for action in actions:
        kind = 'compute' if action.flags & rd.ActionFlags.Dispatch else 'graphics'
        program = metadata[kind].get(keys[kind].get(action.eventId))
        composite = program and kind == 'graphics' and any(n.startswith('TransparencyResolveConstants') for n in program['constants'])
        if not program or not ({'hairAlbedo', 'hairRoughness'}.issubset(program['readonly']) or
                'transparencyHairLighting' in program['readonly'] or composite): continue
        controller.SetFrameEvent(action.eventId, False)
        pipeline = controller.GetPipelineState()
        sampled = program['readonly']
        if 'hairAlbedo' in sampled and 'hairRoughness' in sampled and any(t.resource != rd.ResourceId.Null() for t in pipeline.GetOutputTargets()):
            assert program['module_sha256'] in native_programs, 'Capture did not run a supplied native Hair shader'
            target = color_target(pipeline)
            accumulation_targets.add(target)
            outputs['hair_accumulation'] = action.eventId, target
            draws.append(action.eventId)
        elif 'transparencyHairLighting' in sampled:
            reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
            for used in pipeline.GetReadOnlyResources(rd.ShaderStage.Compute):
                if used.access.index < len(reflection.readOnlyResources) and \
                        reflection.readOnlyResources[used.access.index].name == 'transparencyHairLighting':
                    composite_inputs.add(used.descriptor.resource)
        elif composite:
            outputs['scene_after_hair'] = action.eventId, color_target(pipeline)
    assert draws and references, 'Expected real Hair lighting draws and supplied native replacements'
    assert set(outputs) == {'hair_accumulation', 'scene_after_hair'}, 'Missing Hair outputs'
    # Release omits debug object names. Prove the producer/consumer attachment
    # identity through the actual composite descriptor instead of those labels.
    assert len(accumulation_targets) == 1 and composite_inputs == accumulation_targets, \
        'Hair composite does not consume the captured accumulation attachment'
    assert outputs['scene_after_hair'][1] not in accumulation_targets, 'Hair composite aliases its input'
    before = {}
    for name, (event, resource) in outputs.items():
        controller.SetFrameEvent(event, True)
        before[name] = bytes(controller.GetTextureData(resource, rd.Subresource()))
    repeated = {}
    for name, (event, resource) in outputs.items():
        controller.SetFrameEvent(event, True)
        repeated[name] = compare(before[name], bytes(controller.GetTextureData(resource, rd.Subresource())))
    report['originalReplayRepeat'] = repeated
    assert all(value['passed'] for value in repeated.values()), 'Original replay is not deterministic'
    for original, path in references.items():
        target, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV, path.read_bytes(),
            rd.ShaderCompileFlags(), rd.ShaderStage.Pixel)
        assert target != rd.ResourceId.Null(), messages
        replacements.append(target)
        controller.ReplaceResource(original, target)
        replaced.append(original)
    comparisons = {}
    for name, (event, resource) in outputs.items():
        controller.SetFrameEvent(event, True)
        comparisons[name] = compare(before[name], bytes(controller.GetTextureData(resource, rd.Subresource())))
    report.update(status='compared', passed=all(v['passed'] for v in comparisons.values()),
        draw_events=draws, comparisons=comparisons,
        attachment_identity=dict(accumulation=str(next(iter(accumulation_targets))),
            composite_input=str(next(iter(composite_inputs))), scene=str(outputs['scene_after_hair'][1]),
            resolution=[textures[outputs['hair_accumulation'][1]].width,
                textures[outputs['hair_accumulation'][1]].height]),
        captured_native_shader_sha256=current_programs,
        reference_shader_sha256={p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in references.values()})
    exit_code = 0 if report['passed'] else 1
except Exception:
    report.update(status='failed', passed=False, error=traceback.format_exc())
finally:
    (output/'hair-shader-comparison.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    if controller is not None:
        for original in replaced: controller.RemoveReplacement(original)
        for target in replacements: controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
