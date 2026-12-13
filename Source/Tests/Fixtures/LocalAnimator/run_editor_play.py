"""Exercise the production Editor Play lifecycle on the original role, then remove only the fixture delta."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys
import uuid

workspace = Path('D:/WorkSpace/ForestEngine')
project = workspace / 'LightGoesOnSliceDemoProject'
requested_output = Path(sys.argv[1])
evidence = requested_output if requested_output.is_absolute() else workspace / 'EngineDoc/07_Evidence/Animation/LocalAnimator_20261211' / requested_output
evidence.mkdir(exist_ok=False)
scene = project / 'Scenes/LightGoesOn.json'
script = project / 'Scripts/__local_animator_editor_verify.lua'
source = Path(__file__).with_name('editor_play.lua')
exe = workspace / 'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
role = 'eaee199a-55f9-52f7-9b58-d36da034a752'
component = str(uuid.uuid4())
sha = lambda data: hashlib.sha256(data).hexdigest()
busy = subprocess.run(['powershell', '-NoProfile', '-Command',
    'Get-Process -Name ForestEditor,ForestRuntime,GameLauncher -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id'],
    capture_output=True, text=True).stdout.strip()
assert not busy, ('Existing application is left untouched', busy)
assert not script.exists(), 'Fixture script path is already occupied'

def find_role(raw):
    decoder = json.JSONDecoder()
    cursor = raw.index('[', raw.index('"entities"')) + 1
    while True:
        while raw[cursor].isspace() or raw[cursor] == ',': cursor += 1
        value, size = decoder.raw_decode(raw[cursor:])
        if value['id'] == role: return cursor, size, value
        cursor += size

original = scene.read_bytes()
raw = original.decode('utf-8')
start, size, old_role = find_role(raw)
old_role_text = raw[start:start+size]
new_role = json.loads(json.dumps(old_role))
# Verify the current authored repeat policy without replacing it with a one-shot.
timeline_id = '6aefba0c-b053-5462-897a-a041d09a44f7'
config = next(c['data'] for c in new_role['components'] if c['id'] == timeline_id)
assert config['playOn'] == 'Awake' and config['loopMode'] == 'Loop' and config['loopCount'] == 2147483647
new_role['components'].append(dict(id=component, type='Script', version=1, enabled=True,
    data=dict(path='Scripts/'+script.name, language='lua', entry='LocalAnimatorEditorVerify', fields={})))
staged = (raw[:start]+json.dumps(new_role, ensure_ascii=False, indent=2)+raw[start+size:]).encode('utf-8')
env = {k:v for k,v in os.environ.items() if not k.startswith(('FORESTENGINE_GPU_PROFILE_', 'FORESTENGINE_AUTOPLAY_', 'FORESTENGINE_EDITOR_PREVIEW_CAMERA_'))}
env.update(FORESTENGINE_AUTOPEN_PROJECT=str(project), FORESTENGINE_AUTOCLOSE_SECONDS='300',
    FORESTENGINE_AUTOPLAY_SECONDS='36', FORESTENGINE_AUTOPLAY_CYCLES='2', FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='3',
    FORESTENGINE_AUTOPLAY_CAMERA_POSE='9.34 1.68 -4.55 0 48.65 0',
    FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(evidence), FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',
    FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES='20', FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES='8',
    FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1', FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='0',
    VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation')
result = dict(sceneBeforeSHA256=sha(original), originalEntity=role, temporaryComponent=component,
    fixtureOnly=True, purpose='Formal Editor Play-Stop-Play, public Timeline transport and independently moving original body/face')
try:
    script.write_bytes(source.read_bytes())
    scene.write_bytes(staged)
    with (evidence/'stdout.log').open('w', encoding='utf-8') as stdout, (evidence/'stderr.log').open('w', encoding='utf-8') as stderr:
        process = subprocess.Popen([str(exe)], cwd=exe.parent, env=env, stdout=stdout, stderr=stderr,
            creationflags=subprocess.CREATE_NO_WINDOW)
        result.update(pid=process.pid, exeSHA256=sha(exe.read_bytes()))
        (evidence/'launch.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        print('EDITOR_FACE_STARTED', process.pid, flush=True)
        result['exitCode'] = process.wait()
finally:
    current = scene.read_bytes().decode('utf-8')
    cursor, length, current_role = find_role(current)
    current_role['components'] = [c for c in current_role['components'] if c['id'] != component]
    restored_role = old_role_text if current_role == old_role else json.dumps(current_role, ensure_ascii=False, indent=2)
    scene.write_bytes((current[:cursor]+restored_role+current[cursor+length:]).encode('utf-8'))
    # Exact fixture file only. Do not remove any generated user assets or restore an entire stale scene.
    if script.exists() and script.read_bytes() == source.read_bytes(): script.unlink()
    result['sceneRestoredExactly'] = sha(scene.read_bytes()) == sha(original)
    result['temporaryComponentRemoved'] = all(c['id'] != component for c in find_role(scene.read_bytes().decode('utf-8'))[2]['components'])
    result['temporaryScriptRemoved'] = not script.exists()
    (evidence/'completion.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
log = (evidence/'stdout.log').read_text(encoding='utf-8', errors='replace')
result['functionalPassCount'] = log.count('[LocalAnimatorEditor] PASS')
result['editorPlayConfirmedCount'] = log.count('Automation Play confirmed:')
result['editorStopCount'] = log.count('Automation Stop requested;')
result['gpuValidationMessages'] = log.count('VUID-')
result['captureFiles'] = [p.name for p in evidence.glob('*.png')]
result['audioSeekFailed'] = 'Audio Clip seek failed' in log
result['status'] = 'PASS' if result['exitCode']==0 and result['functionalPassCount']==2 and result['sceneRestoredExactly'] and result['temporaryScriptRemoved'] and not result['audioSeekFailed'] else 'FAIL'
(evidence/'completion.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
print(json.dumps(result, indent=2), flush=True)
assert result['status']=='PASS', result
