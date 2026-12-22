"""Read-only native audit of the single scene-media background owner.

Requires TRANSPARENCY_CAPTURE_FILE, TRANSPARENCY_AUDIT_OUTPUT and
TRANSPARENCY_BACKGROUND_REFERENCE_MODULE. Optional EXPECT_EMPTY/EXPECT_CLOUD
require the corresponding real native paths, not just source declarations.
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


output=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True,exist_ok=True)
report={'passed':False}
capture=controller=None
exit_code=1


def flatten(actions):
    return [item for action in actions for item in [action,*flatten(action.children)]]


try:
    capture=rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    result,controller=capture.OpenCapture(rd.ReplayOptions(),None)
    assert result==rd.ResultCode.Succeeded,str(result)
    expected=hashlib.sha256(Path(os.environ['TRANSPARENCY_BACKGROUND_REFERENCE_MODULE']).read_bytes()).hexdigest()
    backgrounds=[]
    surfaces=[]
    for action in flatten(controller.GetRootActions()):
        if not action.flags & rd.ActionFlags.Dispatch: continue
        controller.SetFrameEvent(action.eventId,False)
        pipeline=controller.GetPipelineState()
        reflection=pipeline.GetShaderReflection(rd.ShaderStage.Compute)
        if reflection is None: continue
        resources={r.name for r in reflection.readWriteResources}
        if 'atmosphereSceneColorOutput' in resources: backgrounds.append(action)
        if is_surface_resolve_resources(resources): surfaces.append(action)
    assert len(backgrounds)==1,'Background must execute exactly once, including an empty record set'
    action=backgrounds[0]
    controller.SetFrameEvent(action.eventId,True)
    pipeline=controller.GetPipelineState()
    reflection=pipeline.GetShaderReflection(rd.ShaderStage.Compute)
    actual=hashlib.sha256(bytes(reflection.rawBytes)).hexdigest()
    report.update(native_module_sha256=actual,reference_module_sha256=expected)
    report['native_module_byte_identical'] = actual==expected
    descriptors={}
    for definitions,used in [(reflection.readOnlyResources,pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
                             (reflection.readWriteResources,pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
        for item in used:
            if item.access.index<len(definitions): descriptors[definitions[item.access.index].name]=item.descriptor
    required=['rawOpaqueSceneColor','atmosphereSceneDepth','atmosphereSceneColorOutput',
        'atmosphereWaterNormal','atmosphereWaterPositionDepth','atmosphereClearAerialScattering']
    assert all(name in descriptors for name in required),'Missing real background input/output descriptors'
    assert all(descriptors[name].resource!=rd.ResourceId.Null() for name in required)
    color=descriptors['atmosphereSceneColorOutput'].resource
    texture=next(t for t in controller.GetTextures() if t.resourceId==color)
    data=bytes(controller.GetTextureData(color,rd.Subresource()))
    original=pipeline.GetShader(rd.ShaderStage.Compute)
    reference,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,
        Path(os.environ['TRANSPARENCY_BACKGROUND_REFERENCE_MODULE']).read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
    assert reference!=rd.ResourceId.Null(),messages
    try:
        controller.ReplaceResource(original,reference)
        controller.SetFrameEvent(action.eventId,True)
        baseline=bytes(controller.GetTextureData(color,rd.Subresource()))
        assert data==baseline,'Native background differs from original algorithm on the same real inputs'
    finally:
        controller.RemoveReplacement(original)
        controller.FreeTargetResource(reference)
    report['same_input_original_module_replay_byte_identical']=True
    assert len(data)==texture.width*texture.height*8
    values=list(struct.iter_unpack('<4e',data))
    assert all(math.isfinite(v) for pixel in values for v in pixel),'Nonfinite native background'
    assert all(p[3]==1.0 for p in values),'Background alpha changed'
    assert descriptors['rawOpaqueSceneColor'].resource!=color,'Background read/write alias'
    names={r.resourceId:r.name for r in controller.GetResources()}
    report.update(event=action.eventId,background_dispatches=1,surface_dispatches=len(surfaces),
        native_module_sha256=actual,reference_module_sha256=expected,
        hdr_sha256=hashlib.sha256(data).hexdigest(),width=texture.width,height=texture.height,
        nonzero_pixels=sum(max(p[:3])>0 for p in values),
        input_resources={name:{'id':str(descriptors[name].resource),'name':names.get(descriptors[name].resource,'')}
            for name in required})
    if os.environ.get('TRANSPARENCY_BACKGROUND_EXPECT_EMPTY')=='1':
        assert not surfaces,'Empty scene recorded surface Capture/Resolve work'
        report['empty_surface_fast_path']=True
    if os.environ.get('TRANSPARENCY_BACKGROUND_EXPECT_CLOUD')=='1':
        cloud=descriptors['atmosphereCloudOpticalDepth'].resource
        cloud_data=bytes(controller.GetTextureData(cloud,rd.Subresource()))
        occupied=sum(p[3]>1e-6 for p in struct.iter_unpack('<4e',cloud_data))
        assert occupied>0,'Cloud-enabled fixture produced no actual occupied cloud interval'
        assert report['nonzero_pixels']>0,'Cloud/sky proof was blank'
        report['occupied_cloud_texels']=occupied
    report.update(passed=True,scope='Actual single background dispatch, resource bindings and same-input original-module replay; native/compiler module hashes may differ; this audit does not validate Cloud internal cuts')
    exit_code=0
except Exception:
    report.update(error=traceback.format_exc())
finally:
    (output/'background-owner-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if controller is not None: controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
