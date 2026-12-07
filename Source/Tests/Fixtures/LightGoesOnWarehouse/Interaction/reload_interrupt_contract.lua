-- Real owner methods and original ended subscription, simulated event delivery.
local callback,requests,phaseChanges,accept,synchronous=nil,0,0,true,false
local player={get_anim_comp=function(self)return self end}
local slot={slotId='hc-encounter',state='Playing',clipName='LeonBound'}
function player:get_slot_status(h)assert(h==7);return slot end
local encounter={player=player,playerGuid='p',playerSlot=7}
local gun=setmetatable({actionHostOwnerGuid='p',actions={},flashlightOn=true},{__index=Pistol})
state.pistol=gun
function gun:set_pistol_phase(phase)phaseChanges=phaseChanges+1;self.phase=phase end
local function ended(g,completed)
 callback(nil,{handle={index=8,generation=g},end_reason=completed and 0 or 1,error_code=completed and 0 or 1})
end
vans={log=function()end,action={
 subscribe_action_event=function(id,n,fn)assert(id=='p'and n=='ended');callback=fn;return 1 end,
 request_cancel=function(id,h)
  assert(id=='p'and h==gun.actions.reload and state.weaponBusy and character.fullBodyActionActive)
  requests=requests+1
  if synchronous then ended(h.generation,false)end
  return accept,accept and ''or'rejected'
 end}}
assert(gun:ensure_pistol_subscription())
local function start(g)
 gun.phase='Reloading';gun.actions.reload={index=8,generation=g};startBusy()
end
start(1)
for _,status in ipairs({'Queued','Rejected','Invalid','BlendingOut'})do slot.state=status;taken(encounter)end
slot.state='BlendingIn';slot.slotId='other';taken(encounter);slot.slotId='hc-encounter'
assert(not gun:interrupt_reload_for_full_body('other','death'))
gun.actions.shot={index=9,generation=1};taken(encounter);gun.actions.shot=nil
assert(requests==0)
taken(encounter);taken(encounter);assert(gun:interrupt_reload_for_full_body('p','death'))
assert(requests==1 and gun.actions.reload and state.weaponBusy and state.ownsWeaponAction and character.fullBodyActionActive)
ended(0,false);assert(gun.actions.reload and state.weaponBusy)
ended(1,false);ended(1,false)
assert(not gun.actions.reload and not state.weaponBusy and not state.ownsWeaponAction and not character.fullBodyActionActive)
assert(phaseChanges==1 and gun.phase=='Equipped'and not gun.reloadCancelPending and gun.flashlightOn)
start(2);ended(1,false);assert(state.weaponBusy);ended(2,true);assert(requests==1 and phaseChanges==2)
start(3);accept=false;slot.state='Playing';slot.clipName='LeonFlinch';taken(encounter)
assert(requests==2 and not gun.reloadCancelPending and gun.actions.reload and state.weaponBusy)
accept=true;synchronous=true;assert(gun:interrupt_reload_for_full_body('p','death'))
assert(requests==3 and not gun.actions.reload and not gun.reloadCancelPending and not state.weaponBusy and phaseChanges==3)
local rates={}
for _,low in ipairs({false,true})do
 local layer=require('leon_native_layers').new(require('leon_source_data'))
 local f={action='Reload',weaponKey=low and 'ReloadTacticalCrouch'or'ReloadTactical',weaponTime=.9,weaponLength=3.25,equipped=true,crouching=low}
 for i=1,30 do layer:update(1/60,f)end
 f.action='Idle';local first=layer:update(1/60,f)
 assert(layer.upperState=='UpperIdle'and first.finalUpperBlend and first.baseFromReload==not low)
 local nextFrame=layer:update(1/60,f);assert(not nextFrame.baseFromReload)
 local last
 for i=1,60 do last=layer:update(1/60,f)end
 assert(not last.finalUpperBlend and last.upperWeight==0 and last.upperTransition==1)
 rates[#rates+1]=f.weaponKey..'='..tostring(layer.upperSeconds)
end
report=table.concat(rates,', ')
-- Exercise actual combat/death call sites; no real hit, action or actor exists.
synchronous=false
S={phase='attack',attackTime=.6,epoch=1,attackHand='r',attackHandle={index=17,generation=3},time=1,warehouseRuntime=true}
function same(a,b)return a and b and a.index==b.index and a.generation==b.generation end
function valid(o)return o==player end
function action()return {handle=S.attackHandle,elapsed_seconds=.6}end
local low=false
function player:get_cct_comp()return self end
function player:get_capsule_state()return {crouched=low}end
local locked=false
runtime={acquire_character_restriction=function()locked=true end}
function encounter:player_pose(name)slot.clipName=name;self.playerSlot=7 end
function encounter:act()return S.attackHandle end
setmetatable(encounter,{__index=C})
local ev={handle=S.attackHandle,payload={hitType='melee',hitRegion='LeftArm'}}
start(4);encounter:hit({handle={index=17,generation=2},payload=ev.payload});assert(requests==3)
encounter:hit(ev);encounter:hit(ev);assert(requests==4 and locked and slot.clipName=='LeonFlinch');ended(4,false)
low=true;S.contact=nil;S.attackHand='l';start(5);encounter:hit(ev);assert(requests==4)
local health=12;vans.action.read_attribute=function()return health end
encounter:pending();assert(requests==5 and slot.clipName=='LeonBound');ended(5,false)
S.contact=nil;start(6);encounter:hit(ev);health=0;encounter:pending();assert(requests==5)
package.loaded.slice_state=S
package.loaded.leon_interactions={release_warehouse_entry_stop=function()end}
package.loaded.interaction_manager={get_session=function()end}
package.loaded.leon_interaction_state={actors={}}
package.loaded.demohall_runtime=runtime
S.phase='release_tail'
local adapter=require('warehouse_actor').new(encounter)
adapter:release('death');adapter:release('death')
assert(requests==6 and gun.actions.reload and state.weaponBusy)
ended(6,false);assert(not state.weaponBusy and gun.flashlightOn)

