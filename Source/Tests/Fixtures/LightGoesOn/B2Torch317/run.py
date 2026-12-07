"""Four isolated real-player torch views. Default reads only. No production writes."""
from pathlib import Path
import argparse,copy,hashlib,json,os,shutil,subprocess
SRC=Path(__file__).resolve().parents[5];R=SRC.parents[1]
S=R/'.scratch/LightGoesOnPixelRebuild_20261203/NativeCandidate'
F=R/'RuntimeSnapshots/RendererD5_Scene280_20261204';E=R/'EngineDoc/07_Evidence/Projects/LightGoesOnRefinement_20261203/B2Torch317'
read=lambda p:json.loads(p.read_text('utf-8-sig'))
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
enc=lambda d:(json.dumps(d,ensure_ascii=False,indent=2)+'\n').encode('utf8')
def guard():
    q=subprocess.run(['powershell','-NoProfile','-Command',"$ErrorActionPreference='Stop';Get-Process | Where-Object {$_.ProcessName -match '^(Forest.*|GameLauncher.*|.*renderdoc.*)$'} | Select-Object Id,ProcessName | ConvertTo-Json -Compress"],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW,check=True)
    assert not q.stdout.strip(),q.stdout
def run(job,execute):
    d=read(R/'.scratch/B2Torch309/AxisCorrection/Ready'/job/'scene_delta.json');scene=S/'Scenes/LightGoesOn.json';original=scene.read_bytes()
    assert sha(scene)==d['sceneSHA256'] and not d['errors']
    for item in d['dependencies']:
        assert item['passSHA'] and sha(S/item['path'])==item['expected']
    src=SRC/'Source/Tests/Fixtures/LightGoesOn/B2Torch309/Runtime/Scripts/b2_torch309.lua';dst=S/'Scripts/b2_torch309.lua'
    assert sha(src)=='cced27b3f4835b54c075f1a2ed74a23f3815418348023a5c8b5f3f44f497a598'
    if dst.exists():assert sha(dst)==sha(src)
    s=read(scene)
    for row in d['changes']:
        c=next(c for e in s['entities'] if e['id']==row['entityGuid'] for c in e['components'] if c['id']==row['componentGuid']);assert c['type']==row['componentType'];obj=c
        for key in row['fieldPath'][:-1]:obj=obj[key]
        assert obj[row['fieldPath'][-1]]==row['old'];obj[row['fieldPath'][-1]]=copy.deepcopy(row['new'])
    fog=next(c for e in s['entities'] if e['id']=='cd33d8f2-b522-514f-8b49-36487e97c7e9' for c in e['components'] if c['type']=='LocalVolumetricFog')
    assert fog['data']['anisotropy']==.25;fog['data']['anisotropy']=.5
    if not execute:print(json.dumps(dict(job=job,status='CPU_READY_NATIVE_NOT_RUN',sourceSHA=sha(scene),changes=len(d['changes']),localFogG=.5)));return
    guard();out=E/job;out.mkdir(parents=True,exist_ok=False);(out/'scene_before.json').write_bytes(original)
    (out/'delta309.json').write_bytes(enc(d));(out/'runner_source.txt').write_bytes(Path(__file__).read_bytes())
    ours=None;result=dict(job=job,passed=False);newScript=not dst.exists()
    try:
        if newScript:shutil.copy2(src,dst)
        scene.write_bytes(enc(s));ours=sha(scene)
        plan=dict(mode='play',giMode='clipmapDDGI',endAfterAcceptedFrames=1804,events=[],captures=[dict(afterAcceptedFrames=f,display=True,giViews=False) for f in [900,1800]])
        (out/'event_plan.json').write_bytes(enc(plan));env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')};env['FORESTENGINE_AUTOPLAY_CAMERA_POSE']=d['observer']['envAUTOPLAY_CAMERA_POSE']
        guard();subprocess.run(['python',str(SRC/'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'),'--editor',str(F/'Release/ForestEditor.exe'),'--engine',str(F),'--project',str(S),'--output',str(out/'native'),'--mode','play','--timeout','200','--gi-event-plan',str(out/'event_plan.json')],cwd=R,env=env,check=True)
        native=read(out/'native/profile-validation.json');log=(out/'native/stdout.log').read_text('utf-8-sig',errors='replace')
        rows=[x for x in log.splitlines() if '[B2Torch309]' in x];fail=[x for x in log.splitlines() if '[Torch158] event=FAIL ' in x or '[B2Torch309] event=READINESS_LOST' in x]
        result.update(native=native,actualSceneSHA256=ours,observations=rows,failures=fail)
        result['passed']=native['passed'] and native['normal_shutdown'] and native['allocations_zero'] and not native['errors'] and not fail and any('event=READY_GAMEPLAY ' in x for x in rows) and any('event=OBSERVATION_COMPLETE ' in x for x in rows)
    finally:
        result['restored']=sha(scene)==ours
        if result['restored']:scene.write_bytes(original)
        if newScript:
            result['scriptRestored']=sha(dst)==sha(src)
            if result['scriptRestored']:dst.unlink()
        (out/'result.json').write_bytes(enc(result))
        assert result['restored'],'Preserved unknown parallel changes'
    assert result['passed'],str(out/'result.json')
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--job',action='append',choices=['outside_off','outside_on','receipt_off','receipt_on']);p.add_argument('--execute',action='store_true');a=p.parse_args()
    for job in a.job or ['outside_off','outside_on','receipt_off','receipt_on']:run(job,a.execute)
