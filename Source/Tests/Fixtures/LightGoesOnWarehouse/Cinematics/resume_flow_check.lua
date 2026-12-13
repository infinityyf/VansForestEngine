-- Offline checks for the WarehouseSequence delta. Run with the project Scripts on package.path.
-- They exercise gates and observation consistency only. No engine or visual acceptance.
local Flow=require('warehouse_flow')
local function noop()end
local function yes()return true end
local function methods(t)return setmetatable(t,{__index=function()return noop end})end
local enemy=methods{safe=true,set_attack_allowed=function(s,v)s.allowed=v end,
 request_settle=function(s,v)s.settle=v end,is_safe_for_cinematic=function(s)return s.safe end,
 request=function()error('story selected a hand')end}
local camera=methods{begin=function(s,k)s.cut=k;return{}end,
 sample=function()return{complete=true,gameplayViewRestored=true,seconds=7.3}end}
local f=Flow.new{enemy=enemy,actor=methods{begin_reveal=yes},cinema=camera,presentation=methods{},
 actions={reset=yes,cancel=yes,close=yes,acquire=yes,latched=yes,returned=yes},
 interactions=methods{configure_warehouse_switch=yes,reset_warehouse_switch=yes}}
assert(f:reset())
local o={insideWarehouse=true,playerSessionSafe=true,canControlCharacter=true,enemyRevealed=true}
f.entryHandle={};f:change('Entry');f:update(.01,o)
assert(f.state=='Combat'and not enemy.allowed and not enemy.settle)
for i=1,8 do f:update(.1,o);assert(not enemy.allowed)end
f:update(.01,o);assert(enemy.allowed)
assert(f.combatSeconds==0 and f.playableSeconds>.75)
o.engaged=false;for i=1,320 do f:update(.1,o)end
assert(f.state=='Combat'and f.combatSeconds==0 and enemy.allowed)
o.engaged=true;o.fullBodyBlocked=true;f:update(1,o);assert(f.combatSeconds==0)
o.fullBodyBlocked=false;f:update(.25,o);assert(f.combatSeconds==.25)
o.engaged=false;f:update(5,o);assert(f.combatSeconds==.25)
o.engaged=true
o.insideWarehouse=false;local t=f.combatSeconds;f:update(2,o)
assert(enemy.settle and not enemy.allowed and t==f.combatSeconds)
o.insideWarehouse=true;enemy.safe=false;f:update(.2,o);assert(enemy.settle)
enemy.safe=true;f:update(.2,o);assert(not enemy.allowed and not enemy.settle)
f.combatSeconds=29.99;f:update(.02,o);assert(f.state=='HintWait'and enemy.settle)
o.insideWarehouse=false;f:update(.2,o);assert(not rawget(camera,'cut'))
o.insideWarehouse=true;f:update(.1,o);assert(camera.cut=='Hint')
f:update(.1,o);assert(f.state=='Combat'and not enemy.allowed)
for i=1,4 do f:update(.1,o);assert(not enemy.allowed)end
f:update(.2,o);f:update(.01,o);assert(enemy.allowed)
print('PASS autonomous permission, playable grace, outside recovery, safe hint and return')
local selected,visible,pressed,count=nil,true,false,0
package.loaded.interaction_manager={update=noop,is_busy=function()return false end,
 select_nearest=function(filter)if selected and f:can_switch(f.previewOnly)and filter(selected)then return selected end end,
 get_selected=function()return selected end}
vans={input={is_key_pressed=function(k)return pressed==k end}}
local input=require('warehouse_input').new({},nil,{is_gameplay_mode=yes,can_control_character=yes},yes)
input.visible=function(_,target)return target~=nil and visible end
selected={interact=function()assert(f:can_switch()and not f.previewOnly);count=count+1;return true end}
local frame=0
local function tick(key,dt)pressed=key;frame=frame+1;return input:update(dt or .05,frame,true,f,selected)end
if arg and arg[1]=='bounded'then
enemy.safe=false;tick(false);assert(not f.switchIntent)
tick('F');assert(f.switchIntent and enemy.settle and not enemy.allowed and count==0)
visible=false;tick(false);assert(not f.switchIntent)
visible=true;tick('F');tick('ESCAPE');assert(not f.switchIntent)
tick('F');tick(false,3.2);assert(not f.switchIntent)
tick('F');enemy.safe=true;assert(tick(false));tick(false);assert(count==1 and not f.switchIntent)
local current=f.observation
current.returnPreview=true;current.playerSessionSafe=false
selected.get_world_anchor=function()return{x=0,y=1,z=0}end
input.camera={get_camera_comp=function()return{world_to_viewport=function()return{x=.5,y=.5},true end}end}
pressed='F';frame=frame+1;input:update(.01,frame,false,f,selected)
assert(f.switchIntent and count==1 and not selected.previewTurn)
current.playerSessionSafe=true;selected.waitingOnFacing=true;tick(false);assert(count==1)
selected.waitingOnFacing=false;assert(tick(false));assert(count==2)
enemy.safe=false;tick('F');tick('W');assert(not f.switchIntent)
tick('F');assert(f.switchIntent);current.health=100
local hit={};for k,v in pairs(current)do hit[k]=v end;hit.health=72
f:update(.01,hit);assert(not f.switchIntent and count==2)
print('PASS returning pose preview waits for facing, new movement and real health loss cancel')
print('PASS original selection, one F, no polling takeover, lost visibility, Escape, expiry and single dispatch')
else
 enemy.safe=false;tick(false);assert(not enemy.settle and not f.switchIntent)
 enemy.safe=true;assert(tick('F'));tick(false);assert(count==1)
 print('PASS direct manager selection and one F dispatch without a wait queue')
end
local v={frame=3,position={x=0,y=1,z=2},forward={x=1,y=0,z=0},up={x=0,y=1,z=0},fov=50}
local obs={frame=3,base=v,resolved=v,liveGameplay=v,follow={ownerMatches=true,stateFresh=true,velocityFresh=true,actual={position=v.position}},
 criticalPoints={v.position},actor={readyForControl=true,motionOwnerReleased=true},input={mouseEpochFresh=true,receiverReady=true}}
local h=require('warehouse_handoff').new(function()return obs end,{raycast=noop,sweep_sphere=noop})
h:note_return_cut('edge',3);assert(not h:release_ready('edge'))
h:note_return_cut('edge',2);assert(h:release_ready('edge'))
obs.follow.actual.position={x=1,y=1,z=2};assert(not h:plan('edge'))
print('PASS handoff requires post-cut frame and matching live Follow position')
local b={exposure={},bloom={intensity=1},dof={},motionBlur={},chromaticAberration={},vignette={enable=false,intensity=.1}}
local effects=require('warehouse_effects')
local hit=effects.compose(b,{hitAge=.01},{})
local aim=effects.compose(b,{hitAge=.01,aiming=true},{})
assert(hit.vignette.enable and hit.vignette.intensity>aim.vignette.intensity and not b.vignette.enable)
assert(effects.compose(b,{inversionAge=0},{reduceFlashes=true}).bloom.intensity==1)
local owned=nil
vans.postprocess={begin_override=function()assert(not owned);owned=42;return owned,b end,
 update_override=function(k,p)assert(k==owned);return true end,
 release_override=function(k)assert(k==owned);owned=nil;return true end}
local pp=require('warehouse_profile_output').new({})
assert(pp:update({}));assert(pp:set_options({noBlur=true}));assert(not owned)
assert(pp:update({}));assert(pp:release());assert(pp:release());assert(not owned)
print('PASS reduced feedback, base immutability, option release, reacquisition and idempotent release')
local state={phase='hunt',reset=1,locomotion={generation=1,grounded=true,ready=true,state='Idle'}}
package.loaded.slice_state=state
package.loaded.demohall_runtime={}
package.loaded.slice_lighting={}
package.loaded.palm_tracks={}
package.loaded.slice_encounter={Encounter={}}
local owner=require('palm_performance').Encounter
local a=setmetatable({flowEpoch=7,manualInputEnabled=false,sense={visible=true,clear=true,inReach=true,distance=1.6}},{__index=owner})
a:set_autonomous(true);a:set_attack_allowed(true)
assert(not a:request('r')and not a:is_engaged(7))
a.sense.exchanged=true;assert(a:is_engaged(7)and not a:is_engaged(8))
a.sense.visible=false;assert(not a:is_engaged(7));a.sense.visible=true
a.sense.distance=5;a.sense.inReach=false;assert(not a:is_engaged(7))
local m=state.locomotion;m.ready=false;m.state='PalmWalk';m.actualVelocity={x=.6,z=0}
assert(a:is_engaged(7));m.blocked=true;assert(not a:is_engaged(7))
m.blocked=false;m.actualVelocity.x=0;assert(not a:is_engaged(7))
state.phase='release_tail';a.releaseTail={};a.enemySlot=1;assert(a:is_engaged(7))
a:set_autonomous(false);assert(not a:request('l'))
print('PASS enemy observation rejects pre-exchange, stale, invisible, stalled and distant idle samples')

local decision=require('palm_decision')
local blocked=false
vans.physics_query={raycast=function()return blocked end}
local body={is_valid=yes,get_transform=function()return{get_position=function()return{x=0,y=1,z=7}end}end}
local c={enemy={get_transform_id=function()return 1 end},head=body,chest=body,sense={untilMemory=-1}}
local e,p={x=0,y=0,z=0},{x=0,y=0,z=7}
assert(decision.sight_geometry(c,e,p,0,false))
blocked=true;assert(not decision.sight_geometry(c,e,p,0,false))
blocked=false;assert(not decision.sight_geometry(c,e,p,180,false))
assert(c.sense.last==nil and c.sense.exposedSince==nil and c.sense.untilMemory==-1)
print('PASS shared initial sight geometry respects occlusion and cone without touching exposure or memory')
