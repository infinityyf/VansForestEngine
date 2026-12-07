-- Native acceptance inputs. Teleports isolate checkpoints; hits use the production
-- pistol and actual GAF sweep, never direct callbacks or forged HitResults.
local M={Driver={}};local S=require('slice_state')
local function pulse(t,last,at)return last<at and t>=at end
function M.Driver:stage(name)
 self.name=name;self.clock=0;self.last=-1;__sliceVerify.stage=name;vans.log('[HandVerify] stage='..name..' phase='..S.phase)
end
function M.Driver:teleport(p)
 self.player:get_cct_comp():set_motion_intent({x=0,y=0,z=0},0,0,nil,false,5.5,16)
 self.player:get_cct_comp():set_position({x=p.x,y=p.y+.9,z=p.z})
end
function M.Driver:on_start()
 self.player=vans.find_object('SurvivalCharacter');self.enemy=vans.find_object('U01_FiberHost_TownJacket');self.native=vans.input
 self.follow=require('camera_follow');self.originalCamera=self.follow.update
 __sliceVerify={stage='start',done=false,phases={},hands={},bodyShots=0,rootShots=0,rootFirstProtected=false,socketMaxError=0,multiInstances=0,targetLossPass=false,failureRetry=false,missPass=false}
 self:teleport({x=37.2,y=.04,z=-11.1});self:stage('encounter')
 local d=self
 __sliceVerify.observe_post_frame=function()
  local r=__sliceVerify
  if not d.enemy:is_valid()then return true end
  for _,h in ipairs({'l','r'})do
   local hand=d.enemy:get_anim_comp():get_bone_world_position('hand_'..h);local fiber=vans.find_object('HC_'..h..'_1_Whole');local root=fiber:get_anim_comp():get_bone_world_position('Fiber_00')
   if hand and root and fiber:get_render_comp():is_enabled()then
    local dist=math.sqrt((root.x-hand.x)^2+(root.y-hand.y)^2+(root.z-hand.z)^2);r.socketMaxError=math.max(r.socketMaxError,math.abs(dist-math.sqrt(.065^2+.012^2)))
   end
  end
  if S.phase=='wrap'and d.name=='wrap_closeup'then
   local function p(i)return vans.find_object('HC_Sleeve_'..i):get_transform():get_position()end
   local a,b,c=p(4),p(7),p(10);local ax,ay,az=c.x-a.x,c.y-a.y,c.z-a.z;local len=math.sqrt(ax*ax+ay*ay+az*az);ax,ay,az=ax/len,ay/len,az/len
   local dx,dy,dz=b.x-a.x,b.y-a.y,b.z-a.z;local dot=dx*ax+dy*ay+dz*az;local zx,zy,zz=dx-ax*dot,dy-ay*dot,dz-az*dot;len=math.sqrt(zx*zx+zy*zy+zz*zz);zx,zy,zz=zx/len,zy/len,zz/len
   local yx,yy,yz=ay*zz-az*zy,az*zx-ax*zz,ax*zy-ay*zx;local cx,cy,cz=a.x+zx*.075,a.y+zy*.075,a.z+zz*.075
   local fiber=vans.find_object('HC_'..S.attackHand..'_1_Whole'):get_anim_comp();local previous=nil;local angle=0;local count=0
   for i=0,60 do
    local w=fiber:get_bone_world_position(string.format('Fiber_%02d',i))
    if w then
     local x,y,z=w.x-cx,w.y-cy,w.z-cz;local along=x*ax+y*ay+z*az;local py,pz=x*yx+y*yy+z*yz,x*zx+y*zy+z*zz;local radius=math.sqrt(py*py+pz*pz)
     if along>-.02 and along<.26 and radius>.045 and radius<.105 then
      local q=math.atan(pz,py);if previous then angle=angle+(q-previous+math.pi)%(2*math.pi)-math.pi end;previous=q;count=count+1
     end
    end
   end
   r.wrapRadians=math.max(r.wrapRadians or 0,math.abs(angle));r.wrapJoints=math.max(r.wrapJoints or 0,count)
   if d.clock>.4 and not d.wrapBonesLogged then
    d.wrapBonesLogged=true
    for i=0,60 do local w=fiber:get_bone_world_position(string.format('Fiber_%02d',i));if w then vans.log(string.format('[WrapBoneWorld] %d %.6f %.6f %.6f',i,w.x,w.y,w.z))end end
    for i=3,14 do local q=p(i);vans.log(string.format('[WrapTargetWorld] %d %.6f %.6f %.6f',i,q.x,q.y,q.z))end
   end
  end
  return true
 end
 vans.input=setmetatable({is_key_down=function()return false end,is_key_released=function()return false end,
  get_mouse_delta=function()return 0,0 end,is_mouse_button_released=function()return false end,
  is_key_pressed=function(k)
   local n,t,l=d.name,d.clock,d.last
   if k=='H'then return(n=='encounter'or n=='bodyshot')and pulse(t,l,.15)end
   if k=='L'then return n=='encounter'and pulse(t,l,.3)end
   if k=='F'then return(n=='encounter'or n=='failure_encounter')and pulse(t,l,.5)or n=='rack'and(pulse(t,l,.2)or pulse(t,l,.7))or n=='cover'and pulse(t,l,.2)or n=='lever'and pulse(t,l,.2)end
   if k=='X'then return n=='retry'and pulse(t,l,.2)or n=='failure_retry'and pulse(t,l,3.0)end
   return false
  end,
  is_mouse_button_down=function(k)return k=='RIGHT'and(d.name=='bodyshot'or d.name=='rootshot')end,
  is_mouse_button_pressed=function(k)return k=='LEFT'and(d.name=='bodyshot'or d.name=='rootshot')and(pulse(d.clock,d.last,1.4)or pulse(d.clock,d.last,2.3)or pulse(d.clock,d.last,3.2))end,
 },{__index=self.native})
 self.follow.update=function(state,sample,dt,query)
  local n=d.name;local p=d.player:is_valid()and d.player:get_transform():get_position()or{x=34,y=0,z=-11}
  if n=='failure_encounter'then
   local camera,rotation=d.originalCamera(state,sample,dt,query)
   if S.phase=='wrap'and rotation then
    __sliceVerify.cameraRoll=math.max(__sliceVerify.cameraRoll or 0,math.abs(rotation.z))
    if not d.cameraLogged then d.cameraLogged=true;vans.log(string.format('[CameraObserve] clock=%.4f roll=%.4f dt=%.4f',S.clock,rotation.z,dt))end
   end
   return camera,rotation
  end
  local target
  if n=='bodyshot'then local e=d.enemy:get_transform():get_position();target={x=e.x,y=e.y+1,z=e.z}
  elseif n=='rootshot'then target={x=38.5,y=.28,z=-10.25}
  elseif n=='cover'or n=='lever'then target={x=30.25,y=1.7,z=-13.15}
  else local e=d.enemy:get_transform():get_position();target={x=e.x,y=e.y+1.05,z=e.z}end
  local dx,dz=target.x-p.x,target.z-p.z;local len=math.max(.01,math.sqrt(dx*dx+dz*dz));dx,dz=dx/len,dz/len
  local camera=(n=='bodyshot'or n=='rootshot')and{x=p.x-dx*.9+dz*.5,y=p.y+1.55,z=p.z-dz*.9-dx*.5}or{x=35.9,y=1.7,z=-12.9}
  if n=='cover'or n=='lever'then camera={x=29.3,y=1.8,z=-11.65}end
  if n=='wrap_closeup'then
   local arm=vans.find_object('HC_Sleeve_7'):get_transform():get_position()
   camera={x=arm.x+1.1,y=arm.y+.35,z=arm.z-.7};target=arm
  end
  if n=='residue'then camera={x=35.9,y=1.4,z=-12.7}end
  local x,y,z=target.x-camera.x,target.y-camera.y,target.z-camera.z
  return camera,{x=math.deg(math.atan(y,math.sqrt(x*x+z*z))),y=math.deg(math.atan(z,x)),z=0}
 end
 self.shot=vans.action.subscribe_action_event(self.player:get_guid(),'Combat.Shot',function(_,ev)
  local i=ev.payload and ev.payload.surfaceImpact;if not i then return end
  vans.log('[HandVerify] actual impact '..tostring(i.componentGuid))
  if self.name=='bodyshot'then __sliceVerify.bodyShots=__sliceVerify.bodyShots+1 end
  if self.name=='rootshot'and i.componentGuid=='4104405e-6274-5c8e-bd85-7adeb9260ca9'then
   __sliceVerify.rootShots=__sliceVerify.rootShots+1
   if __sliceVerify.rootShots==1 then __sliceVerify.rootFirstProtected=S.phase~='root_sever'end
  end
 end)
end
function M.Driver:on_update(dt)
 self.last=self.clock;self.clock=self.clock+math.min(math.max(dt,0),.1);local t=self.clock;local r=__sliceVerify;r.phases[S.phase]=true
 if S.phase=='wrap'then r.hands[S.attackHand]=true end
 if S.phase=='wrap'and self.wrapLoggedReset~=S.reset then
  r.hands[S.attackHand]=true
  self.wrapLoggedReset=S.reset
  local root=vans.find_object('HC_'..S.attackHand..'_1_Whole'):get_anim_comp():get_bone_world_position('Fiber_00')
  if root then vans.log(string.format('[WrapPath] root %.6f %.6f %.6f',root.x,root.y,root.z))end
  for i=1,15 do local o=vans.find_object('HC_Sleeve_'..i);if o then local p=o:get_transform():get_position();vans.log(string.format('[WrapPath] %d %.6f %.6f %.6f',i,p.x,p.y,p.z))end end
 end
 -- Bone observations run only after the owning native scheduler completes.
 if self.name=='encounter'and S.phase=='attack'and not self.missStarted then
  self.missStarted=true;self:teleport({x=37.2,y=.04,z=-13});self:stage('miss')
 elseif self.name=='miss'and S.phase=='hunt'then
  assert(S.health==100,'An out-of-range attack damaged the player');r.missPass=true;self:teleport({x=37.2,y=.04,z=-11.1});self:stage('return_encounter')
 elseif(self.name=='encounter'or self.name=='return_encounter')and S.phase=='wrap'then self:stage('wrap_closeup')
 elseif(self.name=='encounter'or self.name=='return_encounter')and t>24 then error('No actual palm Combat.Hit within 24 seconds')
 elseif self.name=='wrap_closeup'and t>.6 then
  vans.log(string.format('[HandVerify] actual wrap radians=%.4f joints=%d socketError=%.6f',r.wrapRadians or 0,r.wrapJoints or 0,r.socketMaxError))
  r.multiInstances=0;for _,h in ipairs({'l','r'})do for i=0,2 do if vans.find_object('HC_'..h..'_'..i..'_Whole'):get_render_comp():is_enabled()then r.multiInstances=r.multiInstances+1 end end end
  self:teleport({x=37.2,y=.04,z=-9.9});self:stage('rack')
 elseif self.name=='rack'and S.phase=='tear'then self:stage('tear')
 elseif self.name=='rack'and t>2 then error('Rack surface interaction failed')
 elseif self.name=='tear'and S.phase=='escape'then self:teleport({x=35.3,y=.04,z=-11.8});self:stage('bodyshot')
 elseif self.name=='bodyshot'and S.phase=='body_recoil'then self:stage('body_recoil')
 elseif self.name=='bodyshot'and t>6 then error('Production pistol failed body hit')
 elseif self.name=='body_recoil'and t>.8 then self:teleport({x=37.8,y=.04,z=-12});self:stage('rootshot')
 elseif self.name=='rootshot'and S.phase=='root_sever'then self:stage('stagger')
 elseif self.name=='rootshot'and t>6 then error('Two real root shots failed')
 elseif self.name=='stagger'and S.phase=='reconnect'then r.staggerSeconds=S.time-(self.staggerStart or S.time);self:stage('reconnect')
 elseif self.name=='stagger'then self.staggerStart=self.staggerStart or S.time
 elseif self.name=='reconnect'and S.phase=='hunt'then self:teleport({x=30.25,y=.04,z=-12.1});self:stage('cover')
 elseif self.name=='cover'and S.coverOpen then self:stage('lever')
 elseif self.name=='cover'and t>4 then error('Red guard failed to open')
 elseif self.name=='lever'and S.phase=='invert'then self:stage('invert')
 elseif self.name=='lever'and t>4 then error('Local lever failed to invert')
 elseif self.name=='invert'and S.phase=='residue_alive'then self:stage('residue')
 elseif self.name=='residue'and t>3 then self:stage('retry')
 elseif self.name=='retry'and S.phase=='dormant'and t>.4 then
  assert(S.health==100 and not S.coverOpen and not S.bagDropped and S.rootHitCount==0,'Retry did not restore encounter facts')
  self:teleport({x=37.2,y=.04,z=-11.1});self:stage('failure_encounter')
 elseif self.name=='failure_encounter'and S.phase=='failed'then r.sawFailure=true;self:stage('failure_retry')
 elseif self.name=='failure_encounter'and t>70 then error('Repeated actual melee hits did not reach failure')
 elseif self.name=='failure_retry'and S.phase=='dormant'and t>3.2 then
  assert(S.health==100,'Failure retry health not reset');assert((r.cameraRoll or 0)>.1,'Original camera owner did not apply hit feedback');r.failureRetry=true;self:stage('target_loss')
 elseif self.name=='target_loss'and t>.2 and self.player:is_valid()then self.player:destroy()
 elseif self.name=='target_loss'and t>.8 then
  r.targetLossPass=true
  for _,h in ipairs({'l','r'})do for i=0,2 do r.targetLossPass=r.targetLossPass and not vans.find_object('HC_'..h..'_'..i..'_Whole'):get_render_comp():is_enabled()end end
  assert(r.targetLossPass,'Target loss left palm meshes visible');r.done=true;self:stage('done')
 end
end
function M.Driver:on_destroy()
 vans.input=self.native;if self.follow then self.follow.update=self.originalCamera end
 if self.shot then vans.action.unsubscribe_action_event(self.shot)end
end
return M
