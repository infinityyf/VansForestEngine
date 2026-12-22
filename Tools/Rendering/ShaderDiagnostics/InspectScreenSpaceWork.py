"""Read SSR tile/warp occupancy and GTAO estimator distribution via qrenderdoc.

Uses SHADER_COMPARE_SOURCE_ROOT, SHADER_COMPARE_CAPTURE_FILE and
SHADER_COMPARE_OUTPUT. This is workload evidence, not native GPU timing.
"""
import collections
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import traceback

import renderdoc as rd

root = Path(os.environ['SHADER_COMPARE_SOURCE_ROOT']).resolve()
output = Path(os.environ['SHADER_COMPARE_OUTPUT']).resolve()
output.mkdir(parents=True, exist_ok=False)
sys.path.insert(0, str(root / 'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import pipeline_bindings

report = {'passed': False, 'scope': 'Captured SSR/GTAO work; not native timing'}
capture = controller = None
code = 1


def flatten(actions):
    return [item for action in actions for item in [action] + flatten(action.children)]


try:
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['SHADER_COMPARE_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert status == rd.ResultCode.Succeeded, str(status)
    actions = flatten(controller.GetRootActions())
    keys, metadata = pipeline_bindings(controller, rd, actions, lambda kind, action: kind == 'compute')
    selected = {key for key, value in metadata['compute'].items()
                if {'inputHIZ', 'inputColor'}.issubset(value['readonly'])
                and {'traceRadiance', 'traceDistance'}.issubset(value['readwrite'])}
    dispatches = [a for a in actions if a.flags & rd.ActionFlags.Dispatch
                  and keys['compute'].get(a.eventId) in selected and not a.children]
    assert len(dispatches) == 1, str(len(dispatches))
    event = dispatches[0].eventId
    controller.SetFrameEvent(event, True)
    pipe = controller.GetPipelineState()
    reflection = pipe.GetShaderReflection(rd.ShaderStage.Compute)
    resources = {reflection.readWriteResources[b.access.index].name: b.descriptor.resource
                 for b in pipe.GetReadWriteResources(rd.ShaderStage.Compute)}
    report.update(event=event, resources={k: str(v) for k, v in resources.items()},
                  capturedShaderSha256=hashlib.sha256(bytes(reflection.rawBytes)).hexdigest())
    control_name = next(n for n in resources if 'Control' in n)
    list_name = next(n for n in resources if 'List' in n)
    control = struct.unpack('<4I', bytes(controller.GetBufferData(resources[control_name], 0, 16)))
    count, x, y, z = control
    records = list(struct.iter_unpack('<3I', bytes(controller.GetBufferData(resources[list_name], 0, count * 12))))
    occupancy = collections.Counter((bin(lo).count('1') + bin(hi).count('1')) for _, lo, hi in records)
    active = sum(k * v for k, v in occupancy.items())
    report.update(control=control, activePixels=active, scheduledPixelSlots=count * 64,
                  occupancyHistogram=dict(sorted(occupancy.items())), activeFraction=active / max(count * 64, 1))
    report['rayWarps32'] = {
        'withActivePixels': sum(sum(((lo | (hi << 32)) >> (8 * w)) & 255 != 0 for w in range(8))
                                for _, lo, hi in records),
        'afterStablePixelCompaction': sum((n + 7) // 8 * frequency for n, frequency in occupancy.items())}
    (output / 'tile_records.bin').write_bytes(b''.join(struct.pack('<3I', *r) for r in records))
    textures = {t.resourceId: t for t in controller.GetTextures()}
    before = {n: bytes(controller.GetTextureData(resources[n], rd.Subresource()))
              for n in ('traceRadiance', 'traceDistance')}
    report['outputs'] = {n: dict(bytes=len(data), width=textures[resources[n]].width,
                                  height=textures[resources[n]].height,
                                  sha256=hashlib.sha256(data).hexdigest()) for n, data in before.items()}
    controller.SetFrameEvent(event, True)
    report['originalReplayRepeat'] = {n: before[n] == bytes(controller.GetTextureData(resources[n], rd.Subresource()))
                                      for n in before}
    ao_keys = {key for key, value in metadata['compute'].items()
               if {'normalInput', 'materialInput', 'positionInput', 'depthInput'}.issubset(value['readonly'])
               and {'rawOutput', 'edgeOutput'}.issubset(value['readwrite'])}
    ao_actions = [a for a in actions if a.flags & rd.ActionFlags.Dispatch
                  and keys['compute'].get(a.eventId) in ao_keys and not a.children]
    assert len(ao_actions) == 1, str(len(ao_actions))
    controller.SetFrameEvent(ao_actions[0].eventId, True)
    pipe = controller.GetPipelineState()
    reflection = pipe.GetShaderReflection(rd.ShaderStage.Compute)
    inputs = {reflection.readOnlyResources[b.access.index].name: b.descriptor.resource
              for b in pipe.GetReadOnlyResources(rd.ShaderStage.Compute)}
    outputs = {reflection.readWriteResources[b.access.index].name: b.descriptor.resource
               for b in pipe.GetReadWriteResources(rd.ShaderStage.Compute)}
    raw = textures[outputs['rawOutput']]
    position_texture = textures[inputs['positionInput']]
    sx = (position_texture.width + raw.width - 1) // raw.width
    sy = (position_texture.height + raw.height - 1) // raw.height
    data = {n: bytes(controller.GetTextureData(inputs[n], rd.Subresource()))
            for n in ('positionInput', 'normalInput', 'materialInput')}
    formats = {n: struct.Struct('<' + ('f' if textures[inputs[n]].format.compByteWidth == 4 else 'e') *
                                textures[inputs[n]].format.compCount) for n in data}
    grass_id = int(re.search(r'^#define\s+MATERIAL_ID_GRASS\s+(\d+)',
                            (root / 'EngineAssets/Shaders/Common/Common.glsl').read_text(encoding='utf-8-sig'), re.MULTILINE).group(1))
    ao_counts = collections.Counter()
    mixed = collections.defaultdict(set)
    for y in range(raw.height):
        for x in range(raw.width):
            pixel = min(y * sy, position_texture.height - 1) * position_texture.width + min(x * sx, position_texture.width - 1)
            p, n, m = [formats[k].unpack_from(data[k], pixel * formats[k].size)
                       for k in ('positionInput', 'normalInput', 'materialInput')]
            kind = 'invalid' if p[3] <= 0 or sum(v*v for v in n[:3]) < .25 else ('grass' if round(m[2]) == grass_id else 'horizon')
            ao_counts[kind] += 1
            mixed[(x // 8, y // 8)].add(kind)
    report['gtaoWork'] = dict(event=ao_actions[0].eventId, width=raw.width, height=raw.height,
                             pixels=dict(ao_counts), tiles=len(mixed),
                             mixedEstimatorTiles=sum('grass' in v and 'horizon' in v for v in mixed.values()))
    report['passed'] = True
    code = 0
except Exception:
    report['error'] = traceback.format_exc()
finally:
    (output / 'ssr_work.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    if controller is not None:
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    os._exit(code)
