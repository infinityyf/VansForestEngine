"""Same-execution ordered surface/attachment oracle for non-peeling output phases.

qrenderdoc --python: TRANSPARENCY_CAPTURE_FILE, TRANSPARENCY_AUDIT_OUTPUT,
TRANSPARENCY_AUDIT_SOURCE_ROOT. Then system Python: this_file --evaluate OUTPUT.
Each target window alone borrows dead record storage and the temporal state tail;
readback stops at that window's final composite, before its next consumers.
Stored Glass QUERY and ordinary SURFACES are supported. Resident queries and
streamed peels need a probe that keeps every cross-pixel record immutable.
"""
import gzip,hashlib,json,math,os,re,struct,subprocess,sys,traceback
from pathlib import Path
sys.dont_write_bytecode=True
EMPTY=0xffffffff
STAMP=0x434f4800
sha=lambda b:hashlib.sha256(b).hexdigest()
def write(path,value):path.write_text(json.dumps(value,indent=2)+'\n',encoding='utf-8')
def flat(actions):return [v for a in actions for v in [a]+flat(a.children)]

DIAGNOSTIC=r'''
void main()
{
    bool selected=resolveRegion.phase==PHASE0u && resolveRegion.querySource==QUERY0u &&
        resolveRegion.x==X0u && resolveRegion.y==Y0u && resolveRegion.width==W0u && resolveRegion.height==H0u;
    if(!selected){CompositionProductionMain();return;}
    if(gl_GlobalInvocationID.x>=resolveRegion.width || gl_GlobalInvocationID.y>=resolveRegion.height)return;
    uvec2 pixel=gl_GlobalInvocationID.xy+uvec2(resolveRegion.x,resolveRegion.y);
    if(any(greaterThanEqual(pixel,uvec2(transparencyFrame.width,transparencyFrame.height))))return;
    vec4 background=imageLoad(transparencySceneColor,ivec2(pixel));
    CompositionProductionMain();
    uint dense=TransparencyDensePixel(pixel,transparencyFrame);
    if(dense==VANS_TRANSPARENCY_EMPTY_KEY)return;
    TransparencyRetainedRange range=TransparencyGetRetainedRange(pixel);
    uint count=range.frontCount+range.protectedCount;
    uint base=resolveRegion.resolveStateOffsetWords+dense*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS;
    uvec4 bits=floatBitsToUint(background);
    for(uint c=0u;c<4u;++c)transparencyMetadata[base+9u+c]=bits[c];
    transparencyMetadata[base+13u]=0x434f4800u|range.status;
    transparencyMetadata[base+14u]=count;
    if(range.status!=TRANSPARENCY_RANGE_COMPLETE)return;
    vec2 uv=(vec2(pixel)+0.5)/vec2(transparencyFrame.width,transparencyFrame.height);
    // Ordinary evaluation and stored-node queries never read neighbouring records.
    for(uint layer=0u;layer<count;++layer)
    {
        uint slot=TransparencyRetainedSlot(range,layer);
        VansTransparencySurfaceRecordGPU record=TransparencyReadRetainedSurface(range,layer);
        bool nativeAlpha;TransparencyTransport media,rain;
        TransparencyTransport prefix=TransparencyRetainedCameraPrefix(record,slot,uv,resolveRegion.phase,media,rain);
        TransparencyTransport evaluated=TransparencyEvaluateSurface(record,uv,resolveRegion.phase,resolveRegion.querySource,prefix,nativeAlpha);
        TransparencyTransport camera=TransparencyRetainedCameraSurface(record,slot,uv,resolveRegion.phase,evaluated,media,rain);
        float alpha=(record.kindAndFlags&VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR ?
            1.0-camera.transmittance.x:unpackHalf2x16(record.transmittanceBAndBlendAlpha).y;
        uvec3 C=floatBitsToUint(camera.radiance),T=floatBitsToUint(camera.transmittance);
        transparencyRecords[slot]=VansTransparencySurfaceRecordGPU(C.x,C.y,C.z,T.x,T.y,T.z,
            record.orderedDepth,record.stableToken,floatBitsToUint(alpha),nativeAlpha?1u:0u,record.kindAndFlags,slot);
    }
    if(NEGATIVE0u!=0u){
        transparencyMetadata[base]=floatBitsToUint(1250.0);transparencyMetadata[base+1u]=floatBitsToUint(25.0);transparencyMetadata[base+2u]=floatBitsToUint(250.0);
        transparencyMetadata[base+5u]=floatBitsToUint(1250.0);transparencyMetadata[base+6u]=floatBitsToUint(25.0);transparencyMetadata[base+7u]=floatBitsToUint(250.0);
    }
}
'''

def diagnostic_source(original,push,negative=False):
    renamed,n=re.subn(r'void\s+main\s*\(\s*\)','void CompositionProductionMain()',original)
    assert n==1
    tail=DIAGNOSTIC
    for token,value in dict(X0=push[0],Y0=push[1],W0=push[2],H0=push[3],PHASE0=push[4],QUERY0=push[5],NEGATIVE0=int(negative)).items():
        tail=re.sub(r'\b'+re.escape(token)+r'u\b',str(value)+'u',tail)
    return renamed+tail

def capture_export():
    import renderdoc as rd
    root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
    sys.path.insert(0,str(root/'Tools/Rendering/TransparencyCapture'))
    from CaptureOutput import pipeline_bindings,resolve_state_words
    from InspectTransparencyQueries import is_surface_resolve_resources
    out=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);out.mkdir(parents=True,exist_ok=False)
    report=dict(passed=False,node='19.71',scope='Coherent target-window camera operators, original background and native attachment output in one replay stop; not source BSDF equivalence, temporal output or upscaler image quality',snapshots=[])
    capture=controller=None;targets=[];replaced=set();temporary=[];code=1
    try:
        assert resolve_state_words(root)==15,'Update the temporal-tail probe for the current shared ABI'
        capture=rd.OpenCaptureFile();assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
        status,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert status==rd.ResultCode.Succeeded
        actions=flat(controller.GetRootActions());keys,metadata=pipeline_bindings(controller,rd,actions)
        textures={v.resourceId:v for v in controller.GetTextures()};buffers={v.resourceId:v for v in controller.GetBuffers()}
        resolves=[];composites=[]
        def bound(stage):
            pipe=controller.GetPipelineState();ref=pipe.GetShaderReflection(stage);items={}
            for definitions,used in [(ref.readOnlyResources,pipe.GetReadOnlyResources(stage)),(ref.readWriteResources,pipe.GetReadWriteResources(stage))]:
                for value in used:items[definitions[value.access.index].name]=value.descriptor.resource
            return pipe,items
        for action in actions:
            if action.eventId in keys['compute']:
                info=metadata['compute'][keys['compute'][action.eventId]]
                if not is_surface_resolve_resources(info['readonly']|info['readwrite']):continue
                controller.SetFrameEvent(action.eventId,True);pipe,items=bound(rd.ShaderStage.Compute)
                push=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))
                if push[4]==1:continue  # BUILD stays original; only final output phases are instrumented.
                assert push[4] in (0,2) and push[5]==0,'Resident queries need a probe preserving all cross-pixel records'
                find=lambda term:next(v for n,v in items.items() if term.lower() in n.lower())
                frame=struct.unpack('<24I',bytes(controller.GetBufferData(find('Metadata'),0,96)))
                assert frame[12]==0 and frame[13:15]==(0,1),'Use the peeling-aware contract for streamed records'
                resolves.append(dict(event=action.eventId,push=push,shader=pipe.GetShader(rd.ShaderStage.Compute),
                    module_sha256=info['module_sha256'],metadata=find('Metadata'),keys=find('FrontKeys'),records=find('SurfaceRecords'),color=items['transparencySceneColor']))
            elif action.eventId in keys['graphics']:
                info=metadata['graphics'][keys['graphics'][action.eventId]]
                if not any(n.startswith('TransparencyResolveConstants') for n in info['constants']):continue
                if not any('metadata' in n.lower() for n in info['readonly']|info['readwrite']):continue
                controller.SetFrameEvent(action.eventId,True);pipe=controller.GetPipelineState()
                push=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts));mode=push[7]
                assert mode in (0,1)
                blend=pipe.GetColorBlends();assert len(blend)==1 and blend[0].enabled==bool(mode)
                if mode:
                    for channel in [blend[0].colorBlend,blend[0].alphaBlend]:
                        assert channel.source==rd.BlendMultiplier.One and channel.destination==rd.BlendMultiplier.InvSrcAlpha and channel.operation==rd.BlendOperation.Add
                composites.append(dict(event=action.eventId,push=push,color=pipe.GetOutputTargets()[0].resource))
        assert resolves and len(composites)==2*len(resolves)
        assert len({v['shader'] for v in resolves})==1,'Expected one current surface program'
        assert len({v['color'] for v in resolves})==1,'Use one actual view per composition audit'
        for index,row in enumerate(resolves):
            x,y,w,h=row['push'][:4]
            for previous in resolves[:index]:
                px,py,pw,ph=previous['push'][:4]
                assert x>=px+pw or px>=x+w or y>=py+ph or py>=y+h,'Output windows overlap'
        source=root/'EngineAssets/Shaders/Transparency/TransparencySurfaceResolve.comp'
        original=source.read_text(encoding='utf-8-sig')
        compiler=Path(os.environ.get('TRANSPARENCY_GLSLANG',r'C:/VulkanSDK/1.4.321.1/Bin/glslangValidator.exe'))
        validator=compiler.with_name('spirv-val.exe')
        def snapshot(index,negative=False):
            row=resolves[index];p=row['push'];pair=composites[index*2:index*2+2]
            assert [v['push'][7] for v in pair]==[0,1] and all(v['push'][:7]==p[:7] for v in pair)
            assert row['event']<pair[0]['event']<pair[1]['event'] and all(v['color']==row['color'] for v in pair)
            if index+1<len(resolves):assert pair[-1]['event']<resolves[index+1]['event']
            name=('negative' if negative else 'window')+str(index);path=out/(name+'.comp');module=out/(name+'.spv');temporary.extend([path,module])
            path.write_text(diagnostic_source(original,p,negative),encoding='utf-8')
            command=[str(compiler),'-V','--target-env','vulkan1.2','-Os','-I'+str(source.parent),'-I'+str(root/'EngineAssets/Shaders'),str(path),'-o',str(module)]
            result=subprocess.run(command,stdout=subprocess.PIPE,stderr=subprocess.PIPE,universal_newlines=True);assert result.returncode==0,result.stdout+result.stderr
            result=subprocess.run([str(validator),'--target-env','vulkan1.2',str(module)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,universal_newlines=True);assert result.returncode==0,result.stdout+result.stderr
            target,messages=controller.BuildTargetShader('main',rd.ShaderEncoding.SPIRV,module.read_bytes(),rd.ShaderCompileFlags(),rd.ShaderStage.Compute)
            assert target!=rd.ResourceId.Null(),messages;targets.append(target)
            controller.ReplaceResource(row['shader'],target);replaced.add(row['shader'])
            # Exactly one stop. No SetFrameEvent between these four readbacks.
            controller.SetFrameEvent(pair[-1]['event'],True)
            meta=bytes(controller.GetBufferData(row['metadata'],0,0));frame=struct.unpack_from('<24I',meta)
            assert len({row['metadata'],row['keys'],row['records']})==3,'Physical capture pools alias'
            assert (p[6]+(frame[5]//3)*15)*4<=len(meta),'Resolve state exceeds Metadata'
            stats=struct.unpack_from('<8I',meta,frame[7]*4);assert stats[1]==stats[2]==stats[6]==stats[7]==0 and stats[4]==stats[5]
            key=bytes(controller.GetBufferData(row['keys'],0,frame[5]*8))
            records=bytes(controller.GetBufferData(row['records'],0,(frame[5]+stats[5])*48))
            hdr=bytes(controller.GetTextureData(row['color'],rd.Subresource()))
            texture=textures[row['color']];assert texture.format.compByteWidth==2 and texture.format.compCount==4 and len(hdr)==frame[0]*frame[1]*8
            exports={}
            for kind,data in [('metadata',meta),('keys',key),('records',records),('hdr',hdr)]:
                leaf=name+'.'+kind+'.gz';(out/leaf).write_bytes(gzip.compress(data,compresslevel=6));exports[kind]=dict(file=leaf,bytes=len(data),sha256=sha(data))
            controller.RemoveReplacement(row['shader']);replaced.remove(row['shader']);controller.FreeTargetResource(target);targets.remove(target)
            logical=sum(buffers[row[k]].length for k in ['metadata','keys','records'])
            return dict(index=index,negative=negative,resolve_event=row['event'],stop_event=pair[-1]['event'],push=list(p),frame=list(frame),stats=list(stats),exports=exports,logical_bytes_per_slot=logical,diagnostic_module_sha256=sha(module.read_bytes()),original_module_sha256=row['module_sha256'])
        for index in range(len(resolves)):
            report['snapshots'].append(snapshot(index));write(out/'composition-progress.json',dict(completed_windows=index+1,total_windows=len(resolves)))
        occupied=[v['index'] for v in report['snapshots'] if v['stats'][3]>0];assert occupied,'Empty source does not validate composition'
        report['snapshots'].append(snapshot(occupied[0],True))
        report.update(passed=True,window_count=len(resolves),graphics_draws=len(keys['graphics']),compute_dispatches=len(keys['compute']),
            state_words=15,state_background_words=[9,10,11,12],state_probe_words=[13,14],record_words=12,
            same_execution_readback=True,shader_replacements_restored=True,production_buffers_or_images_added=0,
            scope='Non-peeling ordinary SURFACES or complete stored-node Glass QUERY. BUILD and earlier windows stay original; each target alone exports camera operators after native evaluation. Native first 12 state words and attachment output stay intact except the explicit negative control. Stop precedes target temporal/upscaler consumers; no resident cross-pixel record is modified. BSDF equivalence and dynamic quality remain separate.')
        code=0
    except Exception:report.update(error=traceback.format_exc())
    finally:
        if controller is not None:
            for shader in replaced:controller.RemoveReplacement(shader)
            for target in targets:controller.FreeTargetResource(target)
        report['temporary_cleanup']=[]
        for path in temporary:
            if path.exists():report['temporary_cleanup'].append(dict(name=path.name,bytes=path.stat().st_size));path.unlink()
        write(out/'composition-capture.json',report)
        if controller is not None:controller.Shutdown()
        if capture is not None:capture.Shutdown()
        os._exit(code)

def evaluate(out):
    import numpy as np
    capture= json.loads((out/'composition-capture.json').read_text(encoding='utf-8-sig'));assert capture['passed'] and capture['same_execution_readback']
    report=dict(node='19.71',passed=False,scope='Independent FP64 ordered affine composition of every retained camera-space operator and original background, plus original native attachment output from one execution per window. No cross-replay matching; no BSDF or temporal quality claim.',windows=[])
    eps=2**-23
    gamma=lambda n:n*eps/(1-n*eps)
    # Vulkan basic blending need only preserve the destination's precision.
    # Bound each possible binary16 conversion/arithmetic separately, including
    # the source alpha near one. Output-only ULPs miss its cancellation error.
    # https://docs.vulkan.org/spec/latest/chapters/framebuffer.html#framebuffer-blending
    def half_step(value):
        return np.maximum(2**-24,np.exp2(np.floor(np.log2(np.maximum(np.abs(value),2**-14)))-10))
    def read(v):
        data=gzip.decompress((out/v['file']).read_bytes());assert len(data)==v['bytes'] and sha(data)==v['sha256'];return data
    try:
        for snap in capture['snapshots']:
            f=snap['frame'];x0,y0,w,h=snap['push'][:4];state=snap['push'][6]
            meta=np.frombuffer(read(snap['exports']['metadata']),dtype='<u4');keys=np.frombuffer(read(snap['exports']['keys']),dtype='<u4').reshape(-1,2)
            raw=np.frombuffer(read(snap['exports']['records']),dtype='<u4').reshape(-1,12);values=raw.view('<f4')
            hdr=np.frombuffer(read(snap['exports']['hdr']),dtype='<f2').astype(np.float64).reshape(f[1],f[0],4);assert np.isfinite(hdr).all()
            pixels=f[5]//3;checked=occupied=overlap=records_count=empty=failures=state_failures=maximum_layers=0
            maximum_error=maximum_ratio=0.0;kind_counts={};alpha_modes={'native':0,'general':0};reverse_changed=0;failure_samples=[];rain_affected=0
            # Current allocation order: state, optional media prefixes, optional
            # Glass payload/suffix, then the aligned Rain parameter descriptor.
            # A SURFACES frame has no suffix allocation at all.
            end=f[16]+f[17]*6 if f[16] else (f[20]+(f[5]+f[6])*12 if f[20] else state+pixels*15)
            rain_offset=((end+63)//64)*64
            rain=meta[rain_offset:rain_offset+16];assert len(rain)==16 and rain[0] in (0,1)
            if rain[0]:
                assert rain[9]==4
                rain_state=meta[rain[7]:rain[7]+4];assert len(rain_state)==4 and not np.any(rain_state[1:3])
            for y in range(y0,y0+h):
                for x in range(x0,x0+w):
                    page=int(meta[24+(y//16)*f[2]+x//16])
                    if page==EMPTY:continue
                    assert page<f[4];dense=page*256+(y%16)*16+x%16;base=state+dense*15
                    assert int(meta[base+13])&0xffffff00==STAMP,'Target window probe did not execute'
                    status=int(meta[base+13])&255;assert status in (0,1)
                    front=[]
                    for rank in range(3):
                        slot=dense*3+rank
                        if keys[slot,0]==EMPTY:break
                        front.append(slot)
                    count,offset,cursor=map(int,[meta[f[11]+dense],meta[f[11]+pixels+dense],meta[f[11]+2*pixels+dense]])
                    assert cursor==count and offset+count<=f[6]
                    slots=front+list(range(f[5]+offset,f[5]+offset+count));n=len(slots)
                    assert int(meta[base+14])==n and (status==1)==(n>0)
                    B=meta[base+9:base+13].view('<f4').astype(np.float64);assert np.isfinite(B).all()
                    expected=B.copy();C=np.zeros(3);T=np.ones(3);magnitude=np.zeros(3);retention=1.0;alpha_magnitude=0.0;general=False;last=None
                    for slot in slots:
                        row=raw[slot];v=values[slot];key=tuple(map(int,row[6:8]));assert last is None or last<key;last=key
                        assert int(row[11])==slot and row[9] in (0,1)
                        if slot<f[5]:assert tuple(map(int,keys[slot]))==key
                        c=v[:3].astype(np.float64);t=v[3:6].astype(np.float64);a=float(v[8]);assert np.isfinite(c).all() and np.isfinite(t).all() and math.isfinite(a)
                        kind=int(row[10])&65535;kind_counts[kind]=kind_counts.get(kind,0)+1
                        if rain[0]:
                            prefix=meta[int(rain[8])+slot*4:int(rain[8])+slot*4+4].view('<f4')
                            assert len(prefix)==4 and np.isfinite(prefix).all()
                            rain_affected+=bool(np.any(prefix[:3]!=0) or prefix[3]!=1)
                        magnitude+=np.abs(T*c);C+=T*c;T*=t
                        retention*=float(t[0]) if kind==4 else 1-a
                        general=general or row[9]==0
                    c_magnitude=magnitude.copy();expected[:3]=C+T*B[:3];magnitude+=np.abs(T*B[:3])
                    for slot in reversed(slots):
                        a=float(values[slot,8]);expected[3]=a+(1-a)*expected[3]
                        alpha_magnitude=abs(a)+abs(1-a)*alpha_magnitude
                    native=meta[base:base+9].view('<f4').astype(np.float64)
                    if n:
                        assert np.isfinite(native[:4]).all() and np.isfinite(native[5:9]).all(),'Nonfinite native aggregate state'
                        occupied+=1;overlap+=n>1;maximum_layers=max(maximum_layers,n);records_count+=n
                        flags=int(meta[base+4]);assert flags&3==3 and bool(flags&4)==general
                        c_error=np.abs(native[:3]-C);r_error=abs(native[3]-retention)
                        c_bound=gamma(4*n+12)*np.maximum(c_magnitude,np.abs(C))+(n+1)*2**-149
                        r_bound=gamma(n+4)*abs(retention)+(n+1)*2**-149
                        state_bad=bool(np.any(c_error>c_bound) or r_error>r_bound)
                        state_failures+=state_bad
                        alpha_modes['general' if general else 'native']+=1
                    else:empty+=1
                    bound=np.empty(4);bound[:3]=gamma(4*n+24)*magnitude
                    if not general and n:bound[:3]+=eps*(1+abs(retention))*np.abs(B[:3])
                    bound[3]=gamma(6*n+24)*(alpha_magnitude+abs(B[3])+1)
                    if not general and n:
                        source=np.r_[C,1-retention]
                        alpha_error=half_step(source[3])
                        factor_error=alpha_error+half_step(abs(retention)+alpha_error)
                        product_magnitude=(abs(retention)+factor_error)*np.abs(B)
                        blend_error=half_step(source)+factor_error*np.abs(B)+half_step(product_magnitude)
                        bound+=blend_error+half_step(np.abs(expected)+blend_error)
                    else:bound+=half_step(np.abs(expected)+bound)
                    difference=np.abs(hdr[y,x]-expected);bad=bool(np.any(difference>bound));failures+=bad
                    if bad and len(failure_samples)<4:
                        failure_samples.append(dict(pixel=[x,y],layers=n,general=bool(general),background=B.tolist(),
                            expected=expected.tolist(),actual=hdr[y,x].tolist(),bound=bound.tolist(),
                            state=native.tolist(),operators=[values[s,:6].astype(float).tolist() for s in slots]))
                    maximum_error=max(maximum_error,float(difference.max()));maximum_ratio=max(maximum_ratio,float((difference/bound).max()))
                    if n>1:
                        reverse=B[:3].copy()
                        for slot in slots:reverse=values[slot,:3].astype(np.float64)+values[slot,3:6].astype(np.float64)*reverse
                        reverse_changed+=bool(np.any(np.abs(reverse-expected[:3])>bound[:3]))
                    checked+=1
            assert records_count==snap['stats'][3],('Complete record coverage',records_count,snap['stats'][3])
            if snap['stats'][3]:assert checked and occupied
            else:assert occupied==records_count==0,'An empty capture published a surface'
            result=dict(index=snap['index'],negative=snap['negative'],allocated_pixels=checked,occupied_pixels=occupied,empty_pixels=empty,overlap_pixels=overlap,records=records_count,maximum_layers=maximum_layers,kind_counts=kind_counts,alpha_modes=alpha_modes,state_failures=state_failures,attachment_failures=failures,maximum_absolute_error=maximum_error,maximum_error_to_bound=maximum_ratio,reverse_order_changed_pixels=reverse_changed,failure_samples=failure_samples,
                rain_enabled=bool(rain[0]),rain_affected_records=rain_affected,media_prefix_published=bool(f[20]))
            report['windows'].append(result)
            write(out/'evaluation-progress.json',dict(completed_windows=len(report['windows']),total_windows=len(capture['snapshots']),latest=result))
            if snap['negative']:assert failures>0 and state_failures>0,'Negative corruption was not detected'
            else:assert failures==state_failures==0,('Same-execution composition oracle',result)
        positives=[v for v in report['windows'] if not v['negative']];assert len(positives)==capture['window_count'] and sum(v['records'] for v in positives)>0
        report.update(passed=True,window_count=len(positives),retained_records=sum(v['records'] for v in positives),occupied_pixels=sum(v['occupied_pixels'] for v in positives),empty_pixels=sum(v['empty_pixels'] for v in positives),overlap_pixels=sum(v['overlap_pixels'] for v in positives),maximum_layers=max(v['maximum_layers'] for v in positives),negative_control_detected=True,
            error_bound='FP32 gamma forward bound from actual signed operator magnitudes; native blend separately bounds binary16 source color/alpha conversion, inverse-alpha subtraction, product and output addition, including alpha cancellation amplified by the background. Direct output bounds one binary16 conversion. Accumulated radiance and retention checked in FP32 before blending.',
            blending_precision_source='https://docs.vulkan.org/spec/latest/chapters/framebuffer.html#framebuffer-blending')
    except Exception:report.update(error=traceback.format_exc())
    write(out/'surface-composition-audit.json',report)
    print(json.dumps({k:v for k,v in report.items() if k not in ['windows','scope','error_bound']}))
    return 0 if report['passed'] else 1

arguments=getattr(sys,'argv',())  # qrenderdoc embeds Python without a command-line vector.
if '--evaluate' in arguments:
    index=arguments.index('--evaluate');sys.exit(evaluate(Path(arguments[index+1])))
else:capture_export()
