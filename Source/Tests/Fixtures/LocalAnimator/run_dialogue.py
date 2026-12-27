"""Test an authored dialogue and optional new single-line timelines on a disposable copy."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import uuid

FIXTURE = Path(__file__).resolve().parent
sys.path.insert(0,str(FIXTURE.parent/'LightGoesOn/Shadow308'))
from guard308 import require_idle


def read(path):
    return json.loads(path.read_text('utf-8-sig'))


def save(path,value):
    path.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n','utf-8')


def lua(value):
    if isinstance(value,list):
        return '{'+','.join(map(lua,value))+'}'
    if isinstance(value,dict):
        return '{'+','.join(k+'='+lua(v) for k,v in value.items())+'}'
    return json.dumps(value,ensure_ascii=False)


def uid():
    return str(uuid.uuid4())


def stage(project, config, out, names):
    scene=(project/config['scene']).resolve()
    assert scene.is_relative_to(project/'Scenes')
    doc=read(scene)
    face=(project/config['animator']).parent
    index={read(Path(str(f)+'.meta'))['guid']:f for ext in ('*.vtimeline','*.wav') for f in face.glob(ext)}
    template=read(project/config['lineTemplate'])
    role,=[e for e in doc['entities'] if e['id']==template['bindings'][0]['targetGuid']]
    master,=[c for c in role['components'] if c['type']=='Timeline']
    assert index[master['data']['timeline']['guid']]==project/config['timeline']
    cases=[]
    duration=0
    for filename in [Path(config['timeline']).name]+names:
        path=face/filename
        assert path.is_file() and path.parent==face and path.suffix=='.vtimeline'
        if not cases:
            component=master['id']
        else:
            component=uid()
            parts=[dict(id=uid(),type='Transform',version=1,enabled=True,
                        data=dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),
                   dict(id=component,type='Timeline',version=1,enabled=True,
                        data=dict(timeline=dict(guid=read(Path(str(path)+'.meta'))['guid']),
                                  playOn='Manual',bindingRootMode='World',playRate=1,loopMode='None',loopCount=1,priority=0))]
            doc['entities'].append(dict(id=uid(),name='FaceTest_'+path.stem,parent=None,components=parts))
        timeline=read(path)
        rate=timeline['timebase']['ticksPerSecond']
        end=timeline['durationTicks']
        children=[s for t in timeline['tracks'] if t['type']=='Timeline.SubTimeline' for s in t['sections']]
        rows=[]
        for start,child in ([(s['startTick'],read(index[s['assetGuid']])) for s in children] or [(0,timeline)]):
            audio,=[s for t in child['tracks'] if t['type']=='Timeline.AudioClip' for s in t['sections']]
            animated=any(t['type']=='Timeline.AnimationClip' for t in child['tracks'])
            rows.append(dict(wav=index[audio['assetGuid']].name,guid=audio['assetGuid'],face=animated,
                             start=start,finish=start+audio['durationTicks'],margin=min(rate//8,audio['durationTicks']//4)))
        upper,lower=config.get('lipBones',['FACIAL_C_LipUpper','FACIAL_C_LipLower'])
        cases.append(dict(id=component,lines=rows,finish=end,upper=upper,lower=lower,motion=config.get('lipMotionMeters',.001)))
        duration+=end/rate
    driver=project/'Scripts/_dialogue_probe.lua'
    data=project/'Scripts/_dialogue_cases.lua'
    assert not driver.exists() and not data.exists()
    shutil.copyfile(FIXTURE/'dialogue_play.lua',driver)
    data.write_text('return '+lua(cases),'utf-8')
    role['components'].append(dict(id=uid(),type='Script',version=1,enabled=True,data=dict(
        path='Scripts/'+driver.name,entry='Driver',language='lua',fields=dict(output=(out/'samples.csv').as_posix()))))
    save(scene,doc)
    save(out/'cases.json',cases)
    return duration+len(cases)+35


def main():
    if not __debug__:
        raise ValueError('Assertions required')
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--line',action='append',default=[],help='Additional published child filename in the same face folder')
    args=parser.parse_args()
    out=args.output.resolve()
    c=read(args.profile)
    source=(args.profile.parent/c['project']).resolve()
    assert not out.is_relative_to(source)
    exe=(args.profile.parent/c['engineRoot']/'.build/cmake-win/ForestEngine/Release/ForestEditor.exe').resolve(strict=True)
    require_idle()
    out.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory(prefix='FacePlay_',dir=out.parent) as tmp:
        project=Path(tmp).resolve()
        for name in ('Assets','Scenes','Scripts','ProjectSettings','Library/Artifacts','Library/PipelineCache'):
            if (source/name).is_dir():
                shutil.copytree(source/name, project/name)
        config=read(source/'ForestProject.json')
        config['defaultScene']=c['scene']
        save(project/'ForestProject.json',config)
        seconds=stage(project,c,out,args.line)
        env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
        env.update(FORESTENGINE_AUTOPEN_PROJECT=str(project),FORESTENGINE_AUTOPLAY_SECONDS=str(seconds),
                   FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',
                   FORESTENGINE_AUTOCLOSE_SECONDS=str(seconds+180))
        require_idle()
        with (out/'editor.log').open('wb') as log:
            run=subprocess.run([str(exe)],cwd=exe.parent,env=env,stdout=log,stderr=subprocess.STDOUT,
                               creationflags=subprocess.CREATE_NO_WINDOW,timeout=seconds+240)
    logs=(out/'editor.log').read_text('utf8',errors='replace').splitlines()
    errors=[s for s in logs if re.search(r'\[(ERROR|FATAL)\]|VUID-|Validation Error|Faulted Scripts/',s)]
    observations=[s for s in logs if '[FaceTake]' in s]
    passed=run.returncode==0 and not errors and any('[FaceTake] PASS' in s for s in observations)
    save(out/'result.json',dict(exitCode=run.returncode,passed=passed,errors=errors,observations=observations,
                                 editorSHA256=hashlib.sha256(exe.read_bytes()).hexdigest(),copyRemoved=not project.exists()))
    print(read(out/'result.json'))
    return 0 if passed else 1


if __name__=='__main__':
    sys.exit(main())
