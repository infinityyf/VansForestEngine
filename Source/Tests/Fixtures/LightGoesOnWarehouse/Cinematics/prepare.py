"""WarehouseSequence stage 1: scoped assets and scene, never overwrite main scene."""
from pathlib import Path
import copy, hashlib, json, math, uuid

W=Path('D:/WorkSpace/ForestEngine')
P=W/'LightGoesOnSliceDemoProject'
F=Path(__file__).parent
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Cinematics'
def guid(n): return str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/WarehouseSequence/'+n))
def save(p,v):
 p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def component(n,t,d): return dict(id=guid(n+'/'+t),type=t,version=1,enabled=True,data=d)
def transform(n,p): return component(n,'Transform',dict(position=p,rotation=[0,0,0,1],scale=[1,1,1]))
def entity(n,cs): return dict(id=guid(n),name=n,parent=None,components=cs)
base=P/'Scenes/LightGoesOn.json';raw=base.read_bytes();scene=json.loads(raw.decode('utf-8-sig'))
assert hashlib.sha256(raw).hexdigest()=='f872064fe3d644fe19090466b8766f05dd720b2bec05ed7b3490cbcb398f1fe9'
template=json.loads((W/'DemoHall2Project/Assets/Cinematics/TownArrival_Handoff.vtimeline').read_text())
main=next(e for e in scene['entities'] if e['name']=='MainCamera')
shots=[
 ('I1',[26.70,.75,-11.00],[29.35,1.35,-11.35],40,6),
 ('I2',[38.40,1.50,-10.65],[29.35,1.05,-11.35],40,6),
 ('H1',[28.8,1.8,-11.3],[30.899,1.60,-13.061],40,0),
 ('E1',[31.50,1.62,-11.75],[30.80,1.45,-13.04],34,0),
 ('E2',[34.20,1.65,-12.20],[36.62,.85,-10.18],46,0)]
bindings=[copy.deepcopy(template['bindings'][0])]
manifest=[]
for name,p,target,fov,roll in shots:
 n='WarehouseSequence_'+name
 e=entity(n,[transform(n,p)])
 scene['entities'].append(e)
 bindings.append(dict(id='binding-'+name,displayName=n,kind='SceneEntity',targetGuid=e['id'],componentGuid=guid(n+'/Transform'),componentType='transform',assetGuid='',assetPath='',scenePathHint=n,required=True))
 dx,dy,dz=[target[i]-p[i] for i in range(3)]
 rot=[math.degrees(math.atan2(dy,math.hypot(dx,dz))),math.degrees(math.atan2(dz,dx)),roll]
 manifest.append(dict(shot=name,entityGuid=e['id'],position=p,target=target,rotation=rot,verticalFov=fov,roll=roll))
timeline_ids={}
definitions=[('Entry',7.8,[('I1',0,2.2,0),('I2',2.2,7.8,.55)]),('Hint',1.4,[('H1',0,1.4,.22)]),('Ending',4.2,[('E1',0,2.5,0),('E2',2.5,4.2,.3)])]
definitions += [('Photo_'+s[0],60,[(s[0],0,60,0)]) for s in shots]
for name,duration,segments in definitions:
 t=copy.deepcopy(template);ticks=round(duration*60000)
 t.update(durationTicks=ticks,playbackRange=dict(startTick=0,endTick=ticks),workRange=dict(startTick=0,endTick=ticks),bindings=bindings,tracks=[],markers=[])
 for shot,start,end,out in segments:
  tr=copy.deepcopy(template['tracks'][1]);tr['id']='track-'+shot;tr['name']=shot
  ext=tr['extensionData'];ext.update(cameraBindingId='binding-'+shot,blendOutDurationTicks=round(out*60000),cutMode='Cut')
  sec=tr['sections'][0];sec.update(id='section-'+shot,name=shot,startTick=round(start*60000),durationTicks=round((end-start)*60000),sourceInTick=0,sourceOutTick=round((end-start)*60000),extensionData=copy.deepcopy(ext))
  t['tracks'].append(tr)
  lens=copy.deepcopy(template['tracks'][0]);lens.update(id='lens-'+shot,name=shot+' lens',bindingId='binding-'+shot)
  ls=lens['sections'][0];ls.update(id='lens-section-'+shot,startTick=round(start*60000),durationTicks=round((end-start)*60000),sourceOutTick=round((end-start)*60000))
  for ch in ls['channels']:
   ch['id']='channel-'+shot+'-'+ch['name']
   for i,key in enumerate(ch['keys']):key['id']='key-'+shot+'-'+ch['name']+'-'+str(i)
   for key in ch['keys']:key['value']=next(x[3]for x in shots if x[0]==shot)if ch['name']=='fieldOfView'else .1
  t['tracks'].insert(-1,lens)
 t['metadata']=dict(displayName='WarehouseSequence '+name+' PREVIS',description='Stage 1 camera/blocking only; not final body/contact acceptance.',tags=['WarehouseSequence','Previs'])
 asset=P/('Assets/Cinematics/WarehouseSequence/WarehouseSequence_'+name+'.vtimeline')
 save(asset,t);save(Path(str(asset)+'.meta'),dict(guid=guid('asset/'+name),importer='TimelineImporter',version=1,settings={},subAssets={}))
 n='WarehouseSequence_'+name+'Timeline';timeline_ids[name]=guid(n+'/Timeline')
 scene['entities'].append(entity(n,[transform(n,[0,0,0]),component(n,'Timeline',dict(timeline={'guid':guid('asset/'+name)},playOn='Manual',bindingRootMode='World',loopMode='None',loopCount=1,playbackSpeed=1,restoreStateOnStop=True,bindingOverrides=[],parameters={}))]))
# Actor blocking is an explicit fixture initial pose, never a gameplay teleport.
player=next(e for e in scene['entities'] if e['name']=='SurvivalCharacter')
pt=next(c for c in player['components'] if c['type']=='Transform')['data']
pt['position']=[29.35,.04,-11.35];pt['rotation']=[-.5,-.5,-.5,.5]
n='WarehouseSequence_PrevisDriver'
scene['entities'].append(entity(n,[transform(n,[0,0,0]),component(n,'Script',dict(path='Scripts/WarehouseSequence_PrevisDriver.lua',entry='Driver',language='lua',fields={}))]))
save(P/'Scenes/WarehouseSequence_Previs.json',scene)
switch=copy.deepcopy(scene)
next(c for e in switch['entities'] if e['name']=='SurvivalCharacter'for c in e['components']if c['type']=='Transform')['data']['position']=[30.30,.04,-12.14]
next(c for e in switch['entities']if e['name']=='SurvivalCharacter'for c in e['components']if c['type']=='Transform')['data']['rotation']=[0,.7071067811865476,.7071067811865476,0]
next(c for e in switch['entities']if e['name']=='WarehouseSequence_PrevisDriver'for c in e['components']if c['type']=='Script')['data']['fields']={'switchOnly':True}
save(P/'Scenes/WarehouseSequence_SwitchPrevis.json',switch)
save(F/'shots.json',dict(shots=manifest,timelines=timeline_ids))
driver=(F/'driver.lua').read_text('utf-8')
driver=driver.replace('@TIMELINES@','{'+','.join('['+json.dumps(k)+']='+json.dumps(v)for k,v in timeline_ids.items())+'}')
lines=[]
for shot in manifest:
 p,r=shot['position'],shot['rotation'];lines.append("{name='WarehouseSequence_%s',p={x=%s,y=%s,z=%s},r={x=%s,y=%s,z=%s}},"%(shot['shot'],*p,*r))
driver=driver.replace('@SHOTS@','\n'.join(lines))
(P/'Scripts/WarehouseSequence_PrevisDriver.lua').write_text(driver,'utf-8')
save(E/'authoring_manifest.json',dict(date='2026-12-05',type='Stage1 camera previs candidate',status='NATIVE_PENDING',baselineSha256=hashlib.sha256(raw).hexdigest(),entityCount=len(scene['entities']),shots=manifest,timelines=timeline_ids,scope='New unreferenced assets and isolated scene only. No production scene publication.',supersedes=None))
print('Prepared',len(shots),'shots;',len(scene['entities']),'entities')
