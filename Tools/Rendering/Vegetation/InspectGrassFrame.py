"""Read captured grass draw statistics and texture bindings with qrenderdoc --python.

Requires FOREST_GRASS_SOURCE_ROOT, FOREST_GRASS_CAPTURE_FILE and
FOREST_GRASS_CAPTURE_OUTPUT. Replay counters are not native frame timings.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import traceback

import renderdoc as rd

sys.dont_write_bytecode = True
root = Path(os.environ['FOREST_GRASS_SOURCE_ROOT']).resolve()
output = Path(os.environ['FOREST_GRASS_CAPTURE_OUTPUT']).resolve()
workspace = root.parent.parent
assert workspace in output.parents
output.mkdir(parents=True, exist_ok=False)
sys.path.insert(0, str(root / 'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import pipeline_bindings

report = dict(passed=False, scope='RenderDoc replay draw counts and bindings; not native FPS or visual acceptance')
capture = controller = None
code = 1


def publish():
    (output / 'grass_draw_inspection.json').write_text(json.dumps(report, indent=2), encoding='utf-8')


def flatten(actions):
    result = []
    for action in actions:
        result.append(action)
        result.extend(flatten(action.children))
    return result


def scalar_fields(value):
    result = {}
    for name in dir(value):
        if name.startswith('_') or name in ('this', 'thisown'):
            continue
        field = getattr(value, name)
        if callable(field):
            continue
        if isinstance(field, (str, int, float, bool)):
            result[name] = field
        else:
            result[name] = str(field)[:200]
    return result


def artifact_hashes(program):
    hashes = set()
    for folder in (root / 'Library/Artifacts/Shaders/Programs').glob(program + '-*'):
        active = json.loads((folder / 'active.json').read_text(encoding='utf-8-sig'))
        current = folder / 'Objects' / active['artifactKey']
        manifest = json.loads((current / 'manifest.json').read_text(encoding='utf-8-sig'))
        for stage in manifest['stages']:
            if stage['stage'] == 'frag':
                hashes.add(hashlib.sha256((current / stage['file']).read_bytes()).hexdigest())
    return hashes


try:
    path = Path(os.environ['FOREST_GRASS_CAPTURE_FILE']).resolve(strict=True)
    report.update(status='opening', capture=str(path), captureBytes=path.stat().st_size)
    publish()
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(str(path), '', None) == rd.ResultCode.Succeeded, 'Capture file is incomplete or unreadable'
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, 'Capture replay device failed: ' + str(result)
    actions = flatten(controller.GetRootActions())
    report.update(status='classifying pipelines', actionCount=len(actions))
    publish()
    keys, metadata = pipeline_bindings(controller, rd, actions)
    expected = artifact_hashes('GrassDepth') | artifact_hashes('GrassVisible')
    grass_pipelines = {key for key, value in metadata['graphics'].items()
        if value['module_sha256'] in expected or any('grassalbedo' in name.lower() for name in value['readonly'])}
    report['expectedFragmentHashes'] = sorted(expected)
    report['graphicsPipelineMetadata'] = [dict(pipeline=str(key), readonly=sorted(value['readonly']),
        fragmentModuleSha256=value['module_sha256']) for key, value in metadata['graphics'].items()]
    report['grassPipelineCount'] = len(grass_pipelines)
    report['candidateOutputCounts'] = []
    publish()
    images = {str(image.resourceId): image for image in controller.GetTextures()}
    names = {str(value.resourceId): value.name for value in controller.GetResources()}
    grass = []
    textures = {}
    phases = {}
    layout = (root / 'Source/EngineCore/RenderCore/VansGBufferLayout.h').read_text(encoding='utf-8-sig')
    color_count = int(re.search(r'VansGBufferColorAttachmentCount\s*=\s*(\d+)', layout).group(1))
    report['gbufferColorAttachmentCount'] = color_count
    for action in actions:
        if not action.flags & rd.ActionFlags.Drawcall or action.children:
            continue
        if keys['graphics'].get(action.eventId) not in grass_pipelines:
            continue
        controller.SetFrameEvent(action.eventId, False)
        pipe = controller.GetPipelineState()
        targets = [value for value in pipe.GetOutputTargets() if str(value.resource) in images]
        report['candidateOutputCounts'].append(len(targets))
        if len(targets) != color_count:
            continue
        blends = pipe.GetColorBlends()
        masks = [int(blend.writeMask) for blend in blends]
        phase = 'depth' if masks and not any(masks) else 'color'
        state = controller.GetVulkanPipelineState()
        reflection = pipe.GetShaderReflection(rd.ShaderStage.Fragment)
        module = bytes(reflection.rawBytes)
        if phase not in phases:
            phases[phase] = dict(writeMasks=masks, depthStencil=scalar_fields(state.depthStencil),
                fragmentModuleSha256=hashlib.sha256(module).hexdigest())
            (output / ('grass_' + phase + '.spv')).write_bytes(module)
        bindings = {}
        for value in pipe.GetReadOnlyResources(rd.ShaderStage.Fragment):
            definition = reflection.readOnlyResources[value.access.index]
            identity = str(value.descriptor.resource)
            image = images.get(identity)
            if image is None:
                continue
            bindings[definition.name] = identity
            if identity not in textures:
                textures[identity] = dict(name=names.get(identity), width=image.width, height=image.height,
                    mips=image.mips, arraysize=image.arraysize, format=image.format.Name(),
                    slots=[definition.name])
            elif definition.name not in textures[identity]['slots']:
                textures[identity]['slots'].append(definition.name)
        sampler_states = []
        if hasattr(pipe, 'GetSamplers'):
            sampler_states = [scalar_fields(value.descriptor) for value in pipe.GetSamplers(rd.ShaderStage.Fragment)]
        output_sizes = []
        for target in targets:
            image = images.get(str(target.resource))
            if image is not None:
                output_sizes.append([image.width, image.height])
        grass.append(dict(eventId=action.eventId, phase=phase, numIndices=action.numIndices,
            numInstances=action.numInstances, textures=bindings, samplers=sampler_states, outputSizes=output_sizes))
    report.update(status='reading pipeline counters', phases=phases, draws=grass, textures=textures)
    publish()
    assert grass and 'depth' in phases and 'color' in phases, 'Missing the captured production grass passes'
    available = set(controller.EnumerateCounters())
    selected = {}
    for name in ('IAVertices', 'IAPrimitives', 'VSInvocations', 'PSInvocations',
                 'RasterizerInvocations', 'RasterizedPrimitives', 'SamplesPassed'):
        identity = getattr(rd.GPUCounter, name, None)
        if identity is not None and identity in available:
            selected[identity] = name
    report['availableCounters'] = [dict(id=int(value), name=controller.DescribeCounter(value).name)
        for value in available]
    measured = {}
    if selected:
        for value in controller.FetchCounters(list(selected)):
            measured.setdefault(value.eventId, {})[selected[value.counter]] = int(value.value.u64)
    totals = dict(depth={}, color={})
    for draw in grass:
        draw['counters'] = measured.get(draw['eventId'], {})
        for name, value in draw['counters'].items():
            totals[draw['phase']][name] = totals[draw['phase']].get(name, 0) + value
    report.update(status='complete', passed=True, counterTotals=totals)
    publish()
    code = 0
except Exception:
    report.update(status='failed', error=traceback.format_exc())
    publish()
finally:
    if controller is not None:
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    # 仅结束本工具启动的无交互 qrenderdoc helper。
    os._exit(code)
