"""Same formal project, current native skeleton; temporary input/diagnostic driver only."""
from pathlib import Path
import importlib.util,json,sys,re
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/UserSkeletonKimodo_20261208';E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnArmFiberRefinement_20261208';F=Path(__file__).parent
def load(name,path):
 spec=importlib.util.spec_from_file_location(name,path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
def main():
 mode='battle'
 if '--mode'in sys.argv:
  i=sys.argv.index('--mode');mode=sys.argv[i+1];del sys.argv[i:i+2]
 assert mode in ['battle','full']
 if mode=='battle':
  sys.path.insert(0,str(P/'SourceAssets/UserModelReplacement_20261207'))
  source=(F.parent/'UserModels/run_native.py').read_text('utf-8').split('\ndef main():')[0]
  source=source.replace('UserModelReplacement_20261207','UserSkeletonKimodo_20261208').replace("S/'candidate/TownJacketLOD0.glb'","S/'NativeSkeleton.glb'").replace("S/'character_skin.npz'","S/'native_skin.npz'").replace("S/'candidate/Assets/Crowd/CitySample/TownJacket.vanimrig'","P/'Assets/Crowd/CitySample/TownJacket.vanimrig'")
  namespace={'__file__':str(__file__),'__name__':'native_skeleton_driver_generator'};exec(compile(source,'native_skeleton_driver_generator','exec'),namespace);namespace['make_driver']()
  import numpy as np
  sys.path.insert(0,str(P/'SourceAssets/UserModelReplacement_20261207'));from asset_io import Glb
  g=Glb(S/'NativeSkeleton.glb');v,n,u,j,w,f=g.geometry(0);skinData={}
  for side,sign in [('l',1),('r',-1)]:
   rows=[]
   for i in np.flatnonzero((v[:,1]<.015)&(v[:,0]*sign>0)):
    entries=[]
    for bone,weight in zip(j[i],w[i]):
     if weight>1e-7:entries.append([g.names[int(bone)],float(weight),*(g.ibm[int(bone)]@np.r_[v[i],1])[:3].tolist()])
    rows.append(entries)
   skinData[side]=rows
  def lua(x):
   if isinstance(x,str):return json.dumps(x)
   if isinstance(x,list):return '{'+','.join(lua(v)for v in x)+'}'
   return str(x)
  extra='local sourceSkinFeet={l='+lua(skinData['l'])+',r='+lua(skinData['r'])+'}\n'+r'''
local nativeSkinUpdate=D.on_update
function D:on_update(dt)
 nativeSkinUpdate(self,dt)
 self.skinClock=(self.skinClock or 0)+dt
 if self.skinClock<.10 or not exists(self.gatePath)then return end
 self.skinClock=0;local anim=self.enemy:get_anim_comp();local owner=self.enemy:get_transform();local cache={};local rows={}
 for _,side in ipairs({'l','r'})do
  local low=1e9
  for _,vertex in ipairs(sourceSkinFeet[side])do
   local point={x=0,y=0,z=0}
   for _,a in ipairs(vertex)do
    local b=cache[a[1]]
    if not b then b=assert(anim:get_bone_component_transform(a[1]));cache[a[1]]=b end
    local q=rotate(b.rotation,{a[3],a[4],a[5]})
    point.x=point.x+a[2]*(b.position.x+q.x);point.y=point.y+a[2]*(b.position.y+q.y);point.z=point.z+a[2]*(b.position.z+q.z)
   end
   low=math.min(low,owner:transform_point(point).y)
  end
  local p=anim:get_bone_world_position('foot_'..side)
  local hit=vans.physics_query.raycast({origin={x=p.x,y=p.y+.35,z=p.z},direction={x=0,y=-1,z=0},distance=1.4,collision_layer='Player',ignored_transform_id=self.enemy:get_transform_id(),include_static=true,include_dynamic=false,include_controllers=false,include_triggers=false})
  rows[#rows+1]=string.format('%s sole=%.7f clear=%.7f',side,low,hit and low-(p.y+.35-hit.distance)or -999)
 end
 vans.log('[NativeSkinFoot] phase='..tostring(S.phase)..' clip='..tostring(S.enemyController and S.enemyController.enemyClip)..' loco='..tostring(S.locomotion and S.locomotion.state)..' '..table.concat(rows,' '))
end
'''
  path=F/'native_driver.lua';text=path.read_text('utf-8');path.write_text(text.replace('return{Driver=D}',extra+'\nreturn{Driver=D}'),'utf-8')
 else:
  gen=load('full_generator',F.parent/'UserModels/run_full.py');gen.F=F;source=gen.driver();body="D.__fields.scenario={type='string',default='normal'}\nlocal inheritedStart=D.on_start\nfunction D:on_start() self.abortPath=self.gatePath..'.abort';self.switchCase='asset_story';inheritedStart(self);vans.log('[KimodoAttackNative] START native skeleton full route')end\n"+r'''
local inheritedUpdate=D.on_update
function D:on_update(dt)
 inheritedUpdate(self,dt)
 if self.failed then error('Native skeleton full route failed; inspect receipts')end
 if self.done and not self.nativeDone then self.nativeDone=true;vans.log('[KimodoAttackNative] DONE native skeleton full route')end
end
'''
  (F/'native_driver.lua').write_text(source.replace('return{Driver=D}',body+'\nreturn{Driver=D}'),'utf-8')
 path=F/'native_driver.lua';text=path.read_text('utf-8')
 route=json.loads((F/'entry_route.json').read_text('utf-8'))['waypoints']
 goals='{'+','.join('{'+','.join(str(v)for v in g)+'}'for g in route)+'}'
 text,n=re.subn(r'local goals=\{\{19\.1,1(?:\.0)?\}[^\n]+','local goals='+goals,text);assert n==1,n
 if mode=='battle':
  text=text.replace('if distance<.35 then','if distance<.14 then').replace("<7,'Waypoint stalled", "<25,'Waypoint stalled")
  text=text.replace('local x,z=g[1]-p.x,g[2]-p.z',"local crouched=self.player:get_cct_comp():get_capsule_state().crouched==true;local wantLow=self.i==5\n   if crouched~=wantLow then self.key='CTRL';return end\n   local x,z=g[1]-p.x,g[2]-p.z")
  text=text.replace('self.keys.W=e<8',"self.keys.W=e<8;self.keys.LEFT_ALT=true")
 else:
  text=text.replace('(self.assetWay or 1)<=5','(self.assetWay or 1)<='+str(len(route)))
  text=text.replace('local g=goals[self.assetWay];local p=position(self.player)',"local g=goals[self.assetWay];local p=position(self.player)\n   local crouched=self.player:get_cct_comp():get_capsule_state().crouched==true\n   if crouched~=(self.assetWay==5)then self.key='CTRL';return end")
  text=text.replace('self:walk({x=g[1],z=g[2]},false,.35)','self:walk({x=g[1],z=g[2]},true,.14)')
 text=text.replace('local target={x=p.x,y=p.y+.93,z=p.z}',"local hp=owner.enemy:get_anim_comp():get_bone_world_position('hand_l');local ap=owner.enemy:get_anim_comp():get_bone_world_position('lowerarm_l');local target={x=(hp.x+ap.x)*.5,y=(hp.y+ap.y)*.5,z=(hp.z+ap.z)*.5}").replace('local radius=1.65','local radius=.78').replace('self.cam:set_fov(90)','self.cam:set_fov(66)')
 text=text.replace('if not owner.closeMode then', 'if not owner.closeMode and not(S.activation and S.time-S.activation<2.8)then').replace('local a=owner.closeClock/6*2*math.pi+math.rad(e:get_rotation().y)','local a=math.rad(e:get_rotation().y)+.9').replace('local radius=.78','local radius=.63').replace('math.max(.7,math.min(radius,hit.distance-.13))','math.max(.32,math.min(radius,hit.distance-.08))').replace('diagnostic FOV90','diagnostic FOV66, fixed outer-arm camera')
 diagnostic=r'''local armInheritedUpdate=D.on_update
function D:on_update(dt)
 armInheritedUpdate(self,dt)
 self.armClock=(self.armClock or 0)+dt
 if self.armClock<.1 or not exists(self.gatePath)then return end
 self.armClock=0
 local state,tick=vans.timeline.state('6d13c309-PLACEHOLDER')
 local l=S.fiberStatus and S.fiberStatus.l;local r=S.fiberStatus and S.fiberStatus.r
 vans.log(string.format('[ArmRootNative] phase=%s activation=%.5f inversion=%.5f timeline=%s tick=%s leftAbsorbed=%s rightAbsorbed=%s',tostring(S.phase),S.activation and S.time-S.activation or -1,S.inversionTime or -1,tostring(state),tostring(tick),tostring(l and l.absorbed),tostring(r and r.absorbed)))
end
'''
 component=json.loads((P/'SourceAssets/ArmFiberRefinement_20261208/publication.json').read_text('utf-8'))['rootTimelineComponent']
 text=text.replace('return{Driver=D}',diagnostic.replace('6d13c309-PLACEHOLDER',component)+'\nreturn{Driver=D}')
 path.write_text(text,'utf-8')
 host=load('native_host',F.parent/'EnemyKimodo/run_native.py');host.E=E;host.F=F
 lease=json.loads((E/'coordination.json').read_text('utf-8'));lease.update(state='NATIVE_NEW_SKELETON_VALIDATION',nativeLease=dict(released=False),gpuLease=dict(released=False),blenderLease=dict(released=True));(E/'coordination.json').write_text(json.dumps(lease,ensure_ascii=False,indent=2)+'\n','utf-8')
 try:host.main()
 finally:
  out=E/sys.argv[sys.argv.index('--run')+1]/'run.json'
  if out.exists():
   d=json.loads(out.read_text('utf-8'));d.update(date='2026-12-08',type='formal uploaded-native-skeleton Kimodo batch validation',mode=mode);out.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
  lease=json.loads((E/'coordination.json').read_text('utf-8'));lease.update(state='NATIVE_NEW_SKELETON_REVIEW',nativeLease=dict(released=True),gpuLease=dict(released=True),ownEditorClosed=True);(E/'coordination.json').write_text(json.dumps(lease,ensure_ascii=False,indent=2)+'\n','utf-8')
if __name__=='__main__':main()
