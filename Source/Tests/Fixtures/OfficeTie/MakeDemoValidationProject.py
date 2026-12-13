"""生成领带踏步演示的隔离原生夹具；required 参数均显式传递。"""
from pathlib import Path
import argparse
import json
import shutil
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--source-project', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
sys.dont_write_bytecode = True
sys.path.insert(0, str(args.source_project / 'SourceAssets/OfficeMaleTie_20261211'))
from publish_tie import validation, component, uid, write
from publish_demo import animator, attach

validation(args.output)
path = args.output / 'Scenes/Tie.json'
scene = json.loads(path.read_text('utf-8'))
gate, actor = uid('demo-gate'), uid('demo-entry-actor')
for entity, name, x in [(gate, 'DemoDoorFrame', -1), (actor, 'DemoEntryActor', -1.5)]:
    scene['entities'].append(dict(id=entity, name=name, parent=None, components=[
        component(name, 'Transform', dict(position=[x,.025,0], rotation=[0,0,0,1], scale=[1,1,1]))]))
attach(scene, gate)
scene['entities'].append(dict(id=uid('demo-native'), name='DemoNativeDriver', parent=None, components=[
    component('demo-native-transform', 'Transform', dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),
    component('demo-native-script', 'Script', dict(language='lua',path='Scripts/demo_native.lua',entry='Driver',fields={}))]))
for e in scene['entities']:
    for c in e['components']:
        if c['type'] == 'DirectionalLight': c['data']['intensity'] = 2
write(path, scene)
write(args.output / 'Assets/Characters/OfficeMale/OfficeMale.vanimator', animator())
shutil.copy2(args.source_project / 'Scripts/office_male_tie_demo.lua', args.output / 'Scripts/office_male_tie_demo.lua')
for file in ['test_demo.lua','demo_native.lua']:
    shutil.copy2(Path(__file__).with_name(file), args.output / 'Scripts' / file)
(args.output / 'Scripts/demohall_runtime.lua').write_text('return {is_game_started=function()return true end}', 'utf-8')
(args.output / 'Scripts/warehouse_observer.lua').write_text("return {actor=function()return {object=vans.find_object('DemoEntryActor')}end}", 'utf-8')
print('DEMO_VALIDATION_READY', args.output)
