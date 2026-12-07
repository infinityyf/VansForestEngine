-- Offline contracts only. No Editor, physics, input injection or native acceptance.
local root=assert(arg[1],'candidate directory required')
local function module(name)return assert(loadfile(root..'/warehouse_'..name..'.lua'))()end
for _,name in ipairs({'flow','cinema','handoff','input','effects','lighting'})do
 assert(loadfile(root..'/warehouse_'..name..'.lua'));print('PARSE '..name)
end
local checked=0
local function check(ok,name)assert(ok,name);checked=checked+1;print('CONTRACT '..name)end
local enemy={safe=true,requests=0}
function enemy:request(hand)self.pending=hand;self.requests=self.requests+1 end
function enemy:set_attack_allowed(value)self.allowed=value;if not value then self.pending=nil end end
function enemy:request_settle(value)self.settle=value end
function enemy:is_safe_for_cinematic()return self.safe end
function enemy:set_manual_input_enabled(value)self.manual=value end
local interactions={busy=false}
function interactions.configure_warehouse_switch(c)interactions.callbacks=c;return true end
function interactions.reset_warehouse_switch()return true end
function interactions.is_busy()return interactions.busy end
function interactions.is_pose_restoring()return false end
local cinema={begins=0}
function cinema:begin(kind)self.begins=self.begins+1;return{kind=kind}end
for _,n in ipairs({'stop','stop_all','restore_resolved_gameplay','set_return_gate','mark_contact','synchronize_contact','request_return'})do cinema[n]=function()return true end end
function cinema:sample()return{seconds=1,complete=false,gameplayViewRestored=false}end
local actor={}
for _,n in ipairs({'request_entry_stop','begin_reveal','begin_inversion','reset_for_retry','release'})do actor[n]=function()end end
local presentation={}
for _,n in ipairs({'set_lighting','cue','clear_effects','release'})do presentation[n]=function()end end
local flow=module('flow').new({enemy=enemy,interactions=interactions,cinema=cinema,actor=actor,presentation=presentation})
flow:reset();flow.entrySeen=true;flow:change('Combat')
local function observation(inside)return{insideWarehouse=inside,canControlCharacter=true,playerSessionSafe=true,enemyCanRequest=true}end
flow:update(.1,observation(true))
check(enemy.requests==1 and cinema.begins==0,'combat_requests_use_TPS_without_camera_session')
local before=flow.combatSeconds
flow:update(.1,observation(false))
check(not enemy.pending and not enemy.allowed and enemy.settle and flow.combatSeconds==before,'outside_clears_request_and_settles_without_counting')
check(flow.entrySeen and not flow.hintSeen,'outside_preserves_encounter_facts')
enemy.safe=false;flow:update(.2,observation(true))
check(not enemy.allowed and flow.returnFromOutside,'reentry_waits_for_actual_recovery')
local settledBefore=flow.combatSeconds
enemy.safe=true;flow:update(.1,observation(true))
check(flow.combatSeconds==settledBefore and not flow.returnFromOutside,'reentry_release_frame_does_not_consume_grace')
flow.nextAttackAt=flow.combatSeconds+.75
for _=1,7 do flow:update(.1,observation(true))end
check(enemy.requests==1,'reentry_observation_grace_before_next_request')
flow:update(.06,observation(true));check(enemy.requests==2,'requests_resume_after_grace')
flow.combatSeconds=30;flow.hintSeen=false;flow:update(.01,observation(false))
check(flow.state=='HintWait' and cinema.begins==0,'outside_hint_wait_does_not_take_camera')
flow:update(.5,observation(false));check(cinema.begins==0,'outside_hint_wait_remains_TPS')
flow:update(.01,observation(true));check(flow.state=='Hint'and cinema.begins==1,'safe_inside_hint_is_explicit_cutscene')
flow:reset();flow.observation=observation(true);flow.observation.enemyDormant=true
local target={};local session={revision=3}
check(flow:acquired(target,session)and cinema.begins==1,'F_reservation_and_Approach_keep_TPS')
interactions.callbacks.on_contact_started(target,session)
check(cinema.begins==2 and flow.contactHandle.kind=='SwitchContact','E1_waits_for_B_real_contact_start')
flow:released(target,session,true,'user_cancel')
check(flow.state=='RecoverSwitch'and flow.contactHandle~=nil,'cancel_keeps_camera_until_pose_restore_and_valid_return')
flow:reset();check(not flow.contactHandle and not flow.target and not flow.revision,'retry_discards_old_camera_and_session_handles')

local acquireCount=0
local runtime={acquire_control=function()acquireCount=acquireCount+1;return true end}
local adapter=module('cinema').new({},nil,runtime,{plan=function()return nil,'unobserved'end,release_ready=function()return false end})
check(not adapter:begin('Combat',1)and not adapter:begin('Approach',1)and acquireCount==0,'non_cutscene_states_cannot_acquire_camera')
check(not adapter:request_return(nil,'CancelToGameplay')and acquireCount==0,'missing_return_observation_cannot_acquire_control')

local view={position={x=0,y=1.5,z=0},forward={x=1,y=0,z=0},up={x=0,y=1,z=0},fov=42,frame=8}
local context={frame=8,resolved=view,liveGameplay=view,criticalPoints={{x=1,y=1.5,z=0}},
 follow={ownerMatches=true,stateFresh=true,velocityFresh=true},
 actor={readyForControl=true,poseRestoring=false,motionOwnerReleased=true},
 input={mouseEpochFresh=true,receiverReady=true}}
local blocked=false
local observer=module('handoff').new(function()return context end,{sweep_sphere=function()return blocked and{distance=0}or nil end,raycast=function()return nil end})
check(observer:plan('EntryToGameplay').mode=='Cut','default_return_is_validated_clean_cut')
observer:note_return_cut('EntryToGameplay',7)
check(observer:release_ready('EntryToGameplay'),'coherent_view_actor_input_admits_release')
context.actor.poseRestoring=true;check(not observer:release_ready('EntryToGameplay'),'pose_blend_tail_blocks_release');context.actor.poseRestoring=false
context.input.mouseEpochFresh=false;check(not observer:release_ready('EntryToGameplay'),'stale_mouse_blocks_release');context.input.mouseEpochFresh=true
blocked=true;check(not observer:plan('EntryToGameplay'),'camera_overlap_refuses_return_target')
print('OFFLINE_CONTRACTS '..checked..' PASS; NATIVE_NOT_RUN')
