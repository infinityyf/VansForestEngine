-- 原生验收驱动只发送原输入门面，不写角色位置、任务事实、止挡或敌人结果。
local S=require('slice_state')
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local D={__fields={gatePath={type='string',default=''},scenario={type='string',default='smoke'}}}
local function wrap(x)return(x+180)%360-180 end
local function clamp(v,k)return math.max(-k,math.min(k,v))end
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
local function point(o)return o:get_transform():get_position()end
function D:log(text)vans.log('[ObjectiveNative] '..text)end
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
 if self.phase=='warehouse'and self.t-(self.walkReport or 0)>1 then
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
function D:walk_switch()
 local stand=require('leon_warehouse_contact_data').anchors.stand
 local p=point(self.player);local x,z=stand[1]-p.x,stand[3]+.19-p.z;local n=math.sqrt(x*x+z*z)
 if n<.065 then self:log('SWITCH_POSITION actual='..p.x..','..p.z);return true end
 local c=self.cam:get_camera_control_snapshot();if not c or not c.completed then return false end
 local f=c.gameplay.forward;local length=math.sqrt(f.x*f.x+f.z*f.z)
 local forward=(x*f.x+z*f.z)/(n*length);local right=(-x*f.z+z*f.x)/(n*length)
 if forward>.34 then self.keys.W=true elseif forward<-.34 then self.keys.S=true end
 if right>.34 then self.keys.D=true elseif right<-.34 then self.keys.A=true end
 self.keys.LEFT_ALT=true;return false
end
function D:bridge_checks(r)
 assert(type(vans.action.revoke_action_set)=='function'and type(vans.action.enqueue_event)=='function')
 local ok,why=vans.action.enqueue_event(r.enemy.playerGuid,{index=1,generation=0},'Native.Invalid',{})
 assert(ok==nil and type(why)=='string','Invalid generation accepted')
 ok,why=self.cam:project_resolved_world_to_viewport({x=1,y=2})
 assert(ok==nil and type(why)=='string','Partial position accepted')
 local set=r.actions.actionSet
 ok,why=vans.action.revoke_action_set(r.enemy.playerGuid,{index=set.index,generation=set.generation+1})
 assert(ok==false and type(why)=='string','Stale ActionSet accepted')
 assert(r.objectiveView.Layout:set_property('Width',1920)==true,'UI setter lost success result')
 assert(r.objectiveView.Layout:set_property('NotAnObjectiveProperty',1)==false,'Invalid UI property accepted')
 self:log('BRIDGE invalid_generation_and_stale_set_rejected=true')
 self.uiSub=vans.ui.on_prepare(function()
  local view=self.cam:get_camera_control_snapshot();local p=point(self.player)
  local result=self.cam:project_resolved_world_to_viewport({x=p.x,y=p.y+1,z=p.z})
  assert(result and result.frame==view.frame and view.frame==view.workingFrame,'Projection is not the current final frame')
  self.samples=self.samples+1
  if self.samples==3 then self:log('UI_PREPARE current_final_frame=true')end
 end)
end
function D:on_update(dt)
 self.t=self.t+dt;self.keys={};self.key=nil;self.fire=false;self.look=false;self.dx=0;self.dy=0
 if self.failed or self.done or not exists(self.gatePath)then return end
 local r=S.warehouseRuntime
 if r and not self.checked then self:bridge_checks(r);self.checked=true end
 if opening.phase=='Menu'then self.key='ENTER'end
 if not r or not runtime.is_game_started()then return end
 local snapshot=r.objectives:snapshot();local p=point(self.player)
 if snapshot.id~=self.lastStage then self.lastStage=snapshot.id;self:log('STAGE '..tostring(snapshot.id))end
 if snapshot.status=='Failed'then self.failed=true;self:log('FAIL objective_failed '..tostring(r.objectives.stages.error));return end
 if self.scenario=='smoke'then
  if snapshot.index==1 and self.samples>15 and self.t>4 then self.done=true;self:log('DONE smoke=true')end
  return
 end
 if self.scenario=='inspect'and snapshot.index==3 then
  if (r.objectiveView.age or 0)>1.2 then self.done=true;self:log('DONE inspection_and_goal_feedback=true')end
  return
 end
 local reading=r.objectives.evidence.session
 if reading then
  if not self.budgetChecked then
   local ok=vans.action.enqueue_event(r.enemy.playerGuid,reading.handle,'Native.InvalidBudget',{data=string.rep('x',5000)})
   assert(ok==false and not r.objectives.evidence:is_recorded(),'Oversized payload changed evidence')
   self.budgetChecked=true;self:log('BRIDGE oversized_payload_rejected=true')
  end
  if reading.age>.55 then
   if self.scenario=='cancel'and not self.cancelSent then self.key='ESCAPE';self.cancelSent=true;self.cancelAt=self.t
   elseif not self.recordSent then self.key='F';self.recordSent=true end
  end
  return
 end
 if not runtime.can_control_character()then self.progress=self.t;return end
 self.look=true
 if self.phase=='door'then
  local goals={{1.12,.8},{1.12,-1.15}}
  if self:walk(goals[self.step],dt)then self.step=self.step+1 end
  if self.step>#goals then self:next_phase('receipt')end
 elseif self.phase=='receipt'then
  if not self.atReceipt then
   local goals={{3.1,-2.1},{3.58,-1.8}}
   self.receiptStep=self.receiptStep or 1
   if self:walk(goals[self.receiptStep],dt,.35)then self.receiptStep=self.receiptStep+1 end
   self.atReceipt=self.receiptStep>#goals;return
  end
  local anchor=r.objectives.evidence:get_world_anchor();self:aim(anchor,dt)
  if self.cancelSent and not self.cancelVerified then
   assert(not r.objectives.evidence:is_recorded()and snapshot.index==2,'Precommit cancel advanced the stage')
   self.cancelVerified=true;self:log('CANCEL kept_stage=true recorded=false')
  end
  if r.objectives.evidence:is_recorded()then
   assert(snapshot.index==2 or snapshot.index==3);self:log('RECEIPT real_record=true');self:next_phase('warehouse')
  elseif r.input.offered==r.objectives.evidence and self.t-(self.lastF or -10)>.9 then
   self.lastF=self.t;self.key='F'
  end
  if self.t-(self.lastReport or 0)>5 then
   self.lastReport=self.t;local evidence=r.objectives.evidence
   local origin=self.cam:get_resolved_view_position();local x,y,z=anchor.x-origin.x,anchor.y-origin.y,anchor.z-origin.z
   local d=math.sqrt(x*x+y*y+z*z)
   local hit=vans.physics_query.raycast({origin=origin,direction={x=x/d,y=y/d,z=z/d},distance=d-.04,
    collision_layer='Camera',include_static=true,include_dynamic=true,include_controllers=false,include_triggers=false})
   local uv,onScreen=self.cam:world_to_viewport(anchor)
   self:log('RECEIPT offered='..tostring(r.input.offered==evidence)..' visible='..tostring(r.input:visible(evidence))
    ..' distance='..evidence:distance_to_player()..' available='..tostring(evidence:is_interaction_available())
    ..' blocker='..tostring(hit and(hit.object_name or hit.object_guid or hit.transform_id))..' uv='..uv.x..','..uv.y..' on_screen='..tostring(onScreen))
  end
 elseif self.phase=='warehouse'then
  local goals={{3.1,-3.0},{3.1,-4.9},{6.7,-4.9},{6.7,-6.8},{9.4,-6.8},{12.8,-5.8},{14.8,-5.8},{14.8,-3.2},{17.0,-3.2},{17.0,-6.2},{23.5,-6.2},{23.5,-10.45},{28.1,-10.7},{29.8,-10.7}}
  if self:walk(goals[self.step],dt)then self:log('WAYPOINT '..self.step);self.step=self.step+1 end
  if self.scenario=='early'and self.step==#goals then self:next_phase('early_corner')
  elseif self.step>#goals then self:next_phase('combat')end
 elseif self.phase=='early_corner'then
  if self:walk({28.3,-12.35},dt)then self:next_phase('switch')end
 elseif self.phase=='combat'then
  local e=point(self.enemy);self:aim({x=e.x,y=e.y+1.16,z=e.z},dt)
  if r.flow.state=='Combat'and not self.equipped then self.key='H';self.equipped=true end
  if S.phase=='attack'and S.attackHandle and S.attackTime>=.58 then
   local key=S.attackHandle.index..':'..S.attackHandle.generation
   if not self.shots[key]then self.fire=true;self.shots[key]=true end
  end
  if snapshot.index==5 then self:next_phase('switch')end
 elseif self.phase=='switch'then
  self:aim({x=31.03,y=1.6,z=-13.10},dt)
  if not self.atSwitch then self.atSwitch=self:walk_switch();return end
  if r.input.offered and self.t-(self.lastF or -10)>1.0 then self.key='F';self.lastF=self.t end
  if r.flow.committed then self:log('LATCH real_business=true');self:next_phase('return')end
 elseif self.phase=='return'then
  if snapshot.index==6 then
   assert(r.actions:is_complete(),'UI advanced before GAF completion');self:log('SWITCH gaf_and_business_completed=true')
   self:next_phase('exit')
  end
 elseif self.phase=='exit'then
  local goals={{29.2,-10.65},{26.0,-10.45},{24.2,-10.45}}
  if self:walk(goals[self.step],dt)then self.step=self.step+1 end
  if self.step>#goals then self:next_phase('finish')end
 elseif self.phase=='finish'and snapshot.index==7 then
  assert(r.flow.withdrew and r.flow.committed and self.samples>20)
  if self.t-self.phaseAt<2.5 then return end
  self.resetEpoch=r.flow.epoch;self.key='X';self:next_phase('reset_check')
 elseif self.phase=='reset_check'and r.flow.epoch>self.resetEpoch and runtime.can_control_character()then
  assert(snapshot.index==3 and r.objectives.evidence:is_recorded()and r.actions.session==nil,
   'Checkpoint reset did not restore the objective and retained evidence')
  self:log('RESET checkpoint_objective=3 evidence_retained=true old_action_retired=true')
  self.done=true;self:log('DONE route=true scenario='..self.scenario..' final_projection_samples='..self.samples)
 end
end
function D:on_disable()
 if self.uiSub then self.uiSub:unsubscribe();self.uiSub=nil end
 if vans.input==self.proxy then vans.input=self.native end
 self:log('CLEAN input_restored='..tostring(vans.input==self.native))
end
D.on_destroy=D.on_disable
return {Driver=D}
