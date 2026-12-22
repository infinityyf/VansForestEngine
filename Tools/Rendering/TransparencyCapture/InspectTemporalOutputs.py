"""Read actual common temporal images and their resolver state from a frozen frame.

Run with qrenderdoc --python, TRANSPARENCY_CAPTURE_FILE,
TRANSPARENCY_AUDIT_OUTPUT and TRANSPARENCY_AUDIT_SOURCE_ROOT.
"""
import hashlib,json,math,os,struct,traceback,sys
from pathlib import Path
import renderdoc as rd
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import resolve_state_words
out=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);out.mkdir(parents=True,exist_ok=True)
report={'passed':False,'scope':'actual per-window state, complete public images, zero-mask opaque preservation and final HDR/Present'}
capture=controller=None;code=1
try:
    capture=rd.OpenCaptureFile();assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    status,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert status==rd.ResultCode.Succeeded
    def flatten(actions):return [v for a in actions for v in [a,*flatten(a.children)]]
    actions=flatten(controller.GetRootActions());textures={t.resourceId:t for t in controller.GetTextures()}
    def descriptors(stage):
        pipe=controller.GetPipelineState();reflection=pipe.GetShaderReflection(stage);result={}
        if not reflection:return result
        for definitions,used in [(reflection.readOnlyResources,pipe.GetReadOnlyResources(stage)),(reflection.readWriteResources,pipe.GetReadWriteResources(stage))]:
            for item in used:
                if item.access.index<len(definitions):result[definitions[item.access.index].name]=item.descriptor
        return result
    def raw(image):return bytes(controller.GetTextureData(image.resource,rd.Subresource()))
    def floats(data,width):return struct.unpack('<'+str(len(data)//width)+('f' if width==4 else 'e'),data)
    publications=[];expected=None;images=None;original=None;initial=None;public_ids=None;checked=selected=invalid=0;stride=resolve_state_words(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
    for action in actions:
        if not action.flags&rd.ActionFlags.Dispatch:continue
        controller.SetFrameEvent(action.eventId,True);d=descriptors(rd.ShaderStage.Compute)
        if not {'outputDepth','outputMotion','outputCoverage','outputReactive'}.issubset(d):continue
        x,y,w,h,_,_,state_offset,mode=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))
        if mode==2:
            assert expected is None,'More than one full initialization'
            images={name:d[name] for name in ['outputDepth','outputMotion','outputCoverage','outputReactive']}
            info=textures[images['outputDepth'].resource];width,height=info.width,info.height;pixels=width*height
            original_depth=raw(d['originalDepth'])
            if len(original_depth)==pixels*8:original_depth=b''.join(original_depth[i*8:i*8+4] for i in range(pixels))
            assert len(original_depth)==pixels*4,'Unexpected D32 depth readback layout'
            original=[original_depth,raw(d['originalMotion'])];initial={k:raw(v) for k,v in images.items()}
            assert initial['outputDepth']==original[0] and initial['outputMotion']==original[1],'Opaque depth or motion changed during initialization'
            assert not any(initial['outputCoverage']) and not any(initial['outputReactive']),'Stale initial masks'
            expected=[list(floats(original[0],4)),list(floats(original[1],2)),[0]*pixels,[0]*pixels]
            public_ids={k:str(v.resource) for k,v in images.items()};report['initialize_event']=action.eventId
            continue
        assert mode==3 and expected is not None,'Unexpected temporal output mode'
        meta=[v for k,v in d.items() if 'metadata' in k.lower()];assert len(meta)==1
        words=memoryview(bytes(controller.GetBufferData(meta[0].resource,0,0))).cast('I');frame=words[:24]
        if frame[10]&0x80000000:state_offset=frame[10]&0x7fffffff
        assert (frame[0],frame[1])==(width,height) and x+w<=width and y+h<=height
        for py in range(y,y+h):
            for px in range(x,x+w):
                page=words[24+(py//16)*frame[2]+px//16]
                if page==0xfffffffe:expected[3][py*width+px]=1.0
                if page>=0xfffffffe:continue
                dense=page*256+(py%16)*16+px%16;base=state_offset+dense*stride
                if words[base+4]&3!=3:continue
                index=py*width+px;checked+=1
                depth=struct.unpack('<f',struct.pack('<I',words[base+9]))[0]
                motion=struct.unpack('<2e',struct.pack('<I',words[base+10]))
                policy=words[base+12];coverage,reactive=struct.unpack('<2f',struct.pack('<2I',*words[base+13:base+15]))
                assert all(math.isfinite(v) for v in [depth,*motion,coverage,reactive])
                if policy&0x80000000:
                    selected+=1;expected[0][index]=depth
                    if policy&1:expected[1][index*2:index*2+2]=motion
                    else:invalid+=1;reactive=1.0
                # Public masks use one common R16F format for temporal consumers.
                expected[2][index]=struct.unpack('<e',struct.pack('<e',max(0.0,min(1.0,coverage))))[0]
                expected[3][index]=struct.unpack('<e',struct.pack('<e',max(0.0,min(1.0,reactive))))[0]
        publications.append({'event':action.eventId,'window':[x,y,w,h],'state_offset_words':state_offset})
    assert images and publications and selected>0,'No selected transparent surface was published'
    controller.SetFrameEvent(publications[-1]['event'],True);actual={k:raw(v) for k,v in images.items()}
    assert tuple(expected[0])==floats(actual['outputDepth'],4),'Published depth differs from completed state'
    assert tuple(expected[1])==floats(actual['outputMotion'],2),'Published motion differs from completed state or opaque fallback'
    assert all(abs(a-b)<=0.0005 for a,b in zip(expected[2],floats(actual['outputCoverage'],2))),'Coverage mask differs from completed state'
    assert all(abs(a-b)<=0.0005 for a,b in zip(expected[3],floats(actual['outputReactive'],2))),'Reactive mask differs from completed state'
    untouched=[i for i,v in enumerate(expected[2]) if v==0]
    assert all(actual['outputDepth'][i*4:i*4+4]==original[0][i*4:i*4+4] and actual['outputMotion'][i*4:i*4+4]==original[1][i*4:i*4+4] for i in untouched),'Zero-coverage opaque pixels were modified'
    consumers=[];consumed=set()
    for action in actions:
        if action.eventId<=publications[-1]['event'] or not action.flags&rd.ActionFlags.Dispatch:continue
        controller.SetFrameEvent(action.eventId,True);d=descriptors(rd.ShaderStage.Compute)
        found={name:[key for key,value in d.items() if str(value.resource)==identity] for name,identity in public_ids.items()}
        found={key:value for key,value in found.items() if value}
        if found:consumers.append({'event':action.eventId,'public_reads':found});consumed.update(found)
    required=set(os.environ.get('TRANSPARENCY_EXPECTED_TEMPORAL_CONSUMERS','outputDepth,outputMotion,outputCoverage,outputReactive').split(','))
    assert required.issubset(consumed),'Required public outputs do not reach actual post-resolve consumers: '+str(consumed)
    report['required_consumers']=sorted(required)
    report['consumers']=consumers
    report.update(passed=True,width=width,height=height,public_ids=public_ids,publications=publications,checked_completed_pixels=checked,selected_pixels=selected,invalid_selected_pixels=invalid,zero_coverage_pixels=len(untouched),image_sha256={k:hashlib.sha256(v).hexdigest() for k,v in actual.items()},state_words=stride)
    code=0
except BaseException:report['error']=traceback.format_exc()
finally:
    if controller:controller.Shutdown()
    if capture:capture.Shutdown()
    (out/'temporal-outputs-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
os._exit(code)
