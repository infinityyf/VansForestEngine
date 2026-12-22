"""Read-only native Hair/Cloud prefix, scissor and weighted-mean controls.

Run through qrenderdoc --python with explicit capture/output/reference paths.
The independent cut oracle marches each sampled cut separately. The second
control freezes raw Hair radiance but executes the production prefix consumer,
coverage, early depth and blend state, then compares against captured FP32 tau.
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
EMPTY=0xffffffff
replaced=[]
targets=[]
exit_code=1

def flatten(actions):
    return [item for action in actions for item in [action,*flatten(action.children)]]

def descriptors(stage):
    pipeline=controller.GetPipelineState()
    reflection=pipeline.GetShaderReflection(stage)
    result={}
    if reflection:
        for definitions,used in [(reflection.readOnlyResources,pipeline.GetReadOnlyResources(stage)),
                                 (reflection.readWriteResources,pipeline.GetReadWriteResources(stage))]:
            for item in used:
                if item.access.index<len(definitions):result[definitions[item.access.index].name]=item.descriptor
    return pipeline,result

def resource(items,fragment):
    values=[v.resource for k,v in items.items() if fragment.lower() in k.lower()]
    assert len(values)==1,(fragment,list(items))
    return values[0]

def words(resource_id):
    data=bytes(controller.GetBufferData(resource_id,0,0))
    return struct.unpack('<'+str(len(data)//4)+'I',data)

def fp32(value):
    return struct.unpack('<f',struct.pack('<I',value))[0]

def prefix(data,offset):
    return tuple(fp32(v) for v in data[offset:offset+6])

def image(resource_id):
    return bytes(controller.GetTextureData(resource_id,rd.Subresource()))

def build(path,stage):
    value,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,
        Path(path).read_bytes(),rd.ShaderCompileFlags(),stage)
    assert value!=rd.ResourceId.Null(),messages
    targets.append(value)
    return value

def half_ulp(value):
    value=abs(value)
    return max(2.0**-24,2.0**(math.floor(math.log2(value))-10)) if value else 2.0**-24

def draw_instances(action):
    _,items=descriptors(rd.ShaderStage.Vertex)
    selected=[v for k,v in items.items() if 'instancedata' in k.lower()]
    assert len(selected)==1,(action.eventId,list(items))
    descriptor=selected[0]
    raw=bytes(controller.GetBufferData(descriptor.resource,
        descriptor.byteOffset+action.instanceOffset*16,action.numInstances*16))
    return list(struct.iter_unpack('<4I',raw))

try:
    capture=rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    status,controller=capture.OpenCapture(rd.ReplayOptions(),None)
    assert status==rd.ResultCode.Succeeded,str(status)
    textures={t.resourceId:t for t in controller.GetTextures()}
    queries=[];draws=[];resolves=[];hair_color=None;gi=False
    token_transforms={};draw_transforms={}
    for action in flatten(controller.GetRootActions()):
        if action.flags & rd.ActionFlags.Dispatch:
            controller.SetFrameEvent(action.eventId,False)
            pipeline,items=descriptors(rd.ShaderStage.Compute)
            if 'cloudMainNoise' in items and any('hairlayer' in n.lower() for n in items):queries.append(action)
            if is_surface_resolve_resources(items):resolves.append(action)
        elif action.flags & rd.ActionFlags.Drawcall:
            controller.SetFrameEvent(action.eventId,False)
            pipeline,items=descriptors(rd.ShaderStage.Pixel)
            if 'hairAlpha' in items and any('metadata' in n.lower() for n in items) and not any('hairlayer' in n.lower() for n in items):
                for transform,material,features,first_token in draw_instances(action):
                    for token in range(first_token,first_token+action.numIndices//3):
                        if token in token_transforms:assert token_transforms[token]==transform
                        token_transforms[token]=transform
            if any('metadata' in n.lower() for n in items) and any('hairlayer' in n.lower() for n in items):
                # Release captures need not carry Debug names. The media-lighting
                # interface and its RGBA16F colour attachment identify the producer.
                color=[v.resource for v in pipeline.GetOutputTargets() if v.resource in textures and
                    textures[v.resource].format.compType==rd.CompType.Float and
                    textures[v.resource].format.compCount==4 and textures[v.resource].format.compByteWidth==2]
                if color:
                    assert len(color)==1
                    hair_color=color[0];draws.append(action)
                    instances=draw_instances(action)
                    assert len(instances)==1,'Per-draw blend oracle expects the isolated one-instance Hair cards'
                    draw_transforms[action.eventId]=instances[0][0]
                    gi|=any('giirradiance' in n.lower() for n in items)
    assert queries and draws and resolves and hair_color is not None,('Missing Hair media path',len(queries),len(draws),len(resolves))
    report.update(query_events=[a.eventId for a in queries],hair_draw_events=[a.eventId for a in draws],gi_probe_variant=gi)
    actual_prefixes={};sampled={};regions=[];visibility=None;shader=None;native_status=[];outside_checks=0
    for index,query in enumerate(queries):
        controller.SetFrameEvent(query.eventId,True)
        pipeline,items=descriptors(rd.ShaderStage.Compute)
        current=pipeline.GetShader(rd.ShaderStage.Compute)
        if shader is None:shader=current
        assert shader==current
        data=words(resource(items,'Metadata'));frame=data[:24]
        assert frame[9]==6 and frame[20] and data[-1]==0,('Hair query state',frame,data[-1])
        width,height=frame[:2]
        x,y,w,h,*_=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))
        assert frame[21:24]==(x,y,w) and x+w<=width and y+h<=height
        assert w*h*3<=frame[5]
        regions.append((x,y,w,h))
        depth=words(resource(items,'HairLayer'))
        if visibility is None:visibility=depth
        assert visibility==depth
        before=image(hair_color)
        limit=queries[index+1].eventId if index+1<len(queries) else resolves[0].eventId
        local_draws=[a for a in draws if query.eventId<a.eventId<limit]
        assert local_draws
        for py in range(y,y+h):
            for px in range(x,x+w):
                pixel=py*width+px
                for layer in range(3):
                    key=depth[pixel*3+layer]
                    if key==EMPTY:break
                    slot=((py-y)*w+px-x)*3+layer
                    value=prefix(data,frame[20]+slot*12)
                    assert all(math.isfinite(v) and v>=0 for v in value) and 0<min(value[3:])<=max(value[3:])<=1
                    identity=pixel,key
                    if identity in actual_prefixes:assert actual_prefixes[identity]==value
                    actual_prefixes[identity]=value
                    if px%16==8 and py%16==8:sampled[query.eventId,slot]=value
        controller.SetFrameEvent(local_draws[-1].eventId,True)
        _,draw_items=descriptors(rd.ShaderStage.Pixel)
        native_status.append(words(resource(draw_items,'Metadata'))[-1])
        assert native_status[-1]==0,('Hair fragment prefix lookup failed',query.eventId,native_status[-1])
        after=image(hair_color)
        for pixel in range(width*height):
            px,py=pixel%width,pixel//width
            if not(x<=px<x+w and y<=py<y+h):
                assert before[pixel*8:pixel*8+8]==after[pixel*8:pixel*8+8],('LOAD/scissor changed outside window',regions[-1],pixel)
                outside_checks+=1
    coverage=[0]*(width*height)
    for x,y,w,h in regions:
        for py in range(y,y+h):
            for px in range(x,x+w):coverage[py*width+px]+=1
    assert max(coverage)==1,'Hair lighting query windows overlap'
    visible_pixels=[pixel for pixel in range(width*height) if visibility[pixel*3]!=EMPTY]
    assert visible_pixels and all(coverage[pixel]==1 for pixel in visible_pixels),'Hair lighting windows omit visible Hair'
    native_mean=after
    report.update(width=width,height=height,window_count=len(regions),prefixes=len(actual_prefixes),
        minimum_prefix_transmittance=min(min(v[3:]) for v in actual_prefixes.values()),
        outside_window_pixel_checks=outside_checks,native_query_status=native_status,
        queried_pixels=sum(coverage),unqueried_empty_pixels=coverage.count(0),visible_hair_pixels=len(visible_pixels),
        native_hair_statistics_sha256=hashlib.sha256(native_mean).hexdigest())
    canonical=hashlib.sha256()
    for identity,value in sorted(actual_prefixes.items()):canonical.update(struct.pack('<2I6f',*identity,*value))
    report['canonical_hair_prefix_sha256']=canonical.hexdigest()
    # 采集全部实际 Hair event；不从 Visibility 三层猜测总 coverage。
    records={}
    for action in resolves:
        controller.SetFrameEvent(action.eventId,True)
        _,items=descriptors(rd.ShaderStage.Compute)
        data=words(resource(items,'Metadata'));frame=data[:24]
        assert data[-1]==0
        keys=bytes(controller.GetBufferData(resource(items,'FrontKeys'),0,0))
        raw=bytes(controller.GetBufferData(resource(items,'SurfaceRecords'),0,0))
        x,y,w,h,*_=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))
        for py in range(y,y+h):
            for px in range(x,x+w):
                page=data[24+(py//16)*frame[2]+px//16]
                if page==EMPTY:continue
                dense=page*256+(py%16)*16+px%16;slots=[]
                for layer in range(3):
                    slot=dense*3+layer
                    if struct.unpack_from('<I',keys,slot*8)[0]==EMPTY:break
                    slots.append(slot)
                if not frame[12]:
                    count=data[frame[11]+dense];offset=data[frame[11]+frame[5]//3+dense]
                    slots.extend(range(frame[5]+offset,frame[5]+offset+count))
                for slot in slots:
                    record=struct.unpack_from('<12I',raw,slot*48)
                    if record[2]!=4:continue
                    identity=py*width+px,record[1]
                    assert identity not in records
                    records[identity]=record
    assert records
    assert all(coverage[pixel]==1 for pixel,token in records),'Hair query windows omit an actually captured Hair event'
    # 独立的单 cut 积分控制，不复用生产批量 cursor/scratch。
    reference=build(os.environ['TRANSPARENCY_HAIR_CLOUD_PREFIX_REFERENCE_MODULE'],rd.ShaderStage.Compute)
    controller.ReplaceResource(shader,reference);replaced.append(shader)
    comparisons=counterexamples=0;maximum_error=0.0
    for action in queries:
        controller.SetFrameEvent(action.eventId,True)
        _,items=descriptors(rd.ShaderStage.Compute);data=words(resource(items,'Metadata'))
        for (event,slot),actual in sampled.items():
            if event!=action.eventId:continue
            expected=prefix(data,data[20]+slot*12);old=prefix(data,data[20]+slot*12+6)
            for a,b in zip(actual,expected):
                error=abs(a-b);maximum_error=max(maximum_error,error)
                assert math.isfinite(b) and error<=2e-6+1e-5*abs(b),('Independent cut mismatch',event,slot,actual,expected)
            counterexamples+=max(abs(a-b) for a,b in zip(actual,old))>1e-3
            comparisons+=1
    controller.RemoveReplacement(shader);replaced.remove(shader)
    assert comparisons>0 and counterexamples>0,'Cloud cuts did not expose the original surface query defect'
    report.update(independent_cut_comparisons=comparisons,original_query_counterexamples=counterexamples,maximum_prefix_absolute_error=maximum_error)
    # 因果控制保留实际前缀消费、coverage/early-depth/blend，仅固定 raw BSDF 值。
    mean_shader=build(os.environ['TRANSPARENCY_HAIR_MEDIA_MEAN_REFERENCE_MODULE'],rd.ShaderStage.Pixel)
    originals=set()
    for action in draws:
        controller.SetFrameEvent(action.eventId,False)
        pipeline,_=descriptors(rd.ShaderStage.Pixel);originals.add(pipeline.GetShader(rd.ShaderStage.Pixel))
    for original in originals:controller.ReplaceResource(original,mean_shader);replaced.append(original)
    controller.SetFrameEvent(draws[-1].eventId,True)
    control=image(hair_color)
    expected={};contributions={}
    for (pixel,token),record in records.items():
        third=visibility[pixel*3+2]
        if third!=EMPTY and record[0]>third:continue
        value=actual_prefixes[pixel,record[0]]
        alpha=1-math.exp(-fp32(record[3]))
        contribution=[alpha*(value[c]+value[3+c]*(c+1)) for c in range(3)]+[alpha]
        transform=token_transforms[token]
        assert (pixel,transform) not in contributions,'Fixture has overlapping primitives in one Hair card'
        contributions[pixel,transform]=contribution
        acc=expected.setdefault(pixel,[0.0]*4)
        for c in range(4):acc[c]+=contribution[c]
    maximum_ulps=0.0;worst=None
    for pixel in range(width*height):
        actual=struct.unpack_from('<4e',control,pixel*8)
        value=expected.get(pixel,[0.0]*4)
        for a,b in zip(actual,value):
            assert math.isfinite(a)
            ulps=abs(a-b)/half_ulp(b)
            if ulps>maximum_ulps:
                maximum_ulps=ulps
                worst={'pixel':pixel,'actual':actual,'expected':value,
                    'records':[v for (p,_),v in records.items() if p==pixel],
                    'visibility':visibility[pixel*3:pixel*3+3]}
    report.update(control_maximum_half_ulps=maximum_ulps,control_worst_pixel=worst)
    # 每次写入 RGBA16F 都会舍入，不能把多次 blend 当成只舍入一次的实数求和。
    # 从实际上一 draw 的可表示目标值独立验证下一次加法；原有两步门限不变。
    maximum_blend_ulps=0.0;blend_checks=0;consumed=set()
    for draw in draws:
        controller.SetFrameEvent(draw.eventId-1,True);before=image(hair_color)
        controller.SetFrameEvent(draw.eventId,True);after=image(hair_color)
        _,items=descriptors(rd.ShaderStage.Pixel);frame=words(resource(items,'Metadata'))[:24]
        x,y,w=frame[21:24]
        region=next(r for r in regions if r[:3]==(x,y,w))
        transform=draw_transforms[draw.eventId]
        for py in range(region[1],region[1]+region[3]):
            for px in range(x,x+w):
                pixel=py*width+px;identity=pixel,transform
                observed=struct.unpack_from('<4e',after,pixel*8)
                previous=struct.unpack_from('<4e',before,pixel*8)
                delta=contributions.get(identity,[0.0]*4)
                if identity in contributions:
                    assert identity not in consumed
                    consumed.add(identity)
                for a,b,c in zip(observed,previous,delta):
                    target=b+c
                    ulps=abs(a-target)/half_ulp(target)
                    maximum_blend_ulps=max(maximum_blend_ulps,ulps)
                    assert ulps<=2.0,('Hair prefix/coverage blend differs',draw.eventId,pixel,observed,previous,delta,ulps)
                    blend_checks+=1
    assert consumed==set(contributions),'Some visible Hair records did not contribute to the mean'
    report.update(controlled_hair_statistics_sha256=hashlib.sha256(control).hexdigest(),
        controlled_weighted_mean_pixels=len(expected),maximum_control_half_ulps=maximum_ulps,hair_records=len(records),
        per_draw_blend_checks=blend_checks,maximum_per_draw_blend_half_ulps=maximum_blend_ulps)
    for original in list(replaced):controller.RemoveReplacement(original);replaced.remove(original)
    first_limit=queries[1].eventId if len(queries)>1 else resolves[0].eventId
    report['first_window_draw_transform_order']=[draw_transforms[d.eventId] for d in draws if d.eventId<first_limit]
    exact_shader=build(os.environ['TRANSPARENCY_HAIR_MEDIA_EXACT_MEAN_REFERENCE_MODULE'],rd.ShaderStage.Pixel)
    for original in originals:controller.ReplaceResource(original,exact_shader);replaced.append(original)
    controller.SetFrameEvent(draws[-1].eventId,True)
    exact_control=image(hair_color)
    assert exact_control!=native_mean and all(math.isfinite(v) for value in struct.iter_unpack('<4e',exact_control) for v in value)
    report['exact_accumulation_control_sha256']=hashlib.sha256(exact_control).hexdigest()
    for original in list(replaced):controller.RemoveReplacement(original);replaced.remove(original)
    reference_path=os.environ.get('TRANSPARENCY_REFERENCE_HAIR_CLOUD_AUDIT')
    if reference_path:
        earlier=json.loads(Path(reference_path).read_text(encoding='utf-8-sig'))
        for key in ['width','height','prefixes','hair_records','canonical_hair_prefix_sha256','exact_accumulation_control_sha256']:
            assert report[key]==earlier[key],('Budget changed Hair statistics',key,report[key],earlier[key])
        report['cross_run_native_statistics_identical']=report['native_hair_statistics_sha256']==earlier['native_hair_statistics_sha256']
        report['cross_run_unquantized_control_identical']=report['controlled_hair_statistics_sha256']==earlier['controlled_hair_statistics_sha256']
        report['cross_run_draw_order_identical']=report['first_window_draw_transform_order']==earlier['first_window_draw_transform_order']
    report.update(passed=True,scope='Actual near-three Hair Cloud cuts; all prefix/fragment status, disjoint LOAD/scissor windows, independent sampled integration and frozen-raw weighted mean. Hair/Glass filtered statistics and visual acceptance remain open.')
    exit_code=0
except Exception:
    report['error']=traceback.format_exc()
finally:
    (output/'hair-cloud-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if controller is not None:
        for original in replaced:controller.RemoveReplacement(original)
        for target in targets:controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None:capture.Shutdown()
    os._exit(exit_code)
