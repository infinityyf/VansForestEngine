-- One explicit CCT start placement scopes this test to the new room-link door.
-- Subsequent crossings use ordinary W/mouse input, without door angle/force writes or F input.
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local control=require('leon_camera_control')
local door=require('connecting_workshop_door')
local D={__fields={gatePath={type='string',default=''}}}
local function exists(p)local f=io.open(p,'rb');if not f then return false end;f:close();return true end
local function wrap(a)return(a+180)%360-180 end
function D:angle()local q=self.leaf:get_local_rotation();return wrap(math.deg(2*math.atan(q.y,q.w))-90)end
function D:log(tag)
 local p=self.p or{x=0,y=0,z=0};local s=door.get_state();local angle=self.leaf and self:angle()or 0
 vans.log(('[ConnectingDoorNative] %s step=%s p=%.5f,%.5f,%.5f angle=%.4f active=%s hinge=%s lock=%s warning=%s'):format(tag,self.phase or'boot',p.x,p.y,p.z,angle,tostring(s and s.activated),tostring(s and s.hingeEnabled),tostring(s and s.lockEnabled),tostring(s and s.warningActive)))
end
function D:phase_next(p)self.phase=p;self.time=0;self.notified=false;self:log('BEGIN')end
function D:on_start()
 self.native=vans.input;self.down={};self.age=0;self.dx=0;self.dy=0
 local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return s.down[k]==true end,is_key_pressed=function(k)return s.key==k end,
 is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,
 get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START')
end
function D:aim(dt,x,z)
 local f,ok=self.cam:get_resolved_view_forward();if not ok then return false end
 local ey=wrap(math.deg(math.atan(x-self.p.x,z-self.p.z))-math.deg(math.atan(f.x,f.z)))
 local cap=math.min(8,150*dt);self.dx=-math.max(-cap,math.min(cap,ey*.38))/.12
 local pitch=math.deg(math.atan(f.y,math.sqrt(f.x*f.x+f.z*f.z)))
 self.dy=math.max(-cap,math.min(cap,(pitch+8)*.38))/.12
 return math.abs(ey)<12
end
function D:lamp(on)
 assert(door.set_warning_active(on));assert(self.light:is_enabled()==on)
 assert(math.abs(self.light:get_intensity()-(on and 32 or 0))<.0001)
 assert(self.glow:is_enabled()==on and self.dark:is_enabled()~=on)
 self:log(on and'LAMP_ON_PASS'or'LAMP_OFF_PASS')
end
function D:capture()
 if not self.notified then self.notified=true;self:log('CAPTURE_READY')end
end
function D:on_update(dt)
 self.down={};self.key=nil;self.age=self.age+dt;if self.done or not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.key='ENTER'end
  assert(not self.phase and self.age<50,'Gameplay did not release control');return
 end
 if not control.owner then return end
 if not self.phase then
  self.player=assert(vans.find_object('SurvivalCharacter'));self.cct=assert(self.player:get_cct_comp());self.cam=assert(vans.find_object('MainCamera'):get_camera_comp())
  self.leaf=assert(vans.find_object('连接门_动态门扇'));self.light=assert(vans.find_object('连接门_红色警示光源'):get_spot_light_comp())
  self.glow=assert(vans.find_object('连接门/红灯发光灯罩'):get_render_comp());self.dark=assert(vans.find_object('连接门/红灯熄灭灯罩'):get_render_comp())
  local s=assert(door.get_state());assert(not s.activated and not s.hingeEnabled and s.lockEnabled)
  self.cct:set_position({x=7.05,y=.98,z=-5.47})
  local actor=require('leon_interaction_state').actors.SurvivalCharacter;if actor and actor.mover then actor.mover:reset_air_state()end
  self.p=self.cct:get_position();self:lamp(false);self:phase_next('settle');return
 end
 self.p=self.cct:get_position();self.time=self.time+dt;assert(self.time<30,'Door route stalled '..self.phase)
 local goalX=self.phase=='exit'and 7.05 or 9.35;local aligned=self:aim(dt,goalX,-5.47)
 if self.phase=='settle'then
  if self.time>1 then self:phase_next('locked_push')end
 elseif self.phase=='locked_push'then
  if aligned then self.down.W=true end
  if self.time>4 then
   assert(self.p.x>7.65 and self.p.x<8.28,'Locked door did not block CCT');assert(math.abs(self:angle())<.2,'Locked leaf moved')
   self:log('LOCKED_BLOCK_PASS');self:phase_next('locked_off_view')
  end
 elseif self.phase=='locked_off_view'then
  if self.time>1 then self:capture()end
  if self.time>3 then
   assert(door.activate());assert(door.activate());local s=door.get_state();assert(s.activated and s.hingeEnabled and not s.lockEnabled)
   self:log('ACTIVATION_PASS');self:lamp(true);self:phase_next('enter')
  end
 elseif self.phase=='enter'then
  if aligned then self.down.W=true end
  if self.p.x>9.20 then assert(math.abs(self:angle())>25,'Door did not physically rotate');self:log('ENTER_PASS');self:phase_next('inside_on_view')end
 elseif self.phase=='inside_on_view'then
  if self.time>1 then self:capture()end
  if self.time>3 then self:phase_next('exit')end
 elseif self.phase=='exit'then
  if aligned then self.down.W=true end
  if self.p.x<7.20 then self:log('EXIT_PASS');self:lamp(false);self:phase_next('returned_off_view')end
 elseif self.phase=='returned_off_view'then
  if self.time>1 then self:capture()end
  if self.time>3 then self:lamp(true);self:phase_next('returned_on_view')end
 elseif self.phase=='returned_on_view'then
  if self.time>1 then self:capture()end
  if self.time>3 then self:lamp(false);self.done=true;self:log('DONE')end
 end
 if not self.sample or self.age-self.sample>.3 then self.sample=self.age;self:log('SAMPLE')end
end
function D:on_destroy()
 if vans.input==self.proxy then vans.input=self.native end
 self:log('STOP_RESTORED_INPUT')
end
return{Driver=D}
