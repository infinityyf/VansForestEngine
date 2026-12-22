"""当前完整查询的只读审计；驻留记录与跨窗口节点共用独立传输核对。"""
import hashlib,json,math,os,re,struct,subprocess
from pathlib import Path
from TransparencySuffixCache import TransparencySuffixCache, SUFFIX_ENTRY_WORDS, SUFFIX_ENTRY_BYTES, SUFFIX_PARAMETER_WORDS
from CaptureOutput import attachment_events, surface_transmission, resolve_state_words
EMPTY=0xffffffff

def floats(words):
    return struct.unpack('<'+'f'*len(words),struct.pack('<'+'I'*len(words),*words))

def surface_fingerprint(pixel,record,data,frame):
    value=struct.pack('<I10I',pixel,*(record[:3]+record[4:11]))
    kind=record[2]&65535
    if record[2]&0x04000000:value+=data[(frame[15]+record[3]*16)*4:(frame[15]+(record[3]+1)*16)*4]
    elif kind==4:value+=struct.pack('<I',record[3])
    return value

def finish_material_hash(count,total):
    return hashlib.sha256(struct.pack('<Q',count)+total.to_bytes(32,'little')).hexdigest()

def zero_local_hair_radiance(source):
    # 修改局部 Hair 的唯一求值定义，同时覆盖驻留重建和窗口 BUILD；不改相机均值。
    match=re.search(r'TransparencyTransport\s+TransparencyEvaluateHairInLocalSpace\s*\([^)]*\)\s*\{',source)
    assert match,'Missing current local Hair definition'
    start=match.end();end=start;depth=1
    while depth:
        assert end<len(source),'Unclosed local Hair definition'
        if source[end]=='{':depth+=1
        elif source[end]=='}':depth-=1
        end+=1
    body,n=re.subn(r'\breturn\s+surface\s*;', 'surface.radiance=vec3(0.0);return surface;',source[start:end-1])
    assert n==1,'Local Hair return changed; update the diagnostic explicitly'
    return source[:start]+body+source[end-1:]

def is_surface_resolve_resources(names):
    # Rain 背景复用同一 storage image 名称；表面消费者还必须实际读取完整记录和 key。
    names=set(names)
    return 'transparencySceneColor' in names and any('surfacerecords' in n.lower() for n in names) and any('frontkeys' in n.lower() for n in names)



def compose_camera_surface(source, transmission, flags, air_source, air_transmission, rain_prefix):
    # Independent CPU composition: Rain is the outer camera-domain prefix.
    rain_source, rain_t = rain_prefix[:3], rain_prefix[3]
    prefix_source = tuple(r+rain_t*a for r,a in zip(rain_source, air_source))
    prefix_t = tuple(rain_t*a for a in air_transmission)
    camera = tuple(p*c+(1-t)*(r if flags & 0x02000000 else s)
                   for p,c,t,r,s in zip(prefix_t,source,transmission,rain_source,prefix_source))
    return camera, prefix_source, prefix_t


def verify_suffix_samples(operators,observed,background):
    checks=invalid=0;maximum_error=0.0
    for pixel in operators:
        row=operators[pixel];sources=[]
        assert len(row)==len(observed[pixel]),'Incomplete suffix diagnostic coverage'
        for (C,T,flags,D),(_,S,P) in zip(row,observed[pixel]):
            camera=tuple(p*c+(1-t)*(d if flags&0x02000000 else s) for p,c,t,s,d in zip(P,C,T,S,D));sources.append((camera,T))
        for layer,(bits,S,P) in enumerate(observed[pixel]):
            if min(P)<=1e-6:assert bits==(EMPTY,)*3;invalid+=1;continue
            total=[0.0]*3;trans=[1.0]*3;scale=1.0
            for C,T in sources[layer:]:
                total=[a+t*c for a,t,c in zip(total,trans,C)];trans=[a*b for a,b in zip(trans,T)];scale=max(scale,*map(abs,total),*map(abs,C))
            expected=[a+t*b for a,t,b in zip(total,trans,background(pixel))]
            actual=floats(bits);error=max(abs(a*t+s-e) for a,t,s,e in zip(actual,P,S,expected));maximum_error=max(maximum_error,error)
            tolerance=2e-6+(12*len(row)+12)*2**-23*max(scale,*map(abs,expected),*map(abs,S))
            assert error<=tolerance,('Complete suffix oracle',pixel,layer,error,tolerance);checks+=1
    return checks,invalid,maximum_error


def audit_queries(controller,rd,output,root,targets,replacements,temporaries):
    def flatten(actions):return [v for a in actions for v in [a]+flatten(a.children)]
    def bound(stage=rd.ShaderStage.Compute):
        pipe=controller.GetPipelineState();reflection=pipe.GetShaderReflection(stage)
        items={}
        if reflection is None:return pipe,items
        for definitions,used in [(reflection.readOnlyResources,pipe.GetReadOnlyResources(stage)),(reflection.readWriteResources,pipe.GetReadWriteResources(stage))]:
            for item in used:
                if item.access.index<len(definitions):items[definitions[item.access.index].name]=item.descriptor
        return pipe,items
    events=[];capture_draws=[];record_dispatches=[];background_events=[];draw_discovery=[]
    actions=flatten(controller.GetRootActions())
    for a in actions:
        if a.flags&rd.ActionFlags.Dispatch:
            controller.SetFrameEvent(a.eventId,True);pipe,items=bound()
            if 'atmosphereSceneColorOutput' in items:background_events.append((a.eventId,items['rawOpaqueSceneColor'].resource))
            records=[v.resource for k,v in items.items() if 'surfacerecords' in k.lower()]
            if records:record_dispatches.append((a.eventId,records[0]))
            if not is_surface_resolve_resources(items):continue
            push=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))
            if push[4] in (1,2):events.append((a.eventId,push,pipe.GetShader(rd.ShaderStage.Compute)))
        elif a.flags&rd.ActionFlags.Drawcall:
            controller.SetFrameEvent(a.eventId,True);_,items=bound(rd.ShaderStage.Fragment)
            records=[v.resource for k,v in items.items() if 'surfacerecords' in k.lower()]
            metadata=[v.resource for k,v in items.items() if 'metadata' in k.lower()]
            if not records or not metadata:continue
            frame=struct.unpack('<24I',bytes(controller.GetBufferData(metadata[0],0,96)))
            if frame[9]!=4:continue
            opaque=[v.resource for k,v in items.items() if k.lower()=='opaquescenecolor']
            draw_discovery.append(dict(event=a.eventId,resources=sorted(items),shader=str(controller.GetPipelineState().GetShader(rd.ShaderStage.Fragment))))
            if any('raintransport' in name.lower() for name in items):continue
            capture_draws.append((a.eventId,records[0],opaque[0] if opaque else None))
    if not events:return None
    if all(e[1][5]==0 for e in events):
        return audit_stored_queries(controller,rd,output,root,targets,replacements,temporaries,events,actions,background_events,capture_draws)
    assert len(events)==2 and [e[1][4] for e in events]==[1,2],events
    assert not any(a.flags&rd.ActionFlags.Drawcall and events[0][0]<a.eventId<events[1][0] for a in flatten(controller.GetRootActions())), 'Resident query recaptured geometry'
    assert all(e[1][5]==1 and e[1][6]>0 and e[1][7]==0 for e in events)
    assert events[0][1][:4]==events[1][1][:4] and events[0][1][6]==events[1][1][6]
    def find(items,text):return next(v for k,v in items.items() if text.lower() in k.lower())
    def half(word):return struct.unpack('<2e',struct.pack('<I',word))
    def image(resource):return bytes(controller.GetTextureData(resource,rd.Subresource()))
    def cache_for(frame,metadata):return TransparencySuffixCache(frame,lambda o,n:bytes(controller.GetBufferData(metadata,o,n)))
    def background_at(cache,pixel):return cache.background_sample(pixel)
    def capture_state(event):
        controller.SetFrameEvent(event,True);pipe,items=bound();metadata=find(items,'Metadata').resource
        data=bytes(controller.GetBufferData(metadata,0,0));words=struct.unpack('<'+'I'*(len(data)//4),data)
        frame=struct.unpack_from('<24I',data);assert frame[12]==0 and frame[13:15]==(0,1)
        stats=words[frame[7]:frame[7]+8];assert stats[1]==stats[2]==stats[6]==stats[7]==0 and stats[4]==stats[5],stats
        front=frame[5];record_bytes=bytes(controller.GetBufferData(find(items,'SurfaceRecords').resource,0,(front+stats[5])*48))
        keys=bytes(controller.GetBufferData(find(items,'FrontKeys').resource,0,front*8));active_pixels=front//3
        def records_for(pixel,with_slots=False):
            x,y=pixel%frame[0],pixel//frame[0];page=words[24+(y//16)*frame[2]+x//16]
            if page==EMPTY:return ([],[]) if with_slots else []
            assert page<frame[4];dense=page*256+(y%16)*16+x%16;slots=[]
            for rank in range(3):
                key=struct.unpack_from('<2I',keys,(dense*3+rank)*8)
                if key[0]==EMPTY:break
                slots.append(dense*3+rank)
            n=words[frame[11]+dense];offset=words[frame[11]+active_pixels+dense]
            assert words[frame[11]+active_pixels*2+dense]==n
            slots.extend(range(front+offset,front+offset+n))
            values=[struct.unpack_from('<12I',record_bytes,slot*48) for slot in slots]
            assert [v[:2] for v in values]==sorted(set(v[:2] for v in values))
            return (values,slots) if with_slots else values
        digest=hashlib.sha256();counts={};sizes=[];maximum=0;maximum_pixel=0;glass_tokens=set();material_sum=0
        for pixel in range(frame[0]*frame[1]):
            records=records_for(pixel);sizes.append(len(records))
            if len(records)>maximum:maximum,maximum_pixel=len(records),pixel
            for record in records:
                kind=record[2]&65535;counts[kind]=counts.get(kind,0)+1
                fingerprint=surface_fingerprint(pixel,record,data,frame);digest.update(fingerprint)
                material_sum=(material_sum+int.from_bytes(hashlib.sha256(fingerprint).digest(),'little'))%2**256
                if record[2]&0x04000000:
                    glass_tokens.add(record[1])
        assert sum(sizes)==stats[3]
        return dict(frame=frame,metadata=metadata,data=data,words=words,records_for=records_for,hash=digest.hexdigest(),material_hash=finish_material_hash(sum(sizes),material_sum),sizes=sizes,maximum=maximum,maximum_pixel=maximum_pixel,kinds=counts,items=items,glass_tokens=glass_tokens)
    assert background_events and capture_draws,'Missing raw capture or real media-background consumer'
    record_id=capture_draws[-1][1]
    assert all(r==record_id for _,r,_ in capture_draws)
    last_capture=capture_draws[-1][0]
    publication=min(event for event,resource in record_dispatches if resource==record_id and event>last_capture)
    (output/'resident-source-discovery.json').write_text(json.dumps(dict(fragment_candidates=draw_discovery,selected_draws=[v[0] for v in capture_draws],publication=publication,background_events=[v[0] for v in background_events],resolve_events=[v[0] for v in events]),indent=2)+'\n',encoding='utf-8')
    assert background_events[0][0]<capture_draws[0][0]<=last_capture<publication<events[0][0], 'Expected public background, raw capture, publication, then late surface resolve'
    published=capture_state(publication)
    opaque_id=next(resource for _,_,resource in capture_draws if resource is not None)
    textures={v.resourceId:v for v in controller.GetTextures()}
    published_mips=[bytes(controller.GetTextureData(opaque_id,rd.Subresource(mip,0,0))) for mip in range(textures[opaque_id].mips)]
    controller.SetFrameEvent(background_events[0][0],True)
    assert image(background_events[0][1])==published_mips[0], 'Raw capture used a different background from the original opaque owner'
    before=capture_state(events[0][0]);color=find(before['items'],'SceneColor').resource
    B=image(color);snapshot0=cache_for(before['frame'],before['metadata'])
    assert published['hash']==before['hash'],'Late Hair/Rain preparation changed the frozen raw material records'
    assert all(bytes(controller.GetTextureData(opaque_id,rd.Subresource(mip,0,0)))==data for mip,data in enumerate(published_mips))
    raw_source_hash=published['hash'];del published

    state=capture_state(events[1][0]);final_output=attachment_events(controller,rd,actions)[-1];controller.SetFrameEvent(final_output,True);native=image(color);snapshot=cache_for(state['frame'],state['metadata'])
    expected_path=os.environ.get('TRANSPARENCY_EXPECTED_GLASS_TOKENS')
    expected_groups=json.loads(Path(expected_path).read_text(encoding='utf-8-sig')) if expected_path else {}
    for name,tokens in expected_groups.items():
        assert tokens and set(tokens).issubset(state['glass_tokens']), 'Missing retained Glass tokens for '+name
    assert before['hash']==state['hash'] and snapshot0.digest==snapshot.digest
    buffers={b.resourceId:b for b in controller.GetBuffers()}
    physical=[state['metadata'],find(state['items'],'FrontKeys').resource,find(state['items'],'SurfaceRecords').resource]
    assert len(set(physical))==3
    logical_bytes=sum(buffers[p].length for p in physical)
    all_slot_bytes=logical_bytes*int(os.environ.get('TRANSPARENCY_FRAME_SLOTS','1'))
    assert all_slot_bytes<=int(os.environ['TRANSPARENCY_CAPTURE_BUDGET_MIB'])*1024**2
    width,height=state['frame'][:2];covered=0
    for pixel,count in enumerate(state['sizes']):
        if not count:continue
        saved=background_at(snapshot,pixel);assert saved is not None
        assert struct.pack('<3f',*saved)==struct.pack('<3f',*struct.unpack_from('<4e',B,pixel*8)[:3]);covered+=1
    del before
    samples=[p for p,n in enumerate(state['sizes']) if n and ((p%width)%13==0 and (p//width)%13==0 or p==state['maximum_pixel'])]
    records={p:state['records_for'](p) for p in samples};sample_max=max(map(len,records.values()))
    operators={}
    rain_offset=((state['frame'][16]+state['frame'][17]*SUFFIX_ENTRY_WORDS+63)//64)*64
    rain=state['words'][rain_offset:rain_offset+16];assert rain[0] in (0,1)
    for pixel,values in records.items():
        row=[];_,slots=state['records_for'](pixel,True)
        for r,slot in zip(values,slots):
            C=(*half(r[4]),half(r[5])[0]);T=surface_transmission(r);kind=r[2]&65535
            if kind==4:T=(math.exp(-floats((r[3],))[0]),)*3
            elif r[2]&0x04000000:
                fallback=floats(state['words'][state['frame'][15]+r[3]*16+8:state['frame'][15]+r[3]*16+11])
                C=tuple(a+b*c for a,b,c in zip(C,T,fallback));T=(1-half(r[5])[1],)*3
            D=floats(state['words'][rain[8]+slot*rain[9]:rain[8]+slot*rain[9]+3]) if rain[0] else (0.0,)*3
            row.append((C,T,r[2],D))
        operators[pixel]=row
    compiler=r'C:/VulkanSDK/1.4.321.1/Bin/glslangValidator.exe';source=root/'EngineAssets/Shaders/Transparency/TransparencySurfaceResolve.comp'
    prepared=subprocess.run([compiler,'-E','-I'+str(root/'EngineAssets/Shaders'),str(source)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,universal_newlines=True)
    assert prepared.returncode==0,prepared.stderr
    original=prepared.stdout;shader=events[-1][2];event=final_output
    def build(text,name):
        path=output/(name+'.comp');module=output/(name+'.spv')
        if path not in temporaries:temporaries.extend((path,module))
        path.write_text(text,encoding='utf-8')
        proc=subprocess.run([compiler,'-V','--target-env','vulkan1.2','-Os','-I'+str(source.parent),'-I'+str(root/'EngineAssets/Shaders'),str(path),'-o',str(module)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,universal_newlines=True)
        assert proc.returncode==0,proc.stdout+proc.stderr
        target,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,module.read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
        assert target!=rd.ResourceId.Null(),messages
        targets.append(target);return target
    def apply(target,replay_event=None):
        controller.ReplaceResource(shader,target);replacements.add(shader);controller.SetFrameEvent(event if replay_event is None else replay_event,True)
    def restore(target):
        controller.RemoveReplacement(shader);replacements.discard(shader);controller.FreeTargetResource(target);targets.remove(target)
    renamed,n=re.subn(r'void\s+main\s*\(\s*\)', 'void ResidentProductionMain()',source.read_text(encoding='utf-8-sig'));assert n==1
    diagnostic="""
void main()
{
    if(resolveRegion.phase!=VANS_TRANSPARENCY_RESOLVE_QUERY_SUFFIX){ResidentProductionMain();return;}
    if(gl_GlobalInvocationID.x>=resolveRegion.width || gl_GlobalInvocationID.y>=resolveRegion.height)return;
    uvec2 pixel=gl_GlobalInvocationID.xy+uvec2(resolveRegion.x,resolveRegion.y);
    if(!((pixel.x%13u==0u && pixel.y%13u==0u) || (pixel.x==EXTRA_Xu && pixel.y==EXTRA_Yu)))return;
    TransparencyRetainedRange range=TransparencyGetRetainedRange(pixel);
    if(range.status!=TRANSPARENCY_RANGE_COMPLETE)return;
    for(uint outputLayer=0u;outputLayer<INSPECTION_COUNTu;++outputLayer)
    {
    uint layer=INSPECTION_FIRSTu+outputLayer;
    if(layer>=range.frontCount+range.protectedCount)break;
    vec2 uv=(vec2(pixel)+0.5)/vec2(transparencyFrame.width,transparencyFrame.height);
    VansTransparencySurfaceRecordGPU record=TransparencyReadRetainedSurface(range,layer);TransparencyTransport media,rain;
        TransparencyTransport prefix=TransparencyRetainedCameraPrefix(record,TransparencyRetainedSlot(range,layer),uv,VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX,media,rain);
    vec3 local;bool valid=TransparencyReadResidentSuffix(range,pixel,uv,layer,local);
    uint dense=TransparencyDensePixel(pixel,transparencyFrame);
    uint offset=resolveRegion.resolveStateOffsetWords+dense*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS+outputLayer*9u;
    uvec3 C=valid?floatBitsToUint(local):uvec3(VANS_TRANSPARENCY_EMPTY_KEY),S=floatBitsToUint(prefix.radiance),T=floatBitsToUint(prefix.transmittance);
    for(uint c=0u;c<3u;++c){transparencyMetadata[offset+c]=C[c];transparencyMetadata[offset+3u+c]=S[c];transparencyMetadata[offset+6u+c]=T[c];}
    }
}
"""
    observed={p:[] for p in samples}
    # 仅在回放的 QUERY 事件停止点借用 ResolveState，按可用字数分批；
    # 不运行后续消费者，不占用 suffix 背景，也不依赖生产缓存的物理容量。
    stride=resolve_state_words(root)
    batch_capacity=stride//9
    dense_pixels={p:state['words'][24+(p//width//16)*state['frame'][2]+(p%width)//16]*256+((p//width)%16)*16+p%width%16 for p in samples}
    for first_layer in range(0,sample_max,batch_capacity):
        batch_count=min(batch_capacity,sample_max-first_layer)
        tail=diagnostic.replace('EXTRA_X',str(state['maximum_pixel']%width)).replace('EXTRA_Y',str(state['maximum_pixel']//width)).replace('INSPECTION_FIRST',str(first_layer)).replace('INSPECTION_COUNT',str(batch_count))
        target=build(renamed+tail,'resident-diagnostic');apply(target,events[-1][0])
        inspected=bytes(controller.GetBufferData(state['metadata'],events[-1][1][6]*4,(state['frame'][5]//3)*stride*4))
        for pixel in samples:
            for local_index in range(max(0,min(batch_count,len(records[pixel])-first_layer))):
                offset=(dense_pixels[pixel]*stride+local_index*9)*4;words=struct.unpack_from('<9I',inspected,offset)
                observed[pixel].append((words[:3],floats(words[3:6]),floats(words[6:9])))
        restore(target)
    controller.SetFrameEvent(event,True);assert image(color)==native and cache_for(state['frame'],state['metadata']).digest==snapshot.digest
    checks,invalid,maximum_error=verify_suffix_samples(operators,observed,lambda p:background_at(snapshot,p))
    def difference(actual):
        return dict(changed_hdr_pixels=sum(actual[i:i+8]!=native[i:i+8] for i in range(0,len(native),8)),maximum_hdr_rgb_difference=max(abs(a[c]-b[c]) for a,b in zip(struct.iter_unpack('<4e',actual),struct.iter_unpack('<4e',native)) for c in range(3)),hdr_sha256=hashlib.sha256(actual).hexdigest())
    begin=re.search(r'bool\s+TransparencyRadianceQueryCandidate\s*\(',original).start();end=re.search(r'vec3\s+TransparencyFilterRadianceQuery\s*\(',original).start()
    def clamp_candidates(limit):
        body,n=re.subn(r'layer\s*<\s*count','layer < min(count,'+str(limit)+'u)',original[begin:end]);assert n==1
        return original[:begin]+body+original[end:]
    controls={};images={}
    for name,text in [('current_native',original),('front_three_only',clamp_candidates(3)),('front_32_only',clamp_candidates(32))]:
        target=build(text,name);apply(target);actual=image(color);controls[name]=difference(actual);images[name]=actual;restore(target)
    assert images['current_native']==native
    zero_hair=None
    if state['kinds'].get(4):
        target=build(zero_local_hair_radiance(original),'zero-local-hair');apply(target);zero_hair=difference(image(color));assert zero_hair['changed_hdr_pixels']>0;restore(target)
    controller.SetFrameEvent(event,True);assert image(color)==native and cache_for(state['frame'],state['metadata']).digest==snapshot.digest
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_BEYOND_32')=='1':assert controls['front_32_only']['changed_hdr_pixels']>0
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_FRONT_THREE_EQUIVALENCE')=='1':assert controls['front_three_only']['changed_hdr_pixels']==0
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_DEEP_SUFFIX')=='1':assert controls['front_three_only']['changed_hdr_pixels']>0
    return dict(passed=True,status='audited',query_source='complete_resident_records',query_position_limit=None,capture_traversals=1,capture_and_prefix_reused=True,rain_enabled=bool(rain[0]),width=width,height=height,windows_per_traversal=1,
        logical_bytes_per_slot=logical_bytes,logical_bytes_all_slots=all_slot_bytes,suffix_entry_capacity=snapshot.entry_capacity,background_entries_per_pixel=1,maximum_pixel_records=state['maximum'],records_per_traversal=sum(state['sizes']),retained_kind_counts=state['kinds'],
        frozen_records_identical_between_traversals=True,suffix_immutable_across_query_windows=True,background_snapshot_pixels=covered,snapshot_fp32_and_background_exact=True,
        native_final_hdr_sha256=hashlib.sha256(native).hexdigest(),final_hdr_sha256=hashlib.sha256(native).hexdigest(),background_hdr_sha256=hashlib.sha256(B).hexdigest(),
        suffix_storage_sha256=snapshot.digest,sampled_pixels=len(samples),sampled_layers=sample_max,suffix_checks=checks,diagnostic_dispatches=(sample_max+batch_capacity-1)//batch_capacity,layers_per_diagnostic=batch_capacity,invalid_prefix_entries=invalid,maximum_suffix_reprojected_error=maximum_error,
        deep_candidate_controls=controls,zero_local_hair_control=zero_hair,compile_control_hdr_exact=True,restored_hdr_exact=True,
        raw_publication_event=publication,last_raw_capture_draw=last_capture,media_background_event=background_events[0][0],raw_capture_after_media_background=True,raw_material_records_unchanged_until_resolve=True,raw_record_sha256=raw_source_hash,raw_background_mips_unchanged=len(published_mips),raw_background_same_as_opaque_owner=True,
        expected_glass_token_groups=expected_groups,observed_glass_tokens=sorted(state['glass_tokens']),
        raw_record_multiset_sha256=state['material_hash'],
        scope='All native retained identities and frozen material inputs; all produced background snapshots; independent composition of all layers at deterministic sample pixels under actual native prefixes. All retained positions are queried while one complete non-peeling capture is resident; Water owns its earlier rendering stages independently.')


def audit_stored_queries(controller,rd,output,root,targets,replacements,temporaries,events,actions,background_events,capture_draws):
    builds=[v for v in events if v[1][4]==1];queries=[v for v in events if v[1][4]==2]
    assert builds and queries and [v[1][4] for v in events]==sorted(v[1][4] for v in events)
    assert len({v[2] for v in events})==1 and len(builds)==len(queries)
    assert [v[1][:4] for v in builds]==[v[1][:4] for v in queries]
    def bindings():
        pipe=controller.GetPipelineState();reflection=pipe.GetShaderReflection(rd.ShaderStage.Compute);items={}
        for definitions,used in [(reflection.readOnlyResources,pipe.GetReadOnlyResources(rd.ShaderStage.Compute)),(reflection.readWriteResources,pipe.GetReadWriteResources(rd.ShaderStage.Compute))]:
            for item in used:
                if item.access.index<len(definitions):items[definitions[item.access.index].name]=item.descriptor.resource
        return items
    def image(resource):return bytes(controller.GetTextureData(resource,rd.Subresource()))
    def halves(word):return struct.unpack('<2e',struct.pack('<I',word))
    def progress(phase,**values):
        (output/'query-progress.json').write_text(json.dumps(dict(phase=phase,**values),indent=2)+'\n',encoding='utf-8')
    controller.SetFrameEvent(builds[-1][0],True);items=bindings()
    find=lambda token:next(v for k,v in items.items() if token.lower() in k.lower())
    metadata=find('Metadata');color=find('SceneColor')
    frame=struct.unpack('<24I',bytes(controller.GetBufferData(metadata,0,96)))
    snapshot=TransparencySuffixCache(frame,lambda o,n:bytes(controller.GetBufferData(metadata,o,n)))
    assert not snapshot.is_resident_background
    width,height=frame[:2];background=image(color)
    final_event=attachment_events(controller,rd,actions)[-1]
    controller.SetFrameEvent(final_event,True);native=image(color)
    assert len(native)==width*height*8 and all(math.isfinite(v) for row in struct.iter_unpack('<4e',native) for v in row)
    expected={p:{row[:2] for row in snapshot.entries(p)} for p in range(width*height) if snapshot.count(p)}
    sizes={p:len(v) for p,v in expected.items()};maximum=max(sizes.values()) if sizes else 0
    maximum_pixel=min(p for p,n in sizes.items() if n==maximum) if sizes else 0
    samples=[p for p in sizes if ((p%width)%13==0 and (p//width)%13==0) or p==maximum_pixel]
    operators={p:{} for p in samples};prefixes={p:{} for p in samples}
    buffers={b.resourceId:b for b in controller.GetBuffers()}
    physical=[metadata,find('FrontKeys'),find('SurfaceRecords')]
    assert len(set(physical))==3
    logical=sum(buffers[v].length for v in physical);all_slots=logical*int(os.environ.get('TRANSPARENCY_FRAME_SLOTS','1'))
    assert all_slots<=int(os.environ['TRANSPARENCY_CAPTURE_BUDGET_MIB'])*1024**2
    textures={t.resourceId:t for t in controller.GetTextures()}
    opaque=next((v[2] for v in capture_draws if v[2] is not None),None)
    assert opaque is not None and background_events
    controller.SetFrameEvent(builds[0][0],True)
    opaque_mips=[bytes(controller.GetTextureData(opaque,rd.Subresource(mip,0,0))) for mip in range(textures[opaque].mips)]
    assert image(color)==background
    controller.SetFrameEvent(background_events[0][0],True)
    assert image(background_events[0][1])==opaque_mips[0],'Capture used a different raw-opaque background from its public owner'
    rows=[];raw_hashes={};total={1:0,2:0};material_sums={1:0,2:0};kinds={};glass_tokens=set();rain_enabled=None;previous_writes={}
    for index,(event,push,_) in enumerate(events):
        controller.SetFrameEvent(event,True);current=bindings()
        assert all(current[k]==v for k,v in items.items()),'Query bindings changed between capture traversals'
        raw=bytes(controller.GetBufferData(metadata,0,0));words=struct.unpack('<'+'I'*(len(raw)//4),raw);f=words[:24]
        assert f[9]==4 and f[0:3]==frame[0:3] and f[15:20]==frame[15:20]
        stats=words[f[7]:f[7]+8]
        assert stats[1]==stats[2]==stats[6]==stats[7]==0 and stats[4]==stats[5],stats
        if f[20]:assert words[-1]==0,'A real media prefix query failed'
        if push[4]==1:assert image(color)==background,'BUILD changed the public scene background'
        if push[4]==2:
            current_cache=TransparencySuffixCache(f,lambda o,n:raw[o:o+n])
            assert current_cache.digest==snapshot.digest,'QUERY changed the complete logical suffix'
        front=f[5];active=front//3
        keys=bytes(controller.GetBufferData(physical[1],0,front*8))
        records=bytes(controller.GetBufferData(physical[2],0,(front+stats[5])*48))
        rain_offset=((f[16]+f[17]*SUFFIX_ENTRY_WORDS+63)//64)*64
        rain=words[rain_offset:rain_offset+16];assert len(rain)==16 and rain[0] in (0,1)
        if rain_enabled is None:rain_enabled=bool(rain[0])
        assert rain_enabled==bool(rain[0])
        digest=hashlib.sha256();observed=0;sample_rows={};local_max=0
        x,y,w,h=push[:4]
        for py in range(y,y+h):
            for px in range(x,x+w):
                pixel=py*width+px;page=words[24+(py//16)*f[2]+px//16]
                if page==EMPTY:continue
                assert page<f[4];dense=page*256+(py%16)*16+px%16;slots=[]
                for rank in range(3):
                    key=struct.unpack_from('<2I',keys,(dense*3+rank)*8)
                    if key[0]==EMPTY:break
                    actual=(0x3f800000-key[0],0xfffffffe-key[1]) if f[12] else key
                    assert struct.unpack_from('<2I',records,(dense*3+rank)*48)==actual
                    slots.append(dense*3+rank)
                count=words[f[11]+dense];offset=words[f[11]+active+dense]
                assert count<=f[6] and offset<=f[6]-count and words[f[11]+2*active+dense]==count
                slots.extend(range(front+offset,front+offset+count))
                values=[struct.unpack_from('<12I',records,slot*48) for slot in slots]
                assert len({v[:2] for v in values})==len(values)
                if pixel in operators and push[4]==1 and values:
                    sample_rows[pixel]=(dense,values);local_max=max(local_max,len(values))
                for record in sorted(values,key=lambda v:v[:2]):
                    kind=record[2]&65535;assert kind in (1,2,4)
                    observed+=1;fingerprint=surface_fingerprint(pixel,record,raw,f);digest.update(fingerprint)
                    material_sums[push[4]]=(material_sums[push[4]]+int.from_bytes(hashlib.sha256(fingerprint).digest(),'little'))%2**256
                    if record[2]&0x04000000:
                        assert record[3]<f[19];glass_tokens.add(record[1])
                    if push[4]==1:
                        assert pixel in expected and record[:2] in expected[pixel],'A native raw identity was duplicated or absent from the complete cache'
                        expected[pixel].remove(record[:2]);kinds[kind]=kinds.get(kind,0)+1
                if pixel in operators and push[4]==1:
                    for record,slot in zip(values,slots):
                        C=(*halves(record[4]),halves(record[5])[0]);T=surface_transmission(record)
                        kind=record[2]&65535
                        if kind==4:T=(math.exp(-floats((record[3],))[0]),)*3
                        elif record[2]&0x04000000:
                            fallback=floats(words[f[15]+record[3]*16+8:f[15]+record[3]*16+11])
                            C=tuple(a+b*c for a,b,c in zip(C,T,fallback));T=(1-halves(record[5])[1],)*3
                        D=floats(words[rain[8]+slot*rain[9]:rain[8]+slot*rain[9]+3]) if rain[0] else (0.0,)*3
                        operators[pixel][record[:2]]=(C,T,record[2],D)
        window=(push[4],tuple(push[:4]));prior=previous_writes.get(window,0) if f[12] and f[13] else 0
        assert observed==stats[3]-prior,(observed,stats,prior)
        previous_writes[window]=stats[3]
        identity=(tuple(push[:4]),f[13]);total[push[4]]+=observed
        if push[4]==1:
            assert identity not in raw_hashes;raw_hashes[identity]=digest.hexdigest()
            rows.append(dict(event=event,push=push,frame=f,samples=sample_rows,maximum=local_max))
        else:assert raw_hashes[identity]==digest.hexdigest(),'Frozen records/material payloads changed between BUILD and QUERY'
        progress('raw-records',events_read=index+1,event_count=len(events),records_per_phase=total)
    assert total[1]==total[2]==snapshot.allocated and all(not v for v in expected.values())
    assert material_sums[1]==material_sums[2]
    compiler='C:/VulkanSDK/1.4.321.1/Bin/glslangValidator.exe';source=root/'EngineAssets/Shaders/Transparency/TransparencySurfaceResolve.comp'
    renamed,n=re.subn(r'void\s+main\s*\(\s*\)','void QueryAuditProductionMain()',source.read_text(encoding='utf-8-sig'));assert n==1
    shader=events[0][2]
    def build(text,name):
        path=output/(name+'.comp');module=output/(name+'.spv')
        if path not in temporaries:temporaries.extend((path,module))
        path.write_text(text,encoding='utf-8')
        proc=subprocess.run([compiler,'-V','--target-env','vulkan1.2','-Os','-I'+str(source.parent),'-I'+str(root/'EngineAssets/Shaders'),str(path),'-o',str(module)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,universal_newlines=True)
        assert proc.returncode==0,proc.stdout+proc.stderr
        target,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,module.read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
        assert target!=rd.ResourceId.Null(),messages;targets.append(target);return target
    def apply(target,event):
        controller.ReplaceResource(shader,target);replacements.add(shader);controller.SetFrameEvent(event,True)
    def restore(target):
        controller.RemoveReplacement(shader);replacements.discard(shader);controller.FreeTargetResource(target);targets.remove(target)
    diagnostic='''
void main(){
    QueryAuditProductionMain();
    if(resolveRegion.phase!=VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX || transparencyFrame.peelIndex!=PEELu ||
       resolveRegion.x!=X0u || resolveRegion.y!=Y0u || resolveRegion.width!=WIDTH0u || resolveRegion.height!=HEIGHT0u)return;
    if(gl_GlobalInvocationID.x>=resolveRegion.width || gl_GlobalInvocationID.y>=resolveRegion.height)return;
    uvec2 pixel=gl_GlobalInvocationID.xy+uvec2(resolveRegion.x,resolveRegion.y);
    if(!((pixel.x%13u==0u && pixel.y%13u==0u) || (pixel.x==EXTRAXu && pixel.y==EXTRAYu)))return;
    TransparencyRetainedRange range=TransparencyGetRetainedRange(pixel);
    if(range.status!=TRANSPARENCY_RANGE_COMPLETE)return;
    vec2 uv=(vec2(pixel)+0.5)/vec2(transparencyFrame.width,transparencyFrame.height);
    uint base=resolveRegion.resolveStateOffsetWords+TransparencyDensePixel(pixel,transparencyFrame)*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS;
    for(uint i=0u;i<VANS_TRANSPARENCY_RESOLVE_STATE_WORDS/6u;++i){uint layer=FIRSTu+i;if(layer>=range.frontCount+range.protectedCount)break;
        VansTransparencySurfaceRecordGPU record=TransparencyReadRetainedSurface(range,layer);TransparencyTransport media,rain;
        TransparencyTransport prefix=TransparencyRetainedCameraPrefix(record,TransparencyRetainedSlot(range,layer),uv,VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX,media,rain);
        uvec3 S=floatBitsToUint(prefix.radiance),T=floatBitsToUint(prefix.transmittance);
        for(uint c=0u;c<3u;++c){transparencyMetadata[base+i*6u+c]=S[c];transparencyMetadata[base+i*6u+3u+c]=T[c];}
    }
}
'''
    stride=resolve_state_words(root)
    identity_probe=diagnostic[:diagnostic.index('    for(uint i=0u;i<VANS_TRANSPARENCY_RESOLVE_STATE_WORDS/6u;')]+'''
    uint count=range.frontCount+range.protectedCount,changed=0u;
    for(uint layer=0u;layer<count;++layer){
        VansTransparencySurfaceRecordGPU record=TransparencyReadRetainedSurface(range,layer);TransparencyTransport media,rain;
        TransparencyTransport prefix=TransparencyRetainedCameraPrefix(record,TransparencyRetainedSlot(range,layer),uv,VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX,media,rain);
        if(any(notEqual(prefix.radiance,vec3(0.0))) || any(notEqual(prefix.transmittance,vec3(1.0))))++changed;
    }
    transparencyMetadata[base]=count;transparencyMetadata[base+1u]=changed;
}
'''
    dispatches=0;identity_rows=0
    for row in rows:
        if not row['samples']:continue
        p=row['push'];f=row['frame']
        values=dict(PEEL=f[13],X0=p[0],Y0=p[1],WIDTH0=p[2],HEIGHT0=p[3],EXTRAX=maximum_pixel%width,EXTRAY=maximum_pixel//width)
        tail=identity_probe
        for token,value in values.items():tail=tail.replace(token+'u',str(value)+'u')
        target=build(renamed+tail,'stored-prefix-identity-probe');apply(target,row['event'])
        data=bytes(controller.GetBufferData(metadata,p[6]*4,(f[5]//3)*stride*4))
        identity=True
        for pixel,(dense,records) in row['samples'].items():
            count,changed=struct.unpack_from('<2I',data,dense*stride*4)
            assert count==len(records),'Identity probe did not visit all native sample layers'
            identity=identity and changed==0
        restore(target);dispatches+=1
        if identity:
            for pixel,(_,records) in row['samples'].items():
                for record in records:
                    key=record[:2];assert key not in prefixes[pixel]
                    prefixes[pixel][key]=((0.0,)*3,(1.0,)*3)
            identity_rows+=1;progress('actual-prefixes',diagnostic_dispatches=dispatches,identity_rows=identity_rows);continue
        for first in range(0,row['maximum'],stride//6):
            values=dict(PEEL=f[13],X0=p[0],Y0=p[1],WIDTH0=p[2],HEIGHT0=p[3],FIRST=first,EXTRAX=maximum_pixel%width,EXTRAY=maximum_pixel//width)
            tail=diagnostic
            for token,value in values.items():tail=tail.replace(token+'u',str(value)+'u')
            target=build(renamed+tail,'stored-prefix-diagnostic');apply(target,row['event'])
            data=bytes(controller.GetBufferData(metadata,p[6]*4,(f[5]//3)*stride*4))
            for pixel,(dense,records) in row['samples'].items():
                for index in range(first,min(first+stride//6,len(records))):
                    S,T=struct.unpack_from('<3f',data,(dense*stride+(index-first)*6)*4),struct.unpack_from('<3f',data,(dense*stride+(index-first)*6+3)*4)
                    key=records[index][:2];assert key not in prefixes[pixel];prefixes[pixel][key]=(S,T)
            restore(target);dispatches+=1;progress('actual-prefixes',diagnostic_dispatches=dispatches)
    sampled_operators={};observed={}
    for pixel in samples:
        entries=snapshot.entries(pixel);keys=[v[:2] for v in entries]
        assert set(keys)==set(operators[pixel])==set(prefixes[pixel])
        sampled_operators[pixel]=[operators[pixel][key] for key in keys]
        observed[pixel]=[(entry[2:5],*prefixes[pixel][entry[:2]]) for entry in entries]
    checks,invalid,error=verify_suffix_samples(sampled_operators,observed,lambda p:struct.unpack_from('<4e',background,p*8)[:3])
    controller.SetFrameEvent(final_event,True);assert image(color)==native
    prepared=subprocess.run([compiler,'-E','-I'+str(root/'EngineAssets/Shaders'),str(source)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,universal_newlines=True)
    assert prepared.returncode==0,prepared.stderr;original=prepared.stdout
    a=re.search(r'bool\s+TransparencyRadianceQueryCandidate\s*\(',original).start();b=re.search(r'vec3\s+TransparencyFilterRadianceQuery\s*\(',original).start()
    controls={}
    def difference(actual):
        return dict(changed_hdr_pixels=sum(actual[i:i+8]!=native[i:i+8] for i in range(0,len(native),8)),maximum_hdr_rgb_difference=max(abs(x[c]-y[c]) for x,y in zip(struct.iter_unpack('<4e',actual),struct.iter_unpack('<4e',native)) for c in range(3)),hdr_sha256=hashlib.sha256(actual).hexdigest())
    for name,limit in [('current_native',None),('front_three_only',3),('front_32_only',32)]:
        text=original
        if limit is not None:
            body,n=re.subn(r'layer\s*<\s*count','layer < min(count,'+str(limit)+'u)',original[a:b]);assert n==1
            text=original[:a]+body+original[b:]
        target=build(text,name);apply(target,final_event);actual=image(color);controls[name]=difference(actual);restore(target)
        if limit is None:assert actual==native,'Native compile control changed HDR'
    zero_hair=None
    if kinds.get(4):
        target=build(zero_local_hair_radiance(original),'zero-local-hair');apply(target,final_event);zero_hair=difference(image(color));restore(target)
        if os.environ.get('TRANSPARENCY_EXPECT_HAIR_QUERY')=='1':assert zero_hair['changed_hdr_pixels']>0
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_BEYOND_32')=='1':assert controls['front_32_only']['changed_hdr_pixels']>0
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_DEEP_SUFFIX')=='1':assert controls['front_three_only']['changed_hdr_pixels']>0
    if os.environ.get('TRANSPARENCY_AUDIT_REQUIRE_FRONT_THREE_EQUIVALENCE')=='1':assert controls['front_three_only']['changed_hdr_pixels']==0
    controller.SetFrameEvent(final_event,True);assert image(color)==native
    restored=TransparencySuffixCache(frame,lambda o,n:bytes(controller.GetBufferData(metadata,o,n)));assert restored.digest==snapshot.digest
    assert all(bytes(controller.GetTextureData(opaque,rd.Subresource(mip,0,0)))==value for mip,value in enumerate(opaque_mips))
    expected_path=os.environ.get('TRANSPARENCY_EXPECTED_GLASS_TOKENS');groups=json.loads(Path(expected_path).read_text(encoding='utf-8-sig')) if expected_path else {}
    for name,tokens in groups.items():assert tokens and set(tokens).issubset(glass_tokens),name
    progress('audited',suffix_checks=checks,maximum_suffix_reprojected_error=error)
    return dict(passed=True,status='audited',query_source='complete_stored_records',query_position_limit=None,capture_traversals=2,capture_and_prefix_reused=False,
        width=width,height=height,windows_per_traversal=len({v[1][:4] for v in builds}),resolve_dispatches=len(events),maximum_peel_passes=max(v['frame'][14] for v in rows),
        logical_bytes_per_slot=logical,logical_bytes_all_slots=all_slots,suffix_entry_capacity=snapshot.entry_capacity,suffix_entry_bytes=SUFFIX_ENTRY_BYTES,
        allocated_suffix_entries=snapshot.allocated,maximum_pixel_records=maximum,records_per_traversal=total[1],retained_kind_counts=kinds,rain_enabled=rain_enabled,
        all_native_keys_matched_once=True,all_cached_nodes_reachable=True,frozen_records_identical_between_traversals=True,suffix_immutable_across_query_windows=True,
        sampled_pixels=len(samples),sampled_layers=maximum,suffix_checks=checks,diagnostic_dispatches=dispatches,identity_prefix_rows_proved=identity_rows,layers_per_diagnostic=stride//6,invalid_prefix_entries=invalid,maximum_suffix_reprojected_error=error,
        native_final_hdr_sha256=hashlib.sha256(native).hexdigest(),final_hdr_sha256=hashlib.sha256(native).hexdigest(),background_hdr_sha256=hashlib.sha256(background).hexdigest(),suffix_storage_sha256=snapshot.digest,
        deep_candidate_controls=controls,zero_local_hair_control=zero_hair,compile_control_hdr_exact=True,restored_hdr_exact=True,raw_background_mips_unchanged=len(opaque_mips),raw_background_same_as_opaque_owner=True,
        expected_glass_token_groups=groups,observed_glass_tokens=sorted(glass_tokens),raw_record_multiset_sha256=finish_material_hash(total[1],material_sums[1]),
        scope='All native keys and frozen material records across every window/peel dispatch; complete cache reachability; independent suffix composition at deterministic sample pixels using the actual original prefixes. Full source/dynamic visual and performance acceptance remain separate.')
