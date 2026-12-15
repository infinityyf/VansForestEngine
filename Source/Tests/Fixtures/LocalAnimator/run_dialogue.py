"""Use a temporary full-scene asset and the existing Release Editor Play path."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

ROOT = Path('D:/WorkSpace/ForestEngine')
PROJECT = ROOT/'LightGoesOnSliceDemoProject'
FIXTURE = Path(__file__).resolve().parent
sys.path.insert(0,str(FIXTURE.parent/'LightGoesOn/Shadow308'))
from guard308 import require_idle

def write(path,value):
    path.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')

def close_owned(process):
    api=ctypes.WinDLL('user32')
    callback=ctypes.WINFUNCTYPE(ctypes.c_bool,ctypes.c_void_p,ctypes.c_void_p)
    @callback
    def visit(window,_):
        pid=ctypes.c_ulong()
        api.GetWindowThreadProcessId(ctypes.c_void_p(window),ctypes.byref(pid))
        if pid.value==process.pid: api.PostMessageW(ctypes.c_void_p(window),0x10,0,0)
        return True
    api.EnumWindows(visit,0)

parser=argparse.ArgumentParser()
parser.add_argument('--output',type=Path,required=True)
args=parser.parse_args()
out=args.output.resolve()
assert ROOT/'EngineDoc/07_Evidence' in out.parents
require_idle()
out.mkdir(parents=True,exist_ok=False)
config=PROJECT/'ForestProject.json'
original=config.read_bytes()
production=PROJECT/'Scenes/LightGoesOn.json'
scene_before=production.read_bytes()
scene=PROJECT/'Scenes/_OfficeDialogue_Verification.json'
script=PROJECT/'Scripts/_office_dialogue_verify.lua'
assert not scene.exists() and not script.exists()
doc=json.loads(scene_before)
role=next(v for v in doc['entities'] if v['id']=='eaee199a-55f9-52f7-9b58-d36da034a752')
publication=json.loads((out.parent/'publication.json').read_text('utf-8'))
for line,component_id in zip(publication['lines'][1:],['977c6665-33c9-4701-8a68-797283051ff8','0cc78932-4e15-41a6-88ee-63653fa5fbe0']):
    # Timeline is a singleton per entity; independent test players use separate owners.
    owner=dict(id=component_id[:-1]+'a',name='DialogueFixture_'+line['name'],parent=None,
        components=[dict(id=component_id[:-1]+'b',type='Transform',version=1,enabled=True,
            data=dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),
            dict(id=component_id,type='Timeline',version=1,enabled=True,data=dict(
            timeline=dict(guid=line['guid']),playOn='Manual',bindingRootMode='World',playRate=1,loopMode='None',loopCount=1,priority=0))])
    doc['entities'].append(owner)
role['components'].append(dict(id='fa0d96b5-fd53-43c9-9940-6eb30b803301',type='Script',version=1,enabled=True,data=dict(
    path='Scripts/'+script.name,entry='Driver',language='lua',fields=dict(output=(out/'samples.csv').as_posix()))))
project_config=json.loads(original)
project_config['defaultScene']='Scenes/'+scene.name
exe=ROOT/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
env={k:v for k,v in os.environ.items() if not k.startswith(('FORESTENGINE_','VK_INSTANCE_LAYERS'))}
env.update(FORESTENGINE_AUTOPEN_PROJECT=str(PROJECT),FORESTENGINE_AUTOPLAY_SECONDS='52',
    FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOCLOSE_SECONDS='200')
process=None
report={}
try:
    write(scene,doc)
    shutil.copyfile(FIXTURE/'dialogue_play.lua',script)
    write(config,project_config)
    staged=config.read_bytes()
    require_idle()
    with (out/'stdout.log').open('wb') as stdout,(out/'stderr.log').open('wb') as stderr:
        process=subprocess.Popen([str(exe)],cwd=exe.parent,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
        write(out/'launch.json',dict(pid=process.pid,exe=str(exe),exeSHA256=hashlib.sha256(exe.read_bytes()).hexdigest(),scene='temporary full production scene copy',options={k:v for k,v in env.items() if k.startswith('FORESTENGINE_')}))
        print('OFFICE_DIALOGUE_EDITOR_STARTED',process.pid,flush=True)
        start=time.monotonic()
        while process.poll() is None:
            log=(out/'stdout.log').read_text('utf-8',errors='replace')
            if '[OfficeDialogue] PASS' in log or '[ERROR]' in log or 'Faulted Scripts/' in log or time.monotonic()-start>170:
                close_owned(process)
                break
            time.sleep(.5)
        code=process.wait(30)
    log=(out/'stdout.log').read_text('utf-8',errors='replace')
    errors=[line for line in log.splitlines() if re.search(r'\[(ERROR|FATAL)\]|VUID-|Validation Error|Faulted Scripts/',line)]
    report=dict(exitCode=code,passed='[OfficeDialogue] PASS' in log,errors=errors,
        observations=[line for line in log.splitlines() if '[OfficeDialogue]' in line])
    write(out/'result.json',report)
finally:
    if process and process.poll() is None:
        close_owned(process)
        process.wait(30)
    assert config.read_bytes()==staged,'Concurrent project configuration change; refuse overwrite'
    config.write_bytes(original)
    scene.unlink()
    script.unlink()
    for path in (Path(str(scene)+'.meta'),Path(str(script)+'.meta')):
        if path.exists(): path.unlink()
    write(out/'restore.json',dict(projectConfigExact=config.read_bytes()==original,productionSceneExact=production.read_bytes()==scene_before,temporaryFilesRemoved=not scene.exists() and not script.exists()))
print(json.dumps(report,ensure_ascii=False,indent=2))
assert report.get('passed') and not report['errors'], report
