"""Native DOF/transparent transport audit; explicit capture, output and modules.

Verifies the original depth/lens kernel, actual background-copy policy, immutable
suffix and the realized per-pixel affine identity C+T*K(B). Two read-only shader
controls keep the original suffix traversal and isolate C and T only at final
resolve. A CPU kernel uses actual sampler state and a device precision bound.
No production shader, image, project setting or capture is changed.
TRANSPARENCY_AUDIT_SOURCE_ROOT supplies the current shared suffix decoder.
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
from TransparencySuffixCache import TransparencySuffixCache

output=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);output.mkdir(parents=True,exist_ok=True)
report={'passed':False};capture=controller=None;targets=[];replaced=None;exit_code=1
EMPTY=0xffffffff
OFFSETS=[(1,0),(.707,.707),(0,1),(-.707,.707),(-1,0),(-.707,-.707),(0,-1),(.707,-.707),(.5,.25),(-.25,.5),(-.5,-.25),(.25,-.5),(.866,.5),(-.5,.866),(-.866,-.5),(.5,-.866)]

def flatten(actions):return [v for a in actions for v in [a,*flatten(a.children)]]
def image(value):return bytes(controller.GetTextureData(value,rd.Subresource()))
def pixels(value):return list(struct.iter_unpack('<4e',value))
def half_ulp(value):
    value=abs(value)
    return max(2**-24,2**(math.floor(math.log2(value))-10)) if value else 2**-24
def descriptors(stage):
    p=controller.GetPipelineState();r=p.GetShaderReflection(stage);result={};samplers={}
    if r:
        for definitions,used in [(r.readOnlyResources,p.GetReadOnlyResources(stage)),(r.readWriteResources,p.GetReadWriteResources(stage))]:
            for v in used:
                if v.access.index<len(definitions):
                    name=definitions[v.access.index].name;result[name]=v.descriptor;samplers[name]=v.sampler
    return p,r,result,samplers
def resource(items,name):
    matches=[v.resource for k,v in items.items() if name.lower() in k.lower()]
    assert len(matches)==1,(name,list(items))
    return matches[0]
def metadata(items):
    raw=bytes(controller.GetBufferData(resource(items,'Metadata'),0,0))
    return struct.unpack('<'+str(len(raw)//4)+'I',raw)
def build(path):
    value,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,Path(path).read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
    assert value!=rd.ResourceId.Null(),messages
    targets.append(value);return value
def sampler_info(value):
    assert value.object!=rd.ResourceId.Null(),'Actual combined image sampler is unavailable'
    assert value.filter.minify==value.filter.magnify and value.filter.minify in (rd.FilterMode.Point,rd.FilterMode.Linear)
    assert not value.unnormalized
    return dict(filter=str(value.filter.minify),address_u=str(value.addressU),address_v=str(value.addressV)),value.filter.minify==rd.FilterMode.Linear,value.addressU,value.addressV
def index(value,size,address):
    if address==rd.AddressMode.ClampEdge:return min(max(value,0),size-1)
    if address==rd.AddressMode.Wrap:return value%size
    if address==rd.AddressMode.Mirror:
        value%=2*size
        return value if value<size else 2*size-1-value
    raise AssertionError(('Unsupported actual sampler address mode',address))
def sample(values,x,y,sampler):
    _,linear,au,av=sampler
    if not linear:
        xx=index(math.floor(x+.5),width,au);yy=index(math.floor(y+.5),height,av)
        return values[yy*width+xx],(0.0,)*4,[values[yy*width+xx]]
    xx,yy=math.floor(x),math.floor(y);fx,fy=x-xx,y-yy
    q=[values[index(yy+dy,height,av)*width+index(xx+dx,width,au)] for dx,dy in [(0,0),(1,0),(0,1),(1,1)]]
    result=tuple((1-fy)*((1-fx)*q[0][c]+fx*q[1][c])+fy*((1-fx)*q[2][c]+fx*q[3][c]) for c in range(4))
    # 八位实际 subTexelPrecisionBits；每轴一个最小可分辨步长的保守误差。
    bound=tuple((max(abs(q[1][c]-q[0][c]),abs(q[3][c]-q[2][c]))+max(abs(q[2][c]-q[0][c]),abs(q[3][c]-q[1][c])))/precision for c in range(4))
    return result,bound,q
def coc(depth):
    focal=max(8,min(focal_mm,300));focus=max(focus_m*1000,focal+1);obj=max(depth*1000,focal+1)
    value=abs((focal/max(fstop,.7))*focal*(focus-obj)/(obj*max(abs(focus-focal),1)))
    return min(max(value/max(sensor_mm,1)*height,0),max_coc)
def uniform_kernel(values,pixel):
    x,y=pixel%width,pixel//width;depth=depths[pixel][3]
    if depth<=.0001:return None
    radius=coc(depth)
    if radius<=.25:return None
    value=list(values[pixel][:3]);bound=[0.0]*3;weight_sum=1.0
    for ox,oy in OFFSETS:
        sx,sy=x+ox*radius,y+oy*radius
        d,_,quad=sample(depths,sx,sy,depth_sampler)
        # 只对原核的确定性、均匀有效深度支持域做严格独立颜色校验。
        # 边界/无效深度不被假定为线性过滤，也不被改成新核。
        if any(abs(v[3]-depth)>1e-6 for v in quad):return None
        weight=min(max(radius/max(max_coc,.001),0),1)
        color,error,_=sample(values,sx,sy,color_sampler)
        for c in range(3):value[c]+=color[c]*weight;bound[c]+=error[c]*weight
        weight_sum+=weight
    return tuple(v/weight_sum for v in value),tuple(v/weight_sum for v in bound)

try:
    report['audit_source_sha256']=hashlib.sha256(Path(os.environ['TRANSPARENCY_DOF_AUDIT_SOURCE']).read_bytes()).hexdigest()
    precision=2**int(os.environ['TRANSPARENCY_DOF_SUBTEXEL_PRECISION_BITS'])
    assert precision>=16
    capture=rd.OpenCaptureFile();assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    status,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert status==rd.ResultCode.Succeeded,str(status)
    dofs=[];resolves=[];opaque=[];color_id=None;raw_opaque_id=None
    actions=flatten(controller.GetRootActions())
    for action in actions:
        if action.flags & rd.ActionFlags.Dispatch:
            controller.SetFrameEvent(action.eventId,False);p,r,items,samplers=descriptors(rd.ShaderStage.Compute)
            if {'srcColor','gbuffer2','dstColor'}.issubset(items):dofs.append(action)
            if is_surface_resolve_resources(items):resolves.append(action);color_id=items['transparencySceneColor'].resource
            if 'rawOpaqueSceneColor' in items:raw_opaque_id=items['rawOpaqueSceneColor'].resource
        elif action.flags & rd.ActionFlags.Drawcall:
            controller.SetFrameEvent(action.eventId,False);_,_,items,_=descriptors(rd.ShaderStage.Pixel)
            if 'opaqueSceneColor' in items:opaque.append((action.eventId,items['opaqueSceneColor'].resource))
    assert len(dofs)==1 and resolves and dofs[0].eventId<resolves[0].eventId,(len(dofs),len(resolves))
    controller.SetFrameEvent(dofs[0].eventId,True);p,r,items,samplers=descriptors(rd.ShaderStage.Compute)
    assert items['srcColor'].resource==color_id
    block_index=next(i for i,b in enumerate(r.constantBlocks) if any(v.name=='enableDOF' for v in b.variables))
    block=r.constantBlocks[block_index];desc=p.GetConstantBlock(rd.ShaderStage.Compute,block_index,0).descriptor
    data=bytes(controller.GetBufferData(desc.resource,desc.byteOffset,block.byteSize))
    enable,focus_m,focal_mm,fstop,sensor_mm,max_coc,inv_width,inv_height=struct.unpack_from('<i7f',data)
    assert enable==1 and max_coc>.25
    dof_color_id=items['dstColor'].resource
    before=image(items['srcColor'].resource);filtered=image(dof_color_id)
    width=round(1/inv_width);height=round(1/inv_height);assert len(before)==len(filtered)==width*height*8
    depth_description=next(t for t in controller.GetTextures() if t.resourceId==items['gbuffer2'].resource)
    assert depth_description.format.compCount==4 and depth_description.format.compByteWidth in (2,4)
    depths=list(struct.iter_unpack('<4e' if depth_description.format.compByteWidth==2 else '<4f',image(items['gbuffer2'].resource)))
    assert len(depths)==width*height
    pre=pixels(before);dof=pixels(filtered)
    color_sampler=sampler_info(samplers['srcColor']);depth_sampler=sampler_info(samplers['gbuffer2'])
    report.update(width=width,height=height,dof_event=dofs[0].eventId,resolve_events=[a.eventId for a in resolves],
        dof_parameters=[enable,focus_m,focal_mm,fstop,sensor_mm,max_coc,inv_width,inv_height],
        color_sampler=color_sampler[0],depth_sampler=depth_sampler[0],subtexel_precision_bits=int(math.log2(precision)),
        dof_changed_pixels=sum(a!=b for a,b in zip(pre,dof)),pre_dof_sha256=hashlib.sha256(before).hexdigest(),dof_sha256=hashlib.sha256(filtered).hexdigest())
    sky_only=os.environ.get('TRANSPARENCY_DOF_EXPECT_SKY_ONLY','0')=='1'
    if sky_only:
        assert all(v[3]<=.0001 for v in depths),'Sky passthrough control contains valid opaque depth'
        assert before==filtered,'Original zero-depth DOF branch changed the sky background'
    else:assert report['dof_changed_pixels']>0,'DOF had no observable effect'
    kernel_checks=0;max_kernel_half=0.0;max_kernel_bound_ratio=0.0
    for pixel in range(width*height):
        expected=uniform_kernel(pre,pixel)
        if expected is None:continue
        value,bound=expected
        for a,b,e in zip(dof[pixel][:3],value,bound):
            error=abs(a-b);limit=e+2*half_ulp(b)+2e-6
            assert math.isfinite(a) and error<=limit,('DOF kernel mismatch',pixel,a,b,limit)
            max_kernel_half=max(max_kernel_half,error/half_ulp(b));max_kernel_bound_ratio=max(max_kernel_bound_ratio,error/limit)
        kernel_checks+=1
    if not sky_only:assert kernel_checks>100,'Insufficient actual uniform-depth DOF support'
    report.update(uniform_depth_kernel_pixels=kernel_checks,maximum_kernel_half_ulps=max_kernel_half,
        maximum_kernel_precision_bound_ratio=max_kernel_bound_ratio,sky_zero_depth_passthrough=sky_only)
    controller.SetFrameEvent(resolves[0].eventId-1,True);background=image(color_id);bg=pixels(background)
    assert background==filtered,'Unified background is not the original DOF output'
    # 每个实际窗口/剥离轮覆盖过的像素，避免把未写的控制图区域当作 C 或 T。
    covered=set();original=None;suffix_reference=None;expected_transmission={};seen=set();gain_pixels=set();hair_accumulation=None;resident=False
    for action in resolves:
        controller.SetFrameEvent(action.eventId,True);p,_,items,_=descriptors(rd.ShaderStage.Compute)
        current=p.GetShader(rd.ShaderStage.Compute)
        if original is None:original=current
        assert current==original
        meta=metadata(items);frame=meta[:24]
        if frame[20]:assert meta[-1]==0
        stats=meta[frame[7]:frame[7]+8]
        assert stats[1]==stats[2]==stats[6]==stats[7]==0 and stats[4]==stats[5],'Incomplete native collection'
        keys=bytes(controller.GetBufferData(resource(items,'FrontKeys'),0,0))
        records=bytes(controller.GetBufferData(resource(items,'SurfaceRecords'),0,0))
        x,y,w,h,phase,query_source,*_=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts));resident=resident or query_source==1
        if phase==1:
            suffix_reference=TransparencySuffixCache(frame,lambda offset,size:bytes(controller.GetBufferData(resource(items,'Metadata'),offset,size))).digest
            continue
        for py in range(y,y+h):
            for px in range(x,x+w):
                page=meta[24+(py//16)*frame[2]+px//16]
                if page==EMPTY:continue
                dense=page*256+(py%16)*16+px%16
                slots=[]
                for layer in range(3):
                    slot=dense*3+layer
                    if struct.unpack_from('<I',keys,slot*8)[0]==EMPTY:break
                    slots.append(slot)
                if not frame[12]:
                    count=meta[frame[11]+dense];offset=meta[frame[11]+frame[5]//3+dense]
                    slots.extend(range(frame[5]+offset,frame[5]+offset+count))
                pixel=py*width+px
                if slots:covered.add(pixel)
                for slot in slots:
                    record=struct.unpack_from('<12I',records,slot*48);identity=pixel,record[1]
                    assert identity not in seen,'A native event contributed twice'
                    seen.add(identity);kind=record[2]&0xffff
                    if kind==4:
                        if hair_accumulation is None:hair_accumulation=pixels(image(items['transparencyHairLighting'].resource))
                        tau=struct.unpack('<f',struct.pack('<I',record[3]))[0]
                        value=(math.exp(-tau) if hair_accumulation[pixel][3]>.0001 else 1.0,)*3
                    elif record[2]&0x04000000:
                        coverage=struct.unpack('<2e',struct.pack('<I',record[5]))[1];value=(1-coverage,)*3
                    else:
                        value=surface_transmission(record)
                    assert all(math.isfinite(v) and v>=0 for v in value)
                    if max(value)>1:
                        assert record[2]&0x01000000,'Unmarked nonphysical transmission gain'
                        gain_pixels.add(pixel)
                    previous=expected_transmission.setdefault(pixel,[1.0]*3)
                    for c in range(3):previous[c]*=value[c]
        if suffix_reference is not None:
            assert TransparencySuffixCache(frame,lambda offset,size:bytes(controller.GetBufferData(resource(items,'Metadata'),offset,size))).digest==suffix_reference,'DOF/query changed immutable suffix'
    controller.SetFrameEvent(attachment_events(controller,rd,actions)[-1],True)
    final=image(color_id);actual=pixels(final)
    assert covered
    if opaque:
        event,opaque_id=opaque[-1];controller.SetFrameEvent(event,True)
        pyramid=image(opaque_id)
        blur=os.environ['TRANSPARENCY_DOF_BLUR_TRANSMISSION']=='1'
        assert raw_opaque_id is not None
        raw_opaque=image(raw_opaque_id)
        # 当前传输背景仍是 RawOpaque；驻留发布只前移同一输入，不改 DOF 的有效颜色域。
        assert pyramid==raw_opaque,'Transmission pyramid differs from the actual pre-existing raw-opaque domain'
        actions=flatten(controller.GetRootActions())
        raw_copies=[a.eventId for a in actions if a.copySource==raw_opaque_id and a.copyDestination==opaque_id]
        dof_copies=[a.eventId for a in actions if a.copySource==dof_color_id and a.copyDestination==color_id]
        assert len(raw_copies)==len(dof_copies)==1,('Missing actual background copy',raw_copies,dof_copies)
        if resident:
            assert raw_copies[0]<opaque[0][0]<dofs[0].eventId, 'Resident material input was not frozen before late DOF'
        else:
            assert (dof_copies[0]<raw_copies[0])==blur,'The actual copy order does not match the current windowed policy'
        report.update(glass_background_blur_setting=blur,actual_transmission_background_domain='RawOpaque',
            raw_opaque_copy_event=raw_copies[0],dof_scene_copy_event=dof_copies[0],copy_order_matches_current_production=True,early_resident_snapshot_reused=resident,
            transmission_background_equals_filtered_scene=pyramid==filtered,
            opaque_pyramid_mip0_sha256=hashlib.sha256(pyramid).hexdigest(),raw_opaque_sha256=hashlib.sha256(raw_opaque).hexdigest())
    controls=[]
    for variable in ['TRANSPARENCY_DOF_SOURCE_MODULE','TRANSPARENCY_DOF_TRANSMITTANCE_MODULE']:
        target=build(os.environ[variable]);controller.ReplaceResource(original,target);replaced=original
        controller.SetFrameEvent(attachment_events(controller,rd,actions)[-1],True);controls.append(pixels(image(color_id)))
        controller.RemoveReplacement(original);replaced=None
    sources,transmission=controls;maximum_factor_half=0.0;maximum_factor_bound=0.0;maximum_transmission_half=0.0
    realized_pre=[];unchanged=0
    for pixel in range(width*height):
        if pixel not in covered:
            assert final[pixel*8:pixel*8+8]==background[pixel*8:pixel*8+8]
            unchanged+=1;realized_pre.append(pre[pixel]);continue
        c=sources[pixel];t=transmission[pixel]
        values=[]
        for channel in range(3):
            assert math.isfinite(c[channel]) and math.isfinite(t[channel]) and t[channel]>=0,('Invalid controlled transport',pixel,channel,c,t,actual[pixel])
            expected_t=expected_transmission[pixel][channel]
            transmission_error=abs(t[channel]-expected_t)/half_ulp(expected_t)
            maximum_transmission_half=max(maximum_transmission_half,transmission_error)
            assert transmission_error<=2.0,('Controlled T differs from independent native event product',pixel,t,expected_transmission[pixel])
            if t[channel]>1:assert pixel in gain_pixels
            expected=c[channel]+t[channel]*bg[pixel][channel]
            bound=half_ulp(c[channel])+abs(bg[pixel][channel])*half_ulp(t[channel])+half_ulp(expected)+2e-6
            error=abs(actual[pixel][channel]-expected)
            assert error<=bound,('Affine factorization mismatch',pixel,channel,actual[pixel],c,t,bg[pixel],bound)
            maximum_factor_half=max(maximum_factor_half,error/half_ulp(expected));maximum_factor_bound=max(maximum_factor_bound,error/bound)
            values.append(struct.unpack('<e',struct.pack('<e',c[channel]+t[channel]*pre[pixel][channel]))[0])
        realized_pre.append(tuple(values)+(1.0,))
    # 同一个已实现仿射算子的“不加区分地先合成再模糊”反例；不是新景深实现。
    counterexamples=0;maximum_naive_difference=0.0
    for pixel in covered:
        naive=uniform_kernel(realized_pre,pixel)
        if naive is None:continue
        value,bound=naive
        difference=max(abs(a-b) for a,b in zip(actual[pixel][:3],value));maximum_naive_difference=max(maximum_naive_difference,difference)
        if any(abs(a-b)>e+8*half_ulp(b)+1e-3 for a,b,e in zip(actual[pixel][:3],value,bound)):counterexamples+=1
    report.update(uniform_depth_kernel_pixels=kernel_checks,maximum_kernel_half_ulps=max_kernel_half,
        maximum_kernel_precision_bound_ratio=max_kernel_bound_ratio,covered_pixels=len(covered),empty_pixels_unchanged=unchanged,
        maximum_affine_half_ulps=maximum_factor_half,maximum_affine_format_bound_ratio=maximum_factor_bound,
        final_hdr_sha256=hashlib.sha256(final).hexdigest(),naive_preblur_counterexample_pixels=counterexamples,
        native_event_count=len(seen),artistic_gain_pixels=len(gain_pixels),maximum_controlled_transmission=max(max(transmission[p][:3]) for p in covered),
        maximum_transmission_product_half_ulps=maximum_transmission_half,
        maximum_naive_preblur_rgb_difference=maximum_naive_difference,
        scope='Original kernel/depth on uniform valid support, all-pixel realized affine transport and actual Glass background-copy policy. Full discontinuity/temporal/multilayer DOF and upscaler acceptance remain open.')
    report['control_module_sha256']={name:hashlib.sha256(Path(os.environ[name]).read_bytes()).hexdigest() for name in ['TRANSPARENCY_DOF_SOURCE_MODULE','TRANSPARENCY_DOF_TRANSMITTANCE_MODULE']}
    report['passed']=True
    exit_code=0
except Exception:report.update(passed=False,error=traceback.format_exc())
finally:
    (output/'transparency-dof-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if controller is not None:
        if replaced is not None:controller.RemoveReplacement(replaced)
        for target in targets:controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None:capture.Shutdown()
    os._exit(exit_code)
