"""Compare captured Deferred output with the current SPIR-V on the same frame.

Run through qrenderdoc --python. Required environment: CLOTH_CAPTURE_FILE,
CLOTH_CAPTURE_OUTPUT, CLOTH_REPLACEMENT_SHADER. The capture is read-only; this
tests the specified shader revision, not an older engine or full-frame history.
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
        if action.flags & rd.ActionFlags.Drawcall:
            yield action
        for child in draws(action.children):
            yield child


def pixels(data, texture):
    assert texture.format.compCount == 4
    assert texture.format.compType == rd.CompType.Float
    assert texture.format.compByteWidth in (2, 4)
    fmt = '<4e' if texture.format.compByteWidth == 2 else '<4f'
    assert len(data) == texture.width * texture.height * struct.calcsize(fmt)
    return struct.iter_unpack(fmt, data)


output = Path(os.environ['CLOTH_CAPTURE_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
state = {'scope': 'same-frame Deferred shader replacement; non-Cloth material pixels',
         'capture': os.environ['CLOTH_CAPTURE_FILE'], 'status': 'opening'}
capture = None
controller = None
original = None
replacement = None
exit_code = 1
try:
    capture = rd.OpenCaptureFile()
    result = capture.OpenFile(state['capture'], '', None)
    assert result == rd.ResultCode.Succeeded, str(result)
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    names = {r.resourceId: r.name for r in controller.GetResources()}
    textures = {names[t.resourceId]: t for t in controller.GetTextures()}
    lighting = textures['RawOpaqueSceneColorImage']
    gbuffer = textures['GBuffer1Image']
    light_draws = []
    for action in draws(controller.GetRootActions()):
        if action.numIndices > 6:
            continue
        controller.SetFrameEvent(action.eventId, False)
        pipeline = controller.GetPipelineState()
        if any(target.resource == lighting.resourceId for target in pipeline.GetOutputTargets()):
            light_draws.append((action.eventId, pipeline.GetShader(rd.ShaderStage.Pixel)))
    assert len(light_draws) == 1, 'Expected one Deferred lighting draw: ' + str(light_draws)
    event, original = light_draws[0]
    controller.SetFrameEvent(event, True)
    reflection = controller.GetPipelineState().GetShaderReflection(rd.ShaderStage.Pixel)
    # Keep the captured shader to reproduce both revisions on a later warm
    # frame, without rolling back or modifying engine source files.
    (output / 'captured-deferred.spv').write_bytes(bytes(reflection.rawBytes))
    subresource = rd.Subresource()
    before = controller.GetTextureData(lighting.resourceId, subresource)
    identities = controller.GetTextureData(gbuffer.resourceId, subresource)
    source = Path(os.environ['CLOTH_REPLACEMENT_SHADER']).read_bytes()
    replacement, errors = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV,
        source, rd.ShaderCompileFlags(), rd.ShaderStage.Pixel)
    assert replacement != rd.ResourceId.Null(), errors
    state.update(shader_sha256=hashlib.sha256(source).hexdigest(), event=event,
                 shader_build_messages=errors, width=lighting.width, height=lighting.height)
    controller.ReplaceResource(original, replacement)
    controller.SetFrameEvent(event, True)
    after = controller.GetTextureData(lighting.resourceId, subresource)
    non_cloth = dict(pixels=0, changed_pixels=0, maximum_absolute_rgb_error=0.0)
    cloth = dict(pixels=0, changed_pixels=0, maximum_absolute_rgb_error=0.0)
    for a, b, identity in zip(pixels(before, lighting), pixels(after, lighting), pixels(identities, gbuffer)):
        material = round(identity[2])
        if material == 0:
            continue
        stats = cloth if material == 5 else non_cloth
        assert all(math.isfinite(x) for x in a[:3] + b[:3]), 'Nonfinite RGB'
        difference = max(abs(x-y) for x, y in zip(a[:3], b[:3]))
        stats['pixels'] += 1
        stats['changed_pixels'] += difference > 0
        stats['maximum_absolute_rgb_error'] = max(stats['maximum_absolute_rgb_error'], difference)
    assert non_cloth['pixels'] > 0 and cloth['pixels'] > 0, 'Both material classes must be present'
    state.update(non_cloth=non_cloth, cloth=cloth,
                 passed=non_cloth['maximum_absolute_rgb_error'] == 0.0, status='compared')
    state.update(captured_rgb_data_sha256=hashlib.sha256(before).hexdigest(),
                 current_rgb_data_sha256=hashlib.sha256(after).hexdigest())
    exit_code = 0 if state['passed'] else 1
except Exception:
    state.update(status='failed', error=traceback.format_exc())
finally:
    (output / 'cloth-shader-regression.json').write_text(json.dumps(state, indent=2)+'\n', encoding='utf-8')
    if controller is not None:
        if original is not None and replacement is not None:
            controller.RemoveReplacement(original)
            controller.FreeTargetResource(replacement)
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    os._exit(exit_code)
