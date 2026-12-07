"""唯一项目的小型 Stage2 测试场景；只改临时场景/QA资产，绝不覆盖主场景。"""
from pathlib import Path
import os,argparse,copy,hashlib,json,math,shutil,uuid
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
A=P/'SourceAssets/WarehouseEnemy_20261205'
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Enemy'
def guid(n):return str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/WarehouseEnemyNative/'+n))
def save(p,j):p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def component(n,t,data):return dict(id=guid(n+'/'+t),type=t,version=1,enabled=True,data=data)
def main():
 lease=json.loads((E.parent/"coordination.json").read_bytes())["editorLease"]
 assert lease["ownerThreadId"]==os.environ["CODEX_THREAD_ID"] and "Enemy AI" in lease["scope"]
 ap=argparse.ArgumentParser();ap.add_argument('--case',default='normal',choices=['normal','miss','interrupt_early','interrupt_late','release_range','reset','startstop','turn90','turn180','safe_gate','burst','cover','flank','east','west','unreachable','crouch','original','disable','burst_right','cross','path_reset','brake']);a=ap.parse_args()
 source=P/'Scenes/LightGoesOn.json';raw=source.read_bytes();scene=json.loads(raw);byid={e['id']:e for e in scene['entities']};byname={e['name']:e for e in scene['entities']}
 # Current main already owns both socket bindings and Locomotor. Suppress story direction only in this focused scene.
 runtime=byname['WarehouseSequence_Runtime']
 runtime['components']=[c for c in runtime['components'] if c['type']!='Script']
 assert byname['HC_Aim_l_1']['parent']['kind']=='socket' and byname['HC_Aim_r_1']['parent']['kind']=='socket'
 assert any(c['id']=='10185cbf-2be0-5196-8179-f8ca1eafd2a3' for c in byname['U01_FiberHost_TownJacket']['components'])
 # 只设置每条专项的初始作者站位；测试中没有检查点传送。
 player=byname['SurvivalCharacter'];pt=next(c for c in player['components']if c['type']=='Transform')['data']
 pt['position']=[33.35,.04,-11.35]
 if a.case=='startstop':pt['position']=[32.8,.04,-11.35]
 if a.case=='brake':pt['position']=[30.7,.04,-11.35]
 if a.case=='original':pt['position']=[26.1067,.04,-10.7163]
 if a.case=='flank':
  # Approach from behind in the clear southern aisle. The initial facing is authored once.
  pt['position']=[32.3,.04,-11.4]
  host=next(c for c in byname['U01_FiberHost_TownJacket']['components'] if c['type']=='Transform')['data']
  host.update(position=[35.15,.03,-11.4],rotation=[0,.70710678,0,.70710678])
 if a.case in ('east','west','unreachable','crouch'):
  x={'west':29.5,'crouch':34.8,'unreachable':35.0}.get(a.case,35.5)
  pt['position']=[x,.04,-8.0]
  host=next(c for c in byname['U01_FiberHost_TownJacket']['components'] if c['type']=='Transform')['data']
  host.update(position=[x,.03,-11.1],rotation=[0,0,0,1])
 if a.case=='unreachable':
  # Real box stack above the navigable floor. Initial fixture placement only.
  pt['position']=[33.54,1.91,-9.5]
  host.update(position=[33.54,.03,-11.45],rotation=[0,0,0,1])
 if a.case in ('disable','path_reset'):
  pt['position']=[35.5,.04,-8.]
  host=next(c for c in byname['U01_FiberHost_TownJacket']['components'] if c['type']=='Transform')['data']
  host.update(position=[35.5,.03,-11.1],rotation=[0,0,0,1])
 # 基础动作专项关闭额外 PP；保留原曝光/GI，稳定仓灯，不改正式配置。
 pp=scene['settings']['postProcess']
 for name in ['bloom','dof','motionBlur','chromaticAberration','vignette','filmGrain']:pp[name]['enable']=False
 # 战斗专项只用正式 MainCamera/CameraFollow；保留角色真实移动和瞄准参考。
 driver='WarehouseEnemyNative_Driver';scene['entities'].append(dict(id=guid(driver),name=driver,parent=None,components=[component(driver,'Transform',dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),component(driver,'Script',dict(path='Scripts/WarehouseEnemyNative_Driver.lua',entry='Driver',language='lua',fields={'scenario':a.case,'runtimeSource':str(P/'Scripts/demohall_runtime.lua'),'ownershipFixture':str(F/'ControlOwnership.lua')}))]))
 wash=copy.deepcopy(byname['U01_G2_WorkLight']);wash['id']=guid('ObservationWash');wash['name']='WarehouseEnemyNative_ObservationWash'
 for c in wash['components']:
  c['id']=guid('ObservationWash/'+c['type'])
  if c['type']=='Transform':c['data']['position']=[35.7,2.8,-10.2]
  elif c['type']=='SpotLight':c['data'].update(color=[1,1,1],intensity=4.0,radius=4)
 scene['entities'].append(wash)
 nav=A/'navigation-scene-delta.json'
 if nav.exists():
  surface=json.loads(nav.read_bytes())['entity']
  if surface['id'] not in byid:scene['entities'].append(surface)
 save(P/'Scenes/WarehouseEnemy_Stage2Native.json',scene)
 shutil.copy2(F/'native_driver.lua',P/'Scripts/WarehouseEnemyNative_Driver.lua')
 assert hashlib.sha256(source.read_bytes()).hexdigest()==hashlib.sha256(raw).hexdigest()
 save(A/'native-fixture.json',dict(scenario=a.case,mainSceneSha256=hashlib.sha256(raw).hexdigest(),testScene='Scenes/WarehouseEnemy_Stage2Native.json',entityCount=len(scene['entities']),runtimeTeleports=False,hitInjection=False,extraPostprocessing=False))
 shutil.copy2(A/'native-fixture.json',E/'native-fixture.json')
 print(json.dumps({'prepared':a.case,'entities':len(scene['entities']),'mainSceneUnchanged':True}))
if __name__=='__main__':main()
