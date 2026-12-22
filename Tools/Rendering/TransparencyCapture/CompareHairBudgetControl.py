"""Read-only RenderDoc control: freeze only Hair mean, keep actual records/background.

Requires TRANSPARENCY_HAIR_CONTROL_CAPTURE_A/B, _SHADER and _OUTPUT.
The production captures are never modified. Source-input/oracle audits are
required separately; this test does not claim equal native lighting inputs.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import traceback
import renderdoc as rd
import sys
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from InspectTransparencyQueries import is_surface_resolve_resources
from CaptureOutput import attachment_events, surface_transmission


output = Path(os.environ['TRANSPARENCY_HAIR_CONTROL_OUTPUT'])
output.mkdir(parents=True,exist_ok=True)
source = Path(os.environ['TRANSPARENCY_HAIR_CONTROL_SHADER']).read_bytes()
report = {'passed':False}
exit_code = 1


def flatten(actions):
    return [item for action in actions for item in [action,*flatten(action.children)]]


def replay(path):
    capture = controller = None
    original = target = None
    try:
        capture = rd.OpenCaptureFile()
        assert capture.OpenFile(path,'',None) == rd.ResultCode.Succeeded
        result,controller = capture.OpenCapture(rd.ReplayOptions(),None)
        assert result == rd.ResultCode.Succeeded,str(result)
        actions=flatten(controller.GetRootActions())
        final_event=attachment_events(controller,rd,actions)[-1]
        dispatches = [a for a in actions if a.flags & rd.ActionFlags.Dispatch]
        for action in reversed(dispatches):
            controller.SetFrameEvent(action.eventId,False)
            pipeline = controller.GetPipelineState()
            reflection = pipeline.GetShaderReflection(rd.ShaderStage.Compute)
            if reflection and is_surface_resolve_resources(r.name for r in list(reflection.readOnlyResources)+list(reflection.readWriteResources)):
                break
        else: raise AssertionError('No production resolve')
        for definitions,used in [(reflection.readOnlyResources,pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),(reflection.readWriteResources,pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
            for item in used:
                if definitions[item.access.index].name=='transparencySceneColor':color=item.descriptor.resource
        original = pipeline.GetShader(rd.ShaderStage.Compute)
        controller.SetFrameEvent(final_event,True)
        native = bytes(controller.GetTextureData(color,rd.Subresource()))
        target,messages = controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,source,rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
        assert target != rd.ResourceId.Null(),messages
        controller.ReplaceResource(original,target)
        controller.SetFrameEvent(final_event,True)
        controlled = bytes(controller.GetTextureData(color,rd.Subresource()))
        assert len(native) == len(controlled) and len(controlled)%8 == 0
        assert native != controlled,'Control did not alter its intended input'
        assert all(math.isfinite(v) for p in struct.iter_unpack('<4e',controlled) for v in p)
        return controlled,{'capture':path,'event':action.eventId,'native_hdr_sha256':hashlib.sha256(native).hexdigest(),
            'controlled_hdr_sha256':hashlib.sha256(controlled).hexdigest(),'pixels':len(controlled)//8}
    finally:
        if controller is not None:
            if original is not None: controller.RemoveReplacement(original)
            if target is not None: controller.FreeTargetResource(target)
            controller.Shutdown()
        if capture is not None: capture.Shutdown()


try:
    a,info_a = replay(os.environ['TRANSPARENCY_HAIR_CONTROL_CAPTURE_A'])
    b,info_b = replay(os.environ['TRANSPARENCY_HAIR_CONTROL_CAPTURE_B'])
    report.update(a=info_a,b=info_b,shader_sha256=hashlib.sha256(source).hexdigest(),
        changed_pixels=sum(x!=y for x,y in zip(struct.iter_unpack('<4e',a),struct.iter_unpack('<4e',b))))
    assert a == b,'Budget changed HDR even with equal controlled mean and real equal record/background inputs'
    report.update(passed=True,scope='Frozen analytic per-pixel Hair mean; actual native records/tau/background. Native GI means differ across runs.')
    exit_code = 0
except Exception:
    report.update(error=traceback.format_exc())
finally:
    (output/'hair-budget-control.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    os._exit(exit_code)
