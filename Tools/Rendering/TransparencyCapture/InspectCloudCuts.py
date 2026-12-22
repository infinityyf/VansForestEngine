"""Native Cloud cuts audit: frozen-input Cloud equivalence, independent single-cut
replay, actual cached-prefix consumption and immutable Glass suffix association.
The caller supplies the preserved Cloud view reference and capture/output paths.
The independent single-cut oracle is built from current test source and cleaned up.
TRANSPARENCY_AUDIT_SOURCE_ROOT supplies the current shared suffix decoder.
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
sys.path.insert(0,str(Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture'))
from InspectTransparencyQueries import is_surface_resolve_resources, compose_camera_surface
from CaptureOutput import attachment_events, surface_transmission
from TransparencySuffixCache import TransparencySuffixCache, SUFFIX_ENTRY_WORDS, SUFFIX_ENTRY_BYTES, SUFFIX_PARAMETER_WORDS

output=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True,exist_ok=True)
report={'passed':False,'prefix_tolerance_absolute':2e-6,'prefix_tolerance_relative':1e-5}
report['audit_sha256']=hashlib.sha256((Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])/'Tools/Rendering/TransparencyCapture/InspectCloudCuts.py').read_bytes()).hexdigest()
capture=controller=None
query_targets,query_replacements,query_temporaries=[],set(),[]
reference_temporaries=[]
exit_code=1
EMPTY=0xffffffff


def flatten(actions):
    return [item for action in actions for item in [action,*flatten(action.children)]]


def descriptors():
    pipeline=controller.GetPipelineState()
    reflection=pipeline.GetShaderReflection(rd.ShaderStage.Compute)
    result={}
    if reflection is None:return pipeline,reflection,result
    for definitions,used in [(reflection.readOnlyResources,pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),
                             (reflection.readWriteResources,pipeline.GetReadWriteResources(rd.ShaderStage.Compute))]:
        for item in used:
            if item.access.index<len(definitions):result[definitions[item.access.index].name]=item.descriptor
    return pipeline,reflection,result


def uniform_snapshot(pipeline):
    reflection=pipeline.GetShaderReflection(rd.ShaderStage.Compute)
    result={}
    for index,block in enumerate(reflection.constantBlocks):
        if not block.bufferBacked:continue
        descriptor=pipeline.GetConstantBlock(rd.ShaderStage.Compute,index,0).descriptor
        if descriptor.resource==rd.ResourceId.Null():continue
        result[block.name]=(str(descriptor.resource),descriptor.byteOffset,
            bytes(controller.GetBufferData(descriptor.resource,descriptor.byteOffset,block.byteSize)))
    return result


def resource(items,fragment):
    found=[v.resource for k,v in items.items() if fragment.lower() in k.lower()]
    assert len(found)==1,(fragment,list(items))
    return found[0]


def f32(word):
    return struct.unpack('<f',struct.pack('<I',word))[0]


def prefix(words,offset):
    return tuple(f32(v) for v in words[offset:offset+6])


def slots(words,frame,keys,x,y):
    width,height,columns,tiles,capacity,front=frame[:6]
    page=words[24+(y//16)*columns+x//16]
    if page==EMPTY:return []
    assert page<capacity
    dense=page*256+(y%16)*16+x%16
    found=[]
    for layer in range(3):
        slot=dense*3+layer
        if struct.unpack_from('<I',keys,slot*8)[0]==EMPTY:break
        found.append(slot)
    if not frame[12]:
        pixels=front//3
        count=words[frame[11]+dense];offset=words[frame[11]+pixels+dense]
        assert count<=frame[6] and offset<=frame[6]-count
        assert words[frame[11]+2*pixels+dense]==count
        found.extend(range(front+offset,front+offset+count))
    return found


def build_reference(path):
    result,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,
        Path(path).read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
    assert result!=rd.ResourceId.Null(),messages
    return result


def build_single_cut_reference():
    root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
    source=root/'Tools/Rendering/TransparencyCapture/InspectCloudPrefix.comp'
    module=output/'single-cut-reference.spv'
    reference_temporaries.append(module)
    arguments=['-V',str(source),'-o',str(module),'--target-env','vulkan1.2','-Os']
    result=subprocess.run(['C:/VulkanSDK/1.4.321.1/Bin/glslangValidator.exe']+arguments,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    assert result.returncode==0,result.stdout.decode('utf-8',errors='replace')
    result=subprocess.run(['C:/VulkanSDK/1.4.321.1/Bin/spirv-val.exe','--target-env','vulkan1.2',str(module)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    assert result.returncode==0,result.stdout.decode('utf-8',errors='replace')
    report['single_cut_oracle']=dict(source=str(source),source_sha256=hashlib.sha256(source.read_bytes()).hexdigest(),
        module_sha256=hashlib.sha256(module.read_bytes()).hexdigest(),compiled_per_audit=True,temporary_artifacts_removed_on_exit=True)
    return build_reference(module)


try:
    capture=rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    status,controller=capture.OpenCapture(rd.ReplayOptions(),None)
    assert status==rd.ResultCode.Succeeded,str(status)
    cloud_events=[];queries=[];resolves=[];color_id=None
    actions=flatten(controller.GetRootActions())
    for action in actions:
        if not action.flags & rd.ActionFlags.Dispatch:continue
        controller.SetFrameEvent(action.eventId,False)
        pipeline,reflection,items=descriptors()
        names=set(items)
        if 'cloudResult' in names:cloud_events.append(action)
        if 'cloudMainNoise' in names and any('surfacerecords' in n.lower() for n in names):queries.append(action)
        if is_surface_resolve_resources(names):resolves.append(action);color_id=items['transparencySceneColor'].resource
    assert len(cloud_events)==1 and queries and resolves,(len(cloud_events),len(queries),len(resolves))
    pairs=[(max((q for q in queries if q.eventId<r.eventId),key=lambda q:q.eventId),r) for r in resolves]
    if len(queries)!=len(resolves):
        assert len(queries)==1 and len(resolves)==2
        for r in resolves:
            controller.SetFrameEvent(r.eventId,True)
            assert struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))[5]==1

    event=cloud_events[0]
    controller.SetFrameEvent(event.eventId,True)
    pipeline,reflection,items=descriptors()
    source_inputs={name:str(items[name].resource) for name in ['cloudSceneDepth','cloudMainNoise','cloudDetailNoise','localMediaInjection']}
    source_uniforms=uniform_snapshot(pipeline)
    cloud_resources=[items[n].resource for n in ['cloudResult','cloudDepth','cloudOpticalDepth']]
    originals=[bytes(controller.GetTextureData(r,rd.Subresource())) for r in cloud_resources]
    depth_description=next(t for t in controller.GetTextures() if t.resourceId==cloud_resources[1])
    assert depth_description.format.compType==rd.CompType.Float and depth_description.format.compCount==4 and depth_description.format.compByteWidth==4
    def depth_ranges(raw):return b''.join(struct.pack('<2f',*v[:2]) for v in struct.iter_unpack('<4f',raw))
    terminals=[v[2] for v in struct.iter_unpack('<4f',originals[1])]
    assert all(math.isfinite(v) and v>0 for v in terminals),'Source Cloud terminal was not published'
    original_shader=pipeline.GetShader(rd.ShaderStage.Compute)
    controller.SetFrameEvent(queries[0].eventId,True)
    query_pipeline,_,query_items=descriptors()
    assert all(str(query_items[name].resource)==resource_id for name,resource_id in source_inputs.items()),'Cloud source/query sampled different frame inputs'
    query_uniforms=uniform_snapshot(query_pipeline)
    shared_uniforms=sorted(set(source_uniforms)&set(query_uniforms))
    assert all(any(fragment.lower() in name.lower() for name in shared_uniforms) for fragment in ['camera','cloud','atmosphere'])
    for name in shared_uniforms:
        a,b=source_uniforms[name],query_uniforms[name]
        assert a[:2]==b[:2] and a[2][:min(len(a[2]),len(b[2]))]==b[2][:min(len(a[2]),len(b[2]))],('Cloud frame uniform changed',name)
    report['same_frame_input_identity']=dict(sampled_images=source_inputs,shared_uniform_blocks=shared_uniforms,all_common_uniform_bytes_equal=True)
    original_background=bytes(controller.GetTextureData(color_id,rd.Subresource()))
    reference=build_reference(os.environ['TRANSPARENCY_CLOUD_REFERENCE_MODULE'])
    try:
        controller.ReplaceResource(original_shader,reference)
        controller.SetFrameEvent(event.eventId,True)
        controls=[bytes(controller.GetTextureData(r,rd.Subresource())) for r in cloud_resources]
        assert originals[0]==controls[0] and originals[2]==controls[2] and depth_ranges(originals[1])==depth_ranges(controls[1]),'Cloud extraction changed a frozen-input original view channel'
        # The old kernel's unused BA channels are zero. Missing producer metadata
        # must reject through the real current query instead of rebuilding a terminal.
        controller.SetFrameEvent(queries[0].eventId,True)
        _,_,invalid_items=descriptors()
        invalid_data=bytes(controller.GetBufferData(resource(invalid_items,'Metadata'),0,0))
        missing_terminal_status=struct.unpack_from('<I',invalid_data,len(invalid_data)-4)[0]
        assert missing_terminal_status==1,'An absent source terminal did not fail closed'
        assert bytes(controller.GetTextureData(color_id,rd.Subresource()))==original_background,'Cloud terminal publication changed the original opaque/media background'
    finally:
        controller.RemoveReplacement(original_shader);controller.FreeTargetResource(reference)
    report.update(cloud_view_existing_channels_same_input_byte_identical=True,
        cloud_depth_range_sha256=hashlib.sha256(depth_ranges(originals[1])).hexdigest(),
        cloud_source_terminal_count=len(terminals),cloud_source_terminal_range_meters=[min(terminals),max(terminals)],
        missing_source_terminal_rejected=missing_terminal_status==1,
        opaque_media_background_same_input_byte_identical=True,
        opaque_media_background_sha256=hashlib.sha256(original_background).hexdigest(),
        cloud_output_sha256=[hashlib.sha256(v).hexdigest() for v in originals],
        occupied_cloud_texels=sum(v[3]>1e-6 for v in struct.iter_unpack('<4e',originals[2])))
    assert report['occupied_cloud_texels']>0
    sampled={};identities={};canonical={};physical_records={};query_original=None;query_reference=None
    records_seen=0;suffix_snapshot=None;last_meta=None;last_frame=None
    cloud_prefix_min_t=1.0
    for query,resolve in pairs:
        assert query.eventId<resolve.eventId
        controller.SetFrameEvent(resolve.eventId,True)
        consumer_region=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))
        _,_,consumer_items=descriptors()
        consumer_data=bytes(controller.GetBufferData(resource(consumer_items,'Metadata'),0,0))
        consumer_words=struct.unpack('<'+str(len(consumer_data)//4)+'I',consumer_data)
        controller.SetFrameEvent(query.eventId,True)
        pipeline,reflection,items=descriptors()
        current_shader=pipeline.GetShader(rd.ShaderStage.Compute)
        if query_original is None:query_original=current_shader
        assert current_shader==query_original
        metadata=resource(items,'Metadata');key_id=resource(items,'FrontKeys');record_id=resource(items,'SurfaceRecords')
        data=bytes(controller.GetBufferData(metadata,0,0));words=struct.unpack('<'+str(len(data)//4)+'I',data)
        frame=words[:24]
        assert frame[20] and frame[21:]==(0,0,0)
        assert words[-1]==0,'Media query or Hair fragment prefix failed'
        stats=words[frame[7]:frame[7]+8]
        assert stats[1]==stats[2]==stats[6]==stats[7]==0 and stats[4]==stats[5],('incomplete capture',stats)
        keys=bytes(controller.GetBufferData(key_id,0,0));records=bytes(controller.GetBufferData(record_id,0,0))
        logical_bytes=len(data)+len(keys)+len(records)
        all_slot_bytes=logical_bytes*int(os.environ['TRANSPARENCY_FRAME_SLOTS'])
        assert all_slot_bytes<=int(os.environ['TRANSPARENCY_CAPTURE_BUDGET_MIB'])*1024**2
        report.update(logical_bytes_per_slot=logical_bytes,logical_bytes_all_slots=all_slot_bytes)
        x,y,w,h,phase,query_source,_,_=consumer_region
        background=bytes(controller.GetTextureData(color_id,rd.Subresource()))
        for py in range(y,y+h):
            for px in range(x,x+w):
                retained=slots(words,frame,keys,px,py)
                bg=list(struct.unpack_from('<4e',background,(py*frame[0]+px)*8))[:3]
                if frame[12] and frame[13]:
                    page=words[24+(py//16)*frame[2]+px//16]
                    if page!=EMPTY:
                        state=frame[12]+(page*256+(py%16)*16+px%16)*6
                        bg=[f32(v) for v in words[state:state+3]]
                for slot in (retained if frame[12] else reversed(retained)):
                    record=struct.unpack_from('<12I',records,slot*48)
                    assert record[11]==slot,'Cached media pointer did not follow the sorted record'
                    value=prefix(words,frame[20]+slot*12)
                    assert all(math.isfinite(v) and v>=0 for v in value) and max(value[3:])<=1.000001
                    cloud_prefix_min_t=min(cloud_prefix_min_t,*value[3:])
                    records_seen+=1
                    identity=(phase,py*frame[0]+px,*record[:2])
                    assert identity not in canonical,'A retained Cloud surface was replayed twice'
                    physical_records[identity]=struct.pack('<11I6f',*record[:11],*value)
                    # 引用槽位由并发分配决定；规范摘要比较实际 payload，而不是物理索引。
                    normalized=list(record[:11]);payload_words=[]
                    if record[2]&0x04000000:
                        payload_start=frame[15]+record[3]*16
                        payload_words=words[payload_start:payload_start+16]
                        assert len(payload_words)==16, 'Incomplete canonical Glass payload'
                        normalized[3]=0
                    canonical[identity]=struct.pack('<11I6f',*normalized,*value)+struct.pack('<'+str(len(payload_words))+'I',*payload_words)
                    if phase==1:
                        c=list(struct.unpack('<2e',struct.pack('<I',record[4])))+[struct.unpack('<2e',struct.pack('<I',record[5]))[0]]
                        t=list(surface_transmission(record))
                        coverage=struct.unpack('<2e',struct.pack('<I',record[5]))[1]
                        if record[2]&0xffff==4:
                            t=[math.exp(-f32(record[3]))]*3
                        elif record[2]&0x04000000:
                            payload=frame[15]+record[3]*16
                            fallback=[f32(v) for v in words[payload+8:payload+11]]
                            c=[a+b*d for a,b,d in zip(c,t,fallback)]
                            t=[1-coverage]*3
                        rain_offset=((frame[16]+frame[17]*SUFFIX_ENTRY_WORDS+63)//64)*64
                        rain=consumer_words[rain_offset:rain_offset+16];assert rain[0] in (0,1)
                        rain_prefix=[f32(v) for v in consumer_words[rain[8]+slot*rain[9]:rain[8]+slot*rain[9]+4]] if rain[0] else (0.0,0.0,0.0,1.0)
                        camera,composed_c,composed_t=compose_camera_surface(c,t,record[2],value[:3],value[3:],rain_prefix)
                        bg=[camera[k]+t[k]*bg[k] for k in range(3)]
                        local=tuple((bg[k]-composed_c[k])/composed_t[k] for k in range(3)) if min(composed_t)>1e-6 else None
                        identities[(py*frame[0]+px,*record[:2])]=(local,min(composed_t),max(map(abs,bg)))
                    if px%16==8 and py%16==8:
                        sampled[(query.eventId,slot)]=value
        controller.SetFrameEvent(resolve.eventId,True)
        _,_,resolve_items=descriptors()
        last_meta=resource(resolve_items,'Metadata');last_frame=frame
        if phase==1:
            contents=bytes(controller.GetBufferData(last_meta,0,0))
            suffix_snapshot=TransparencySuffixCache(frame,lambda offset,size:contents[offset:offset+size])
    assert records_seen and sampled
    canonical_hash=hashlib.sha256()
    for identity,value in sorted(canonical.items()):canonical_hash.update(struct.pack('<4I',*identity)+value)
    report['canonical_records_and_media_sha256']=canonical_hash.hexdigest()
    physical_hash=hashlib.sha256()
    for identity,value in sorted(physical_records.items()):physical_hash.update(struct.pack('<4I',*identity)+value)
    report['physical_records_and_media_sha256']=physical_hash.hexdigest()
    report['canonical_glass_payload_words']=16
    report['canonical_includes_referenced_payload_not_physical_slot']=True
    if suffix_snapshot is not None:
        contents=bytes(controller.GetBufferData(last_meta,0,0));frame=last_frame
        assert suffix_snapshot.digest==TransparencySuffixCache(frame,lambda offset,size:contents[offset:offset+size]).digest,'Glass query mutated a published suffix'
        from InspectTransparencyQueries import audit_queries
        complete=audit_queries(controller,rd,output,Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT']),query_targets,query_replacements,query_temporaries)
        assert complete is not None and complete['passed']
        report.update(complete_queries=complete,suffix_immutable=True)
    controller.SetFrameEvent(resolves[-1].eventId,True)
    _,_,items=descriptors()
    hdr_resource=items['transparencySceneColor'].resource
    controller.SetFrameEvent(attachment_events(controller,rd,actions)[-1],True)
    hdr=bytes(controller.GetTextureData(hdr_resource,rd.Subresource()))
    report['final_hdr_sha256']=hashlib.sha256(hdr).hexdigest()
    query_reference=build_single_cut_reference()
    comparisons=changed_legacy=0;max_error=0.0
    try:
        controller.ReplaceResource(query_original,query_reference)
        for action in queries:
            controller.SetFrameEvent(action.eventId,True)
            _,_,items=descriptors()
            data=bytes(controller.GetBufferData(resource(items,'Metadata'),0,0))
            words=struct.unpack('<'+str(len(data)//4)+'I',data);offset=words[20]
            for (event,slot),actual in sampled.items():
                if event!=action.eventId:continue
                expected=prefix(words,offset+slot*12);legacy=prefix(words,offset+slot*12+6)
                assert all(math.isfinite(v) for v in expected)
                for a,b in zip(actual,expected):
                    error=abs(a-b);max_error=max(max_error,error)
                    assert error<=2e-6+1e-5*abs(b),('single-cut mismatch',event,slot,actual,expected)
                if max(abs(a-b) for a,b in zip(actual,legacy))>1e-3:changed_legacy+=1
                comparisons+=1
    finally:
        controller.RemoveReplacement(query_original);controller.FreeTargetResource(query_reference)
    assert comparisons>0 and changed_legacy>0,'No actual Cloud-internal cut exposed the original defect'
    report.update(passed=True,query_dispatches=len(queries),surface_dispatches=len(resolves),prefix_reused=len(queries)<len(resolves),
        retained_record_observations=records_seen,sampled_single_cut_comparisons=comparisons,
        sampled_original_query_counterexamples=changed_legacy,maximum_prefix_absolute_error=max_error,
        minimum_prefix_transmittance=cloud_prefix_min_t,
        scope='Frozen Cloud view outputs; sampled independent single-cut replay; all native prefix identities/domain; optional Glass local-suffix inverse/identity/immutability. Bent-ray medium integration and final visual acceptance remain open.')
    exit_code=0
except Exception:
    report['error']=traceback.format_exc()
finally:
    (output/'cloud-cuts-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if controller is not None:
        for shader in query_replacements:controller.RemoveReplacement(shader)
        for target in query_targets:controller.FreeTargetResource(target)
        controller.Shutdown()
    for path in query_temporaries+reference_temporaries:
        if path.exists():path.unlink()
    if capture is not None:capture.Shutdown()
    os._exit(exit_code)
