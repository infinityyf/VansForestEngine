"""逐个固定机位使用引擎内部 DisplayCapture，退出恢复临时角色起点。"""
import argparse, hashlib, json, math, os, pathlib, subprocess, traceback, uuid

p = argparse.ArgumentParser(description=__doc__)
for name in ['engine','editor','project','output']:
    p.add_argument('--'+name,type=pathlib.Path,required=True)
p.add_argument('--actor-at-window',action='store_true')
p.add_argument('--play',action='store_true')
p.add_argument('--only',nargs='+')
a = p.parse_args()
a.output.mkdir(parents=True,exist_ok=False)
scene = a.project/'Scenes/LightGoesOn.json'
original = scene.read_bytes()
modified = None
report = dict(passed=False,scope='Native fixed-camera GPU display readbacks; no performance acceptance',
    originalSceneSha256=hashlib.sha256(original).hexdigest(),views=[])
process = None
driver = a.project/'Scripts/_GlassGameplayFixture.lua'
driver_bytes = None
views = [
    ('front_far',[12.4,1.8,6.0],[12.4,1.7,0]),
    ('front_near',[12.4,1.65,2.0],[12.4,1.7,0]),
    ('left_oblique',[9.5,1.65,1.4],[12.4,1.7,0]),
    ('right_oblique',[15.6,1.65,1.4],[12.4,1.7,0]),
    ('close_left',[11.3,1.65,0.75],[12.4,1.7,0]),
    ('close_right',[13.5,1.65,0.75],[12.4,1.7,0]),
    ('interior',[12.4,1.7,-2.0],[12.4,1.7,0]),
    ('interior_oblique',[14.6,1.7,-1.5],[12.4,1.7,0]),
]
if a.only:
    assert set(a.only) <= {v[0] for v in views}, 'Unknown fixed view'
    views = [v for v in views if v[0] in a.only]
def publish():
    (a.output/'run.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
try:
    if a.actor_at_window or a.play:
        doc = json.loads(original.decode('utf-8-sig'))
    if a.actor_at_window:
        actor = next(e for e in doc['entities'] if e['name']=='SurvivalCharacter')
        transform = next(c for c in actor['components'] if c['type']=='Transform')['data']
        report['originalActorPosition'] = transform['position']
        transform['position'] = [11.9,0.0215,1.1]
    if a.play:
        assert not driver.exists(), 'The temporary gameplay driver path is already owned'
        driver_bytes = pathlib.Path(__file__).with_name('GlassGameplayDriver.lua').read_bytes()
        driver.write_bytes(driver_bytes)
        (a.output/'driver_executed.lua.txt').write_bytes(driver_bytes)
        host = next(e for e in doc['entities'] if e['name']=='WarehouseSequence_Runtime')
        host['components'].append(dict(id=str(uuid.uuid5(uuid.NAMESPACE_URL,'Forest/GlassGameplayFixture')),
            type='Script',version=1,enabled=True,data=dict(path='Scripts/_GlassGameplayFixture.lua',
            language='lua',entry='Driver',fields={})))
    if a.actor_at_window or a.play:
        modified = (json.dumps(doc,ensure_ascii=False,indent=2)+'\n').encode('utf-8')
        scene.write_bytes(modified)
    for name,position,target in views:
        out = a.output/name
        out.mkdir()
        x,y,z = [b-c for b,c in zip(target,position)]
        rotation = [math.degrees(math.atan2(y,math.hypot(x,z))),math.degrees(math.atan2(z,x)),0]
        env = {k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
        env.update(FORESTENGINE_AUTOPEN_PROJECT=str(a.project),FORESTENGINE_AUTOCLOSE_SECONDS='100',
            FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(out),FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',
            FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES='2',FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES='8',
            FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1',
            VK_LOADER_LAYERS_DISABLE='VK_LAYER_KHRONOS_validation')
        env.pop('VK_INSTANCE_LAYERS',None)
        pose = ' '.join(str(v) for v in position+rotation)
        if a.play:
            env.update(FORESTENGINE_AUTOPLAY_SECONDS='90',
                FORESTENGINE_AUTOPLAY_CAMERA_POSE=pose)
        else:
            env['FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE'] = pose
        row = dict(name=name,position=position,rotation=rotation)
        report['views'].append(row)
        publish()
        with (out/'stdout.log').open('wb') as stdout, (out/'stderr.log').open('wb') as stderr:
            process = subprocess.Popen([str(a.editor)],cwd=a.editor.parent.parent,env=env,
                stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
            row['pid'] = process.pid
            publish()
            row['exitCode'] = process.wait(timeout=145)
        images = list(out.glob('*.png'))
        row['images'] = [f.name for f in images]
        text = (out/'stdout.log').read_text(encoding='utf-8-sig',errors='replace')+'\n'+(out/'stderr.log').read_text(encoding='utf-8-sig',errors='replace')
        row['normalShutdown'] = 'Engine shutdown complete' in text
        row['actualGameplay'] = '[GlassGameplay] CONTROL_READY actualGameplay=true' in text
        row['errors'] = [line for line in text.splitlines() if '[ERROR]' in line or 'VUID-' in line]
        row['completed'] = row['exitCode']==0 and bool(images) and row['normalShutdown'] and not row['errors'] and (not a.play or row['actualGameplay'])
        publish()
        assert row['completed'], 'Native GPU display capture failed for '+name
    report['passed'] = all(v['completed'] for v in report['views'])
except BaseException:
    report['error'] = traceback.format_exc()
finally:
    if process and process.poll() is None:
        process.terminate()
        process.wait(timeout=20)
    if modified is not None:
        assert scene.read_bytes()==modified, 'Concurrent scene edit; restore only the temporary actor field manually'
        scene.write_bytes(original)
    if driver_bytes is not None:
        assert driver.read_bytes()==driver_bytes, 'Temporary driver changed outside this fixture'
        driver.unlink()
    report['sceneRestored'] = scene.read_bytes()==original
    publish()
raise SystemExit(0 if report['passed'] and report['sceneRestored'] else 1)
