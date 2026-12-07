"""Single-frame D5 shadow evidence. No launch unless --execute. See --help."""
from pathlib import Path
import argparse, hashlib, json, os, re, subprocess, sys, tempfile
D=Path(__file__).resolve().parent
SRC=D.parents[4]
W=SRC.parents[1]
EV=W/'EngineDoc/07_Evidence'
TOOLS=SRC/'Tools/Rendering/TransparencyCapture'
D5=W/'RuntimeSnapshots/RendererD5_Scene280_20261204'
MARKERS={'aim':'[ReferenceAim302] event=TURN_DONE','torch':'[Torch158] event=BEGIN case=final_hold'}
HISTORY=['VUID-VkMemoryDedicatedAllocateInfo-buffer-02965','VUID-VkMemoryDedicatedAllocateInfo-image-02964','VUID-vkCmdDraw-None-09600']
def require(ok,what):
    if not ok:raise RuntimeError(what)
def read(p):return json.loads(p.read_text('utf-8-sig'))
def save(p,v):p.write_text(json.dumps(v,indent=2,ensure_ascii=False)+'\n','utf8')
def sha(p):
    h=hashlib.sha256()
    with p.open('rb') as f:
        for b in iter(lambda:f.read(4194304),b''):h.update(b)
    return h.hexdigest()
def rack_cache(project,inv):
    import struct
    rows=[]
    for s in inv['shelves']:
        if '/RackSide305/' not in s['model']:continue
        source=project/s['model'];guid=s['settings']['model']['guid']
        cache=project/'Library/Artifacts/Meshes'/(guid+'.vmesh')
        row=dict(component=s['component'],model=guid,sourceCandidate=s['authorRTCandidate'],cachePresent=cache.is_file())
        rows.append(row)
        if not cache.is_file():continue
        with cache.open('rb') as f:header=f.read(72)
        if len(header)<72 or header[:8]!=b'VANSMSH\0' or struct.unpack_from('<III',header,8)!=(8,0,1):
            row['unsupportedHeader']=True;continue
        size,stamp,source_hash,vertices,indices,stride,flags=struct.unpack_from('<QqQiiII',header,32)
        value=14695981039346656037
        for byte in source.read_bytes():value=((value^byte)*1099511628211)&0xffffffffffffffff
        row.update(cacheSHA=sha(cache),sourceSizeMatches=size==source.stat().st_size,sourceHashMatches=source_hash==value,
                   vertexCount=vertices,indexCount=indices,indexCountMatches=indices==s['indices'],stride=stride,chunkFlags=flags)
    return rows
def guard():
    from guard308 import require_idle
    require_idle()
def inventory(project):
    import numpy as np
    scene=(project/read(project/'ForestProject.json')['defaultScene']).resolve(strict=True)
    require(project in scene.parents,'default scene outside project')
    doc=read(scene);by={x['id']:x for x in doc['entities']}
    index={read(p).get('guid'):p.with_suffix('') for p in (project/'Assets').rglob('*.meta')}
    def world(e):
        tr=next(c['data'] for c in e['components'] if c['type']=='Transform')
        x,y,z,w=tr['rotation'];m=np.eye(4);m[:3,3]=tr['position']
        m[:3,:3]=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])@np.diag(tr['scale'])
        return world(by[e['parent']['entityGuid']])@m if e.get('parent') else m
    shelves=[];lights=[];scripts=[]
    for e in by.values():
        parent=by.get((e.get('parent') or {}).get('entityGuid'),{})
        for c in e['components']:
            v=c['data']
            if c['type']=='Script' and c['enabled']:scripts.append(v.get('path'))
            if e['name'] in ('Dusk_U01_SensorLight_NW','U01_NW_Bulkhead_UpperLobe288','U01_NW_Bulkhead_WallLobe293') and c['type'] in ('PointLight','SpotLight'):
                m=world(e);axis=m[:3,2]/np.linalg.norm(m[:3,2])
                lights.append(dict(name=e['name'],entity=e['id'],component=c['id'],enabled=c['enabled'],type=c['type'][:-5].lower(),position=m[:3,3].tolist(),toLight=axis.tolist(),settings=v))
            if c['type']!='ModelRenderer' or not re.fullmatch('WH_(North|South)[1-4]',parent.get('name','')):continue
            p=index[v['model']['guid']];meta=read(Path(str(p)+'.meta'));settings=meta['settings']
            require(p.suffix.lower()=='.obj',str(p))
            indices=sum(3*(len(q.split())-3) for q in p.read_text().splitlines() if q.startswith('f '))
            material=index[v['materialOverrides']['default']['guid']];mat=read(material)
            eligible=bool(c['enabled'] and v.get('renderType','opaque')=='opaque' and v.get('rayTracingMode','auto')!='disabled' and settings.get('buildRayTracingData'))
            shelves.append(dict(name=e['name'],rack=parent['name'],entity=e['id'],component=c['id'],enabled=c['enabled'],settings=v,model=p.relative_to(project).as_posix(),modelSHA=sha(p),materialType=mat.get('materialType'),importSettings=settings,authorRTCandidate=eligible,indices=indices,matrix=world(e).T.flatten().tolist()))
    require(shelves,'Missing shelves')
    jacket=None
    for e in by.values():
        if e['name']!='SurvivalCharacter':continue
        c=next(t for t in e['components'] if t['type']=='ModelRenderer');v=c['data']
        named=v['materialOverrides']['Jacket1'];slot=v['submeshMaterialOverrides']['0']
        mat=index[named['guid']];tex=read(mat)['textures']['roughness'];p=index[tex['guid']]
        jacket=dict(entity=e['id'],component=c['id'],named=named,slot0=slot,roughness=tex,sourceSHA=sha(p),textureMeta=read(Path(str(p)+'.meta')))
    return dict(scene=str(scene),sceneHash=sha(scene),lights=lights,shelves=shelves,jacketAuthor=jacket,activeScripts=scripts,limitations='Source eligibility only. Runtime mesh support, culling, BLAS builds and TLAS instance membership require independent evidence.')
def adapter(source):
    # Use the audited one-frame Tools runner, retaining its native process and report protocol.
    require(sha(source)=='14654c3291e04261586cbf42a54c5c99064708424eb62b5d1f88be6745cdeec8','Review changed Tools runner before adapting')
    text=source.read_text('utf-8-sig')
    def replace(old,new):
        nonlocal text
        require(text.count(old)==1,old);text=text.replace(old,new)
    replace("(root/'Tools/Rendering/TransparencyCapture/RunRenderDocCapture.py')","Path(os.environ['SH308_SOURCE'])")
    replace("assert root in original_capture.parents,'Capture path left the owned workspace'","assert root in original_capture.parents or output in original_capture.parents")
    replace('0x100000|0x1000|0x1','0x100000|0x1000')
    replace('    start=time.monotonic();start_wall=time.time()',"""    prior_log=log.read_bytes() if log.exists() else b''
    start=time.monotonic();start_wall=time.time()""")
    replace('                if ready_marker in content and ready_at is None:',"""                prior=prior_log.decode('utf-8-sig',errors='replace').replace(chr(13)+chr(10),chr(10))
                current=content[len(prior):] if prior and content.startswith(prior) else content
                if ready_marker in current and ready_at is None:""")
    replace('    kernel.TerminateProcess.argtypes=[w.HANDLE,w.UINT];kernel.TerminateProcess.restype=w.BOOL','')
    replace("kernel.TerminateProcess(process,1);kernel.WaitForSingleObject(process,10000)\n                report['owned_process_terminated']=True","report['owned_exit_after_error']=kernel.WaitForSingleObject(process,timeout*1000)==0")
    replace('target.TriggerCapture(1);triggered=True',"report.update(triggerDelaySeconds=time.monotonic()-ready_at);target.TriggerCapture(1);triggered=True;publish()")
    replace("assert report.get('path') and report['capture_bytes']>0","assert triggered and report.get('path') and report['capture_bytes']>0")
    replace('        result=rd.ExecuteAndInject',"""        from guard308 import exclusive_inside_qrenderdoc
        exclusive_inside_qrenderdoc()
        result=rd.ExecuteAndInject""")
    replace('        if target is not None:target.Shutdown()',"""        if log.exists() and log.stat().st_mtime>=start_wall:
            text=log.read_text(encoding='utf-8-sig',errors='replace')
            (output/'engine.log').write_text(text,encoding='utf-8')
            report['process_vuids']=sorted(set(re.findall(r'VUID-[A-Za-z0-9-]+',text)))
            report['errors']=[line for line in text.splitlines() if '[ERROR]' in line]
        if target is not None:target.Shutdown()""")
    text="import sys,os\nsys.dont_write_bytecode=True\nsys.path.insert(0,os.environ['SH308_HOME'])\n"+text
    require(text.count('TriggerCapture(')==1 and 'time.monotonic()-ready_at>=2' in text,'single trigger')
    compile(text,str(source),'exec');return text
def launch(a):
    engine=a.engine.resolve(strict=True);editor=engine/'Release/ForestEditor.exe';source=a.capture_script.resolve(strict=True);out=a.output.resolve()
    require(engine==D5.resolve(strict=True) and (engine/'EngineAssets').is_dir(),'Use the formal frozen D5 root only')
    require(sha(editor)=='d5cc3c85677486ddcb24089c8305871797992a1f268b3ac1b7756db12c3be37f','Unexpected Editor')
    require(EV.resolve() in out.parents and not out.exists(),'Choose fresh outer EngineDoc/07_Evidence output')
    q=a.qrenderdoc.resolve(strict=True);adapted=adapter(source)
    env={k:v for k,v in os.environ.items() if not k.startswith(('FORESTENGINE_','TRANSPARENCY_CAPTURE_','SH308_'))}
    env.update(SH308_HOME=str(D),SH308_SOURCE=str(source),SH308_OUT=str(out),PYTHONDONTWRITEBYTECODE='1')
    record=dict(mode=a.mode,execute=a.execute,engine=str(engine),editor=str(editor),source=str(source),runnerSHA=sha(source),editorSHA=sha(editor),historicalShadow278PairVUID=HISTORY,validationCleanNotEstablished=True)
    if a.mode=='capture':
        require(a.project is not None,'--project is required')
        project=a.project.resolve(strict=True);inv=inventory(project);scene=Path(inv['scene'])
        marker=MARKERS[a.ready];pose=a.pose or ('26.716864 1.814972 -11.161741 -7.936721 -0.987650 0' if a.ready=='torch' else None)
        if pose:env['FORESTENGINE_AUTOPLAY_CAMERA_POSE']=pose
        env.update(TRANSPARENCY_AUDIT_SOURCE_ROOT=str(engine),TRANSPARENCY_CAPTURE_PROJECT=str(project),TRANSPARENCY_CAPTURE_EDITOR=str(editor),TRANSPARENCY_CAPTURE_OUTPUT=str(out/'native'),TRANSPARENCY_CAPTURE_PLAY_SECONDS='85',TRANSPARENCY_CAPTURE_AUTOCLOSE_SECONDS='230',TRANSPARENCY_CAPTURE_TIMEOUT='340',TRANSPARENCY_CAPTURE_READY_MARKER=marker,TRANSPARENCY_CAPTURE_API_VALIDATION='1' if a.api_validation else '0')
        record.update(sceneSHA=inv['sceneHash'],marker=marker,pose=pose,lights=inv['lights'],shelves=len(inv['shelves']),rack305=[s['component'] for s in inv['shelves'] if '/RackSide305/' in s['model']],apiValidation=a.api_validation)
        expected={'U01_NW_Bulkhead_UpperLobe288':'263c52df-758c-5580-9ad1-0788d84491a2','U01_NW_Bulkhead_WallLobe293':'0ed6d0ab-4876-5859-80e0-ac3be2f36462'}
        record['missingLights']=[name for name,g in expected.items() if not any(x['name']==name and x['entity']==g and x['enabled'] and x['type']=='spot' for x in inv['lights'])]
        record['activeScripts']=inv['activeScripts']
        record['status']='TOOL_READY_WAIT_ART_LIGHTS' if record['missingLights'] else 'CPU_READY_CHECK_MARKER_DRIVER'
        if a.execute:require(not record['missingLights'],record['missingLights'])
        script=out/'capture308.py';report=out/'native/capture-validation.json'
    else:
        require(a.capture is not None,'--capture must point at the capture output directory')
        cap=a.capture.resolve(strict=True);r=read(cap/'native/capture-validation.json');rdc=Path(r['path']).resolve(strict=True)
        require(r.get('passed') and sha(rdc)==r['capture_sha256'],'missing or changed capture')
        require((source.parent/'CaptureOutput.py').is_file(),'Missing source Tools/CaptureOutput.py')
        inv=read(cap/'inventory.json');require(inv['sceneHash']==read(cap/'launch.json')['sceneSHA'],'inventory mismatch')
        env.update(SH308_RDC=str(rdc),SH308_INVENTORY=str(cap/'inventory.json'),SH308_EVENT=str(a.event),SH308_FULL=str(int(a.full_scan)))
        record.update(capture=str(rdc),captureVUID=r.get('process_vuids'),captureErrors=r.get('errors'),sceneSHA=inv['sceneHash'])
        script=D/'replay.py';report=out/'report.json'
    print(json.dumps(record,indent=2),flush=True)
    if not a.execute:return
    import msvcrt
    with (Path(tempfile.gettempdir())/'ForestShadow308.lock').open('a+b') as lock:
        lock.seek(0);msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
        guard();out.mkdir(parents=True);save(out/'launch.json',record);save(out/'inventory.json',inv)
        if a.mode=='capture':script.write_text(adapted,'utf8')
        startup=subprocess.STARTUPINFO();startup.dwFlags|=subprocess.STARTF_USESHOWWINDOW;startup.wShowWindow=0
        with (out/'qrenderdoc.stdout.log').open('wb') as stdout,(out/'qrenderdoc.stderr.log').open('wb') as stderr:
            guard()
            with subprocess.Popen([str(q),'--python',str(script)],cwd=engine,env=env,stdout=stdout,stderr=stderr,startupinfo=startup,creationflags=subprocess.CREATE_NO_WINDOW) as proc:
                from guard308 import register,wait_helpers
                register(out,proc.pid,q)
                print('Owned qrenderdoc PID',proc.pid,flush=True);rc=proc.wait()
                save(out/'after-processes.json',wait_helpers(out))
        info=read(report) if report.exists() else {}
        if a.mode=='replay' and (out/'gbuffer.json').exists():
            from jacket import extract
            extract(out,out/'jacket')
        record.update(exitCode=rc,report=str(report),currentVUID=info.get('process_vuids',info.get('replayVUID')),transportPassed=bool(info.get('passed')))
        if a.mode=='capture':
            record['sceneUnchanged']=sha(scene)==inv['sceneHash']
            save(out/'rack-cache.json',rack_cache(project,inv))
            log=out/'native/engine.log'
            if log.exists():
                lines=log.read_text('utf8',errors='replace').splitlines()
                save(out/'native-observations.json',dict(acceleration=[x for x in lines if re.search(r'BuildRayTracingAS|skippedNoRayTracing|TLAS|BLAS',x,re.I)],marker=[x for x in lines if marker in x],validation=[x for x in lines if 'VUID-' in x or '[ERROR]' in x]))
        save(out/'result.json',record);require(rc==0 and info.get('passed') and record.get('sceneUnchanged',True),str(report))
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=['capture','replay']);p.add_argument('--engine',type=Path,default=D5);p.add_argument('--capture-script',type=Path,default=TOOLS/'RunRenderDocCapture.py')
    p.add_argument('--qrenderdoc',type=Path,default=Path('C:/Program Files/RenderDoc/qrenderdoc.exe'));p.add_argument('--output',type=Path,required=True)
    p.add_argument('--project',type=Path);p.add_argument('--ready',choices=MARKERS,default='aim');p.add_argument('--pose');p.add_argument('--api-validation',action='store_true')
    p.add_argument('--capture',type=Path);p.add_argument('--event',type=int,default=0);p.add_argument('--full-scan',action='store_true');p.add_argument('--execute',action='store_true')
    launch(p.parse_args())


