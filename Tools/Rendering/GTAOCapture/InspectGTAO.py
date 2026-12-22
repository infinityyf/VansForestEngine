"""Read-only GTAO and Present export, run with qrenderdoc --python.

GTAO_CAPTURE_FILE and GTAO_CAPTURE_OUTPUT are required. Resources are resolved
from the actual compute bindings, including Release captures without labels.
"""
import gzip
import hashlib
import json
import os
from pathlib import Path
import struct
import traceback
import zlib
import renderdoc as rd


def flatten(actions):
    return [a for action in actions for a in [action] + flatten(action.children)]


def gray_png(path, width, height, values):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    pixels = bytes(max(0, min(255, round(v * 255))) for v in values)
    rows = b''.join(b'\0' + pixels[y*width:(y+1)*width] for y in range(height))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


out = Path(os.environ['GTAO_CAPTURE_OUTPUT'])
out.mkdir(parents=True, exist_ok=False)
report = dict(passed=False, capture=os.environ['GTAO_CAPTURE_FILE'], stages=[])
capture = controller = None
replacements = []
code = 1
try:
    capture = rd.OpenCaptureFile()
    status = capture.OpenFile(report['capture'], '', None)
    assert status == rd.ResultCode.Succeeded, str(status)
    status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert status == rd.ResultCode.Succeeded, str(status)
    textures = {t.resourceId: t for t in controller.GetTextures()}
    resources = {r.resourceId: r.name for r in controller.GetResources()}
    actions = flatten(controller.GetRootActions())
    seen = set()
    stage_bindings = {}

    def export(resource, name, grayscale=False):
        texture = textures[resource]
        data = bytes(controller.GetTextureData(resource, rd.Subresource()))
        (out / (name + '.raw.gz')).write_bytes(gzip.compress(data))
        if grayscale:
            fmt = '<' + ('e' if texture.format.compByteWidth == 2 else 'f') * texture.format.compCount
            gray_png(out / (name + '.png'), texture.width, texture.height,
                     (v[0] for v in struct.iter_unpack(fmt, data)))
        else:
            save = rd.TextureSave(); save.resourceId = resource; save.mip = 0
            save.slice.sliceIndex = 0; save.destType = rd.FileType.PNG
            assert controller.SaveTexture(save, str(out / (name + '.png')))
        return dict(resource=str(resource), width=texture.width, height=texture.height,
                    format=texture.format.Name(), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())

    for action in actions:
        if not action.flags & rd.ActionFlags.Dispatch:
            continue
        controller.SetFrameEvent(action.eventId, False)
        pipe = controller.GetPipelineState()
        shader = pipe.GetShader(rd.ShaderStage.Compute)
        reflection = pipe.GetShaderReflection(rd.ShaderStage.Compute)
        if reflection is None:
            continue
        names = {r.name for r in reflection.readWriteResources}
        if 'rawOutput' in names and 'edgeOutput' in names:
            stage = 'main'
        elif 'depthOutput' in names and any(r.name == 'depthInput' for r in reflection.readOnlyResources):
            stage = 'depth'
        elif any(r.name == 'rawInput' for r in reflection.readOnlyResources) and any(r.name == 'edgeInput' for r in reflection.readOnlyResources):
            stage = 'denoise'
        else:
            continue
        bound = {}
        for definitions, used in [(reflection.readOnlyResources, pipe.GetReadOnlyResources(rd.ShaderStage.Compute)),
                                  (reflection.readWriteResources, pipe.GetReadWriteResources(rd.ShaderStage.Compute))]:
            for value in used:
                bound[definitions[value.access.index].name] = value.descriptor.resource
        item = dict(stage=stage, event=action.eventId, shader=str(shader),
                    sha256=hashlib.sha256(bytes(reflection.rawBytes)).hexdigest(),
                    bindings={n: str(v) for n,v in bound.items()})
        for slot, block in enumerate(reflection.constantBlocks):
            if not any(v.name == 'sliceCount' for v in block.variables):
                continue
            descriptor = pipe.GetConstantBlock(rd.ShaderStage.Compute, slot, 0).descriptor
            variables = controller.GetCBufferVariableContents(pipe.GetComputePipelineObject(), shader,
                rd.ShaderStage.Compute, reflection.entryPoint, slot, descriptor.resource,
                descriptor.byteOffset, descriptor.byteSize)
            integers = {'sliceCount', 'stepsPerSide', 'sourceMip', 'mipCount'}
            item['parameters'] = {v.name: (v.value.s32v[0] if v.name in integers else v.value.f32v[0]) for v in variables}
        report['stages'].append(item)
        stage_bindings[stage] = (shader, action.eventId, bound, item)
        (out / (stage + '.spv')).write_bytes(bytes(reflection.rawBytes))
        if stage == 'main':
            item['raw'] = export(bound['rawOutput'], 'raw', True)
            item['normal'] = export(bound['normalInput'], 'normal')
            item['position'] = export(bound['positionInput'], 'position')
            # A portable, lossless input bundle for the standalone production GPU benchmark.
            # Data is external profiling evidence; no default test depends on its location.
            bundle = dict(event=action.eventId, parameters=item['parameters'], inputs={}, references={})
            for name in ('positionInput', 'normalInput', 'materialInput', 'depthInput', 'rawOutput', 'edgeOutput'):
                texture = textures[bound[name]]
                assert texture.format.compType == rd.CompType.Float, name
                metadata = dict(width=texture.width, height=texture.height,
                    components=texture.format.compCount, componentBytes=texture.format.compByteWidth,
                    format=texture.format.Name(), mips=[])
                for mip in range(texture.mips if name == 'depthInput' else 1):
                    subresource = rd.Subresource(); subresource.mip = mip
                    data = bytes(controller.GetTextureData(bound[name], subresource))
                    width, height = max(1, texture.width >> mip), max(1, texture.height >> mip)
                    assert len(data) == width * height * metadata['components'] * metadata['componentBytes'], name
                    filename = name + '-mip' + str(mip) + '.bin'
                    (out / filename).write_bytes(data)
                    metadata['mips'].append(dict(file=filename, bytes=len(data),
                        sha256=hashlib.sha256(data).hexdigest()))
                destination = bundle['references'] if name in ('rawOutput', 'edgeOutput') else bundle['inputs']
                destination[name] = metadata
            cameras = []
            for slot, block in enumerate(reflection.constantBlocks):
                if not block.bufferBacked or not any(v.name == 'ScreenParams' for v in block.variables):
                    continue
                descriptor = pipe.GetConstantBlock(rd.ShaderStage.Compute, slot, 0).descriptor
                data = bytes(controller.GetBufferData(descriptor.resource, descriptor.byteOffset, block.byteSize))
                assert len(data) == block.byteSize
                filename = 'camera.bin'; (out / filename).write_bytes(data)
                cameras.append(dict(file=filename, bytes=len(data), sha256=hashlib.sha256(data).hexdigest()))
            assert len(cameras) == 1, 'Expected the actual bound camera block'
            bundle['camera'] = cameras[0]
            (out / 'benchmark.json').write_text(json.dumps(bundle, indent=2), encoding='utf-8')
            item['benchmarkBundle'] = 'benchmark.json'
        if stage == 'denoise':
            item['result'] = export(bound['result'], 'denoised', True)
        seen.add(stage)
    controller.SetFrameEvent(max(a.eventId for a in actions), True)
    report['present'] = []
    for resource, texture in textures.items():
        if 'Swapchain Image' in resources.get(resource, ''):
            report['present'].append(export(resource, 'present-' + str(int(resource))))
    # 可选同帧 A/B：旧 Main 需预先固定旧采样参数，避免误用新帧中的 push constants。
    if os.environ.get('GTAO_BASELINE_SHADERS'):
        baseline = Path(os.environ['GTAO_BASELINE_SHADERS'])
        report['same_frame_baseline'] = {}
        for stage in ('depth', 'main', 'denoise'):
            original = stage_bindings[stage][0]
            source = (baseline / (stage + '.spv')).read_bytes()
            replacement, errors = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV,
                source, rd.ShaderCompileFlags(), rd.ShaderStage.Compute)
            assert replacement != rd.ResourceId.Null(), errors
            controller.ReplaceResource(original, replacement)
            replacements.append((original, replacement))
            report['same_frame_baseline'][stage + '_shader_sha256'] = hashlib.sha256(source).hexdigest()
        _, event, bound, current = stage_bindings['main']
        controller.SetFrameEvent(event, True)
        for name in ('normal', 'position'):
            resource = bound[name + 'Input']
            digest = hashlib.sha256(bytes(controller.GetTextureData(resource, rd.Subresource()))).hexdigest()
            assert digest == current[name]['sha256'], 'A/B changed upstream ' + name
        report['same_frame_baseline']['inputs_identical'] = True
        report['same_frame_baseline']['raw'] = export(bound['rawOutput'], 'baseline-raw', True)
        _, event, bound, _ = stage_bindings['denoise']
        controller.SetFrameEvent(event, True)
        report['same_frame_baseline']['denoised'] = export(bound['result'], 'baseline-denoised', True)
    assert {'main', 'depth', 'denoise'} <= seen, str(seen)
    report['passed'] = True
    code = 0
except BaseException:
    report['error'] = traceback.format_exc()
finally:
    if controller:
        for original, replacement in replacements:
            controller.RemoveReplacement(original)
            controller.FreeTargetResource(replacement)
    if controller: controller.Shutdown()
    if capture: capture.Shutdown()
    (out / 'inspection.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    os._exit(code)
