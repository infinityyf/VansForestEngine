"""Audit independent Water and late transparency in one frozen native frame.

Run with qrenderdoc --python. Required: TRANSPARENCY_AUDIT_SOURCE_ROOT,
TRANSPARENCY_CAPTURE_FILE and TRANSPARENCY_AUDIT_OUTPUT. The fixture uses
ordinary surface records and disables camera media, Cloud and Rain.
"""
import hashlib,json,math,os,re,struct,subprocess,time,traceback
from pathlib import Path
import renderdoc as rd
import sys
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import attachment_events, surface_transmission

root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
output=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);output.mkdir(parents=True,exist_ok=True)
report=dict(passed=False,scope='Independent Water and late transparency; frozen ordinary-surface fixture')
report['audit_sha256']=hashlib.sha256((root/'Tools/Rendering/TransparencyCapture/InspectWater.py').read_bytes()).hexdigest()
capture=controller=None;target=None;replacements=[];temporary=[];exit_code=1;started=time.monotonic()
def flatten(actions):return [v for a in actions for v in [a,*flatten(a.children)]]
def bindings(pipeline,reflection,stage):
    result={}
    for definitions,used in [(reflection.readOnlyResources,pipeline.GetReadOnlyResources(stage)),
                             (reflection.readWriteResources,pipeline.GetReadWriteResources(stage))]:
        for item in used:
            if item.access.index<len(definitions):
                name=definitions[item.access.index].name
                result[name[:-4] if name.endswith('_var') else name]=item.descriptor
    return result
def raw(resource):return bytes(controller.GetTextureData(resource,rd.Subresource()))
def values(resource):
    info=textures[resource];fmt=info.format
    assert fmt.compType==rd.CompType.Float and fmt.compByteWidth in (2,4)
    result=list(struct.iter_unpack('<'+str(fmt.compCount)+('e' if fmt.compByteWidth==2 else 'f'),raw(resource)))
    assert len(result)==info.width*info.height and all(math.isfinite(c) for v in result for c in v)
    return result
def member(node,name,fmt):
    controller.SetFrameEvent(node['event'],False)
    pipe=controller.GetPipelineState();reflection=pipe.GetShaderReflection(node['stage'])
    for i,block in enumerate(reflection.constantBlocks):
        for field in block.variables:
            if field.name==name:
                desc=pipe.GetConstantBlock(node['stage'],i,0).descriptor
                data=bytes(controller.GetBufferData(desc.resource,desc.byteOffset,block.byteSize))
                return struct.unpack_from(fmt,data,field.byteOffset)
    raise AssertionError(name)
try:
    capture=rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    result,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert result==rd.ResultCode.Succeeded,str(result)
    textures={t.resourceId:t for t in controller.GetTextures()};actions=flatten(controller.GetRootActions())
    assert not any(str(a.customName).startswith('Water Work ') for a in actions),'Obsolete Water work was submitted'
    nodes={};capture_shaders=set();capture_events=[];resolves=[];previous=0
    for action in actions:
        if not action.flags&(rd.ActionFlags.Dispatch|rd.ActionFlags.Drawcall):continue
        stage=rd.ShaderStage.Compute if action.flags&rd.ActionFlags.Dispatch else rd.ShaderStage.Fragment
        controller.SetFrameEvent(action.eventId,False);pipe=controller.GetPipelineState();reflection=pipe.GetShaderReflection(stage)
        if reflection is None:continue
        bound=bindings(pipe,reflection,stage);name=None
        if 'waterRefractionData' in bound and stage==rd.ShaderStage.Fragment:name='composite'
        elif 'volumeColorOut' in bound and 'waterBackgroundPyramid' in bound:name='volume'
        elif 'reflectionOut' in bound and 'waterGBufPosDepth' in bound:name='ssr'
        elif 'rawTransmittance' in bound and 'transmittanceOut' in bound:name='filter'
        elif 'atmosphereSceneColorOutput' in bound:name='media'
        if name:
            assert name not in nodes,name
            if name!='media':assert not any('transparency' in k.lower() or 'rain' in k.lower() for k in bound),bound.keys()
            nodes[name]=dict(event=action.eventId,shader=reflection.resourceId,stage=stage,bound=bound)
            if name=='composite':nodes[name]['target']=pipe.GetOutputTargets()[0].resource
        if stage==rd.ShaderStage.Fragment and any('surfacerecords' in k.lower() for k in bound):
            capture_shaders.add(reflection.resourceId);capture_events.append(action.eventId)
        if 'transparencySceneColor' in bound:
            resolves.append(dict(event=action.eventId,before=previous,shader=reflection.resourceId,stage=stage,bound=bound))
        previous=action.eventId
    assert set(nodes)=={'composite','volume','ssr','filter','media'},nodes.keys()
    assert resolves and capture_shaders and capture_events
    assert nodes['volume']['event']<nodes['filter']['event']<nodes['ssr']['event']<nodes['composite']['event']<nodes['media']['event']<min(capture_events)
    report['events']={k:v['event'] for k,v in nodes.items()};report['capture_events']=capture_events
    node=resolves[-1];assert len(resolves)==1,'Use a batch-aware audit for pressure scenes'
    final_event=attachment_events(controller,rd,actions)[-1];bound=node['bound'];color=bound['transparencySceneColor'].resource
    def descriptor(part):return next(v for k,v in bound.items() if part.lower() in k.lower())
    meta=descriptor('Metadata');keys_desc=descriptor('FrontKeys');records_desc=descriptor('SurfaceRecords')
    controller.SetFrameEvent(final_event,False)
    frame=struct.unpack('<24I',bytes(controller.GetBufferData(meta.resource,0,96)))
    width,height,columns,tiles,capacity,front_capacity,protected_capacity,stats_offset,active_offset,mode,rank,count_offset=frame[:12]
    assert frame[12]==frame[20]==frame[21]==0 and mode==4 and rank==0
    metadata=struct.unpack('<'+str(count_offset+front_capacity)+'I',bytes(controller.GetBufferData(meta.resource,0,(count_offset+front_capacity)*4)))
    stats=metadata[stats_offset:stats_offset+8];assert stats[1]==stats[2]==stats[6]==stats[7]==0 and stats[4]==stats[5],stats
    keys=bytes(controller.GetBufferData(keys_desc.resource,0,(front_capacity+protected_capacity)*8))
    records=bytes(controller.GetBufferData(records_desc.resource,0,(front_capacity+protected_capacity)*48))
    camera=member(nodes['composite'],'cameraPosition','<4f')
    controller.SetFrameEvent(final_event,False)
    water_position=values(nodes['composite']['bound']['waterGBufPosDepth'].resource)
    water_normal=values(nodes['composite']['bound']['waterGBufNormal'].resource)
    controller.SetFrameEvent(node['before'],True);before=raw(color)
    controller.SetFrameEvent(final_event,True);after=raw(color)
    assert len(before)==len(after)==width*height*8
    covered=behind=front=overlap=0;maximum_error=0.0;tokens=set()
    for y in range(height):
        for x in range(width):
            pixel=y*width+x;page=metadata[24+(y//16)*columns+x//16];layers=[];last=None
            if page<capacity:
                dense=page*256+(y%16)*16+x%16
                slots=[]
                for layer in range(3):
                    slot=dense*3+layer
                    if struct.unpack_from('<I',keys,slot*8)[0]==0xffffffff:break
                    slots.append(slot)
                protected_count=metadata[count_offset+dense]
                protected_offset=metadata[count_offset+front_capacity//3+dense]
                assert protected_count<=protected_capacity and protected_offset<=protected_capacity-protected_count
                assert metadata[count_offset+2*(front_capacity//3)+dense]==protected_count
                slots.extend(range(front_capacity+protected_offset,front_capacity+protected_offset+protected_count))
                for slot in slots:
                    key=struct.unpack_from('<2I',keys,slot*8)
                    assert last is None or last<key;last=key
                    words=struct.unpack_from('<12I',records,slot*48);assert words[:2]==key and words[2]&0xffff in (1,2)
                    rg=struct.unpack('<2e',struct.pack('<I',words[4]));ba=struct.unpack('<2e',struct.pack('<I',words[5]))
                    tr=struct.unpack('<2e',struct.pack('<I',words[6]));tb=struct.unpack('<2e',struct.pack('<I',words[7]))
                    layers.append((rg+(ba[0],),tr+(tb[0],)));tokens.add(key[1])
                    if water_normal[pixel][3]>0 and water_position[pixel][3]>0:
                        distance=struct.unpack('<f',struct.pack('<I',words[9]))[0]
                        water_distance=math.sqrt(sum((water_position[pixel][c]-camera[c])**2 for c in range(3)))
                        if distance>water_distance+1e-4:behind+=1
                        else:front+=1
            covered+=bool(layers);overlap+=len(layers)>1
            expected=list(struct.unpack_from('<4e',before,pixel*8))[:3]
            for c,t in reversed(layers):expected=[a+b*v for a,b,v in zip(c,t,expected)]
            actual=struct.unpack_from('<4e',after,pixel*8)
            assert all(math.isfinite(v) for v in actual)
            error=max(abs(a-b) for a,b in zip(actual[:3],expected));maximum_error=max(maximum_error,error)
            assert error<=.001*max(1.,*map(abs,expected)),(pixel,actual,expected,error)
    assert covered>0 and behind>0,'No retained transparent surface behind actual Water'
    report['late_composition']=dict(covered_pixels=covered,overlap_pixels=overlap,records_behind_water=behind,records_before_water=front,
        primitive_tokens=sorted(tokens),maximum_hdr_rgb_error=maximum_error,hdr_sha256=hashlib.sha256(after).hexdigest())
    volume=nodes['volume']['bound'];filtered=nodes['filter']['bound']
    water_resources={'composite':nodes['composite']['target'],'ssr':nodes['ssr']['bound']['reflectionOut'].resource}
    for key in ['volumeColorOut','volumeTransmittanceOut','volumeDepthOut']:water_resources[key]=volume[key].resource
    for key in ['colorOut','transmittanceOut','depthOut']:water_resources['filtered_'+key]=filtered[key].resource
    originals={k:raw(v) for k,v in water_resources.items()}
    grid=textures[volume['volumeColorOut'].resource]
    report['volume_grid']=dict(width=grid.width,height=grid.height,filter=member(nodes['filter'],'filterParams','<4f'))
    source=output/'omit_capture.frag';module=output/'omit_capture.spv';temporary=[source,module]
    source.write_text('#version 450\nvoid main(){}\n',encoding='utf-8')
    result=subprocess.run([r'C:/VulkanSDK/1.4.321.1/Bin/glslangValidator.exe','-V',str(source),'-o',str(module)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    assert result.returncode==0,result.stdout
    target,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,module.read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Fragment)
    assert target!=rd.ResourceId.Null(),messages
    for shader in capture_shaders:controller.ReplaceResource(shader,target);replacements.append(shader)
    controller.SetFrameEvent(final_event,True);without=raw(color)
    assert any(without[i:i+8]!=after[i:i+8] for i in range(0,len(after),8)),'No visible transparency positive control'
    assert all(raw(water_resources[k])==v for k,v in originals.items()),'Transparent producer changed independent Water'
    report['no_transparency_control']=dict(changed_hdr_pixels=sum(without[i:i+8]!=after[i:i+8] for i in range(0,len(after),8)),
        unchanged_water_outputs={k:hashlib.sha256(v).hexdigest() for k,v in originals.items()})
    for shader in replacements:controller.RemoveReplacement(shader)
    replacements=[];controller.SetFrameEvent(final_event,True);assert raw(color)==after
    report.update(passed=True,full_feature_acceptance=False)
    exit_code=0
except Exception:report['error']=traceback.format_exc()
finally:
    if controller is not None:
        for shader in replacements:controller.RemoveReplacement(shader)
        if target is not None:controller.FreeTargetResource(target)
        report['replay_vuids']=sorted({v for m in controller.GetDebugMessages() for v in re.findall(r'VUID-[A-Za-z0-9-]+',m.description)})
        controller.Shutdown()
    if capture is not None:capture.Shutdown()
    for path in temporary:
        if path.exists():path.unlink()
    report['elapsed_seconds']=time.monotonic()-started
    (output/'water-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    os._exit(exit_code)
