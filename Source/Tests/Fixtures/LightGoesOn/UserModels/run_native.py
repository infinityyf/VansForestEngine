"""同一正式项目的增量候选事务；只复用已存在的原生窗口采集/正常输入路径。"""
from pathlib import Path
import importlib.util,json,hashlib,sys,copy,os
import numpy as np
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/UserModelReplacement_20261207';E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207';F=Path(__file__).parent
sys.path.insert(0,str(S));from asset_io import Glb
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
def make_driver():
 base=(F.parent/'EnemyKimodo/native_driver.lua').read_text('utf-8').replace("self:log('DONE scenario='","self:log('COMBAT_DONE scenario='");g=Glb(S/'candidate/TownJacketLOD0.glb');v,n,u,j,w,f=g.geometry(0);s=np.load(S/'character_skin.npz');source=s['sourceV'][s['sourceIds']];data={}
 for side,sign in [('l',1),('r',-1)]:
  ii=np.flatnonzero((source[:,1]<.012)&(source[:,0]*sign>0));points=np.c_[v[ii],np.ones(len(ii))]@g.ibm[g.names.index('foot_'+side)].T;points=np.unique(np.round(points[:,:3],5),axis=0);data[side]=points.tolist()
 def luav(a):return '{'+','.join(luav(x)if isinstance(x,list)else str(float(x))for x in a)+'}'
 rig=read(S/'candidate/Assets/Crowd/CitySample/TownJacket.vanimrig');up={h:next(c for c in rig['contacts']if c['footBone']=='foot_'+h)['soleNormalLocal']for h in ['l','r']}
 body='local footData={l='+luav(data['l'])+',r='+luav(data['r'])+'}\nlocal footUp={l='+luav(up['l'])+',r='+luav(up['r'])+'}\n'+r'''
local inheritedUpdate=D.on_update
local inheritedStart=D.on_start
local inheritedDestroy=D.on_destroy
function D:on_start()
 inheritedStart(self)
 self.follow=require('camera_follow');self.originalFollow=self.follow.update
 local owner=self
 self.diagnosticFollow=function(state,sample,dt,query)
  if not owner.closeMode then return owner.originalFollow(state,sample,dt,query)end
  local e=owner.enemy:get_transform();local p=e:get_position();local a=owner.closeClock/6*2*math.pi+math.rad(e:get_rotation().y)
  local target={x=p.x,y=p.y+.93,z=p.z};local dx,dz=math.sin(a),math.cos(a);local radius=1.65
  local hit=vans.physics_query.raycast({origin=target,direction={x=dx,y=0,z=dz},distance=radius,collision_layer='Camera',ignored_transform_id=owner.enemy:get_transform_id(),include_static=true,include_dynamic=false,include_controllers=false,include_triggers=false})
  if hit then radius=math.max(.7,math.min(radius,hit.distance-.13))end
  local camera={x=target.x+dx*radius,y=target.y,z=target.z+dz*radius}
  return camera,{x=0,y=math.deg(math.atan(target.z-camera.z,target.x-camera.x)),z=0}
 end
 self.follow.update=self.diagnosticFollow
end
local function rotate(q,p)
 local x,y,z=p[1],p[2],p[3];local tx,ty,tz=2*(q.y*z-q.z*y),2*(q.z*x-q.x*z),2*(q.x*y-q.y*x)
 return{x=x+q.w*tx+q.y*tz-q.z*ty,y=y+q.w*ty+q.z*tx-q.x*tz,z=z+q.w*tz+q.x*ty-q.y*tx}
end
function D:on_update(dt)
 inheritedUpdate(self,dt)
 if self.done then
  self.keys={};self.closeClock=(self.closeClock or 0)+dt;self.closeMode=self.closeClock<6
  if not self.closeLogged then self.closeLogged=true;self.diagnosticFov=self.cam:get_fov();self.cam:set_fov(90);vans.log('[UserModelNative] DIAGNOSTIC_CLOSE_ARC actual production pose; camera only; diagnostic FOV90')end
  if self.closeClock>=6 and not self.closeFinished then self.closeFinished=true;self.cam:set_fov(self.diagnosticFov);self:log('DONE scenario='..self.scenario..' closeArc=true')end
 end
 self.footClock=(self.footClock or 0)+dt
 if self.footClock<.10 or not exists(self.gatePath)then return end
 self.footClock=0
 local anim=self.enemy:get_anim_comp();local owner=self.enemy:get_transform();local rows={}
 for _,h in ipairs({'l','r'})do
  local b=anim:get_bone_component_transform('foot_'..h)
  if b then
   local low=1e9
   for _,p in ipairs(footData[h])do
    local q=rotate(b.rotation,p)
    local world=owner:transform_point({x=b.position.x+q.x,y=b.position.y+q.y,z=b.position.z+q.z});low=math.min(low,world.y)
   end
   local p=anim:get_bone_world_position('foot_'..h)
   local hit=vans.physics_query.raycast({origin={x=p.x,y=p.y+.35,z=p.z},direction={x=0,y=-1,z=0},distance=1.4,collision_layer='Player',ignored_transform_id=self.enemy:get_transform_id(),include_static=true,include_dynamic=false,include_controllers=false,include_triggers=false})
   local up=rotate(b.rotation,footUp[h])
   rows[#rows+1]=string.format('%s sole=%.6f ground=%.6f clear=%.6f upY=%.6f ankleY=%.6f',h,low,hit and p.y+.35-hit.distance or -999,hit and low-(p.y+.35-hit.distance)or -999,up.y,p.y)
  end
 end
 vans.log('[UserModelNative] FEET phase='..tostring(S.phase)..' clip='..tostring(S.enemyController and S.enemyController.enemyClip)..' loco='..tostring(S.locomotion and S.locomotion.state)..' locoTime='..tostring(S.locomotion and S.locomotion.time)..' '..table.concat(rows,' '))
end
function D:on_destroy()
 if self.follow and self.follow.update==self.diagnosticFollow then self.follow.update=self.originalFollow end
 if self.diagnosticFov then self.cam:set_fov(self.diagnosticFov)end
 inheritedDestroy(self)
end
'''
 assert base.count('return{Driver=D}')==1
 (F/'native_driver.lua').write_text(base.replace('return{Driver=D}',body+'\nreturn{Driver=D}'),'utf-8')
def main():
 make_driver();patch=read(S/'scene_patch.json');manifest=read(S/'runtime_manifest.json');root=S/'candidate/Runtime'
 wanted=[]
 for item in manifest:
  path=item['path']
  if path in ['Assets/Crowd/CitySample/TownJacketLOD0.glb','Assets/Crowd/CitySample/TownJacket.vanimrig','Assets/Crowd/CitySample/TownJacket.vanimator','Assets/HandCombat/Fibers/PalmBloom.glb','Assets/Slice/Materials/Mat_Enemy_WetRaincoat.mat']or'/EnemyMeshy_'in path or'/HandFiber'in path:wanted.append(item)
 original={};scene=P/'Scenes/LightGoesOn.json';originalScene=scene.read_bytes();d=json.loads(originalScene.decode('utf-8-sig'));changes=[]
 for e in d['entities']:
  for c in e['components']:
   if c['id']==patch['bodyRendererBefore']['id']:
    assert c==patch['bodyRendererBefore'];changes.append((e['id'],c['id'],copy.deepcopy(c)));c.clear();c.update(copy.deepcopy(patch['bodyRendererAfter']))
  if any(c['type']=='Script'and c['data'].get('path')=='Scripts/palm_filament.lua'for c in e['components']):
   c=next(c for c in e['components']if c['type']=='ModelRenderer');changes.append((e['id'],c['id'],copy.deepcopy(c)));c['data']['materialOverrides']={'WetFilament':{'guid':patch['handMaterial']}};c['data']['submeshMaterialOverrides']={'0':{'guid':patch['handMaterial']}}
 removed=[(i,e)for i,e in enumerate(d['entities'])if e['id']in patch['removeEntities']];d['entities']=[e for e in d['entities']if e['id']not in patch['removeEntities']]
 temporary=(json.dumps(d,ensure_ascii=False,indent=2)+'\n').encode('utf-8');record=dict(date='2026-12-07',type='scoped candidate native transaction',sceneBefore=hashlib.sha256(originalScene).hexdigest(),installed=[],restored=False)
 try:
  for item in wanted:
   rel=item['path'];target=P/rel;original[rel]=target.read_bytes()if target.exists()else None;target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes((root/rel).read_bytes());record['installed'].append(rel)
  scene.write_bytes(temporary);save(E/'native_transaction.json',record)
  lease=read(E/'coordination.json');lease.update(gpuLease=dict(released=False,mode='owned official Editor body capture'),blenderLease=dict(released=True));save(E/'coordination.json',lease)
  spec=importlib.util.spec_from_file_location('native_host',F.parent/'EnemyKimodo/run_native.py');host=importlib.util.module_from_spec(spec);spec.loader.exec_module(host);host.E=E;host.F=F;host.main()
 finally:
  if scene.read_bytes()==temporary:scene.write_bytes(originalScene)
  else:
   current=read(scene)
   for entity,cid,before in changes:
    e=next(e for e in current['entities']if e['id']==entity);e['components']=[before if c['id']==cid else c for c in e['components']]
   existing={e['id']for e in current['entities']}
   for index,e in removed:
    if e['id']not in existing:current['entities'].insert(min(index,len(current['entities'])),e)
   save(scene,current);record['concurrentSceneChangesPreserved']=True
  for rel,data in original.items():
   target=P/rel
   if sha(target)!=sha(root/rel):raise RuntimeError('Concurrent asset change preserved; cannot auto-restore '+rel)
   if data is None:target.unlink()
   else:target.write_bytes(data)
  record.update(restored=True,sceneRestored=sha(scene)==hashlib.sha256(originalScene).hexdigest());save(E/'native_transaction.json',record)
  lease=read(E/'coordination.json');lease.update(gpuLease=dict(released=True),nativeLease=dict(released=True));save(E/'coordination.json',lease)
if __name__=='__main__':main()
