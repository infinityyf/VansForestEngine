"""Controlled native Editor/WGC entry. Default only describes the intended run.

--execute requires this actual thread's stage3 lease, published candidate hashes,
one matching runtime and no other native session. Never uses UI automation.
"""
from pathlib import Path
import argparse, hashlib, json, os, re, subprocess, sys, time
sys.dont_write_bytecode=True
from prepare_native import HERE, check_lease, json_bytes, load, make, sha

ERROR=re.compile(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-[A-Za-z0-9]|Script.{0,60}faulted|\[WarehouseInteraction\].*"kind"\s*:\s*"FAIL"',re.I)
PREFIX='[WarehouseInteraction] '
# Coordinator's explicit stage3 matching-build instruction supersedes the old
# project OpenEditor snapshot default. This is one shared build, never copied.
APPROVED_EDITOR_RELATIVE='ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
APPROVED_EDITOR_SHA256='366a624cce74981240fbdd731527fa0abc68b30521b5facf1337d8a25dad8fb5'


def process_inventory():
    names='ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender'
    command=f'Get-Process -Name {names} -ErrorAction SilentlyContinue | Select-Object Id,ProcessName,Path | ConvertTo-Json -Compress'
    result=subprocess.run(['powershell','-NoProfile','-Command',command],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
    # Get-Process returns1 when none of these names exist. CIM is never used.
    if result.stdout.strip():return json.loads(result.stdout)
    assert result.returncode in [0,1],result.stderr
    return []


def stop_recorder(recorder):
    if not recorder:return None
    if recorder.poll()is None:
        try:recorder.stdin.write(b'q\n');recorder.stdin.flush()
        except (BrokenPipeError,OSError):pass
        try:return recorder.wait(timeout=12)
        except subprocess.TimeoutExpired:
            recorder.terminate();return recorder.wait(timeout=8)
    return recorder.returncode


def capture_metrics(path,media_root):
    sys.path.insert(0,str(media_root))
    import av
    import numpy as np
    count=0;first=None;last=None;previous=None;changed=0;maximum_gap=0.;longest_still=0;still=0
    with av.open(str(path))as container:
        stream=container.streams.video[0];width,height=stream.width,stream.height
        for frame in container.decode(video=0):
            count+=1;pts=float(frame.time or 0)
            if first is None:first=pts
            if last is not None:maximum_gap=max(maximum_gap,pts-last)
            last=pts
            sample=np.asarray(frame.to_image().resize((192,108)),dtype=np.int16)
            if previous is not None:
                delta=float(np.abs(sample-previous).mean())
                if delta>.05:changed+=1;still=0
                else:still+=1;longest_still=max(longest_still,still)
            previous=sample
    duration=max(0.,(last or 0)-(first or 0))
    assert count>=90 and duration>=3.,'Recorder did not produce a continuous video interval'
    assert maximum_gap<.25,'Recorder has a large PTS gap'
    assert changed>=20,'WGC video appears frozen/unchanging; inspect original record'
    return {'frames':count,'durationSeconds':duration,'width':width,'height':height,'maxPtsGapSeconds':maximum_gap,
            'changedAdjacentThumbnails':changed,'longestStillAdjacentFrames':longest_still,
            'scope':'Continuity screen only; GUI changes can affect pixels. Visual/action naturalness acceptance remains OPEN.'}


def restore_config(path,original,temporary,report):
    current=path.read_bytes()
    if current==temporary:path.write_bytes(original)
    else:
        now=json.loads(current.decode('utf-8-sig'));before=json.loads(original.decode('utf-8-sig'))
        ours=json.loads(temporary.decode('utf-8-sig'))
        normalized=lambda d:{k:v for k,v in d.items()if k not in ['defaultScene','lastOpenedAt']}
        if now.get('defaultScene')==ours['defaultScene']and normalized(now)==normalized(before):path.write_bytes(original)
        elif now.get('defaultScene')==ours['defaultScene']:
            # Preserve unexpected unrelated edits; remove our own default only.
            now['defaultScene']=before['defaultScene'];path.write_bytes(json_bytes(now));report['configUnexpectedChangesPreserved']=True
    report['configRestored']=path.read_bytes()==original


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project',type=Path,required=True);parser.add_argument('--case',required=True);parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--runtime-root',type=Path,required=True);parser.add_argument('--execute',action='store_true')
    parser.add_argument('--resource-manifest',type=Path,help='Explicit coordinated resource scope for the next native trial; default is the frozen player manifest')
    args=parser.parse_args();project=args.project.resolve();workspace=project.parent
    args.runtime_root=args.runtime_root.resolve()
    case=next(c for c in load(HERE/'native_cases.json')['cases']if c['id']==args.case)
    media_root=workspace/'.scratch/WarehouseSequenceMedia'
    ffmpeg=media_root/'imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
    exe=args.runtime_root/'Release/ForestEditor.exe'
    description={'date':'2026-12-05','type':'Controlled stage3 native run plan','state':'NOT_EXECUTED','case':case,
                 'editor':str(exe),'expectedEditorSHA256':APPROVED_EDITOR_SHA256,
                 'runtimeAuthority':'Coordinator stage3 explicit shared official matching build; supersedes old OpenEditor Snapshot default',
                 'ffmpeg':str(ffmpeg),'sameProjectScene':'Scenes/WarehouseInteraction_Stage3_Test.json',
                 'input':'Scoped in-engine H/L/F/S+Alt shim; original F manager/activation request; HUD shell excluded; no OS/UI simulation',
                 'capture':'WGC exact owned HWND; wait until first frames before gate; one continuous full-window clip, no retiming/generated frames',
                 'naturalnessAcceptance':'OPEN'}
    if not args.execute:
        args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_bytes(json_bytes(description));print(json.dumps(description));return
    lease=check_lease(project)
    busy=process_inventory();assert not busy,f'Another native session is running: {busy}'
    assert exe.exists()and ffmpeg.exists(),'Use the existing matched runtime/media tools; no dependency copy is allowed'
    assert exe.resolve()==(workspace/APPROVED_EDITOR_RELATIVE).resolve(),'Use coordinator-approved shared build directly; no runtime copies'
    assert sha(exe.read_bytes())==APPROVED_EDITOR_SHA256,'Shared Editor fingerprint changed; coordinator must identify the matching build before launch'
    evidence_root=workspace/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Interaction'
    media_bytes=sum(p.stat().st_size for p in evidence_root.rglob('*')if p.is_file()and p.suffix.lower()in ['.mp4','.png','.jpg'])
    assert media_bytes+12*1048576<=256*1048576,'Package media budget requires removal of own redundant temporary media before another run'
    manifest_path=args.resource_manifest.resolve()if args.resource_manifest else project/'SourceAssets/WarehouseInteraction_20261205/candidate_manifest.json'
    manifest=load(manifest_path)
    description['resourceManifest']=str(manifest_path)
    for row in manifest['files']:
        path=project/row['path'];assert path.exists()and sha(path.read_bytes())==row['sha256'],f'B production publication not ready: {row["path"]}'
    assert 'function M.character_restricted('in(project/'Scripts/demohall_runtime.lua').read_text(encoding='utf-8-sig'),'A approved runtime API not published'
    generated=load(project/'SourceAssets/WarehouseInteraction_20261205/native_generated_manifest.json')
    assert generated['case']['id']==case['id'],'Materialize this exact case under B lease first'
    for row in generated['outputs']:
        assert sha((project/row['path']).read_bytes())==row['sha256'],'Generated fixture drift: '+row['path']
    # A run owns one new evidence folder. Never overwrite a prior native result.
    out=args.output.resolve();out.mkdir(parents=True,exist_ok=False)
    config=project/'ForestProject.json';original=config.read_bytes();doc=json.loads(original.decode('utf-8-sig'))
    doc['defaultScene']=description['sameProjectScene'];temporary=json_bytes(doc)
    (out/'original_project_config.json').write_bytes(original)
    gate=out/'recording.ready';video=out/'native_window.mp4'
    environment={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
    environment.update(FORESTENGINE_AUTOPEN_PROJECT=str(project),FORESTENGINE_AUTOPLAY_SECONDS=str(case['maxRecordSeconds']+12),
                       FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS=str(case['maxRecordSeconds']+50),
                       FORESTENGINE_WAREHOUSE_CAPTURE_GATE=str(gate),FORESTENGINE_WAREHOUSE_ABORT=str(out/'abort.request'))
    report=dict(description,state='RUNNING',lease=lease,startUnix=time.time(),editorSHA256=sha(exe.read_bytes()),editorClosed=False,
                productionSceneSHA256=sha((project/'Scenes/LightGoesOn.json').read_bytes()),events=[],errors=[],computerUse=False)
    report['storageBudget']={'existingMediaBytes':media_bytes,'packageMediaLimitBytes':256*1048576,'videoLimitBytes':11*1048576,'maxKeyframes':6}
    (out/'plan.json').write_bytes(json_bytes(description));(out/'run.json').write_bytes(json_bytes(report))
    proc=None;recorder=None;log_offset=0;error_offset=0;deadline=time.monotonic()+120;record_start=None;gate_written=False;stopping_record=False
    try:
        config.write_bytes(temporary)
        with (out/'stdout.log').open('wb')as stdout,(out/'stderr.log').open('wb')as stderr,\
             (out/'recorder.log').open('wb')as rec_log,(out/'recorder_progress.log').open('wb')as progress:
            # Re-read immediately before the process mutation.
            check_lease(project);assert not process_inventory(),'Native session appeared before launch'
            proc=subprocess.Popen([str(exe)],cwd=args.runtime_root,env=environment,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
            report['editorPid']=proc.pid;report['editorExecutable']=str(exe.resolve());print('OWNED_EDITOR_PID',proc.pid,flush=True)
            status_path=workspace/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Interaction/status.json'
            status=load(status_path);status.update(state='STAGE3_NATIVE_RUNNING',editorPid=proc.pid,editorClosed=False);status_path.write_bytes(json_bytes(status))
            while proc.poll()is None:
                text=(out/'stdout.log').read_text(encoding='utf-8',errors='replace')
                end=text.rfind('\n')+1;added=text[log_offset:end];log_offset=end
                for line in added.splitlines():
                    if ERROR.search(line):report['errors'].append({'unix':time.time(),'line':line})
                    if PREFIX in line:
                        payload=line.split(PREFIX,1)[1]
                        try:event=json.loads(payload)
                        except json.JSONDecodeError:continue
                        event['observedUnix']=time.time();report['events'].append(event)
                error_text=(out/'stderr.log').read_text(encoding='utf-8',errors='replace')
                end=error_text.rfind('\n')+1
                for line in error_text[error_offset:end].splitlines():
                    if ERROR.search(line):report['errors'].append({'unix':time.time(),'line':line})
                error_offset=end
                if recorder is None and any(e['kind']=='fixture_ready'for e in report['events']):
                    check_lease(project)
                    # Process query only: no window activation, placement or input.
                    found=subprocess.run(['powershell','-NoProfile','-Command',f'(Get-Process -Id {proc.pid}).MainWindowHandle'],capture_output=True,text=True,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
                    handle=int(found.stdout.strip());assert handle>0,'Owned native Editor HWND missing'
                    report['capturedHwnd']=handle;record_start=time.monotonic();report['recordStartUnix']=time.time()
                    command=[str(ffmpeg),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={handle}:max_framerate=30:capture_cursor=0',
                             '-vf','hwdownload,format=bgra','-t',str(case['maxRecordSeconds']),'-c:v','libx264','-preset','veryfast','-crf','25',
                             '-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(video)]
                    recorder=subprocess.Popen(command,stdin=subprocess.PIPE,stdout=progress,stderr=rec_log,creationflags=subprocess.CREATE_NO_WINDOW)
                    report['recorderPid']=recorder.pid
                if recorder is not None:
                    progress_text=(out/'recorder_progress.log').read_text(encoding='utf-8',errors='replace')
                    frames=[int(n)for n in re.findall(r'^frame=(\d+)\s*$',progress_text,re.M)]
                    if not gate_written and frames and max(frames)>=3:
                        check_lease(project)
                        gate.write_text('WGC captured>=3 frames; native test input may start\n',encoding='utf-8');gate_written=True;report['gateUnix']=time.time()
                    if recorder.poll()is not None and recorder.returncode!=0:report['errors'].append({'line':'WGC recorder failed','exit':recorder.returncode})
                    if video.exists()and video.stat().st_size>11*1048576 and not stopping_record:
                        report['errors'].append({'line':'Per-run video budget reached; stopped own recorder and retained failure clip'})
                    if report['errors']and not stopping_record:
                        report['recorderExit']=stop_recorder(recorder);stopping_record=True
                    elif any(e['kind']=='CASE_RESULT'for e in report['events'])and not stopping_record:
                        report['recorderExit']=stop_recorder(recorder);stopping_record=True
                    elif recorder.poll()is not None and not stopping_record:
                        if not any(e['kind']=='CASE_RESULT'for e in report['events']):report['errors'].append({'line':'Video duration ended without CASE_RESULT'})
                        stopping_record=True
                if time.monotonic()>deadline:
                    report['errors'].append({'line':'Owned Editor exceeded controlled timeout; forced termination is failure evidence'})
                    proc.terminate();report['forcedTermination']=True;proc.wait(timeout=15);break
                # Error detection is immediate; let existing bounded autoPlay
                # execute its normal Stop/Close path instead of UI interaction.
                if report['errors']and not report.get('firstErrorPrinted'):
                    (out/'abort.request').write_text('Native/recorder failure; release fixture input and own interaction.\n',encoding='utf-8')
                    print('NATIVE_FAILURE',report['errors'][0],flush=True);report['firstErrorPrinted']=True
                time.sleep(.08)
            report['exitCode']=proc.wait(timeout=10);report['editorClosed']=True
            if recorder is not None and not stopping_record:report['recorderExit']=stop_recorder(recorder)
        combined=(out/'stdout.log').read_text(encoding='utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text(encoding='utf-8',errors='replace')
        for line in combined.splitlines():
            if ERROR.search(line)and not any(e.get('line')==line for e in report['errors']):report['errors'].append({'line':line})
        report['nativeResultReceived']=any(e['kind']=='CASE_RESULT'for e in report['events'])
        report['normalExit']=report['exitCode']==0 and not report.get('forcedTermination',False)
        report['vmaZeroObserved']=bool(re.search(r'\[VMA\].*\ballocations=0\b',combined))
        if not report['vmaZeroObserved']:report['errors'].append({'line':'Native VMA allocations=0 shutdown receipt missing'})
        if video.exists():
            report['videoSHA256']=sha(video.read_bytes())
            try:report['videoContinuity']=capture_metrics(video,media_root)
            except Exception as exc:report['errors'].append({'line':'Capture continuity check: '+str(exc)})
        else:report['errors'].append({'line':'No continuous native window video'})
        report['state']='NATIVE_RECORDED_REVIEW_OPEN'if report['nativeResultReceived']and report['normalExit']and not report['errors']else'FAILED_OR_INCOMPLETE'
    except BaseException as exc:
        report['errors'].append({'line':'Runner exception: '+repr(exc)});report['state']='FAILED_OR_INCOMPLETE'
        if recorder is not None:report['recorderExit']=stop_recorder(recorder)
        if proc is not None and proc.poll()is None:
            # Only our Popen child can be stopped here. Never enumerate/kill
            # other sessions. An emergency forced exit is explicitly a failure.
            proc.terminate();proc.wait(timeout=15);report['forcedTermination']=True
        report['editorClosed']=proc is None or proc.poll()is not None
        raise
    finally:
        restore_config(config,original,temporary,report)
        report['endUnix']=time.time();report['nativeAcceptance']='OPEN_REQUIRES_VIDEO_REVIEW'
        report['productionSceneUnchanged']=report['productionSceneSHA256']==sha((project/'Scenes/LightGoesOn.json').read_bytes())
        if not report['configRestored']or not report['productionSceneUnchanged']:
            report['errors'].append({'line':'Protected config or main scene did not match closeout baseline'})
            report['state']='FAILED_OR_INCOMPLETE'
        with (out/'events.jsonl').open('w',encoding='utf-8')as stream:
            for event in report['events']:stream.write(json.dumps(event,ensure_ascii=False)+'\n')
        counts={}
        for event in report['events']:counts[event['kind']]=counts.get(event['kind'],0)+1
        report['eventCounts']=counts;report['eventFile']='events.jsonl';report.pop('events')
        (out/'run.json').write_bytes(json_bytes(report))
        status_path=workspace/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Interaction/status.json'
        status=load(status_path);status.update(state=report['state'],editorPid=report.get('editorPid'),editorClosed=report['editorClosed'],latestNativeRun=str(out/'run.json'))
        status.setdefault('nativeEvidence',[]).append(str(out/'run.json'));status_path.write_bytes(json_bytes(status))
        print(json.dumps({k:report.get(k)for k in ['state','exitCode','normalExit','configRestored','editorClosed','nativeResultReceived','nativeAcceptance']}),flush=True)


if __name__=='__main__':main()

