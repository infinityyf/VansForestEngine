"""场景、脚本、资产完整独立副本，不向源项目写入测试数据。"""
from pathlib import Path
import argparse
import json
import shutil
import uuid

parser = argparse.ArgumentParser()
parser.add_argument('--source-project', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
target = args.output.resolve()
target.mkdir(parents=True, exist_ok=True)
for name in ['Scripts', 'ProjectSettings']:
    shutil.copytree(args.source_project / name, target / name, dirs_exist_ok=True)
shutil.copy2(args.source_project / 'ForestProject.json', target / 'ForestProject.json')
shutil.copytree(args.source_project / 'Assets', target / 'Assets', dirs_exist_ok=True)
# 已有产物作为同源冷启动缓存复制；源项目没有产物时仍可正常生成。
cache = args.source_project / 'Library/Artifacts'
if cache.exists():
    shutil.copytree(cache, target / 'Library/Artifacts', dirs_exist_ok=True)
scene = json.loads((args.source_project/'Scenes/LightGoesOn.json').read_text('utf-8'))
for e in scene['entities']:
    for c in e['components']:
        if c['type']=='Script' and c['data'].get('path')=='Scripts/constrained_tie.lua':
            c['data']['fields']['diagnostics']=True
uid=lambda name:str(uuid.uuid5(uuid.NAMESPACE_URL,'office-tie-demo-formal:'+name))
scene['entities'].append(dict(id=uid('entity'),name='OfficeTieDemoValidationOnly',parent=None,components=[
    dict(id=uid('transform'),type='Transform',version=1,enabled=True,data=dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),
    dict(id=uid('driver'),type='Script',version=1,enabled=True,data=dict(language='lua',path='Scripts/demo_formal_native.lua',entry='Driver',fields={}))]))
(target/'Scenes').mkdir(exist_ok=True)
(target/'Scenes/LightGoesOn.json').write_text(json.dumps(scene,ensure_ascii=False,indent=2),'utf-8')
shutil.copy2(Path(__file__).with_name('demo_formal_native.lua'),target/'Scripts/demo_formal_native.lua')
print('FORMAL_DEMO_VALIDATION_READY', target)
