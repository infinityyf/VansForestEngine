import json,uuid,math
from pathlib import Path
import os,shutil,subprocess,sys
from metrics import read
# 参数依次为独立项目副本、结果目录名、引擎二进制目录、控制器源码、可选视角。
# 只在显式标记过的验证副本写入驱动，正式项目和输入源码只读。
fixture=Path(__file__).resolve().parent
root=Path(sys.argv[1]).resolve()
if not (root/'.locomotion_test_copy').is_file():
 raise RuntimeError('Use an isolated project copy with .locomotion_test_copy')
out=root/sys.argv[2]
if out.resolve().parent!=root:
 raise RuntimeError('Result directory must be under the test copy')
exe=Path(sys.argv[3]).resolve()/'ForestContractTests.exe'
src=Path(sys.argv[4]).resolve()
mode=sys.argv[5] if len(sys.argv)>5 else 'wide'
assert mode in ('wide','metrics','rates','original','feet','footdata','footrates')
out.mkdir()
os.chdir(root)
render=Path('ProjectSettings/RenderSettings.json')
settings=json.loads(render.read_bytes())
settings['outputResolution'].update(width=1280,height=720)
settings['upscaler'].update(backend='Off',quality='NativeAA')
render.write_text(json.dumps(settings,ensure_ascii=False),encoding='utf8')
p=Path('Scenes/LightGoesOn.json')
d=json.loads(p.read_bytes())
if mode in ('metrics','rates','footdata','footrates'):
 # 数值回放快于音频设备的真实时钟，仅在验证场景里关闭一次性脚步声。
 for entity in d['entities']:
  for component in entity['components']:
   if component.get('type')=='Script' and component['data'].get('entry')=='Footsteps':
    component['enabled']=False
def guid(n):return str(uuid.uuid5(uuid.NAMESPACE_DNS,'lgotest1222'+n))
def box(n,l,r,h,angle=0):
 t=math.radians(angle)
 a={'position':[(l+r)/2+math.sin(t)*.15,h-.15*math.cos(t),42],'rotation':[0,0,math.sin(t/2),math.cos(t/2)],'scale':[1,1,1]}
 b={'name':n,'bodyType':'static','colliderType':'box','boxExtents':[(r-l)/2/math.cos(t),.15,6],'shapeOffset':[0,0,0],'layer':'Environment','material':{'staticFriction':.8,'dynamicFriction':.65,'restitution':0}}
 d['entities'].append(dict(id=guid(n),name=n,parent=None,components=[dict(id=guid(n+k),type=k,version=1,enabled=True,data=v) for k,v in [('Transform',a),('Physics',b)]]))
box('ProbeTop',36,43,12)
box('ProbeStep',34,36,11.85)
box('ProbeSlope',31,34,11.85-1.5*math.tan(math.radians(8)),8)
box('ProbeBase',20,31,11.85-3*math.tan(math.radians(8)))
if mode in ('rates','footrates'):
 box('ProbeWall',36.7,36.95,12.3)
 wall=d['entities'][-1]['components']
 wall[0]['data']['position'][1]=13.5
 wall[1]['data']['boxExtents'][1]=1.5
if mode=='wide':
 for e in d['entities']:
  for c in e['components']:
   if e['name']=='MainCamera' and c['data'].get('entry')=='CameraFollow':
    c['data']['fields'].update(lookHeight=.97,distance=3.3,shoulderOffset=.18)
 d['settings']['postProcess']['exposure']['exposureCompensation']=3.7
if mode=='feet':
 d['settings']['postProcess']['exposure']['exposureCompensation']=3.7
Path('Scenes/Verification.json').write_text(json.dumps(d,ensure_ascii=False),encoding='utf8')
code=src.read_text(encoding='utf8').rstrip()
assert code.endswith('return M')
probe=(fixture/'probe.lua').read_text(encoding='utf8')
if mode in ('feet','footdata','footrates'):
 probe=probe.rstrip().removesuffix('return M')+'\n'+(fixture/'foot_probe.lua').read_text(encoding='utf8')
Path('Scripts/leon_survival_controller.lua').write_text(code.removesuffix('return M')+'\nlocal captureFrames='+('true' if mode in ('wide','original','feet') else 'false')+'\n'+probe,encoding='utf8')
shutil.copy2(fixture/('rates.lua' if mode in ('rates','footrates') else 'probe_cases.lua'),'Scripts/probe_cases.lua')
with (out/'run.log').open('wb') as log:
 result=subprocess.run([exe,'--light-goes-on-locomotion-gpu',root,out],stdout=log,stderr=subprocess.STDOUT,
     env=dict(os.environ,VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation',ALSOFT_DRIVERS='null'),
     creationflags=subprocess.CREATE_NO_WINDOW,timeout=600)
result.check_returncode()
rows=read(out)
if mode in ('feet','footdata','footrates'):
 from foot_metrics import project
 project(out)
assert rows.stage.iloc[-1]=='finished' and (mode=='feet' or rows.stage.nunique()>=25)
print(rows.groupby('stage',sort=False).agg({'v':'max','ground':'min','gap':['min','max'],'base':'first'}).round(4))
