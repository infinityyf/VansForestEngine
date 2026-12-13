-- 专项验证只替代输入观察，不写角色/门/相机 Transform，也不设置门角或施力。
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local control=require('leon_camera_control')
local D={__fields={gatePath={type='string',default=''}}}
local route={
 {n='approach',x=1.125,z=1.2}, {n='closed_door_view',look=true,hold=2},
 {n='slow_enter',x=1.125,z=-1.30,slow=true}, {n='inside_stop',look=true,hold=2},
 {n='normal_exit',x=1.125,z=1.2}, {n='outside_stop',look=true,hold=1.5},
 {n='normal_enter',x=1.125,z=-1.30}, {n='inside_turn',look=true,hold=1.5},
 {n='fast_exit',x=1.125,z=1.2,fast=true}, {n='rest_after_fast',look=true,hold=1.5},
 {n='slow_reenter',x=1.125,z=-1.30,slow=true},
 {n='slow_return',x=1.125,z=1.2,slow=true}, {n='final_door_view',look=true,hold=3}}
local function exists(p)local f=io.open(p,'rb');if not f then return false end;f:close();return true end
local function wrap(a)return(a+180)%360-180 end
local function heading(x,z)return math.deg(math.atan(x,z))end
function D:log(tag)
 local p=self.p or{x=0,y=0,z=0};local q=self.door and self.door:get_local_rotation()or{y=0,w=1}
 local angle=wrap(math.deg(2*math.atan(q.y,q.w)))
 vans.log(('[PhysicalDoorNative] %s step=%s p=%.5f,%.5f,%.5f angle=%.4f noF=true noDoorWrites=true noActorPlacement=true'):format(tag,self.case and self.case.n or'boot',p.x,p.y,p.z,angle))
end
function D:on_start()
 self.native=vans.input;self.index=0;self.age=0;self.elapsed=0;self.menu=0;self.down={};self.dx=0;self.dy=0
 local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return s.down[k]==true end,is_key_pressed=function(k)return k==s.key end,
 is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,
 get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START')
end
function D:next()
 if self.case then self:log('ARRIVED')end
 self.index=self.index+1;self.case=route[self.index];self.elapsed=0;self.stable=0;self.notified=false
 if not self.case then self.done=true;self:log('DONE');return end
 self:log('BEGIN')
end
function D:on_update(dt)
 self.down={};self.key=nil;if self.done then return end
 self.age=self.age+dt;if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.menu=self.menu+dt;if self.menu>1 then self.key='ENTER'end end
  assert(self.index==0,'Unexpected control handoff during door route');assert(self.age<45,'Opening did not release');return
 end
 if not control.owner then return end
 self.player=self.player or assert(vans.find_object('SurvivalCharacter'))
 self.door=self.door or assert(vans.find_object('K19_SouthDoor_PhysicalLeaf'))
 self.cct=self.cct or assert(self.player:get_cct_comp());self.cam=self.cam or assert(vans.find_object('MainCamera'):get_camera_comp())
 self.p=self.cct:get_position();local f,ok=self.cam:get_resolved_view_forward();if not ok then return end
 if not self.case then self:next();return end
 local a=self.case;self.elapsed=self.elapsed+dt;assert(self.elapsed<32,'Door route stalled '..a.n)
 local tx,tz=a.look and 1.125 or a.x,a.look and -.075 or a.z
 local dx,dz=tx-self.p.x,tz-self.p.z;local dist=math.sqrt(dx*dx+dz*dz)
 local ey=wrap(heading(dx,dz)-heading(f.x,f.z));local cap=math.min(8,150*dt)
 self.dx=-math.max(-cap,math.min(cap,ey*.38))/.12
 local pitch=math.deg(math.atan(f.y,math.sqrt(f.x*f.x+f.z*f.z)))
 self.dy=math.max(-cap,math.min(cap,(pitch+10)*.38))/.12
 if a.look then
  if math.abs(ey)<6 then self.stable=self.stable+dt end
  if self.stable>.7 and not self.notified then self:log('CAPTURE_READY');self.notified=true end
  if self.stable>(a.hold or 1.5)then self:next()end
 else
  if dist<.13 then self:next();return end
  if math.abs(ey)<12 then self.down.W=true;self.down.LEFT_ALT=a.slow==true;self.down.LEFT_SHIFT=a.fast==true end
 end
 if not self.sample or self.age-self.sample>.2 then self.sample=self.age;self:log('SAMPLE')end
end
function D:on_destroy()
 if vans.input==self.proxy then vans.input=self.native end
 self:log('STOP_RESTORED_INPUT')
end
return{Driver=D}
