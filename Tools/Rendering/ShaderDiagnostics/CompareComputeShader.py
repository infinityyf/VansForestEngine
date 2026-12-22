"""Compare a candidate compute shader against the same captured dispatch.

Run via qrenderdoc --python with SHADER_COMPARE_SOURCE_ROOT, SHADER_COMPARE_CAPTURE_FILE,
SHADER_COMPARE_OUTPUT, SHADER_COMPARE_CANDIDATE_SPV and SHADER_COMPARE_CONFIG.
Reports component errors and zero/nonzero support changes; byte equality remains
the pass criterion. Replay is not native FPS evidence.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import sys
import traceback

import renderdoc as rd

configuration = json.loads(Path(os.environ['SHADER_COMPARE_CONFIG']).read_text(encoding='utf-8-sig'))
root = Path(os.environ['SHADER_COMPARE_SOURCE_ROOT']).resolve()
output = Path(os.environ['SHADER_COMPARE_OUTPUT']).resolve()
assert root.parent.parent in output.parents
output.mkdir(parents=True, exist_ok=False)
sys.path.insert(0, str(root / 'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import pipeline_bindings

report = dict(passed=False, scope='Same captured dispatch, unchanged inputs; not native timing')
capture = controller = target = original = None
code = 1


def flatten(actions):
    result = []
    for action in actions:
        result.append(action)
        result.extend(flatten(action.children))
    return result


def compare(before, after, scalar_type, components):
    format = '<' + scalar_type
    assert len(before) == len(after) and len(before) % struct.calcsize(format) == 0
    maximum = changed = nonzero = 0
    channels = [dict(changedScalars=0, maximumAbsoluteError=0, squaredError=0.0,
        zeroSupportChanges=0, errorsAbove1e_6=0, errorsAbove1e_4=0, errorsAbove1e_3=0,
        maximumDifference=None) for _ in range(components)]
    scalar_count = len(before) // struct.calcsize(format)
    assert scalar_count % components == 0
    for index, ((a,), (b,)) in enumerate(zip(struct.iter_unpack(format, before), struct.iter_unpack(format, after))):
        assert math.isfinite(a) and math.isfinite(b), 'Nonfinite compute output'
        nonzero += a != 0.0
        if a == b:
            continue
        error = abs(a - b)
        maximum = max(maximum, error)
        changed += 1
        channel = channels[index % components]
        channel['changedScalars'] += 1
        channel['zeroSupportChanges'] += (a == 0) != (b == 0)
        channel['squaredError'] += error * error
        for threshold, key in ((1e-6, 'errorsAbove1e_6'), (1e-4, 'errorsAbove1e_4'), (1e-3, 'errorsAbove1e_3')):
            channel[key] += error > threshold
        if error > channel['maximumAbsoluteError']:
            channel['maximumAbsoluteError'] = error
            channel['maximumDifference'] = dict(texelIndex=index // components, before=a, after=b)
    for channel in channels:
        channel['rmsError'] = math.sqrt(channel.pop('squaredError') / (scalar_count // components))
    return dict(bytes=len(before), exact=before == after, changedScalars=changed,
        maximumAbsoluteError=maximum, nonzeroReferenceScalars=nonzero,
        components=channels,
        beforeSha256=hashlib.sha256(before).hexdigest(), afterSha256=hashlib.sha256(after).hexdigest())


try:
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['SHADER_COMPARE_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    actions = flatten(controller.GetRootActions())
    keys, metadata = pipeline_bindings(controller, rd, actions,
        lambda kind, action: kind == 'compute')
    pipelines = {key for key, value in metadata['compute'].items()
        if value['module_sha256'] == configuration['shaderSha256']}
    dispatches = [action for action in actions if action.flags & rd.ActionFlags.Dispatch
        and keys['compute'].get(action.eventId) in pipelines and not action.children]
    assert len(dispatches) == 1, 'Expected one selected compute dispatch: ' + str(len(dispatches))
    event = dispatches[0].eventId
    controller.SetFrameEvent(event, True)
    pipeline = controller.GetPipelineState()
    original = pipeline.GetShader(rd.ShaderStage.Compute)
    reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
    resources = {}
    for binding in pipeline.GetReadWriteResources(rd.ShaderStage.Compute):
        name = reflection.readWriteResources[binding.access.index].name
        if name in configuration['outputs']:
            definition = reflection.readWriteResources[binding.access.index]
            key = name if definition.bindArraySize == 1 else name + '[' + str(binding.access.arrayElement) + ']'
            resources[key] = binding.descriptor.resource
    assert {name.split('[', 1)[0] for name in resources} == set(configuration['outputs']), 'Compute output bindings missing'
    textures = {texture.resourceId: texture for texture in controller.GetTextures()}
    buffers = {buffer.resourceId: buffer for buffer in controller.GetBuffers()}
    assert all(resource in textures or resource in buffers for resource in resources.values()), 'Unbound compute output'
    component_counts = {name: textures[resource].format.compCount if resource in textures else 1 for name, resource in resources.items()}
    report['outputExtents'] = {name: dict(width=textures[resource].width, height=textures[resource].height,
        layers=textures[resource].arraysize, mips=textures[resource].mips, components=component_counts[name]) if resource in textures else dict(bufferBytes=buffers[resource].length, components=1)
        for name, resource in resources.items()}
    report.update(event=event, capturedShaderSha256=hashlib.sha256(bytes(reflection.rawBytes)).hexdigest())
    def read(resource):
        if resource not in textures:
            return bytes(controller.GetBufferData(resource, 0, 0))
        data = []
        for layer in range(textures[resource].arraysize):
            for mip in range(textures[resource].mips):
                subresource = rd.Subresource(); subresource.slice = layer; subresource.mip = mip
                data.append(bytes(controller.GetTextureData(resource, subresource)))
        return b''.join(data)
    before = {name: read(resource) for name, resource in resources.items()}
    controller.SetFrameEvent(event, True)
    repeated = {name: read(resource) for name, resource in resources.items()}
    report['originalReplayRepeat'] = {name: compare(data, repeated[name], configuration['outputs'][name.split('[', 1)[0]], component_counts[name]) for name, data in before.items()}
    assert all(value['exact'] for value in report['originalReplayRepeat'].values()), 'Original replay is not deterministic'
    for name in configuration['requireNonzero']:
        assert sum(value['nonzeroReferenceScalars'] for key, value in report['originalReplayRepeat'].items() if key.split('[', 1)[0] == name) > 0, 'Blank compute reference: ' + name
    source = Path(os.environ['SHADER_COMPARE_CANDIDATE_SPV']).read_bytes()
    target, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV, source,
        rd.ShaderCompileFlags(), rd.ShaderStage.Compute)
    assert target != rd.ResourceId.Null(), messages
    controller.ReplaceResource(original, target)
    controller.SetFrameEvent(event, True)
    after = {name: read(resource) for name, resource in resources.items()}
    report['candidate'] = {name: compare(data, after[name], configuration['outputs'][name.split('[', 1)[0]], component_counts[name]) for name, data in before.items()}
    report['candidateShaderSha256'] = hashlib.sha256(source).hexdigest()
    report['passed'] = all(value['exact'] for value in report['candidate'].values())
    code = 0 if report['passed'] else 1
except Exception:
    report['error'] = traceback.format_exc()
finally:
    (output / 'compute_shader_comparison.json').write_text(json.dumps(report, indent=2))
    if controller is not None:
        if original is not None and target is not None:
            controller.RemoveReplacement(original)
        if target is not None:
            controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    os._exit(code)
