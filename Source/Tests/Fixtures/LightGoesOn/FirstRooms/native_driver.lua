-- 原生验收驱动只发送原输入门面，不写角色位置、任务事实、止挡或敌人结果。
local S=require('slice_state')
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local D={__fields={gatePath={type='string',default=''},scenario={type='string',default='verify'}}}
local function wrap(x)return(x+180)%360-180 end
local function clamp(v,k)return math.max(-k,math.min(k,v))end
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
local function point(o)return o:get_transform():get_position()end
function D:log(text)vans.log('[FirstRoomsNative] '..text)end
function D:on_start()
 self.player=assert(vans.find_object('SurvivalCharacter'));self.enemy=assert(vans.find_object('U01_FiberHost_TownJacket'))
 self.cam=assert(vans.find_object('MainCamera')):get_camera_comp();self.native=vans.input
 self.keys={};self.t=0;self.step=1;self.phase='door';self.shots={};self.samples=0
 local d=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return d.keys[k]==true end,
  is_key_pressed=function(k)return d.key==k end,is_key_released=no,
  is_mouse_button_down=function(k)return k=='RIGHT'and d.look==true end,
  is_mouse_button_pressed=function(k)return k=='LEFT'and d.fire==true end,is_mouse_button_released=no,
  get_mouse_delta=function()local x,y=d.dx or 0,d.dy or 0;d.dx=0;d.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START scenario='..self.scenario)
end
function D:aim(target,dt)
 local p,ok=self.cam:get_resolved_view_position();local f,ready=self.cam:get_resolved_view_forward()
 if not ok or not ready then return end
 local x,y,z=target.x-p.x,target.y-p.y,target.z-p.z;local horizontal=math.sqrt(x*x+z*z)
 local ey=wrap(math.deg(math.atan(x,z))-math.deg(math.atan(f.x,f.z)))
 local ep=-math.deg(math.atan(y,horizontal))+math.deg(math.atan(f.y,math.sqrt(f.x*f.x+f.z*f.z)))
 local cap=math.min(8,150*dt);self.dx=-clamp(ey*.38,cap)/.12;self.dy=clamp(ep*.38,cap)/.12
end
function D:walk(goal,dt,tolerance)
 local p=point(self.player);local x,z=goal[1]-p.x,goal[2]-p.z;local distance=math.sqrt(x*x+z*z)
 if distance<(tolerance or .30)then
  self:log('ARRIVED '..goal[1]..','..goal[2]..' actual='..p.x..','..p.z)
  self.best=nil;self.progress=nil;return true
 end
 if not self.best or distance<self.best-.04 then self.best=distance;self.progress=self.t end
 if self.t-(self.progress or self.t)>9 then
  self.failed=true;self:log('FAIL stalled phase='..self.phase..' step='..self.step..' position='..p.x..','..p.y..','..p.z);return false
 end
 if self.phase=='warehouse'and p.x>7.8 and p.x<8.5 and self.t-(self.progress or self.t)>2.1 and not self.crouchTried then
  self.key='CTRL';self.crouchTried=true;self:log('INPUT try_crouch_at_room_passage=true')
 end
 local actor=require('warehouse_observer').actor()
 if self.crouchTried and p.x>9.3 and actor and actor.mover.crouching and self.t-(self.standAt or 0)>1 then
  self.key='CTRL';self.standAt=self.t
 end
 local f,ready=self.cam:get_resolved_view_forward();if not ready then return false end
 -- 沿已通过原生推门验证的输入方式：先对准行走方向，再持续慢走。
 local heading=require('leon_camera_control').view_yaw(math.deg(math.atan(f.x,f.z)))
 local error=wrap(math.deg(math.atan(x,z))-heading);local cap=math.min(8,150*dt)
 self.dx=-clamp(error*.38,cap)/.12
 local pitch=math.deg(math.atan(f.y,math.sqrt(f.x*f.x+f.z*f.z)))
 self.dy=clamp((pitch+10)*.38,cap)/.12
 if math.abs(error)<12 then self.keys.W=true;self.keys.LEFT_ALT=true end
 if self.t-(self.walkReport or 0)>2 then
  self.walkReport=self.t
  local obstruction=vans.physics_query.sweep_sphere({origin={x=p.x,y=p.y+.8,z=p.z},
   direction={x=x/distance,y=0,z=z/distance},distance=math.min(2,distance),radius=.25,collision_layer='Player',
   ignored_transform_id=self.player:get_transform_id(),include_static=true,include_dynamic=true,include_controllers=true,include_triggers=false})
  self:log('WALK goal='..goal[1]..','..goal[2]..' p='..p.x..','..p.z..' heading='..heading
   ..' desired='..math.deg(math.atan(x,z))..' error='..error..' W='..tostring(self.keys.W)..' dx='..self.dx
   ..' blocker='..tostring(obstruction and obstruction.object_name)..' at='..tostring(obstruction and obstruction.distance))
 end
 return false
end
function D:next_phase(name)
 self.phase=name;self.phaseAt=self.t;self.step=1;self.best=nil;self.progress=nil
 self:log('PHASE '..name)
end
local factory={'StorageNorth_CeilingLight','StorageSouth_CeilingLight','B2_Vent_FluorescentLight','B2_Corner_RectLight'}
local office={'Workshop_CeilingLight','Dusk_B1_ResidualDeskLamp','TEMP_Layout_Office_B1',
 'DetectiveDeskRugUE/台灯光源_0_PointLight','DetectiveDeskRugUE/台灯光源_1_SpotLight'}
local emitters={'Lamp_StorageNorth/Mat_ShopLight_Tube','Lamp_StorageSouth/Mat_ShopLight_Tube',
 'UE灯具/风口上方_双灯管','UE灯具/角落矩形灯_SM_Light_Fixture_01_Emissive_1',
 'Lamp_Workshop/Mat_ShopLight_Tube','Mat_Warm_Bulb_Emit'}
local function light(name)
 local o=assert(vans.find_object(name),'Missing '..name)
 return assert(o:get_point_light_comp()or o:get_spot_light_comp()or o:get_rect_light_comp(),'Missing light '..name)
end
function D:check(tag,factoryOn,officeOn)
 local strict=self.scenario~='baseline'
 for group,names in ipairs({factory,office})do
  local on=officeOn;if group==1 then on=factoryOn end
  for _,name in ipairs(names)do
   local c=light(name);local v=c:get_intensity()
   self:log(('LIGHT %s %s enabled=%s intensity=%.5f'):format(tag,name,tostring(c:is_enabled()),v))
   if strict then assert(on and v>0 and c:is_enabled()or not on and v==0,'Light mismatch '..tag..' '..name)end
  end
 end
 for i,name in ipairs(emitters)do
  local r=assert(vans.find_object(name)):get_render_comp();local on=i<=4 and factoryOn or i>4 and officeOn
  self:log('EMITTER '..tag..' '..name..' enabled='..tostring(r and r:is_enabled()))
  if strict then assert(r and r:is_enabled()==on,'Emitter mismatch '..name)end
 end
 local s=assert(require('connecting_workshop_door').get_state())
 self:log('DOOR '..tag..' active='..tostring(s.activated)..' lock='..tostring(s.lockEnabled)..' hinge='..tostring(s.hingeEnabled)..' warning='..tostring(s.warningActive))
 if strict then assert(s.activated==officeOn and s.lockEnabled~=officeOn and s.hingeEnabled==officeOn and s.warningActive==officeOn)end
 if strict then
  local warning=light('连接门_红色警示光源')
  assert(warning:is_enabled()==officeOn and warning:get_intensity()==(officeOn and 32 or 0),'Warning mismatch')
  assert(vans.find_object('连接门/红灯发光灯罩'):get_render_comp():is_enabled()==officeOn)
  assert(vans.find_object('连接门/红灯熄灭灯罩'):get_render_comp():is_enabled()~=officeOn)
 end
 self:log('CHECK '..tag)
end
function D:check_once(tag,factoryOn,officeOn)
 self.checks=self.checks or{};if self.checks[tag]then return end
 self:check(tag,factoryOn,officeOn);self.checks[tag]=true
end
function D:capture(name)if not self.captured then self.captured=true;self:log('CAPTURE '..name)end end
local nextPhase=D.next_phase
function D:next_phase(name)nextPhase(self,name);self.captured=false end
function D:route(goals,dt,nextName)
 if self:walk(goals[self.step],dt,.25)then self.step=self.step+1 end
 if self.step>#goals then self:next_phase(nextName)end
end
function D:on_update(dt)
 self.t=self.t+dt;self.keys={};self.key=nil;self.fire=false;self.look=false;self.dx=0;self.dy=0
 if self.failed or self.done or not exists(self.gatePath)then return end
 if opening.phase=='Menu'then self.key='ENTER'end
 local r=S.warehouseRuntime;if not r or not runtime.is_game_started()then return end
 local o=r.objectives;local e=o.evidence;local p=point(self.player)
 assert(p.x<16,'First-room scope exceeded');assert(r.flow.state~='Combat','Combat entered')
 if not self.initial then self.initial=true;self:check('initial',false,false)end
 if o.workshopPhase~=self.lastPower then
  self.lastPower=o.workshopPhase;self.transitions=(self.transitions or 0)+1
  self:log('POWER '..o.workshopPhase..' t='..self.t)
 end
 if o.workshopPhase=='EntryFlicker'or o.workshopPhase=='TransferFlicker'then
  local v=light(factory[1]):get_intensity()
  self:log('FLICKER '..o.workshopPhase..' t='..o.workshopTime..' intensity='..v)
 end
 local reading=e.session
 if reading then
  assert(o.workshopPhase=='Investigating','Reading changed power')
  if reading.age>.65 and not self.readingChecked then self:check('reading_only',true,false);self.readingChecked=true;self:capture('reading_only')end
  if reading.age>2.2 then
   if not self.cancelSent then self.cancelSent=true;self.key='ESCAPE';self:next_phase('cancel_hold')
   elseif not self.recordSent then self.recordSent=true;self.key='F';self:log('INPUT confirm_receipt')end
  end
  return
 end
 if not runtime.can_control_character()then self.progress=self.t;return end
 self.look=true
 local age=self.t-(self.phaseAt or 0)
 if self.phase=='door'then self:route({{1.12,.8},{1.12,-1.15}},dt,'factory_view')
 elseif self.phase=='factory_view'then
  self:aim({x=4.5,y=2.8,z=-4},dt)
  if age>2 then self:check_once('factory_entered',true,false);self:capture('factory_entered')end
  if age>4 then
   if self.scenario=='baseline'then self.done=true;self:log('DONE baseline_observation=true')
   else self:next_phase('locked_route')end
  end
 elseif self.phase=='locked_route'then self:route({{3.1,-3},{6.7,-3},{6.7,-5.47}},dt,'locked_push')
 elseif self.phase=='locked_push'then
  self:walk({9.35,-5.47},dt,.2)
  if age>4 then
   assert(p.x>7.5 and p.x<8.28,'Closed door failed to block actual CCT')
   self:check('locked_push',true,false);self:log('BLOCKED actual_x='..p.x);self:next_phase('locked_view')
  end
 elseif self.phase=='locked_view'then
  self:aim({x=8.2,y=2.9,z=-5.5},dt)
  if age>1.5 then self:capture('office_dark_door_locked')end
  if age>3.5 then self:next_phase('receipt_route')end
 elseif self.phase=='receipt_route'then self:route({{6.7,-5.47},{6.7,-3},{4.85,-3},{4.85,-2.2}},dt,'receipt')
 elseif self.phase=='cancel_hold'then
  assert(not e:is_recorded()and o.workshopPhase=='Investigating')
  if age>1 then self:check_once('cancelled',true,false);self:capture('cancelled')end
  if age>3 then self:log('CANCEL no_record_no_transfer=true');self:next_phase('receipt')end
 elseif self.phase=='receipt'then
  self:aim(e:get_world_anchor(),dt)
  if r.input.offered==e and self.t-(self.lastF or -10)>1 then self.key='F';self.lastF=self.t;self.readingChecked=false;self.captured=false end
  if e:is_recorded()and not e:is_busy()then self:next_phase('transfer_wait')end
 elseif self.phase=='transfer_wait'then
  if age>3 then self:check_once('office_ready',false,true);assert(e.revision==1);self:capture('factory_dark_after_confirm')end
  if age>5 then self:next_phase('office_route')end
 elseif self.phase=='office_route'then self:route({{4.85,-3},{6.7,-3},{6.7,-5.47},{7.85,-5.47}},dt,'unlocked_view')
 elseif self.phase=='unlocked_view'then
  self:aim({x=8.2,y=2.9,z=-5.5},dt)
  if age>1.5 then self:capture('office_lit_warning_on')end
  if age>3.5 then self:next_phase('push_through')end
 elseif self.phase=='push_through'then
  if self:walk({9.35,-5.47},dt,.15)then
   local q=require('connecting_workshop_door').get_state().leaf:get_local_rotation()
   local angle=wrap(math.deg(2*math.atan(q.y,q.w))-90)
   assert(math.abs(angle)>25,'Hinge did not rotate');self:log('PASSAGE actual_x='..p.x..' hinge_angle='..angle)
   self:next_phase('office_inside')
  end
 elseif self.phase=='office_inside'then
  self:aim({x=11.85,y=2.92,z=-5.32},dt)
  if age>2 then self:check_once('office_inside',false,true);self:capture('office_inside')end
  if age>4 then self:next_phase('duplicate_check')end
 elseif self.phase=='duplicate_check'then
  self:aim({x=10.8,y=1.4,z=-7},dt)
  if age<3 then self.key=math.floor(age*3)%2==0 and'F'or nil end
  if age>4 then
   self:check('duplicate_confirm',false,true);assert(e.revision==1 and self.transitions==5,'Sequence repeated')
   self:capture('office_desk');self:next_phase('finish')
  end
 elseif self.phase=='finish'and age>2 then self.done=true;self:log('DONE first_rooms=true no_combat=true')end
end
function D:on_disable()
 if vans.input==self.proxy then vans.input=self.native end
 self:log('CLEAN input_restored='..tostring(vans.input==self.native))
end
D.on_destroy=D.on_disable
return{Driver=D}
