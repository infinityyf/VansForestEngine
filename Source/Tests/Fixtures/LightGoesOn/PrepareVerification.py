"""生成独立验证场景，默认主场景及游戏脚本不被替换。"""
from pathlib import Path
import argparse,json,shutil,uuid,copy
p=argparse.ArgumentParser();p.add_argument('--project',type=Path,required=True);p.add_argument('--survey-only',action='store_true');p.add_argument('--gi-event-output',type=Path);args=p.parse_args()
root=args.project.resolve();scene=json.loads((root/'Scenes/LightGoesOn.json').read_text('utf-8'))
scene['name']='Light Goes On - native verification'
scene['entities'].append({'id':str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/native-driver')),'name':'NativeVerificationDriver','parent':None,'components':[
    {'id':str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/native-driver/transform')),'type':'Transform','version':1,'enabled':True,'data':{'position':[0,0,0],'rotation':[0,0,0,1],'scale':[1,1,1]}},
    {'id':str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/native-driver/script')),'type':'Script','version':1,'enabled':True,'data':{'path':'Scripts/_slice_verification.lua','entry':'Driver','language':'lua','fields':{}}}]})
(root/'Scenes/Verification.json').write_text(json.dumps(scene,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
shutil.copy2(Path(__file__).with_name('NativeDriver.lua'),root/'Scripts/_slice_verification.lua')
scene['name']='Light Goes On - lighting verification'
occluder=copy.deepcopy(next(e for e in scene['entities']if e['name']=='U01_G2_WorkLight_Housing'))
occluder['name']='LightingTestOccluder';occluder['id']=str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/test-light-occluder'))
for c in occluder['components']:
    c['id']=str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/test-light-occluder/'+c['type']))
    if c['type']=='Transform':c['data'].update(position=[38.15,-10,-10.8],scale=[.8,.2,.8])
scene['entities'].insert(len(scene['entities'])-1,occluder)
scene['entities'][-1]['components'][-1]['data']['path']='Scripts/_slice_lighting_verification.lua'
driver=Path(__file__).with_name('LightingDriver.lua').read_text('utf-8')
if args.survey_only:
    lines=driver.splitlines();matches=[i for i,l in enumerate(lines)if l.startswith('local sequence=')];assert len(matches)==1
    lines[matches[0]]="local sequence={'wall_spot_baseline','wall_spot_occluder','wall_spot_restore','concept_window','concept_sink','concept_g2','concept_warehouse','concept_enemy_crouched','concept_enemy_standing','done'}"
    driver='\n'.join(lines)+'\n'
(root/'Scripts/_slice_lighting_verification.lua').write_text(driver,encoding='utf-8')
(root/'Scenes/LightingVerification.json').write_text(json.dumps(scene,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
print('VERIFICATION_SCENE_READY; default scene unchanged')
# Native Editor GI observer uses actual published light identities, with distinct
# accepted-frame boundaries for each edit. It restores all edits before exit.
names=['Dusk_U01_SensorLight_Entry','Dusk_U01_SensorLight_NW','Dusk_Walkway_SensorLight','U01_G2_WorkLight']
ids={e['name']:e['id']for e in scene['entities']if e['name']in names}
kinds={e['name']:next('point'if c['type']=='PointLight'else'spot'for c in e['components']if c['type']in ['PointLight','SpotLight'])for e in scene['entities']if e['name']in names}
assert len(ids)==4
events=[]
for start in [900,1800]:
    for offset,name in enumerate(names):
        events.append(dict(afterAcceptedFrames=start+offset,entityGuid=ids[name],kind=kinds[name],
                           **({'intensity':0.0}if start==900 else{'restore':True})))
plan=dict(mode='preview',giMode='fixedWorldDDGI',endAfterAcceptedFrames=2600,
          captureGeometryParticipation=True,events=events,
          captures=[dict(afterAcceptedFrames=f,display=True,giViews=True)for f in [899,1699,2590]])
(args.gi_event_output or Path(__file__).with_name('GILightEvents.json')).write_text(json.dumps(plan,indent=2)+'\n',encoding='utf-8')
