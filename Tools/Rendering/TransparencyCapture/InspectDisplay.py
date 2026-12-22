"""Verify the ordinary HDR -> Postprocess -> editor viewport -> Present chain.

Run by qrenderdoc --python with TRANSPARENCY_CAPTURE_FILE and
TRANSPARENCY_AUDIT_OUTPUT. Nonzero display output is a presentation smoke
check; exported images still require visual review for feature equivalence.
"""
import hashlib,json,math,os,struct,traceback
from pathlib import Path
import renderdoc as rd

out=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);out.mkdir(parents=True,exist_ok=True)
report={'passed':False,'scope':'Final Postprocess HDR to actual Present smoke check; feature equivalence requires visual review','draws':[]}
report['capture_sha256']=hashlib.sha256(Path(os.environ['TRANSPARENCY_CAPTURE_FILE']).read_bytes()).hexdigest()
report['audit_sha256']=hashlib.sha256(Path(__file__).read_bytes()).hexdigest() if '__file__' in globals() else None
capture=controller=None;code=1
def flatten(actions):return [v for a in actions for v in [a,*flatten(a.children)]]
def bound(pipe,stage):
    reflection=pipe.GetShaderReflection(stage)
    if reflection is None:return {}
    result={}
    for definitions,used in [(reflection.readOnlyResources,pipe.GetReadOnlyResources(stage)),(reflection.readWriteResources,pipe.GetReadWriteResources(stage))]:
        for item in used:
            if item.access.index<len(definitions):result[definitions[item.access.index].name]=item.descriptor
    return result
def stats(resource):
    texture=textures[resource];data=bytes(controller.GetTextureData(resource,rd.Subresource()))
    result={'id':str(resource),'size':[texture.width,texture.height],'format':str(texture.format.Name()),'sha256':hashlib.sha256(data).hexdigest()}
    if texture.format.compType==rd.CompType.Float and texture.format.compByteWidth in (2,4):
        values=list(struct.iter_unpack('<'+str(texture.format.compCount)+('e' if texture.format.compByteWidth==2 else 'f'),data))
        rgb=[v[:3] for v in values]
        result.update(nonzero_rgb_pixels=sum(any(c!=0 for c in v) for v in rgb),nonfinite=sum(not math.isfinite(c) for v in rgb for c in v),minimum=min(c for v in rgb for c in v),maximum=max(c for v in rgb for c in v))
    return result
def save(resource,name):
    s=rd.TextureSave();s.resourceId=resource;s.mip=0;s.slice.sliceIndex=0;s.destType=rd.FileType.PNG
    assert controller.SaveTexture(s,str(out/(name+'.png')))
try:
    capture=rd.OpenCaptureFile();assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    result,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert result==rd.ResultCode.Succeeded,str(result)
    textures={t.resourceId:t for t in controller.GetTextures()};actions=flatten(controller.GetRootActions())
    # 从实际 Present 反查最终显示链，避免为无关 Capture/Resolve 重复回放整帧。
    for action in reversed(actions):
        if not action.flags&rd.ActionFlags.Drawcall:continue
        controller.SetFrameEvent(action.eventId,False);pipe=controller.GetPipelineState();stage=rd.ShaderStage.Fragment
        resources=bound(pipe,stage)
        if stage==rd.ShaderStage.Fragment:
            targets=[t.resource for t in pipe.GetOutputTargets() if t.resource in textures]
            row={'event':action.eventId,'shader':str(pipe.GetShaderReflection(stage).resourceId) if pipe.GetShaderReflection(stage) else None,'targets':[str(t) for t in targets],'reads':{k:str(v.resource) for k,v in resources.items() if v.resource in textures}}
            report['draws'].append(row)
            if 'colorInput' in resources and 'bloomResult' in resources:
                controller.SetFrameEvent(action.eventId,True)
                row['input']=stats(resources['colorInput'].resource);row['output']=stats(targets[0])
                save(resources['colorInput'].resource,'DisplayInput');save(targets[0],'DisplayOutput')
                row['constant_blocks']=[]
                reflection=pipe.GetShaderReflection(stage)
                for i,block in enumerate(reflection.constantBlocks):
                    if any(v.name=='m_DebugPassthrough' for v in block.variables):
                        desc=pipe.GetConstantBlock(stage,i,0).descriptor;data=bytes(controller.GetBufferData(desc.resource,desc.byteOffset,block.byteSize))
                        row['constant_blocks'].append({'name':block.name,'bytes':data.hex()})
                break
    report['draws'].sort(key=lambda row:row['event'])
    present=max([a for a in actions if a.flags&rd.ActionFlags.Present],key=lambda a:a.eventId)
    controller.SetFrameEvent(present.eventId,True);assert present.copyDestination in textures
    save(present.copyDestination,'ActualPresent');report['present']={'event':present.eventId,'target':stats(present.copyDestination)}
    displays=[d for d in report['draws'] if 'input' in d]
    assert len(displays)==1,'Expected one actual display Postprocess draw; found '+str(len(displays))
    display=displays[0]
    assert display['input']['nonzero_rgb_pixels']>0 and display['input']['nonfinite']==0,'Invalid or black display input'
    assert display['output']['nonzero_rgb_pixels']>0 and display['output']['nonfinite']==0,'Invalid or black display output'
    report['viewport_draws']=[d['event'] for d in report['draws'] if d['event']>display['event'] and display['output']['id'] in d['reads'].values() and str(present.copyDestination) in d['targets']]
    assert report['viewport_draws'],'The displayed scene texture was not sampled into actual Present'
    report['display']=display
    report['passed']=True;code=0
except BaseException:report['error']=traceback.format_exc()
finally:
    if controller:controller.Shutdown()
    if capture:capture.Shutdown()
    (out/'display-chain.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
os._exit(code)
