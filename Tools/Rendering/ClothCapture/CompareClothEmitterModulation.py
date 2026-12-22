"""Check constant linear RGB emission against an otherwise identical white light.

Run with qrenderdoc --python. CLOTH_WHITE_CAPTURE, CLOTH_TINT_CAPTURE and
CLOTH_CAPTURE_OUTPUT are required. Both captures must have Debug resource names.
No shader replacement, image editing or retained raw texture files are used.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import traceback
import renderdoc as rd


def draws(actions):
    for action in actions:
        if action.flags & rd.ActionFlags.Drawcall and action.numIndices <= 6:
            yield action
        yield from draws(action.children)


def read_lighting(path):
    capture = rd.OpenCaptureFile()
    controller = None
    try:
        result = capture.OpenFile(str(path), '', None)
        if result != rd.ResultCode.Succeeded:
            raise RuntimeError(str(result))
        result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
        if result != rd.ResultCode.Succeeded:
            raise RuntimeError(str(result))
        names = {r.resourceId: r.name for r in controller.GetResources()}
        textures = {names.get(t.resourceId): t for t in controller.GetTextures()}
        lighting = textures['RawOpaqueSceneColorImage']
        gbuffer = textures['GBuffer1Image']
        events = []
        for action in draws(controller.GetRootActions()):
            controller.SetFrameEvent(action.eventId, False)
            if any(t.resource == lighting.resourceId for t in controller.GetPipelineState().GetOutputTargets()):
                events.append(action.eventId)
        if len(events) != 1:
            raise ValueError('Expected exactly one Deferred draw')
        controller.SetFrameEvent(events[0], True)
        data = bytes(controller.GetTextureData(lighting.resourceId, rd.Subresource()))
        identities = bytes(controller.GetTextureData(gbuffer.resourceId, rd.Subresource()))
        for texture in (lighting, gbuffer):
            if texture.format.compCount != 4 or texture.format.compType != rd.CompType.Float:
                raise ValueError('Expected floating RGBA textures')
        def unpack(raw, texture):
            fmt = '<4e' if texture.format.compByteWidth == 2 else '<4f'
            if len(raw) != texture.width * texture.height * struct.calcsize(fmt):
                raise ValueError('Unexpected texture readback size')
            return list(struct.iter_unpack(fmt, raw))
        return dict(width=lighting.width, height=lighting.height, event=events[0],
                    pixels=unpack(data, lighting), identities=unpack(identities, gbuffer),
                    sha256=hashlib.sha256(data).hexdigest())
    finally:
        if controller is not None:
            controller.Shutdown()
        capture.Shutdown()


def percentile(values, fraction):
    ordered = sorted(values)
    if not ordered:
        raise ValueError('No non-dark Cloth channel samples')
    position = fraction * (len(ordered) - 1)
    low = math.floor(position)
    high = math.ceil(position)
    return ordered[low] + (ordered[high] - ordered[low]) * (position - low)


output = Path(os.environ['CLOTH_CAPTURE_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
state = dict(scope='constant linear Rect emitter; separate actual frames; Cloth pixels', status='opening')
exit_code = 1
try:
    paths = [Path(os.environ['CLOTH_WHITE_CAPTURE']), Path(os.environ['CLOTH_TINT_CAPTURE'])]
    white, tint = [read_lighting(path) for path in paths]
    if (white['width'], white['height']) != (tint['width'], tint['height']):
        raise ValueError('Capture dimensions differ')
    expected = [128 / 255, 64 / 255, 1.0]
    errors = [[], [], []]
    maximum_absolute = [0.0, 0.0, 0.0]
    cloth_pixels = 0
    identity_mismatch = 0
    for a, b, ia, ib in zip(white['pixels'], tint['pixels'], white['identities'], tint['identities']):
        if round(ia[2]) != round(ib[2]):
            identity_mismatch += 1
            continue
        if round(ia[2]) != 5:
            continue
        cloth_pixels += 1
        if not all(math.isfinite(x) for x in a[:3] + b[:3]):
            raise ValueError('Nonfinite Cloth lighting')
        for channel in range(3):
            target = a[channel] * expected[channel]
            difference = abs(b[channel] - target)
            maximum_absolute[channel] = max(maximum_absolute[channel], difference)
            if target > 1e-4:
                errors[channel].append(difference / target)
    if cloth_pixels < 1000:
        raise ValueError('Insufficient Cloth coverage')
    channels = [dict(channel=name, expected_multiplier=expected[c], samples=len(errors[c]),
                     median_relative_error=percentile(errors[c], .5),
                     p95_relative_error=percentile(errors[c], .95),
                     maximum_relative_error=max(errors[c]), maximum_absolute_error=maximum_absolute[c])
                for c, name in enumerate(('R', 'G', 'B'))]
    passed = identity_mismatch == 0 and all(c['median_relative_error'] <= .005 and
        c['p95_relative_error'] <= .02 and c['maximum_absolute_error'] <= .02 for c in channels)
    state.update(status='compared', passed=passed, cloth_pixels=cloth_pixels,
                 identity_mismatch_pixels=identity_mismatch, width=white['width'], height=white['height'],
                 channels=channels, captures=[dict(path=str(p), event=r['event'], rgb_sha256=r['sha256'])
                     for p, r in zip(paths, (white, tint))])
    exit_code = 0 if passed else 1
except Exception:
    state.update(status='failed', error=traceback.format_exc())
finally:
    (output / 'cloth-emitter-modulation.json').write_text(json.dumps(state, indent=2) + '\n', encoding='utf-8')
    os._exit(exit_code)
