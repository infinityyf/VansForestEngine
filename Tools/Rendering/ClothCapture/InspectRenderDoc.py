"""Replay a Cloth validation capture without changing the engine's render graph.

Run with qrenderdoc --python. CLOTH_CAPTURE_FILE and CLOTH_CAPTURE_OUTPUT are
required. CLOTH_CAPTURE_EXPORT_MATCH optionally selects resource-name substrings
(comma-separated) for PNG inspection and lossless EXR export of floating images.
CLOTH_CAPTURE_EXPORT_RESOURCE_IDS optionally selects exact ResourceId strings
when Release builds have only generic Vulkan resource names.
CLOTH_CAPTURE_EXPORT_EVENT additionally exports that draw's output targets;
the value "lighting" resolves the actual Raw Opaque Lighting draw by its target.
CLOTH_CAPTURE_DISPLAY_EV optionally produces an ACES/sRGB diagnostic view of
the captured ColorImage; this does not assert that editor presentation passed.
"""
import json
import hashlib
import os
from pathlib import Path
import re
import math
import struct
import traceback
import zlib
import renderdoc as rd

output = Path(os.environ['CLOTH_CAPTURE_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
state = {'status': 'opening', 'capture': os.environ['CLOTH_CAPTURE_FILE']}
cap = None
controller = None
exit_code = 1
try:
    cap = rd.OpenCaptureFile()
    result = cap.OpenFile(state['capture'], '', None)
    if result != rd.ResultCode.Succeeded:
        raise RuntimeError(str(result))
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    if result != rd.ResultCode.Succeeded:
        raise RuntimeError(str(result))
    resources = {r.resourceId: r.name for r in controller.GetResources()}
    actions = []
    def visit(items):
        for action in items:
            actions.append({'event': action.eventId, 'name': action.customName,
                            'flags': str(action.flags), 'indices': action.numIndices})
            visit(action.children)
    visit(controller.GetRootActions())
    state['actions'] = actions
    controller.SetFrameEvent(max(a['event'] for a in actions), True)
    state['messages'] = [{'severity': str(m.severity), 'id': m.messageID,
                          'event': m.eventId, 'message': m.description}
                         for m in controller.GetDebugMessages()]
    state['textures'] = []
    filters = [p.lower() for p in os.environ.get('CLOTH_CAPTURE_EXPORT_MATCH', '').split(',') if p]
    selected = {p.strip() for p in os.environ.get('CLOTH_CAPTURE_EXPORT_RESOURCE_IDS', '').split(',') if p.strip()}
    display_ev_text = os.environ.get('CLOTH_CAPTURE_DISPLAY_EV')
    display_ev = float(display_ev_text) if display_ev_text is not None else None
    if display_ev is not None and (not math.isfinite(display_ev) or abs(display_ev) > 16):
        raise ValueError('Display exposure must be finite and within -16..16 EV')
    export_event = os.environ.get('CLOTH_CAPTURE_EXPORT_EVENT')
    targets = {}
    input_names = {}
    if export_event:
        if export_event == 'lighting':
            lighting = [resource for resource, name in resources.items()
                        if name == 'RawOpaqueSceneColorImage']
            if len(lighting) != 1:
                raise ValueError('Expected one named Raw Opaque Lighting target')
            events = []
            for action in actions:
                if 'Drawcall' not in action['flags'] or action['indices'] > 6:
                    continue
                controller.SetFrameEvent(action['event'], False)
                pipeline = controller.GetPipelineState()
                if any(target.resource == lighting[0] for target in pipeline.GetOutputTargets()):
                    # 附件也可能由后续 Forward 绘制写入；同时验证 Deferred 的真实输入接口。
                    shader = pipeline.GetShaderReflection(rd.ShaderStage.Pixel)
                    inputs = {resource.name for resource in shader.readOnlyResources} if shader else set()
                    if {'normalInput', 'gbufferInput0', 'gbufferInput1', 'gbufferInput2', 'ssgi'} <= inputs:
                        events.append(action['event'])
            if len(events) != 1:
                raise ValueError(f'Expected one Raw Opaque Lighting draw, found {events}')
            event = events[0]
        else:
            event = int(export_event)
        if not any(a['event'] == event for a in actions):
            raise ValueError('Requested export event is absent from capture')
        controller.SetFrameEvent(event, True)
        targets = {t.resource: f'DrawEvent{event}Output{i}' for i, t in enumerate(
            controller.GetPipelineState().GetOutputTargets()) if t.resource != rd.ResourceId.Null()}
        if export_event == 'lighting':
            targets = {resource: resources.get(resource, alias) for resource, alias in targets.items()}
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Pixel)
        for used in pipeline.GetReadOnlyResources(rd.ShaderStage.Pixel):
            if used.access.index < len(reflection.readOnlyResources):
                binding_name = reflection.readOnlyResources[used.access.index].name
                input_names[used.descriptor.resource] = binding_name
        # Resolve source interfaces rather than guessing Release resource IDs.
        bindings = set(input_names.values())
        if {'normalInput', 'gbufferInput0', 'gbufferInput1', 'gbufferInput2'} <= bindings:
            for resource, alias in list(targets.items()):
                if alias.endswith('Output0'):
                    targets[resource] = 'RawOpaqueSceneColorImage'
                elif alias.endswith('Output1'):
                    targets[resource] = 'DiffuseExitantRadianceImage'
        state['export_event'] = event
        state['pixel_shader_sha256'] = hashlib.sha256(bytes(reflection.rawBytes)).hexdigest()
        state['pixel_shader_resources'] = [r.name for r in reflection.readOnlyResources]
        state['pixel_shader_constant_blocks'] = [dict(name=r.name, size=r.byteSize,
            variables=[dict(name=v.name, offset=v.byteOffset) for v in r.variables])
            for r in reflection.constantBlocks]
        state['lighting_constants'] = []
        for index, block in enumerate(reflection.constantBlocks):
            descriptor = pipeline.GetConstantBlock(rd.ShaderStage.Pixel, index, 0).descriptor
            if not block.bufferBacked or descriptor.resource == rd.ResourceId.Null():
                continue
            raw = bytes(controller.GetBufferData(descriptor.resource, descriptor.byteOffset, block.byteSize))
            for variable in block.variables:
                if variable.name in {'cameraPosition', 'cameraDirection', 'ScreenParams',
                    'skyLightingParameters', 'deferredProbeDebug', 'gridAndQuery'}:
                    values = raw[variable.byteOffset:variable.byteOffset + 16]
                    if len(values) != 16:
                        raise ValueError('Truncated lighting constant')
                    state['lighting_constants'].append(dict(block=block.name, name=variable.name,
                        float4=list(struct.unpack('<4f', values)), uint4=list(struct.unpack('<4I', values))))
    for texture in controller.GetTextures():
        name = resources.get(texture.resourceId) or str(texture.resourceId)
        item = {'id': str(texture.resourceId), 'name': name, 'width': texture.width,
                'height': texture.height, 'depth': texture.depth, 'arraySize': texture.arraysize,
                'cubemap': texture.cubemap, 'format': texture.format.Name()}
        binding_name = input_names.get(texture.resourceId, '')
        if binding_name:
            item['shader_binding_name'] = binding_name
        state['textures'].append(item)
        if not (any(p in name.lower() or p in binding_name.lower() for p in filters) or str(texture.resourceId) in selected
                or texture.resourceId in targets):
            continue
        export_name = targets.get(texture.resourceId, binding_name or name)
        safe_name = re.sub(r'[^A-Za-z0-9._-]', '_', export_name)
        item['exports'] = []
        if not texture.cubemap and texture.format.compType == rd.CompType.Float and texture.format.compCount == 4:
            raw = bytes(controller.GetTextureData(texture.resourceId, rd.Subresource()))
            fmt = '<4e' if texture.format.compByteWidth == 2 else '<4f'
            if texture.format.compByteWidth not in (2, 4) or len(raw) != texture.width * texture.height * struct.calcsize(fmt):
                raise ValueError('Unsupported floating RGBA readback layout')
            low = [math.inf] * 4
            high = [-math.inf] * 4
            nonfinite = 0
            nonzero_rgb = 0
            material_counts = {} if name == 'GBuffer1Image' or binding_name == 'gbufferInput1' else None
            for pixel in struct.iter_unpack(fmt, raw):
                nonfinite += not all(math.isfinite(v) for v in pixel)
                nonzero_rgb += any(v != 0 for v in pixel[:3])
                if material_counts is not None and math.isfinite(pixel[2]):
                    material = str(round(pixel[2]))
                    material_counts[material] = material_counts.get(material, 0) + 1
                for channel, value in enumerate(pixel):
                    if math.isfinite(value):
                        low[channel] = min(low[channel], value)
                        high[channel] = max(high[channel], value)
            item['readback'] = dict(minimum_rgba=low, maximum_rgba=high,
                nonfinite_pixels=nonfinite, nonzero_rgb_pixels=nonzero_rgb,
                sha256=hashlib.sha256(raw).hexdigest())
            if material_counts is not None:
                item['readback']['material_pixel_counts'] = material_counts
            if display_ev is not None and name == 'ColorImage':
                if nonfinite:
                    raise ValueError('Nonfinite HDR cannot produce a display preview')
                # The captured linear scene is unchanged. This is a diagnostic
                # display transform: the existing PostProcess.frag ACESFilm,
                # fixed exposure, then the standard sRGB framebuffer transfer.
                rgba = bytearray()
                for pixel in struct.iter_unpack(fmt, raw):
                    for value in pixel[:3]:
                        x = max(value, 0.0) * (2.0 ** display_ev)
                        y = min(max((x * (2.51 * x + 0.03)) /
                            (x * (2.43 * x + 0.59) + 0.14), 0.0), 1.0)
                        srgb = 12.92 * y if y <= 0.0031308 else 1.055 * (y ** (1.0 / 2.4)) - 0.055
                        rgba.append(round(255.0 * srgb))
                    rgba.append(255)
                def png_chunk(kind, data):
                    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
                rows = b''.join(b'\0' + rgba[y * texture.width * 4:(y + 1) * texture.width * 4]
                    for y in range(texture.height))
                display_path = output / 'ClothHDRDisplay.png'
                header = struct.pack('>IIBBBBB', texture.width, texture.height, 8, 6, 0, 0, 0)
                display_path.write_bytes(b'\x89PNG\r\n\x1a\n' + png_chunk(b'IHDR', header) +
                    png_chunk(b'sRGB', b'\0') + png_chunk(b'IDAT', zlib.compress(rows)) + png_chunk(b'IEND', b''))
                item['diagnostic_display'] = dict(path=str(display_path), exposure_ev=display_ev,
                    transform='Existing ACESFilm plus sRGB; captured linear HDR remains unchanged',
                    source_sha256=item['readback']['sha256'])
        for face in range(min(texture.arraysize, 6) if texture.cubemap else 1):
            save = rd.TextureSave()
            save.resourceId = texture.resourceId
            save.mip = 0
            save.slice.sliceIndex = face
            save.destType = rd.FileType.PNG
            suffix = '_face' + str(face) if texture.cubemap else ''
            path = output / (safe_name + suffix + '.png')
            exported = {'png_result': str(controller.SaveTexture(save, str(path))), 'png': str(path)}
            if texture.format.compType == rd.CompType.Float:
                save.destType = rd.FileType.EXR
                path = output / (safe_name + suffix + '.exr')
                exported.update(exr_result=str(controller.SaveTexture(save, str(path))), exr=str(path))
            item['exports'].append(exported)
    state['status'] = 'replayed'
    exit_code = 0
except Exception:
    state.update(status='failed', error=traceback.format_exc())
finally:
    (output / 'renderdoc-inspection.json').write_text(json.dumps(state, indent=2), encoding='utf-8')
    if controller is not None:
        controller.Shutdown()
    if cap is not None:
        cap.Shutdown()
    os._exit(exit_code)
