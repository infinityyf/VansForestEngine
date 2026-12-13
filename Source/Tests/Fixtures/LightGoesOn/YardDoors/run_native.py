"""Real hinge impulse probe; inject one owned driver and restore exact source bytes."""
from pathlib import Path
import argparse,hashlib,json,os,re,shutil,subprocess,time,uuid
F=Path(__file__).resolve().parent;W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnYardDoors_20261211';ENGINE=W/'ForestEngine/ForestEngine';EXE=W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
def digest(b):return hashlib.sha256(b).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
    ap=argparse.ArgumentParser();ap.add_argument('--name',required=True);a=ap.parse_args();out=E/a.name;out.mkdir(exist_ok=False)
    busy=subprocess.run(['powershell','-NoProfile','-Command','@(Get-Process ForestEditor -ErrorAction SilentlyContinue | Where-Object {-not $_.HasExited}).Count'],capture_output=True,text=True,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    assert busy.stdout.strip()=='0','Another Editor owns the log; do not close it'
    scene=P/'Scenes/LightGoesOn.json';raw=scene.read_bytes();s=raw.decode('utf-8');code=(F/'native_driver.lua').read_bytes();driver=P/'Scripts/_YardDoorNative.lua';assert not driver.exists()
    # The production NavigationSurface cannot build within its current budget.
    # Disable only that surface in this physics fixture; restore its exact bytes.
    navId='efa2fceb-3db8-555e-aae8-ce299613deff';at=s.index('"'+navId+'"');start=s.rfind('{',0,at);nav,end=json.JSONDecoder().raw_decode(s,start);assert nav['id']==navId and nav['type']=='NavigationSurface'and nav['enabled']
    navBefore=s[start:end];nav['enabled']=False;navTest=json.dumps(nav,ensure_ascii=False,indent=4);s=s[:start]+navTest+s[end:]
    uid=lambda k:str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/YardDoorProbe/'+k))
    ref=lambda g:dict(domain='SceneEntity',guid=g,entityGuid=g)
    host=dict(id=uid('Host'),name='_YardDoorNativeProbe',parent=None,components=[dict(id=uid('Transform'),type='Transform',version=1,enabled=True,data=dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),dict(id=uid('Driver'),type='Script',version=1,enabled=True,data=dict(path='Scripts/_YardDoorNative.lua',entry='Driver',language='lua',fields=dict(office=ref('0cdfdaa6-626c-52a3-b271-04d4e613516a'),warehouse=ref('0bec1bf8-ab9c-5765-97e3-4fd762683403'))))])
    m=re.search(r'\n *\]\s*\}\s*$',s);assert m;addition=',\n'+json.dumps(host,ensure_ascii=False,indent=4);temporary=(s[:m.start()].rstrip()+addition+s[m.start():]).encode('utf-8');assert len(json.loads(temporary)['entities'])==len(json.loads(raw)['entities'])+1
    report=dict(date='2026-12-11',sceneBefore=digest(raw),testScene=digest(temporary),driverSHA256=digest(code),editorSHA256=digest(EXE.read_bytes()),noPlayerMovement=True,noDoorPoseWrites=True,realPhysicsImpulses=True,temporaryNavigationSurfaceDisabled=navId,fullProductionGameplayAccepted=False,errors=[]);proc=None
    config=P/'ForestProject.json';configHash=digest(config.read_bytes());render=P/'ProjectSettings/RenderSettings.json';renderHash=digest(render.read_bytes());log=out/'editor.log';sourceLog=ENGINE/'LOG/ForestEngine.log'
    try:
        assert scene.read_bytes()==raw;driver.write_bytes(code);scene.write_bytes(temporary)
        env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS='40',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='170')
        with log.open('wb')as h:
            proc=subprocess.Popen([str(EXE)],cwd=EXE.parent.parent,env=env,stdout=h,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW);report['pid']=proc.pid;save(out/'run.json',report);print('OWNED_EDITOR',proc.pid,flush=True)
            try:report['exitCode']=proc.wait(timeout=220)
            except subprocess.TimeoutExpired:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
    finally:
        if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
        current=scene.read_bytes()
        if current==temporary:scene.write_bytes(raw)
        elif addition.encode('utf-8')in current:
            clean=current.replace(addition.encode('utf-8'),b'',1);assert clean.count(navTest.encode('utf-8'))==1;clean=clean.replace(navTest.encode('utf-8'),navBefore.encode('utf-8'),1);scene.write_bytes(clean);report['concurrentEditsPreserved']=True
        else:
            report['restorationConflict']=True
        if driver.exists()and driver.read_bytes()==code:driver.unlink()
        meta=Path(str(driver)+'.meta')
        if meta.exists():meta.unlink()
        # stdout belongs to this PID; a shared LOG file can belong to an older run.
        text=log.read_text('utf-8',errors='replace')
        report.update(sceneRestored=digest(scene.read_bytes())==digest(raw),projectUnchanged=digest(config.read_bytes())==configHash,renderSettingsUnchanged=digest(render.read_bytes())==renderHash,normalShutdown='Engine shutdown complete'in text,actualPlay='Automation Play confirmed'in text,editorClosed=proc is None or proc.poll()is not None)
        report['results']=list(dict.fromkeys(re.findall(r'\[YardDoorProbe\] (?:RESULT|PASS) [^\r\n]+',text)));report['hingesPassed']=all('[YardDoorProbe] PASS '+n in text for n in ['office','warehouse'])and'[YardDoorProbe] DONE'in text
        report['errors']=list(dict.fromkeys(l for l in text.splitlines()if re.search(r'\[(ERROR|FATAL)\]|VUID-|Faulted Scripts/',l)));report['hingeScopedPassed']=report['hingesPassed']and report['actualPlay']and report['sceneRestored']and report['normalShutdown']and report.get('exitCode')==0
        report['overallNativePassed']=report['hingeScopedPassed']and not report['errors'];save(out/'run.json',report)
    print(json.dumps(report,ensure_ascii=False),flush=True)
    return 0 if report['hingeScopedPassed']else 1
if __name__=='__main__':raise SystemExit(main())
