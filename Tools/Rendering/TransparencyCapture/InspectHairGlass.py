"""只读检查 Hair 局部记录、Glass suffix 与冻结输入的生产 shader 对照。

qrenderdoc --python；显式传入 TRANSPARENCY_CAPTURE_FILE、
TRANSPARENCY_AUDIT_OUTPUT、TRANSPARENCY_SOURCE_ROOT、
TRANSPARENCY_EXPECT_HAIR_QUERY (0/1)。所有 shader 对照仅存在于 replay。
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import traceback
import renderdoc as rd
import sys
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from InspectTransparencyQueries import is_surface_resolve_resources
from CaptureOutput import attachment_events, surface_transmission

output = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
root = Path(os.environ['TRANSPARENCY_SOURCE_ROOT'])
expect_query = os.environ['TRANSPARENCY_EXPECT_HAIR_QUERY'] == '1'
report = {'passed': False, 'expected_query': expect_query}
capture = controller = None
targets, replaced, temporary = [], [], []
query_replacements=set()
EMPTY = 0xffffffff
exit_code = 1


def publish():
    (output/'hair-glass-audit.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def descriptors(stage):
    pipeline = controller.GetPipelineState()
    reflection = pipeline.GetShaderReflection(stage)
    items = {}
    if reflection:
        for definitions, used in [(reflection.readOnlyResources, pipeline.GetReadOnlyResources(stage)),
                                  (reflection.readWriteResources, pipeline.GetReadWriteResources(stage))]:
            for item in used:
                if item.access.index < len(definitions):
                    items[definitions[item.access.index].name] = item.descriptor
    return pipeline, items










def image(resource_id):
    return bytes(controller.GetTextureData(resource_id, rd.Subresource()))


def build(path, stage):
    target, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV,
        Path(path).read_bytes(), rd.ShaderCompileFlags(), stage)
    assert target != rd.ResourceId.Null(), messages
    targets.append(target)
    return target


def replace(original, target):
    controller.ReplaceResource(original, target)
    replaced.append(original)


def restore():
    while replaced:
        controller.RemoveReplacement(replaced.pop())


def compile_source(source, stem):
    path, module = output/(stem+'.comp'), output/(stem+'.spv')
    temporary.extend([path, module])
    path.write_text(source, encoding='utf-8')
    result = subprocess.run([os.environ.get('TRANSPARENCY_GLSLANG',
        r'C:\VulkanSDK\1.4.321.1\Bin\glslangValidator.exe'), '-V', '--target-env',
        'vulkan1.2', '-Os', str(path), '-o', str(module)], stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, universal_newlines=True)
    assert result.returncode == 0, result.stdout+result.stderr
    return build(module, rd.ShaderStage.Compute)




try:
    report['stage'] = 'opening capture'
    publish()
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert status == rd.ResultCode.Succeeded, str(status)
    report['stage'] = 'discovering production draws and resolves'
    publish()
    resolves, hair_modules, query_modules = [], set(), set()
    gi = False
    actions=flatten(controller.GetRootActions())
    for action in actions:
        if action.flags & rd.ActionFlags.Dispatch:
            controller.SetFrameEvent(action.eventId, False)
            pipeline, items = descriptors(rd.ShaderStage.Compute)
            if is_surface_resolve_resources(items):
                push = struct.unpack_from('<8I', bytes(controller.GetVulkanPipelineState().pushconsts))
                resolves.append((action.eventId, push, pipeline.GetShader(rd.ShaderStage.Compute)))
        elif action.flags & rd.ActionFlags.Drawcall:
            controller.SetFrameEvent(action.eventId, False)
            pipeline, items = descriptors(rd.ShaderStage.Pixel)
            if 'hairAlpha' in items and any('surfacerecords' in n.lower() for n in items):
                module = pipeline.GetShader(rd.ShaderStage.Pixel)
                hair_modules.add(module)
                if 'hairSkyDiffuse' in items:
                    query_modules.add(module)
                    gi |= any('giirradiance' in n.lower() for n in items)
    assert resolves and hair_modules
    assert bool(query_modules) == expect_query, ('Wrong Hair capture program', len(query_modules))
    assert len({r[2] for r in resolves}) == 1
    original = resolves[0][2]
    report.update(resolve_events=[r[0] for r in resolves], phases=[r[1][4] for r in resolves],
        hair_capture_programs=len(hair_modules), local_capture_programs=len(query_modules), gi_probe_variant=gi)
    publish()
    final_event = attachment_events(controller,rd,actions)[-1]
    controller.SetFrameEvent(resolves[-1][0], True)
    _, items = descriptors(rd.ShaderStage.Compute)
    color = items['transparencySceneColor'].resource
    controller.SetFrameEvent(final_event, True)
    native = image(color)
    report['native_final_hdr_sha256'] = hashlib.sha256(native).hexdigest()
    from InspectTransparencyQueries import audit_queries
    query_report=audit_queries(controller,rd,output,root,targets,query_replacements,temporary) if expect_query else None
    if query_report is not None:
        assert query_report['retained_kind_counts'].get(4,0)>0
        report.update(query_report,expected_query=True,stage='audited')
    else:
        assert not expect_query,'The fixture did not execute a complete Glass/Hair query'
        compiler = os.environ.get('TRANSPARENCY_GLSLANG', r'C:\VulkanSDK\1.4.321.1\Bin\glslangValidator.exe')
        report['stage'] = 'frozen HDR shader controls'
        publish()
        expanded = subprocess.run([compiler, '-E', '-I'+str(root/'EngineAssets/Shaders'),
            str(root/'EngineAssets/Shaders/Transparency/TransparencySurfaceResolve.comp')],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
        assert expanded.returncode == 0, expanded.stderr
        control = compile_source(expanded.stdout, 'compile-control')
        replace(original, control)
        controller.SetFrameEvent(final_event, True)
        assert image(color) == native, 'Equivalent preprocessing/compilation changed HDR'
        restore()
        start = expanded.stdout.index('TransparencyTransport TransparencyEvaluateHairInLocalSpace(')
        marker = 'TransparencyTransport surface = TransparencyUnpackSurface(record);'
        point = expanded.stdout.index(marker, start)+len(marker)
        zero_source = expanded.stdout[:point]+'\n surface.radiance = vec3(0.0);\n'+expanded.stdout[point:]
        zero = compile_source(zero_source, 'local-radiance-zero-control')
        replace(original, zero)
        controller.SetFrameEvent(final_event, True)
        changed = image(color)
        changed_pixels = sum(native[p:p+8] != changed[p:p+8] for p in range(0, len(native), 8))
        assert (changed_pixels > 0) == expect_query, ('Wrong local-radiance dependency', changed_pixels)
        report.update(compile_control_hdr_exact=True, zero_local_radiance_changed_pixels=changed_pixels)
        restore()
        if not expect_query:
            refs = root.parent.parent/'EngineDoc/07_Evidence/Rendering/TransparencyEvidence_20261018/HairQueryReferences'
            old_resolve = build(refs/'SurfaceResolve.reference.runtime.spv', rd.ShaderStage.Compute)
            old_capture = build(refs/'HairCapture.reference.runtime.spv', rd.ShaderStage.Pixel)
            replace(original, old_resolve)
            for module in hair_modules:
                replace(module, old_capture)
            controller.SetFrameEvent(final_event, True)
            assert image(color) == native, 'Original direct Hair path changed HDR'
            report['original_resolve_and_capture_hdr_exact'] = True
            restore()
        controller.SetFrameEvent(final_event, True)
        assert image(color) == native, 'Replay replacements did not restore exact HDR'
        report.update(passed=True, stage='audited', restored_hdr_exact=True,
            scope=('All retained local Hair records and suffix keys/prefix associations; frozen full HDR controls. Main-view BSDF approximation; no bent-ray medium or Water acceptance.'
                   if expect_query else 'Direct Hair full HDR: original capture/resolve modules, inactive local-radiance control, replacement restoration. No local-query acceptance.'))
    exit_code = 0
except Exception:
    report['error'] = traceback.format_exc()
finally:
    if controller is not None:
        for shader in query_replacements:controller.RemoveReplacement(shader)
        restore()
        for target in targets:
            controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    for path in temporary:
        if path.exists():
            path.unlink()
    report['temporary_shader_files_remaining'] = [str(p) for p in temporary if p.exists()]
    publish()
    os._exit(exit_code)
