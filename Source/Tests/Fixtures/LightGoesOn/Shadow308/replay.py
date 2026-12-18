"""qrenderdoc-only readback. Reads archived capture data, never opens a project."""
import os,sys,traceback,json,struct,hashlib,re
from pathlib import Path
sys.dont_write_bytecode=True
sys.path.insert(0,os.environ['SH308_HOME'])
sys.path.insert(0,str(Path(os.environ['SH308_SOURCE']).parent))
out=Path(os.environ['SH308_OUT']);ctl=capture=None;code=1
report=dict(passed=False,phase='starting',drawErrors=[],warnings=[],replayVUID=[])
def write(name,obj):(out/name).write_text(json.dumps(obj,indent=2,ensure_ascii=False),'utf8')
def flat(actions):return [a for x in actions for a in [x]+flat(x.children)]
def resources(pipe,stage):
    ref=pipe.GetShaderReflection(stage);result=[]
    if not ref:return result
    for defs,used in [(ref.readOnlyResources,pipe.GetReadOnlyResources(stage)),(ref.readWriteResources,pipe.GetReadWriteResources(stage))]:
        for item in used:
            idx=int(item.access.index)
            if idx<0 or idx>=len(defs):continue
            r=defs[idx];d=item.descriptor
            result.append((dict(name=r.name,set=int(getattr(r,'fixedBindSetOrSpace',-1)),binding=int(getattr(r,'fixedBindNumber',-1)),element=int(getattr(item.access,'arrayElement',0)),resource=str(d.resource),offset=int(d.byteOffset),size=int(d.byteSize)),d))
    return result
def find(buf,st,binding):
    candidates=[d for i,d in buf if (i['set'],i['binding'])==(st,binding)]
    assert len(candidates)==1,(st,binding,len(candidates))
    return candidates[0]
def slots(buf,st,binding):return {i['element']:d.resource for i,d in buf if (i['set'],i['binding'])==(st,binding)}
def read(d,offset,size):
    assert offset>=0 and size>0
    data=bytes(ctl.GetBufferData(d.resource,int(d.byteOffset)+offset,size))
    assert len(data)==size,(str(d.resource),len(data),size)
    return data
def box(pipe,name):
    try:
        v=getattr(pipe,name)(0);return [int(round(getattr(v,k))) for k in ['x','y','width','height']]
    except Exception:return None
def debug():
    if ctl is None:return
    try:
        messages=[dict(event=int(getattr(m,'eventId',0)),severity=str(m.severity),description=m.description) for m in ctl.GetDebugMessages()]
        report.setdefault('debugMessages',[]).extend(messages)
        report['replayVUID']=sorted(set(re.findall(r'VUID-[A-Za-z0-9-]+',str(report['debugMessages']))))
    except Exception:report['warnings'].append(traceback.format_exc())
def main():
    global capture,ctl
    import renderdoc as rd
    from guard308 import exclusive_inside_qrenderdoc
    from CaptureOutput import pipeline_bindings
    from decode import decode,depth_tile,END
    from matching import match_lights
    exclusive_inside_qrenderdoc()
    inventory=json.loads(Path(os.environ['SH308_INVENTORY']).read_text('utf-8-sig'))
    def check(stage,result):
        status=getattr(result,'code',result)
        message=getattr(result,'Message',None)
        info=dict(type=type(result).__name__,code=str(status),name=getattr(status,'name',None),
                  text=str(result),message=str(message() if callable(message) else message))
        try:info['value']=int(status)
        except (ValueError,TypeError):pass
        report[stage]=info
        write('report.json',report)
        if status!=rd.ResultCode.Succeeded:raise RuntimeError(stage+' '+repr(info))
    report['openFileOnly']=os.environ.get('SH308_OPEN_FILE_ONLY')=='1'
    capture=rd.OpenCaptureFile()
    check('OpenFile',capture.OpenFile(os.environ['SH308_RDC'],'',None))
    if report['openFileOnly']:
        report.update(phase='file-open-only',passed=True)
        return
    result,ctl=capture.OpenCapture(rd.ReplayOptions(),None)
    check('OpenCapture',result)
    debug()
    actions=flat(ctl.GetRootActions());draws=[a for a in actions if a.flags&rd.ActionFlags.Drawcall]
    textures={t.resourceId:t for t in ctl.GetTextures()};selected=int(os.environ['SH308_EVENT'])
    keys,meta=pipeline_bindings(ctl,rd,actions,lambda k,a:k=='compute' or a.numIndices<=12)
    def names(kind,eid):
        m=meta[kind][keys[kind][eid]]
        return {n.split('[')[0] for n in m['readonly']|m['readwrite']}
    events=[eid for eid in keys['graphics'] if {'gbufferInput0','gbufferInput1','punctualShadowMap'}<=names('graphics',eid)]
    near=[eid for eid in keys['compute'] if 'localMediaPunctualShadow' in names('compute',eid)]
    rt=[eid for eid in keys['compute'] if names('compute',eid)&{'ssgiScene','tlas'}]
    report.update(phase='pipelines',deferredCandidates=events,nearMediaEvents=near,rtComputeEvents=rt)
    write('report.json',report)
    if not selected:
        assert len(events)==1,'Choose --event from deferredCandidates and replay the same RDC'
        selected=events[0]
    assert selected in events
    ctl.SetFrameEvent(selected,True);pipe=ctl.GetPipelineState();buf=resources(pipe,rd.ShaderStage.Fragment)
    write('fragment-bindings.json',[i for i,d in buf]);report['event']=selected
    # Deferred inputs are read at the same event as LightsData, before changing
    # replay position. D5 UnLit.frag packs roughness in 0.a and metallic in 1.r.
    surfaces={}
    for binding,name in [(1,'gbufferInput0'),(2,'gbufferInput1'),(3,'gbufferInput2'),(0,'normalInput')]:
        resource=find(buf,1,binding).resource;t=textures[resource]
        payload=bytes(ctl.GetTextureData(resource,rd.Subresource()))
        (out/(name+'.bin')).write_bytes(payload)
        surfaces[name]=dict(resource=str(resource),width=t.width,height=t.height,format=t.format.Name(),
                            size=len(payload),sha256=hashlib.sha256(payload).hexdigest(),event=selected)
    write('gbuffer.json',surfaces)
    ld=find(buf,0,1);raw=read(ld,0,END);(out/'LightsData-prefix.bin').write_bytes(raw);lights=decode(raw)
    write('lights.json',lights)
    atlas=slots(buf,1,9);assert set(atlas)=={0,1} and atlas[0]!=atlas[1],str(atlas)
    size=lights['atlasSize'];report['atlases']={}
    for slot,res in atlas.items():
        t=textures[res];fmt=t.format.Name()
        assert t.width==t.height==size and 'D32' in fmt.upper(),fmt
        data=bytes(ctl.GetTextureData(res,rd.Subresource()));assert len(data)==size*size*4
        (out/('atlas%d.d32f'%slot)).write_bytes(data)
        entry=dict(resource=str(res),format=fmt,dimensions=[size,size],sha256=hashlib.sha256(data).hexdigest(),nonemptyViews=0,ownedViews=0)
        for face in lights['views']:
            if face.get('atlas')!=slot:continue
            face['depth'],_=depth_tile(data,size,face['rect']);face['draws']=[]
            entry['ownedViews']+=1;entry['nonemptyViews']+=int(face['depth']['nonempty'])
        report['atlases'][slot]=entry
    report['targets']=match_lights(inventory['lights'],lights);write('lights.json',lights);write('report.json',report)
    media=[]
    for eid in near:
        ctl.SetFrameEvent(eid,True);buf=resources(ctl.GetPipelineState(),rd.ShaderStage.Compute)
        ld2=find(buf,0,1);raw2=read(ld2,0,END)
        media.append(dict(event=eid,shaderSHA=meta['compute'][keys['compute'][eid]]['module_sha256'],sameAtlases=slots(buf,1,4)==atlas,sameLightsResource=ld.resource==ld2.resource and ld.byteOffset==ld2.byteOffset,sameLightsBytes=raw2==raw,bindings=[i for i,d in buf]))
    report['nearMediaBound']=bool(media) and all(m['sameAtlases'] and m['sameLightsBytes'] for m in media)
    write('near-media.json',media)
    acceleration=[]
    for eid in rt:
        ctl.SetFrameEvent(eid,False);b=resources(ctl.GetPipelineState(),rd.ShaderStage.Compute)
        acceleration.append(dict(event=eid,bindings=[i for i,d in b if i['name'].split('[')[0] in ('ssgiScene','tlas')]))
    write('acceleration-bindings.json',acceleration)
    usage=[dict(slot=k,event=int(v.eventId),usage=str(v.usage)) for k,r in atlas.items() for v in ctl.GetUsage(r)]
    write('atlas-usage.json',usage);ids={v['event'] for v in usage}
    candidates=[a for a in draws if a.eventId<selected and (a.eventId in ids or getattr(a,'depthOut',None) in atlas.values() or os.environ['SH308_FULL']=='1')]
    report.update(phase='shadow-draws',candidateDraws=len(candidates));write('report.json',report)
    rows=[];matches=[];faces=lights['views']
    for action in candidates:
        eid=action.eventId
        try:
            ctl.SetFrameEvent(eid,False);pipe=ctl.GetPipelineState();target=pipe.GetDepthTarget().resource
            if target not in atlas.values():continue
            slot=next(k for k,v in atlas.items() if v==target)
            row=dict(event=eid,atlas=slot,viewport=box(pipe,'GetViewport'),scissor=box(pipe,'GetScissor'),indices=int(action.numIndices),firstIndex=int(action.indexOffset),firstInstance=int(action.instanceOffset),count=int(action.numInstances),instances=[])
            rows.append(row)
            if not row['count']:continue
            buf=resources(pipe,rd.ShaderStage.Vertex);instances=find(buf,2,1);models=find(buf,2,0)
            row.update(instanceBuffer=str(instances.resource),modelBuffer=str(models.resource))
            batch=read(instances,16*row['firstInstance'],16*row['count'])
            for transform,material,features,view in struct.iter_unpack('<iiIi',batch):
                matrix=struct.unpack('<16f',read(models,224*transform,64))
                possible=[s for s in inventory['shelves'] if s['indices']==row['indices'] and max(abs(a-b) for a,b in zip(s['matrix'],matrix))<.0008]
                entry=dict(transformIndex=transform,materialIndex=material,vertexFeatureMask=features,passUser0=view,matrixColumnMajor=matrix,shelfCandidates=[s['component'] for s in possible])
                row['instances'].append(entry)
                if 0<=view<len(faces) and faces[view].get('atlas')==slot:
                    if eid not in faces[view]['draws']:faces[view]['draws'].append(eid)
                    if possible:matches.append(dict(event=eid,slot=slot,view=view,rect=faces[view]['rect'],viewport=row['viewport'],scissor=row['scissor'],indices=row['indices'],instance=entry,models=[s['model'] for s in possible]))
        except Exception:report['drawErrors'].append(dict(event=eid,error=traceback.format_exc()))
    write('draws.json',rows);write('shelf-draws.json',matches);write('lights.json',lights)
    summary=[]
    for target in report['targets']:
        candidates=target['candidates'];light=candidates[0] if len(candidates)==1 else {}
        views=target.get('views',[])
        summary.append(dict(name=target['name'],candidateCount=len(candidates),owner=light.get('ownerKey'),
            validOwner=light.get('validAtlasOwner',False),atlas=light.get('atlas'),weight=light.get('atlasWeight'),
            fog=light.get('affectsFog'),gi=light.get('affectsGI'),radiusMatches=target.get('radiusMatches'),
            intensityMatches=target.get('intensityMatches'),views=[dict(index=v['index'],rect=v['rect'],
            occupied=v['depth']['depthLessThanClear'],pixels=v['depth']['pixels'],draws=len(v['draws'])) for v in views]))
    rack=[]
    for s in inventory['shelves']:
        if '/RackSide305/' not in s['model']:continue
        hits=[m for m in matches if s['component'] in m['instance']['shelfCandidates']]
        rack.append(dict(component=s['component'],model=s['model'],authorRTCandidate=s['authorRTCandidate'],
            uniqueDrawEvents=[m['event'] for m in hits if len(m['models'])==1],
            ambiguousDrawEvents=[m['event'] for m in hits if len(m['models'])>1]))
    write('summary.json',dict(targets=summary,rack305=rack,nearMediaBound=report['nearMediaBound'],
        accelerationBindingEvents=len(acceleration),drawErrors=len(report['drawErrors'])))
    report.update(phase='readback-complete',shadowDraws=len(rows),shelfMatches=len(matches),uniqueMatches=sorted({m['instance']['shelfCandidates'][0] for m in matches if len(m['models'])==1}),limitations='Matrix and index count give candidates, not resource identity or surviving depth. Cached views can have zero draws. RT import eligibility and a bound TLAS do not attest per-instance membership. Transport success does not imply valid owners, nonempty tiles, near-media agreement, clean validation or visual acceptance.')
    report['passed']=not report['drawErrors']
try:
    main();code=0 if report['passed'] else 2
except BaseException:report.update(phase='failed',error=traceback.format_exc())
finally:
    debug();write('report.json',report)
    if ctl:ctl.Shutdown()
    if capture:capture.Shutdown()
    os._exit(code)


