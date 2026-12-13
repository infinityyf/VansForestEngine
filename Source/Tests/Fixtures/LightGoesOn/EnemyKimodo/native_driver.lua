-- Production route and attack owners, ordinary input only; no placement or hit injection.
local S=require('slice_state')
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local D={__fields={gatePath={type='string',default=''},scenario={type='string',default='normal'}}}
local goals={{19.1,1.0},{19.1,-5.2},{23.5,-5.2},{23.5,-10.6},{29.85,-10.65}}
local function wrap(x)return(x+180)%360-180 end
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
local function heading(x,z)return math.deg(math.atan(x,z))end
local function clamp(x,k)return math.max(-k,math.min(k,x))end
function D:log(s)vans.log('[KimodoAttackNative] '..s)end
function D:on_start()
 self.player=assert(vans.find_object('SurvivalCharacter'));self.enemy=assert(vans.find_object('U01_FiberHost_TownJacket'))
 self.cam=assert(vans.find_object('MainCamera')):get_camera_comp();self.native=vans.input
 self.t=0;self.i=1;self.keys={};self.dx=0;self.dy=0;self.completed={};self.cancelled={};self.fired={};self.hits={};self.sample=0
 local d=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return d.keys[k]==true end,is_key_pressed=function(k)return k==d.key end,
  is_key_released=no,is_mouse_button_down=function(k)return k=='RIGHT'and d.look==true end,
  is_mouse_button_pressed=function(k)return k=='LEFT'and d.fire==true end,is_mouse_button_released=no,
  get_mouse_delta=function()local x,y=d.dx,d.dy;d.dx=0;d.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy
 self.sub=vans.action.subscribe_action_event(self.enemy:get_guid(),'Combat.Hit',function(_,ev)
  if ev.payload and ev.payload.hitType=='melee'then
   local h=S.attackHand;self.hits[h]=(self.hits[h]or 0)+1
   self:log('HIT hand='..tostring(h)..' attack='..tostring(S.attackTime))
  end
 end)
 self:log('START scenario='..self.scenario)
end
function D:steer(x,y,z,dt)
 local p,ok=self.cam:get_resolved_view_position();local f,fok=self.cam:get_resolved_view_forward()
 if not ok or not fok then return 180 end
 local yaw=heading(x-p.x,z-p.z);local horizontal=math.sqrt((x-p.x)^2+(z-p.z)^2)
 local pitch=-math.deg(math.atan(y-p.y,horizontal))
 local ey=wrap(yaw-heading(f.x,f.z));local ep=pitch+math.deg(math.atan(f.y,math.sqrt(f.x*f.x+f.z*f.z)))
 local cap=math.min(8,150*dt);self.dx=-clamp(ey*.38,cap)/.12;self.dy=clamp(ep*.38,cap)/.12
 return math.abs(ey)
end
function D:on_update(dt)
 self.t=self.t+dt;self.key=nil;self.fire=false;self.keys={};self.look=false;self.dx=0;self.dy=0
 if not exists(self.gatePath)then return end
 local flow=S.warehouseRuntime and S.warehouseRuntime.flow
 if opening.phase=='Menu'then self.key='ENTER'end
 if not runtime.can_control_character()then
  -- Confirmed hit restrictions retain camera control; cutscenes do not.
  self.look=runtime.can_control_camera()
 else
  self.look=true
  if self.i<=#goals then
   local p=self.player:get_transform():get_position();local g=goals[self.i]
   local x,z=g[1]-p.x,g[2]-p.z;local distance=math.sqrt(x*x+z*z)
   if distance<.35 then self:log('WAYPOINT '..self.i);self.i=self.i+1;self.best=nil;self.progress=nil
   else
    if not self.best or distance<self.best-.08 then self.best=distance;self.progress=self.t end
    assert(self.t-(self.progress or self.t)<7,'Waypoint stalled '..self.i..' at '..p.x..','..p.z)
    local f=self.cam:get_resolved_view_forward();local yaw=heading(x,z)
    local c=self.cam:get_resolved_view_position();local a=math.rad(yaw)
    local e=self:steer(c.x+math.sin(a)*8,c.y-.55,c.z+math.cos(a)*8,dt)
    self.keys.W=e<8
   end
  end
 end
 if self.i<=#goals then return end
 local ep=self.enemy:get_transform():get_position();self:steer(ep.x,ep.y+1.12,ep.z,dt)
 if not flow or flow.state~='Combat'then return end
 if not self.combatAt then self.combatAt=self.t;self:log('COMBAT')end
 if self.scenario=='interrupt'and not self.equipSent then self.key='H';self.equipSent=true end
 local c=S.enemyController
 if self.previousHand and S.phase~='attack'then
  local duration=self.previousHand=='r'and 2.55 or 3.12
  if(self.previousTime or 0)>duration-.10 then self.completed[self.previousHand]=true;self:log('COMPLETE '..self.previousHand)end
  self.previousHand=nil
 end
 if S.phase=='attack'then
  local h=S.attackHand;self.previousHand=h;self.previousTime=S.attackTime
  local handle=S.attackHandle;local id=h..':'..tostring(handle and handle.index)..':'..tostring(handle and handle.generation)
  if self.scenario=='interrupt'and not self.fired[id]then
   local mode=not self.cancelled.Early and 'Early'or'Late';local at=mode=='Early'and .65 or 1.18
   -- Ordinary backward input avoids the incoming active window, allowing a
   -- real late shot without fabricating immunity or a Combat.Hit receipt.
   if mode=='Late'and S.attackTime>.15 then self.keys.S=true end
   if S.attackTime>=at then self.fire=true;self.fired[id]=true;self:log('FIRE '..mode..' hand='..h..' t='..S.attackTime)end
  end
 end
 if S.phase=='body_recoil'and S.cancelReason=='hit'and c then
  local name=c.enemyClip or'';local kind=name:match('PalmCancel_[rl]_(%a+)')
  if kind and not self.cancelled[kind]then self.cancelled[kind]=true;self:log('CANCEL '..name)end
 end
 self.sample=self.sample+dt
 if self.sample>.05 and(S.phase=='attack'or S.phase=='body_recoil'or S.phase=='hunt')then
  self.sample=0;local a=self.enemy:get_anim_comp();local l=a:get_bone_world_position('hand_l');local r=a:get_bone_world_position('hand_r')
  self:log(string.format('SAMPLE phase=%s hand=%s attack=%.5f clip=%s contact=%s L=%.4f,%.4f,%.4f R=%.4f,%.4f,%.4f',S.phase,tostring(S.attackHand),S.attackTime or 0,tostring(c and c.enemyClip),tostring(S.contact),l.x,l.y,l.z,r.x,r.y,r.z))
 end
 local ready=self.scenario=='interrupt'and self.cancelled.Early and self.cancelled.Late and S.phase=='hunt'
  or self.scenario=='normal'and self.completed.r and self.completed.l and S.phase=='hunt'
 if ready and not self.done then self.done=true;self:log('DONE scenario='..self.scenario..' hitsR='..tostring(self.hits.r or 0)..' hitsL='..tostring(self.hits.l or 0))end
 if self.done and runtime.can_control_character()then
  local p=self.player:get_transform():get_position();self.keys={S=p.x>24.1}
 end
end
function D:on_destroy()
 if vans.input==self.proxy then vans.input=self.native end
 if self.sub then vans.action.unsubscribe_action_event(self.sub)end
 self:log('STOP original input restored')
end
return{Driver=D}
