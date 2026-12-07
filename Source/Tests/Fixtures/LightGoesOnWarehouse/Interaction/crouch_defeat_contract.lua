-- Candidate methods are real. Only engine observations and unrelated owners are mocked.
runtime=require('demohall_runtime');runtime.begin_game()
state={};character={};S={warehouseRuntime=true}
local low,ground,clear=false,true,true
local center=.92
local cct={}
function cct:get_capsule_state()return {crouched=low,half_height=low and .6 or .9}end
function cct:is_grounded()return ground end
function cct:can_resize_capsule(h)return clear end
function cct:resize_capsule(h,c)assert(clear and not c);low=false;center=center+.3;return true end
function cct:set_position(p)center=p.y end
local function noop()end
cct.set_motion_intent=noop;cct.clear_motion_intent=noop;cct.seed_motion_velocity=noop;cct.set_facing_yaw=noop
local anim={height=.88,plays=0,set_int=noop,set_root_motion_enabled=noop}
function anim:get_bone_world_position(n)return {y=n=='pelvis'and self.height or 0}end
function anim:play_slot(slot,alias)
 assert(low and slot=='hc-encounter'and alias=='HC_PlayerDefeatCrouch')
 self.plays=self.plays+1;self.status='Playing';return self.plays
end
function anim:drive_slot(h,t,w)self.t=t;self.w=w;return true end
function anim:stop_slot(h,b)assert(b==0);self.status='BlendingOut';return true end
function anim:get_slot_status(h)return {state=self.status}end
local obj={is_valid=function()return true end,get_guid=function()return 'same-player'end,
 get_anim_comp=function()return anim end,get_cct_comp=function()return cct end}
local transform={get_position=function()return {x=0,y=0,z=0}end,get_rotation=function()return {y=0}end}
local mover=setmetatable({cct=cct,anim=anim,base='Idle',baseA='Base_Idle',fade=1,clock=0,standingHeight=1.1,
 get_transform=function()return transform end,get_object=function()return obj end,update_acting=noop},{__index=M.LeonMove})
function mover:enter(n,alias)assert(not low or alias:find('Crouch'));self.base=n;self.baseA=alias;self.clock=0;self.loop=true end
function mover:write_base(dt)self.clock=self.clock+dt end
function delta(a,b)return a-b end
function duration()return 1.66 end
function shot_action_window()return false end
context_interactions={is_busy=function()return false end,is_pose_restoring=function()return false end,
 request_warehouse_entry_stop=function(o,c)return mover:request_warehouse_entry_stop(o,c)end,
 release_warehouse_entry_stop=function(o)return mover:release_warehouse_entry_stop(o)end,
 warehouse_entry_stop_ready=function(o)local s=mover.warehouseEntryStop;return s and s.owner==o and s.ready and s.facts end}
package.loaded.leon_interactions=context_interactions
package.loaded.slice_state=S;package.loaded.interaction_manager={get_session=noop}
_G.__demohall_character_state={activeName='test'}
package.loaded.leon_interaction_state={actors={test={object=obj,mover=mover,motor=cct}}}
local hp=0;vans={log=noop,action={read_attribute=function()return hp end}}
local enemy={player=obj,enemy=obj,checkpoint={},release=noop,player_pose=function(self)self.played=true end}
for _,name in ipairs({'enemy','player'})do enemy.checkpoint[name]={halfHeight=.9,center={y=.92},yaw=0}end
function enemy:reset_for_retry()checkpoint(self);return true end
enemy.pendingLowHit='LeonBound';pending(enemy);assert(not enemy.played)
hp=10;enemy.pendingLowHit='LeonFlinch';pending(enemy);assert(enemy.played)
local a=require('warehouse_actor').new(enemy)
local frame=0;local camera={get_camera_comp=function()return {get_camera_control_snapshot=function()return {completed=true,frame=frame}end}end}
local function tick(n)
 for i=1,n do
  frame=frame+1;a:update(1/60,camera)
  if mover.warehouseEntryStop then mover:drive_warehouse_entry_stop(1/60)end
 end
end
tick(2);assert(a.checkpointStand.height==.88)
local function crouch()
 low=true;anim.height=.31;mover.base='CrouchIdle';mover.baseA='Base_CrouchIdle';mover.actualVelocity={x=0,z=0}
end
crouch();assert(not mover:request_warehouse_entry_stop({},{on_stopped=noop}))
a:release('death');tick(140);assert(a.defeat.held and anim.t==1.85 and anim.plays==1)
a:release('retry');clear=false;a:reset_for_retry(1,true)
assert(low and math.abs(center-.62)<1e-6);tick(3);assert(runtime.character_restricted())
clear=true;tick(3);assert(not low and math.abs(center-.92)<1e-6)
anim.height=.88;tick(3);assert(runtime.character_restricted()) -- outgoing slot
anim.status='Interrupted';anim.height=.31;tick(3);assert(runtime.character_restricted())
anim.height=.88;tick(1);a:update(0,camera);assert(runtime.character_restricted())
local other={};runtime.acquire_character_restriction(other);tick(1);assert(not a.defeatReturn and runtime.character_restricted())
runtime.release_character_restriction(other);assert(runtime.can_control_character())
for _,back in ipairs({false,true})do
 crouch();mover.walkBack=back;mover.actualVelocity.z=1
 a:release('death');tick(1);assert(mover.base==(back and 'CrouchWalkEndBack'or'CrouchWalkEnd'))
 mover.actualVelocity.z=0;tick(35);assert(mover.base=='CrouchIdle'and a.defeat.low)
 a:release('retry');a:reset_for_retry(2,true);anim.status='Interrupted';anim.height=.88;tick(3);assert(runtime.can_control_character())
end
crouch();a.checkpointStand=nil;a:release('death');a:release('retry');a:reset_for_retry(3,true)
tick(6);assert(runtime.character_restricted()and not low)
anim.height=.88;tick(3);assert(runtime.character_restricted());tick(1);assert(runtime.can_control_character())

