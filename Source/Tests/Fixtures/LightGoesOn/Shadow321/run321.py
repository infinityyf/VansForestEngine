"""D5 private host spool. All commands are dry runs unless --execute."""
import argparse,ast,contextlib,hashlib,json,lzma,msvcrt,os,re,shutil,stat,subprocess,sys,tarfile,uuid
from pathlib import Path
sys.dont_write_bytecode=True
HERE=Path(__file__).resolve().parent
OLD=HERE.parent/'Shadow308'
sys.path.insert(0,str(OLD))
import run as old
from run import read,save,sha,require
from guard308 import require_idle,register,wait_helpers,inventory
TEMP=Path.home()/'AppData/Local/Temp'
G=1024**3
F=read(HERE/'frozen.json')
FILES=dict(F['assets'],**F['binaries'])
def digest(obj):return hashlib.sha256(json.dumps(obj,sort_keys=True,separators=(',',':')).encode()).hexdigest()
def cleanpath(p):
    require(p.is_absolute() and p.resolve(strict=True)==p and not p.is_symlink() and not p.is_junction() and not p.stat().st_file_attributes&stat.FILE_ATTRIBUTE_REPARSE_POINT,str(p))
    return p
def tree(p):
    cleanpath(p)
    for x in sorted(p.iterdir()):
        cleanpath(x)
        if x.is_dir():yield from tree(x)
        else:yield x
def check(root):
    a={p.relative_to(root).as_posix():sha(p) for p in tree(root/'EngineAssets')}
    require(len(a)==1104 and a==F['assets'],'Frozen asset drift '+str(root))
    for k,h in F['binaries'].items():require(sha(cleanpath(root/k))==h,k)
def install(root):
    for k in FILES:
        dest=root/k;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(old.D5/k,dest)
    check(root)
def adapter(src):
    s=old.adapter(src)
    def replace(a,b):
        nonlocal s
        require(s.count(a)==1,a);s=s.replace(a,b)
    def span(a,b,v):
        i=s.index(a);j=s.index(b,i);replace(s[i:j],v)
    span('    evidence_root=root.parents','    assert not output.exists()',"""    assert root==Path(os.environ['SH321_ROOT']).resolve(strict=True)
    assert output==root/'native' and editor==root/'Release/ForestEditor.exe'
    assert (project/'ForestProject.json').is_file()
""")
    span('    evidence_root=source.parents','        destination.mkdir',"""    if destination==source/'native' and not (destination/'capture-validation.json').exists():
""")
    replace("str(output/'ForestEngine'),options","str(capture_directory/'ForestEngine'),options")
    span('                    assert root in original_capture.parents','                    report.update(phase=',"""                    assert original_capture.parent==capture_directory and not report.get('path')
                    destination=original_capture
""")
    span('                destination=output/original_capture.name','                frame_match=',"""                destination=original_capture
""")
    span('        if original_capture and original_capture.exists()', '        publish()', '')
    replace("        assert triggered and report.get('path')","""        if report.get('path'):
            stable=Path(report['path'])
            assert list(capture_directory.glob('*.rdc'))==[stable]
            report.update(capture_bytes=stable.stat().st_size,capture_sha256=file_sha256(stable))
        assert triggered and report.get('path')""")
    require(not any(t in s for t in ('.rename(','.unlink(','root.parents','source.parents','TerminateProcess(')),'unexpected transfer')
    ast.parse(s,feature_version=(3,6))
    return s
def space(p,n):require(shutil.disk_usage(p).free>=n,'Need '+str(n)+' free on '+str(p))
def small(src,dst):
    for p in src.rglob('*'):
        if p.is_file() and p.suffix in ('.json','.png') and p.stat().st_size<4*1024**2:
            q=dst/p.relative_to(src);q.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,q)
def invoke(a,work,script,extra):
    work.mkdir(parents=True)
    env={k:v for k,v in os.environ.items() if not k.startswith(('FORESTENGINE_','TRANSPARENCY_','SH308_','SH321_'))}
    env.update(SH308_HOME=str(OLD),SH308_SOURCE=str(a.source),SH308_OUT=str(work),SH321_ROOT=str(a.root),TEMP=str(a.spool),TMP=str(a.spool),PYTHONDONTWRITEBYTECODE='1')
    env.update(extra)
    si=subprocess.STARTUPINFO();si.dwFlags|=subprocess.STARTF_USESHOWWINDOW;si.wShowWindow=0
    with (work/'stdout.log').open('wb') as stdout,(work/'stderr.log').open('wb') as stderr:
        require_idle()
        with subprocess.Popen([str(a.q),'--python',str(script)],cwd=a.root,env=env,stdout=stdout,stderr=stderr,startupinfo=si,creationflags=subprocess.CREATE_NO_WINDOW) as proc:
            register(work,proc.pid,a.q);print('Owned qrenderdoc',proc.pid,flush=True);rc=proc.wait()
            save(work/'after-processes.json',wait_helpers(work))
    return rc
def capture(a):
    src=adapter(a.source);check(old.D5)
    project=a.project.resolve(strict=True);inv=old.inventory(project)
    expected={'U01_NW_Bulkhead_UpperLobe288':'263c52df-758c-5580-9ad1-0788d84491a2','U01_NW_Bulkhead_WallLobe293':'0ed6d0ab-4876-5859-80e0-ac3be2f36462'}
    missing=[k for k,g in expected.items() if not any(x['name']==k and x['entity']==g and x['enabled'] and x['type']=='spot' for x in inv['lights'])]
    marker=old.MARKERS[a.ready];pose=a.pose or ('26.716864 1.814972 -11.161741 -7.936721 -0.987650 0' if a.ready=='torch' else None)
    rec=dict(originalRoot=str(old.D5),actualRoot=str(a.root),assetCount=len(F['assets']),assetSHA=digest(F['assets']),binarySHA=digest(F['binaries']),source=str(a.source),sourceSHA=sha(a.source),sceneSHA=inv['sceneHash'],missingLights=missing,marker=marker,pose=pose,apiValidation=a.api_validation,historicalVUID=old.HISTORY,validationCleanNotEstablished=True)
    print(json.dumps(rec,indent=2))
    space(TEMP,32*G);space(a.out.parent,128*1024**2)
    if not a.execute:return
    require(not missing,missing);require_idle()
    a.out.mkdir();a.spool.mkdir();save(a.out/'owner.json',a.owner);save(a.spool/'owner.json',a.owner)
    save(a.out/'launch.json',rec);save(a.out/'inventory.json',inv);save(a.out/'frozen.json',F)
    install(a.root);(a.root/'Captures/RenderDoc').mkdir(parents=True)
    script=a.spool/'capture321.py';script.write_text(src,'utf8')
    env=dict(TRANSPARENCY_AUDIT_SOURCE_ROOT=str(a.root),TRANSPARENCY_CAPTURE_PROJECT=str(project),TRANSPARENCY_CAPTURE_EDITOR=str(a.root/'Release/ForestEditor.exe'),TRANSPARENCY_CAPTURE_OUTPUT=str(a.root/'native'),TRANSPARENCY_CAPTURE_PLAY_SECONDS='85',TRANSPARENCY_CAPTURE_AUTOCLOSE_SECONDS='230',TRANSPARENCY_CAPTURE_TIMEOUT='340',TRANSPARENCY_CAPTURE_READY_MARKER=marker,TRANSPARENCY_CAPTURE_API_VALIDATION=str(int(a.api_validation)))
    if pose:env['FORESTENGINE_AUTOPLAY_CAMERA_POSE']=pose
    work=a.spool/'capture'
    try:rc=invoke(a,work,script,env)
    finally:
        small(work,a.out/'capture');small(a.root/'native',a.out/'native')
        save(a.out/'rack-cache.json',old.rack_cache(project,inv))
    r=read(a.root/'native/capture-validation.json')
    ok=rc==0 and r.get('passed') and sha(Path(inv['scene']))==rec['sceneSHA']
    save(a.out/'transport.json',dict(passed=ok,exitCode=rc,validationCleanNotEstablished=True))
    require(ok,'Capture transport failed, retain spool')
    inspect(a,True)
def raw(a):
    r=read(a.root/'native/capture-validation.json');p=cleanpath(Path(r['path']))
    require(p.parent==a.root/'Captures/RenderDoc' and p.suffix=='.rdc' and list(a.spool.rglob('*.rdc'))==[p],'unexpected RDC')
    require(p.stat().st_size==r['capture_bytes'] and sha(p)==r['capture_sha256'],'changed capture')
    return p,r['capture_sha256']
def inspect(a,probe):
    p,h=raw(a);name='open' if probe else 'replay'
    require(read(a.out/'transport.json')['passed'],'transport')
    if not probe:
        gate=read(a.out/'open-result.json');require(gate['passed'] and gate['sha256']==h,'CPU OpenFile required')
    env=dict(SH308_RDC=str(p),SH308_INVENTORY=str(a.out/'inventory.json'),SH308_EVENT=str(a.event),SH308_FULL=str(int(a.full_scan)),SH308_OPEN_FILE_ONLY=str(int(probe)))
    print(name,p,h)
    if not a.execute:return
    work=a.spool/(name+'-'+uuid.uuid4().hex[:8])
    try:
        rc=invoke(a,work,OLD/'replay.py',env)
        if not probe and (work/'gbuffer.json').exists():
            from jacket import extract
            extract(work,work/'jacket')
        r=read(work/'report.json')
        rec=dict(passed=rc==0 and bool(r.get('passed')) and r.get('openFileOnly')==probe,sha256=h,exitCode=rc,work=str(work),OpenFile=r.get('OpenFile'),OpenCapture=r.get('OpenCapture'),validationCleanNotEstablished=True)
        save(a.out/(name+'-result.json'),rec);print(rec)
        require(rec['passed'],str(work/'report.json'))
    finally:small(work,a.out/work.name)
def stream(f):
    h=hashlib.sha256();n=0
    for b in iter(lambda:f.read(4194304),b''):h.update(b);n+=len(b)
    return dict(size=n,sha256=h.hexdigest())
def statfile(p):
    with p.open('rb') as f:return stream(f)
def check_archive(rdc,other,m):
    with lzma.open(rdc) as f:require(stream(f)==m['raw'],'RDC decompressed digest')
    seen={}
    with lzma.open(other) as f:
        with tarfile.open(fileobj=f,mode='r|') as t:
            for item in t:
                require(item.isfile() and item.name not in seen,'bad tar member')
                seen[item.name]=stream(t.extractfile(item))
        while f.read(4194304):pass
    require(seen==m['files'],'auxiliary archive differs')
def publish(src,dst):
    h=sha(src)
    if not dst.exists():
        tmp=dst.with_name(dst.name+'.partial-'+uuid.uuid4().hex)
        shutil.copyfile(src,tmp);require(sha(tmp)==h,'copy mismatch');tmp.rename(dst)
    require(sha(dst)==h,'existing archive mismatch')
    return h
def items(a,p):
    files={}
    for x in tree(a.spool):
        if x==p or a.pack in x.parents:continue
        k=x.relative_to(a.spool).as_posix()
        # Exclude only byte-identical published D5 inputs, never generated files.
        rel=x.relative_to(a.root).as_posix() if a.root in x.parents else None
        value=statfile(x)
        if rel in FILES and FILES[rel]==value['sha256']:continue
        files[k]=value
    return files
def require_spool_idle(a):
    # CPU归档只排斥仍使用本私有目录的进程，不阻塞其他任务的GPU。
    owned(a)
    known=[]
    for receipt in a.spool.glob('*/owned-qrenderdoc.json'):
        known.append(read(receipt))
    for receipt in a.spool.glob('*/inside-guard.json'):
        known.extend(read(receipt).get('helpers',[]))
    active=[]
    for row in inventory():
        path=Path(row['path']).resolve() if row.get('path') else None
        if row in known or (path and (path==a.spool or a.spool in path.parents)):
            active.append(row)
        elif 'error' in row and any(row['pid']==x['pid'] for x in known):
            active.append(row)
    require(not active,'Private spool still in use. No process stopped. '+repr(active))
def archive(a):
    p,h=raw(a)
    if not a.failed:
        for phase in ('open','replay'):
            r=read(a.out/(phase+'-result.json'));require(r['passed'] and r['sha256']==h,phase)
    a.pack=a.spool/'archive-work'
    m=dict(raw=statfile(p),rawPath=p.relative_to(a.spool).as_posix(),files=items(a,p),omittedOnlyIdenticalFrozenInputs=True,failedRun=a.failed)
    print('Full raw bytes',m['raw'],'other files',len(m['files']))
    if not a.execute:return
    require_spool_idle(a)
    a.pack.mkdir(exist_ok=True);cleanpath(a.pack)
    r=a.pack/(p.name+'.xz');t=a.pack/'attachments.tar.xz'
    if not r.exists():
        temp=r.with_suffix('.partial-'+uuid.uuid4().hex)
        with p.open('rb') as src,lzma.open(temp,'xb',preset=3) as dst:shutil.copyfileobj(src,dst,4194304)
        temp.rename(r)
    # Rebuild attachments on retry so later replay attempts cannot be lost.
    temp=a.pack/('attachments-'+uuid.uuid4().hex+'.tmp')
    with lzma.open(temp,'xb',preset=3) as dst,tarfile.open(fileobj=dst,mode='w|') as tar:
        for k in m['files']:tar.add(a.spool/k,arcname=k,recursive=False)
    temp.replace(t)
    space(a.out,sum(x.stat().st_size for x in [r,t] if not (a.out/x.name).exists())+128*1024**2)
    m['archives']={x.name:publish(x,a.out/x.name) for x in (r,t)}
    check_archive(a.out/r.name,a.out/t.name,m)
    m['canonicalFullReadbackVerified']=True;save(a.out/'archive.json',m)
    print('Verified canonical archives',m['archives'])
    if a.remove_spool:
        require_spool_idle(a)
        require(read(a.out/'archive.json')==m and items(a,p)==m['files'] and statfile(p)==m['raw'],'spool changed')
        require(all(sha(a.out/k)==v for k,v in m['archives'].items()),'archive changed')
        require(a.spool.parent==TEMP and a.spool.name=='ForestShadow321_'+a.owner['id'],'unsafe target')
        shutil.rmtree(a.spool)
        save(a.out/'cleanup.json',dict(removed=str(a.spool),verified=True))
def owned(a):
    cleanpath(a.spool)
    require(a.spool.parent==TEMP and re.fullmatch('ForestShadow321_[0-9a-f]{32}',a.spool.name),'unsafe spool')
    require(read(a.out/'owner.json')==read(a.spool/'owner.json')==a.owner and a.owner['output']==str(a.out) and a.owner['spool']==str(a.spool),'owner mismatch')
    require(read(a.out/'frozen.json')==F,'snapshot mismatch')
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=['capture','open','replay','archive'])
    p.add_argument('--output',required=True,type=Path,help='Same canonical evidence directory for all phases')
    p.add_argument('--project',type=Path);p.add_argument('--ready',choices=old.MARKERS,default='aim');p.add_argument('--pose')
    p.add_argument('--api-validation',action='store_true');p.add_argument('--event',type=int,default=0);p.add_argument('--full-scan',action='store_true')
    p.add_argument('--capture-script',type=Path,default=old.TOOLS/'RunRenderDocCapture.py')
    p.add_argument('--engine',type=Path,default=old.D5);p.add_argument('--qrenderdoc',type=Path,default=Path('C:/Program Files/RenderDoc/qrenderdoc.exe'))
    p.add_argument('--execute',action='store_true');p.add_argument('--failed',action='store_true',help='Preserve failed run, without asserting replay success')
    p.add_argument('--remove-spool',action='store_true',help='Archive only. Remove owned C spool after verified D readback')
    a=p.parse_args();a.out=a.output.resolve()
    require(old.EV.resolve() in a.out.parents and a.out.drive.upper()=='D:','outer evidence only')
    require(not (a.failed or a.remove_spool) or a.mode=='archive','archive options only')
    cleanpath(TEMP);require(TEMP.drive.upper()=='C:' and '#!sandbox' not in str(TEMP),'real host C temp required')
    require(a.engine.resolve(strict=True)==old.D5.resolve(strict=True),'frozen D5 only')
    a.q=a.qrenderdoc.resolve(strict=True);a.source=a.capture_script.resolve(strict=True)
    if a.mode=='capture':
        require(a.project is not None and not a.out.exists() and a.out.parent.is_dir(),'project and fresh output under existing parent required')
        token=uuid.uuid4().hex;a.spool=TEMP/('ForestShadow321_'+token)
        a.owner=dict(id=token,output=str(a.out),spool=str(a.spool))
    else:
        a.owner=read(a.out/'owner.json');a.spool=TEMP/('ForestShadow321_'+a.owner['id']);owned(a)
        rec=read(a.out/'launch.json')
        require(str(a.source)==rec['source'] and sha(a.source)==rec['sourceSHA'],'Tools drift')
    a.root=a.spool/'Engine'
    print('Real private root',a.root,'C free',shutil.disk_usage(TEMP).free,'D free',shutil.disk_usage(a.out.anchor).free,flush=True)
    if a.execute:require('#!sandbox' not in os.environ.get('TEMP','').lower(),'Run outside redirected sandbox on host')
    with contextlib.ExitStack() as stack:
        if a.execute:
            lock=stack.enter_context((TEMP/'ForestShadow308.lock').open('a+b'));lock.seek(0);msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
            if a.mode=='archive':require_spool_idle(a)
            else:require_idle()
        if a.mode=='capture':capture(a)
        elif a.mode=='archive':archive(a)
        else:inspect(a,a.mode=='open')
if __name__=='__main__':main()
