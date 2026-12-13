-- Native input-only probe. No actor placement, car/fence/door writes, F interaction or test impulses.
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local control=require('leon_camera_control')
local D={__fields={gatePath={type='string',default=''}}}
local route={
 {n='door_outer',x=1.125,z=1.2}, {n='street_out',x=15,z=2.2},
 {n='gate_left_start',x=18.25,z=1.9},
 {n='left_normal_block',x=18.8,z=-3,probe=true,seconds=5},
 {n='left_reverse',x=18.25,z=1.9,back=true},
 {n='left_slow_block',x=18.8,z=-3,probe=true,slow=true,seconds=5},
 {n='left_reverse_slow',x=18.25,z=1.9,back=true,slow=true},
 {n='left_crouch_block',x=18.8,z=-3,probe=true,crouch=true,seconds=5},
 {n='left_crouch_restore',x=18.25,z=1.9,back=true},
 {n='restore_standing',wait=true,uncrouch=true,hold=2.5},
 {n='gate_right_start',x=22.4,z=2.2},
 {n='right_fast_block',x=20.5,z=-3,probe=true,fast=true,seconds=5},
 {n='right_reverse',x=22.4,z=2.2,back=true},
 {n='right_jump_block',x=20.5,z=-3,probe=true,jump=true,seconds=6},
 {n='right_reverse_jump',x=22.4,z=2.2,back=true},
 {n='street_return',x=15,z=2.2}, {n='door_approach',x=1.125,z=1.2},
 {n='door_before',look=true,hold=2},
 {n='door_slow_enter',x=1.125,z=-1.30,slow=true},
 {n='door_inside',look=true,hold=2},
 {n='door_normal_exit',x=1.125,z=1.2},
 {n='door_final',look=true,hold=3}}
local function exists(p)local f=io.open(p,'rb');if not f then return false end;f:close();return true end
local function wrap(a)return(a+180)%360-180 end
local function heading(x,z)return math.deg(math.atan(x,z))end
function D:log(tag)
 local p=self.p or{x=0,y=0,z=0};local q=self.door and self.door:get_local_rotation()or{y=0,w=1};local angle=wrap(math.deg(2*math.atan(q.y,q.w)))
 vans.log(('[CrashProbe] %s step=%s p=%.5f,%.5f,%.5f door=%.4f noF=true noActorPlacement=true noGeometryWrites=true'):format(tag,self.case and self.case.n or'boot',p.x,p.y,p.z,angle))
end
function D:on_start()
 self.native=vans.input;self.index=0;self.age=0;self.menu=0;self.down={};self.dx=0;self.dy=0;local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return s.down[k]==true end,is_key_pressed=function(k)return s.pressed and s.pressed[k]==true end,is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native});vans.input=self.proxy;self:log('START')
end
function D:next()
 if self.case then self:log('ARRIVED')end
 self.index=self.index+1;self.case=route[self.index];self.elapsed=0;self.stable=0;self.entered=false;self.notified=false;self.minZ=100;self.maxY=-100;self.lastStandAttempt=nil
 if not self.case then self.done=true;self:log('DONE');return end;self:log('BEGIN')
end
function D:on_update(dt)
 self.down={};self.pressed={};if self.done then return end;self.age=self.age+dt;if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.menu=self.menu+dt;if self.menu>1 then self.pressed.ENTER=true end end
  assert(self.index==0,'Unexpected control handoff during local route');assert(self.age<45,'Opening did not release');return
 end
 if not control.owner then return end
 self.player=self.player or assert(vans.find_object('SurvivalCharacter'));self.door=self.door or assert(vans.find_object('K19_SouthDoor_PhysicalLeaf'));self.cct=self.cct or assert(self.player:get_cct_comp());self.cam=self.cam or assert(vans.find_object('MainCamera'):get_camera_comp());self.p=self.cct:get_position();local f,ok=self.cam:get_resolved_view_forward();if not ok then return end
 if not self.case then self:next();return end
 local a=self.case;self.elapsed=self.elapsed+dt;assert(self.elapsed<35,'Route stalled '..a.n)
 if not self.entered then if a.crouch then self.pressed.LEFT_CONTROL=true end;self.entered=true end
 if a.wait then
  if self.elapsed>.5 and self.p.y<.8 and self.cct:is_grounded()and self.elapsed>(self.lastStandAttempt or 0)+.4 then self.pressed.LEFT_CONTROL=true;self.lastStandAttempt=self.elapsed end
  if self.elapsed>(a.hold or 2.5)then assert(self.p.y>.8,'Crouch did not restore outside obstruction');self:log('STANDING_CONFIRMED');self:next()end;return
 end
 local tx,tz=a.look and 1.125 or a.x,a.look and-.075 or a.z;local dx,dz=tx-self.p.x,tz-self.p.z;local dist=math.sqrt(dx*dx+dz*dz);local ey=wrap(heading(dx,dz)+(a.back and 180 or 0)-heading(f.x,f.z));local cap=math.min(8,150*dt);self.dx=-math.max(-cap,math.min(cap,ey*.38))/.12;local pitch=math.deg(math.atan(f.y,math.sqrt(f.x*f.x+f.z*f.z)));self.dy=math.max(-cap,math.min(cap,(pitch+10)*.38))/.12
 if a.look then
  if math.abs(ey)<6 then self.stable=self.stable+dt end
  if self.stable>.7 and not self.notified then self:log('CAPTURE_READY');self.notified=true end
  if self.stable>(a.hold or 2)then self:next()end
 else
  if a.probe then
   self.minZ=math.min(self.minZ,self.p.z);self.maxY=math.max(self.maxY,self.p.y);assert(self.p.z>-2.3,'Former gate became a passable entry '..a.n)
   if self.elapsed>(a.seconds or 5)then
    if a.jump then assert(self.maxY>1.1,'Jump probe did not actually jump')end
    self:log('BLOCK_CONFIRMED');vans.log(('[CrashProbe] BLOCK_METRICS step=%s minZ=%.5f maxY=%.5f'):format(a.n,self.minZ,self.maxY));self:log('CAPTURE_READY');self:next();return
   end
  elseif dist<.15 then self:next();return end
  if math.abs(ey)<12 then self.down[a.back and'S'or'W']=true;self.down.LEFT_ALT=a.slow==true;self.down.LEFT_SHIFT=a.fast==true end
  if a.jump and self.elapsed>(self.lastJump or 0)+1.2 then self.pressed.SPACE=true;self.lastJump=self.elapsed end
 end
 if not self.sample or self.age-self.sample>.2 then self.sample=self.age;self:log('SAMPLE')end
end
function D:on_destroy()if vans.input==self.proxy then vans.input=self.native end;self:log('STOP_RESTORED_INPUT')end
return{Driver=D}
