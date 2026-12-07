-- Offline owner contract only. No native character, camera or pose is evaluated.
local runtime=require('demohall_runtime')
runtime.begin_game()
local outside={}
local stop,ready,blocked
local anim={height=.88,plays=0,stops=0}
function anim:get_bone_world_position(n)return {y=n=='pelvis'and self.height or 0}end
function anim:play_slot(slot,alias,loop,rate,priority)
 assert(slot=='hc-encounter'and alias=='HC_PlayerDefeat'and not loop and rate==1 and priority==100)
 self.plays=self.plays+1;self.state='Playing';self.t=0;return self.plays
end
function anim:drive_slot(h,t,w)
 assert(h==self.plays and t>=self.t and w>=0 and w<=1)
 self.t=t;self.w=w;return not self.reject
end
function anim:stop_slot(h,b)assert(h==self.plays and b==0);self.stops=self.stops+1;self.state='Interrupted';return true end
function anim:get_slot_status(h)assert(h==self.plays);return {state=self.state}end
local obj={is_valid=function()return true end,get_anim_comp=function()return anim end}
_G.__demohall_character_state={activeName='test'}
package.loaded.leon_interaction_state={actors={test={object=obj,mover={},motor={get_capsule_state=function()return {crouched=false}end}}}}
package.loaded.slice_state={}
package.loaded.interaction_manager={get_session=function()end}
package.loaded.leon_interactions={
 is_busy=function()return blocked end,is_pose_restoring=function()return false end,
 request_warehouse_entry_stop=function(owner,c)
  assert(runtime.character_restricted())
  if runtime.character_restricted(c.restrictionOwner)then return false end
  stop=owner;ready={grounded=true,blendComplete=true};c.on_stopped(obj,ready);return true
 end,
 warehouse_entry_stop_ready=function(owner)if owner==stop then return ready end end,
 release_warehouse_entry_stop=function(owner)if owner==stop then stop=nil;ready=nil end end}
vans={log=function()end}
local a=require('warehouse_actor').new({release=function()end})
local frame=0
local camera={get_camera_comp=function()return {get_camera_control_snapshot=function()return {completed=true,frame=frame}end}end}
local function tick(n)for i=1,n do frame=frame+1;a:update(1/60,camera)end end
runtime.acquire_character_restriction(outside)
a:release('death');tick(2);assert(not stop and anim.plays==0)
runtime.release_character_restriction(outside);blocked=true;tick(2);assert(not stop)
blocked=false;tick(3);assert(anim.plays==1 and anim.w>0 and anim.w<1 and not runtime.can_control_character()and runtime.can_control_camera())
tick(180);assert(anim.plays==1 and anim.t==1.85 and anim.w==1 and a.defeat.held)
a:release('retry_requested');assert(stop and anim.stops==0)
a:release('retry');assert(not stop and anim.stops==1 and anim.w==0)
anim.height=.57;tick(4);assert(runtime.character_restricted())
anim.height=.88;tick(1);a:update(0,camera);assert(runtime.character_restricted())
tick(1);assert(runtime.can_control_character())
a:release('death');tick(5);assert(anim.plays==2 and anim.w<1)
runtime.acquire_character_restriction(outside);a:release('retry');tick(2)
assert(not a.defeatReturn and runtime.character_restricted())
runtime.release_character_restriction(outside);assert(runtime.can_control_character())
anim.reject=true;a:release('death');tick(7);assert(a.deathError and anim.plays==3)
a:release('disabled');assert(runtime.can_control_character()and not stop)
