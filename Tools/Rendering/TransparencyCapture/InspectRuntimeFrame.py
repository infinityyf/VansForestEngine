"""Export actual Runtime background, final linear HDR, camera input and Present.

Read-only replay with TRANSPARENCY_CAPTURE_FILE, TRANSPARENCY_AUDIT_OUTPUT and
TRANSPARENCY_AUDIT_SOURCE_ROOT. This audits one render-only baseline frame;
it does not substitute for live gameplay or dynamic temporal image quality.
"""
import gzip,hashlib,json,math,os,struct,sys,traceback
from pathlib import Path
import renderdoc as rd
sys.dont_write_bytecode=True
root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
sys.path.insert(0,str(root/'Tools/Rendering/TransparencyCapture'))
from InspectTransparencyQueries import is_surface_resolve_resources
from CaptureOutput import pipeline_bindings

out=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);out.mkdir(parents=True,exist_ok=False)
report=dict(passed=False,scope='actual Runtime render-only background, HDR, camera and Present; not dynamic gameplay quality')
capture=controller=None;code=1
sha=lambda value:hashlib.sha256(value).hexdigest()
def flat(actions):return [a for x in actions for a in [x,*flat(x.children)]]
def bindings(pipe,stage):
    ref=pipe.GetShaderReflection(stage);result={}
    if not ref:return result
    for definitions,used in [(ref.readOnlyResources,pipe.GetReadOnlyResources(stage)),(ref.readWriteResources,pipe.GetReadWriteResources(stage))]:
        for value in used:
            if value.access.index<len(definitions):result[definitions[value.access.index].name]=value.descriptor
    return result
def hdr(resource,name):
    texture=textures[resource];data=bytes(controller.GetTextureData(resource,rd.Subresource()))
    assert texture.format.compByteWidth==2 and texture.format.compCount==4 and len(data)==texture.width*texture.height*8
    words=memoryview(data).cast('H');nonfinite=sum((v&0x7c00)==0x7c00 for v in words)
    assert nonfinite==0,'Nonfinite '+name
    path=out/(name+'.rgba16f.gz');path.write_bytes(gzip.compress(data,compresslevel=6))
    saved=rd.TextureSave();saved.resourceId=resource;saved.mip=0;saved.slice.sliceIndex=0;saved.destType=rd.FileType.PNG
    assert controller.SaveTexture(saved,str(out/(name+'.png')))
    return dict(resource=str(resource),width=texture.width,height=texture.height,format=texture.format.Name(),sha256=sha(data),raw_bytes=len(data),nonfinite=nonfinite,raw_export=path.name)
def frontend(resource,name):
    texture=textures[resource];layers=[]
    for layer in range(texture.arraysize):
        subresource=rd.Subresource();subresource.slice=layer
        layers.append(bytes(controller.GetTextureData(resource,subresource)))
    data=b''.join(layers);path=out/(name+'.raw.gz');path.write_bytes(gzip.compress(data,compresslevel=6))
    return dict(width=texture.width,height=texture.height,layers=texture.arraysize,format=texture.format.Name(),
        sha256=sha(data),raw_bytes=len(data),raw_export=path.name)
def deferred_inputs(raw_output):
    usage={v.eventId for v in controller.GetUsage(raw_output)}
    candidates=[a for a in actions if a.flags&rd.ActionFlags.Drawcall and a.eventId<backgrounds[0].eventId and a.eventId in usage]
    matching=[]
    for candidate in candidates:
        controller.SetFrameEvent(candidate.eventId,False)
        targets=[v.resource for v in controller.GetPipelineState().GetOutputTargets() if v.resource in textures]
        # Deferred 同时发布 raw opaque 和真实 diffuse exitant；后续 Forward/Water 不写第二附件。
        if raw_output in targets and len(targets)==2:matching.append(candidate)
    assert len(matching)==1,'Expected one Deferred draw writing the actual raw opaque target; candidates='+str([a.eventId for a in candidates])
    action=matching[0];controller.SetFrameEvent(action.eventId,False)
    pipe=controller.GetPipelineState();stage=rd.ShaderStage.Fragment;ref=pipe.GetShaderReflection(stage)
    module_sha256=sha(bytes(ref.rawBytes));bound_entries=[];bound_constants=[]
    for definitions,used,access in [(ref.readOnlyResources,pipe.GetReadOnlyResources(stage),'readOnly'),
        (ref.readWriteResources,pipe.GetReadWriteResources(stage),'readWrite')]:
        for ordinal,value in enumerate(used):
            assert value.access.index<len(definitions)
            bound_entries.append((definitions[value.access.index].name,int(value.access.index),ordinal,access,value.descriptor))
    for index,block in enumerate(ref.constantBlocks):
        bound_constants.append((block.name,block.byteSize,pipe.GetConstantBlock(stage,index,0).descriptor))
    # SetFrameEvent 包含目标 draw；先冻结其绑定，再退到前一个事件读取真正输入。
    # API 的 readWriteResources 也包含 readonly SSBO。不同停止点可重新回放前缀，
    # 不能把前后指纹变化解释成该 draw 的写入副作用。
    input_event=action.eventId-1;controller.SetFrameEvent(input_event,True)
    buffers={v.resourceId:v for v in controller.GetBuffers()};entries=[];cache={}
    export_inputs=os.environ.get('TRANSPARENCY_AUDIT_EXPORT_UPSTREAM')=='1'
    def fingerprint(resource,offset=0,size=None):
        key=(resource,offset,size)
        if key in cache:return cache[key]
        digest=hashlib.sha256();total=0;parts=[];subresources=[]
        if resource in textures:
            texture=textures[resource]
            for layer in range(texture.arraysize):
                for mip in range(texture.mips):
                    sub=rd.Subresource();sub.slice=layer;sub.mip=mip
                    data=bytes(controller.GetTextureData(resource,sub));digest.update(data)
                    if export_inputs:parts.append(data);subresources.append(dict(layer=layer,mip=mip,offset=total,bytes=len(data)))
                    total+=len(data)
            result=dict(kind='texture',width=texture.width,height=texture.height,depth=texture.depth,
                layers=texture.arraysize,mips=texture.mips,format=texture.format.Name())
        else:
            assert resource in buffers,'Missing bound input resource description'
            available=buffers[resource].length-offset
            assert available>=0
            length=available if size is None else min(size,available)
            for start in range(0,length,1024*1024):
                data=bytes(controller.GetBufferData(resource,offset+start,min(1024*1024,length-start)))
                digest.update(data);total+=len(data)
                if export_inputs:parts.append(data)
            assert total==length,'Incomplete input buffer readback'
            result=dict(kind='buffer',offset=offset,length=length)
        result.update(sha256=digest.hexdigest(),bytes=total)
        if export_inputs:
            filename='DeferredInput'+str(len(cache)).zfill(3)+'.raw.gz'
            (out/filename).write_bytes(gzip.compress(b''.join(parts),compresslevel=6))
            result.update(raw_export=filename,subresources=subresources)
        cache[key]=result;return result
    # 保留 descriptor 顺序与反射索引，不以字典覆盖同名 GI 数组元素。
    for name,index,ordinal,access,desc in bound_entries:
        entry=dict(name=name,reflection_index=index,descriptor_ordinal=ordinal,access=access,
            input=fingerprint(desc.resource,int(desc.byteOffset),int(desc.byteSize)))
        entries.append(entry)
    constants=[]
    for name,byte_size,desc in bound_constants:
        constants.append(dict(name=name,input=fingerprint(desc.resource,int(desc.byteOffset),int(byte_size))))
    return dict(event=action.eventId,input_state_event=input_event,module_sha256=module_sha256,resources=entries,constants=constants,
        scope='Bindings frozen at Deferred draw; inputs read at preceding event including all texture subresources. Different inspection stops may replay the prefix independently; descriptor groups do not imply shader writes. These snapshots and exported HDR do not establish one coherent execution or full upstream equivalence')
try:
    capture=rd.OpenCaptureFile();assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    result,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert result==rd.ResultCode.Succeeded
    textures={v.resourceId:v for v in controller.GetTextures()};actions=flat(controller.GetRootActions());backgrounds=[];surfaces=[];mask_merges=[];byte_writers={}
    # Vulkan 结构化绑定按实际 command buffer / bind point 跟踪。只缓存
    # pipeline 的着色器资源名；图像、descriptor 和像素仍读取各自实际事件。
    # 无法解析的事件独立查询，不能因为缺少元数据而漏掉 draw。
    keys,pipeline_metadata=pipeline_bindings(controller,rd,actions)
    graphics_keys=keys['graphics'];examples=pipeline_metadata['graphics']
    graphics_names={key:value['readonly'] for key,value in examples.items()}
    report['graphics_pipeline_audit']=dict(draws=len(graphics_keys),pipelines=len(examples),
        unknown_events=sum(isinstance(key,tuple) for key in graphics_keys.values()),method='actual Vulkan command-buffer pipeline bindings; reflection shared only within identical pipeline')
    for action in actions:
        if not action.flags&rd.ActionFlags.Dispatch:continue
        controller.SetFrameEvent(action.eventId,False);pipe=controller.GetPipelineState();ref=pipe.GetShaderReflection(rd.ShaderStage.Compute)
        if not ref:continue
        names={v.name for v in ref.readWriteResources}
        if 'atmosphereSceneColorOutput' in names:backgrounds.append(action)
        if is_surface_resolve_resources(names):surfaces.append(action)
        ds=bindings(pipe,rd.ShaderStage.Compute)
        if 'surfaceCoverage' in ds and 'surfaceReactive' in ds and 'reactive' in ds and 'composition' in ds:
            resource=ds['reactive'].resource
            assert resource in byte_writers,'Missing actual producer of FSR auto-reactive mask'
            mask_merges.append((action.eventId,byte_writers[resource],ds))
        for used in pipe.GetReadWriteResources(rd.ShaderStage.Compute):
            texture=textures.get(used.descriptor.resource)
            if texture and texture.format.compCount==1 and texture.format.compByteWidth==1:
                byte_writers[used.descriptor.resource]=action.eventId
    assert len(backgrounds)==1,'Expected one actual background owner'
    controller.SetFrameEvent(backgrounds[0].eventId,True);pipe=controller.GetPipelineState();stage=rd.ShaderStage.Compute;ref=pipe.GetShaderReflection(stage);ds=bindings(pipe,stage)
    report.update(background_event=backgrounds[0].eventId,background_module_sha256=sha(bytes(ref.rawBytes)),surface_dispatches=len(surfaces))
    report['raw_opaque']=hdr(ds['rawOpaqueSceneColor'].resource,'RawOpaque')
    scene_color=ds['atmosphereSceneColorOutput'].resource
    report['background']=hdr(scene_color,'Background')
    cameras=[]
    for index,block in enumerate(ref.constantBlocks):
        fields={v.name:v for v in block.variables}
        if 'FrameParams' not in fields:continue
        desc=pipe.GetConstantBlock(stage,index,0).descriptor;data=bytes(controller.GetBufferData(desc.resource,desc.byteOffset,block.byteSize))
        frame=struct.unpack_from('<4f',data,fields['FrameParams'].byteOffset)
        assert all(math.isfinite(v) for v in frame) and frame[1]==0.0,'Render-only baseline did not retain zero simulation time'
        cameras.append(dict(block=block.name,sha256=sha(data),bytes=len(data),frame_params=frame,raw=data.hex()))
    assert len(cameras)==1,'Missing real camera input'
    report['camera']=cameras[0]
    if os.environ.get('TRANSPARENCY_AUDIT_UPSTREAM')=='1':report['deferred_inputs']=deferred_inputs(ds['rawOpaqueSceneColor'].resource)
    display=None
    for action in reversed(actions):
        if not action.flags&rd.ActionFlags.Drawcall:continue
        names=graphics_names[graphics_keys[action.eventId]]
        if 'colorInput' not in names or 'bloomResult' not in names:continue
        controller.SetFrameEvent(action.eventId,False);pipe=controller.GetPipelineState();ds=bindings(pipe,rd.ShaderStage.Fragment)
        if 'colorInput' not in ds or 'bloomResult' not in ds:continue
        controller.SetFrameEvent(action.eventId,True);display=action
        report['final_hdr']=hdr(ds['colorInput'].resource,'FinalHdr')
        report['pre_upscale_hdr']=hdr(scene_color,'PreUpscaleHdr')
        report['display_event']=action.eventId
        report['display_targets']=[str(v.resource) for v in pipe.GetOutputTargets()]
        break
    assert display is not None,'Missing actual display Postprocess'
    hair={}
    for action in actions:
        if not action.flags&rd.ActionFlags.Drawcall:continue
        names=graphics_names[graphics_keys[action.eventId]]
        if 'hairAlpha' not in names and not('hairAlbedo' in names and 'hairRoughness' in names):continue
        controller.SetFrameEvent(action.eventId,False);pipe=controller.GetPipelineState();resources=bindings(pipe,rd.ShaderStage.Fragment)
        if 'hairAlbedo' in resources and 'hairRoughness' in resources:
            targets=pipe.GetOutputTargets()
            if targets:hair['HairAccumulation']=targets[0].resource
        if 'hairAlpha' in resources and 'hairAlbedo' not in resources:
            for target in pipe.GetOutputTargets():
                texture=textures.get(target.resource)
                if texture and texture.format.compCount==1 and texture.format.compByteWidth==4 and texture.format.compType==rd.CompType.Float:
                    hair['HairOpticalDepth']=target.resource
                    depth=pipe.GetDepthTarget().resource
                    if depth in textures:hair['HairEarlyDepth']=depth
    controller.SetFrameEvent(display.eventId,True)
    report['hair_frontend']={name:frontend(resource,name) for name,resource in hair.items()}
    report['fsr_mask_merges']=[]
    for event,producer,ds in mask_merges:
        controller.SetFrameEvent(producer,True)
        before=bytes(controller.GetTextureData(ds['reactive'].resource,rd.Subresource()))
        controller.SetFrameEvent(event,True)
        after=bytes(controller.GetTextureData(ds['reactive'].resource,rd.Subresource()))
        composition=bytes(controller.GetTextureData(ds['composition'].resource,rd.Subresource()))
        reactive=bytes(controller.GetTextureData(ds['surfaceReactive'].resource,rd.Subresource()))
        coverage=bytes(controller.GetTextureData(ds['surfaceCoverage'].resource,rd.Subresource()))
        assert len(before)==len(after)==len(composition) and len(reactive)==len(coverage)==2*len(before)
        unchanged=reactive_kept=composition_kept=0
        for pixel,value in enumerate(before):
            if reactive[2*pixel:2*pixel+2]==b'\0\0' and coverage[2*pixel:2*pixel+2]==b'\0\0':
                unchanged+=1;reactive_kept+=after[pixel]==value;composition_kept+=composition[pixel]==value
        item=dict(event=event,producer_event=producer,untouched_pixels=unchanged,reactive_preserved_pixels=reactive_kept,
            composition_preserved_pixels=composition_kept,producer_nonzero_pixels=sum(v!=0 for v in before),
            producer_sha256=sha(before),merged_sha256=sha(after))
        report['fsr_mask_merges'].append(item)
        assert unchanged>0 and unchanged==reactive_kept==composition_kept,'FSR merge changed pixels outside transparent coverage'
    present=max((a for a in actions if a.flags&rd.ActionFlags.Present),key=lambda a:a.eventId)
    controller.SetFrameEvent(present.eventId,True);resource=present.copyDestination;assert resource in textures
    texture=textures[resource];pixels=bytes(controller.GetTextureData(resource,rd.Subresource()))
    assert texture.format.compByteWidth==1 and texture.format.compCount==4
    nonzero=sum(bool(pixels[i]|pixels[i+1]|pixels[i+2]) for i in range(0,len(pixels),4))
    assert nonzero>0,'Black actual Present'
    saved=rd.TextureSave();saved.resourceId=resource;saved.mip=0;saved.slice.sliceIndex=0;saved.destType=rd.FileType.PNG
    assert controller.SaveTexture(saved,str(out/'ActualPresent.png'))
    report['present']=dict(event=present.eventId,resource=str(resource),width=texture.width,height=texture.height,sha256=sha(pixels),nonzero_rgb_pixels=nonzero,
        directly_written_by_display=str(resource) in report['display_targets'])
    # The pipeline above is from Display; Runtime may compose its scene texture
    # with UI into the swapchain in a later draw, or copy/blit it explicitly.
    controller.SetFrameEvent(display.eventId,False)
    reachable=set(v.resource for v in controller.GetPipelineState().GetOutputTargets() if v.resource in textures)
    links=[]
    # Runtime 常以实际 copy/blit 直接呈现 Display；这些资源边已在
    # ActionDescription 中，无需为后续上万条 UI draw 逐次重放。
    for action in actions:
        if action.eventId<=display.eventId or action.eventId>=present.eventId:continue
        if action.copySource in reachable and action.copyDestination in textures:
            links.append(dict(event=action.eventId,kind='copy_or_blit',reads=[str(action.copySource)],writes=[str(action.copyDestination)]))
            reachable.add(action.copyDestination)
    if resource not in reachable:
      for action in actions:
        if action.eventId<=display.eventId or action.eventId>=present.eventId:continue
        if action.flags&rd.ActionFlags.Drawcall:
            if all(target in reachable for target in action.outputs if target in textures):continue
            controller.SetFrameEvent(action.eventId,False);next_pipe=controller.GetPipelineState()
            reads={v.resource for v in bindings(next_pipe,rd.ShaderStage.Fragment).values()}
            targets={v.resource for v in next_pipe.GetOutputTargets() if v.resource in textures}
            if reads&reachable:
                links.append(dict(event=action.eventId,kind='sampled_draw',reads=[str(v) for v in reads&reachable],writes=[str(v) for v in targets]))
                reachable|=targets
        elif action.copySource in reachable and action.copyDestination in textures:
            links.append(dict(event=action.eventId,kind='copy_or_blit',reads=[str(action.copySource)],writes=[str(action.copyDestination)]))
            reachable.add(action.copyDestination)
    report['present']['display_to_present_links']=links
    report['present']['display_chain_verified']=resource in reachable
    assert report['present']['display_chain_verified'],'No actual display-to-Present resource chain'
    report.update(passed=True);code=0
except BaseException:report['error']=traceback.format_exc()
finally:
    if controller:controller.Shutdown()
    if capture:capture.Shutdown()
    (out/'runtime-frame.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
os._exit(code)
