-- 项目逻辑合同：使用实际阶段/证据/适配模块，只有引擎边界使用 mock。
local project=assert(arg[1]);package.path=project..'/Scripts/?.lua;'..package.path
local passed=0
local function check(name,fn)fn();passed=passed+1;print('CONTRACT '..name)end
vans={log=function()end,input={is_key_pressed=function()return false end}}
local Stages=require('objective_stages')
local defs=require('objective_definitions')
local function stage_fixture()
 local state={active=0,entered=0,callbacks={},released=0}
 local hooks={}
 for _,d in ipairs(defs)do for _,phase in ipairs({'enter','running','achieved','exit','cancel'})do
  for _,n in ipairs(d[phase])do hooks[n]=function()return true end end
 end end
 local flow=Stages.new({hooks=hooks,prepare=function(scope)
  state.active=state.active+1
  scope:own('test_resource',function()state.active=state.active-1;state.released=state.released+1;return true end)
  state.callbacks[#state.callbacks+1]=function()if scope.active then state.callbackHits=(state.callbackHits or 0)+1 end end
  if state.failPrepare==scope.index then return false,'injected preparation failure'end
  if state.failCleanup==scope.index then scope:own('failing_resource',function()return false,'injected release failure'end)end
  return true
 end,trace=function()state.entered=state.entered+1 end})
 local facts={started=true,playerReady=true,controlReady=true}
 return flow,facts,state,hooks
end
check('six_stages_require_distinct_business_facts',function()
 local f,q,s=stage_fixture();f:update(q);assert(f:snapshot().index==1)
 for _=1,3 do f:update(q)end;assert(s.entered==1)
 q.workshopEntered=true;f:update(q);assert(f:snapshot().index==2)
 q.receiptRecorded=true;q.evidenceBusy=true;f:update(q);assert(f:snapshot().index==2)
 q.evidenceBusy=false;f:update(q);assert(f:snapshot().index==3)
 q.entrySeen=true;f:update(q);assert(f:snapshot().index==4)
 q.switchKnown=true;f:update(q);assert(f:snapshot().index==5)
 q.committed=true;f:update(q);assert(f:snapshot().index==5)
 q.encounterComplete=true;f:update(q);assert(f:snapshot().index==5)
 q.switchActionComplete=true;f:update(q);assert(f:snapshot().index==6)
 q.withdrew=true;f:update(q);assert(f:snapshot().index==7 and s.active==1)
 assert(f:close('scene_unload'));assert(s.active==0)
end)
check('repeat_enter_and_duplicate_success_are_idempotent',function()
 local f,q,s=stage_fixture();f:update(q);assert(f:enter(1,q));assert(s.entered==1 and s.active==1)
 q.workshopEntered=true;f:update(q);local revision=f.revision;f:update(q)
 assert(f.revision==revision and f.current.index==2);assert(f:close())
end)
check('early_encounter_is_bypassed_not_falsely_completed',function()
 local f,q,s,h=stage_fixture();f:update(q);q.workshopEntered=true;f:update(q)
 local achieved=0;local cancelled=0
 defs[2].achieved={'TestAchieved'};h.TestAchieved=function()achieved=achieved+1;return true end
 h.CancelEvidence=function()cancelled=cancelled+1;return true end
 q.entrySeen=true;f:update(q);assert(f.current.index==4)
 defs[2].achieved={}
 assert(achieved==0 and cancelled==1)
 assert(f.resolutions['LGO.O20.InvestigateWorkshop']=='Bypassed');assert(f:close())
end)
check('early_switch_skips_combat_without_replaying_it',function()
 local f,q,s=stage_fixture();f:update(q);q.committed=true;f:update(q);assert(f.current.index==5)
 q.encounterComplete=true;q.switchActionComplete=true;f:update(q);assert(f.current.index==6 and s.entered==3)
 assert(f:close())
end)
check('checkpoint_restores_warehouse_not_street',function()
 local f,q,s=stage_fixture();f:update(q);assert(f:reset(true));f:update(q)
 assert(f.current.index==3 and s.active==1);assert(f:close())
end)
check('temporary_control_loss_cannot_regress_a_completed_stage',function()
 local f,q,s=stage_fixture();f:update(q);q.committed=true;q.encounterComplete=true;q.switchActionComplete=true
 f:update(q);assert(f.current.index==6);local revision=f.revision
 q.controlReady=false;f:update(q);assert(f.current.index==6 and f.revision==revision)
 q.controlReady=true;f:update(q);assert(f.current.index==6 and f.revision==revision);assert(f:close())
end)
check('preparation_failure_cleans_candidate_and_keeps_ui_unadvanced',function()
 local f,q,s=stage_fixture();f:update(q);s.failPrepare=2;q.workshopEntered=true;f:update(q)
 assert(f.status=='Failed'and f.current==nil and s.active==0 and s.entered==1)
end)
check('cleanup_failure_continues_other_cleanup_and_blocks_next_stage',function()
 local f,q,s=stage_fixture();s.failCleanup=1;f:update(q);q.workshopEntered=true;f:update(q)
 assert(f.status=='Failed'and s.active==0 and s.released==2 and s.entered==1)
 assert(not f:reset(true))
end)
check('late_stage_callback_is_inert_after_retirement',function()
 local f,q,s=stage_fixture();f:update(q);local old=s.callbacks[1]
 q.workshopEntered=true;f:update(q);old();assert((s.callbackHits or 0)==0);assert(f:close())
end)
check('hook_exception_releases_all_owned_resources',function()
 local f,q,s,h=stage_fixture();f:update(q);q.workshopEntered=true;f:update(q)
 h.EvidenceCandidates=function()error('injected running fault')end;f:update(q)
 assert(f.status=='Failed'and s.active==0)
end)
local control=require('demohall_runtime');local manager=require('interaction_manager')
local nextHandle,nextToken=0,0;local actions,subscriptions,queue,sets={},{},{},{}
local cancelCount=0;local reject=false;local key=false
local function handleKey(h)return h.index..':'..h.generation end
local function emit(action)
 local event={handle=action.handle,correlation_id=action.correlation,end_reason_name=action.reason,error_code=0}
 queue[#queue+1]=function()for _,s in pairs(subscriptions)do s.callback('ended',event)end end
end
local function drain()local q=queue;queue={};for _,fn in ipairs(q)do fn()end end
vans.input.is_key_pressed=function(k)return k=='F'and key end
vans.action={
 apply_action_set=function()nextHandle=nextHandle+1;local h={index=nextHandle,generation=1};sets[handleKey(h)]=true;return h end,
 revoke_action_set=function(_,h)local k=handleKey(h);if not sets[k]then return false,'stale set'end;sets[k]=nil;return true end,
 can_activate=function()return {success=not reject}end,
 try_activate=function(_,id,context)
  if reject then return {success=false,message='rejected'}end
  nextHandle=nextHandle+1;local h={index=nextHandle,generation=1}
  actions[handleKey(h)]={id=id,handle=h,correlation=context.correlation_id,state='Waiting',step=1}
  return {success=true,queued=false,handle=h}
 end,
 subscribe_action_event=function(_,_,callback)nextToken=nextToken+1;subscriptions[nextToken]={callback=callback};return nextToken end,
 unsubscribe_action_event=function(t)if not subscriptions[t]then return false end;subscriptions[t]=nil;return true end,
 inspect_action=function(_,h)local a=actions[handleKey(h)];if not a then return nil,'stale'end;return {state=a.state,end_reason_name=a.reason}end,
 request_cancel=function(_,h)local a=actions[handleKey(h)];if not a or a.state=='Ended'then return false end
  cancelCount=cancelCount+1;a.state='Ended';a.reason='Cancelled';emit(a);return true
 end,
 enqueue_event=function(_,h,name)
  local a=actions[handleKey(h)];if not a or a.state=='Ended'then return false,'stale Action'end
  local expected=a.id:match('InspectReceipt$')and {'LightGoesOn.Evidence.Recorded'}or {'LightGoesOn.Switch.Latched','LightGoesOn.Switch.Returned'}
  if name~=expected[a.step]then return false,'unexpected receipt'end
  a.step=a.step+1
  if a.step>#expected then a.state='Ended';a.reason='Completed';emit(a)end
  return true
 end}
local function object(guid,p)
 return {valid=true,is_valid=function(s)return s.valid end,get_guid=function()return guid end,
  get_transform=function()return {get_position=function()return p end}end}
end
local Evidence=require('workshop_evidence')
local function evidence_fixture()
 control.reset();control.begin_game();manager.reset();key=false;reject=false;queue={}
 local paper=object('receipt',{x=1,y=.25,z=0});local actor={object=object('player',{x=0,y=0,z=0}),
  motor={is_grounded=function()return true end},mover={loop=true,fade=1,hadInput=false,actualVelocity={x=0,z=0}}}
 local view={shown=false,show_inspection=function(s,show)s.shown=show;return true end}
 local e=Evidence.new({object=paper,actor=function()return actor end,presentation=view,visible=function()return true end,ownerGuid='player'})
 assert(e:enable({active=true,generation=7}));assert(e:update_candidates());assert(e:interact())
 return e,view,paper,actor
end
check('reading_start_is_not_evidence_success',function()
 local e=evidence_fixture();assert(not e:is_recorded()and manager.is_busy());assert(e:close())
 assert(not manager.is_busy()and not control.character_restricted())
end)
check('reading_waits_for_original_mover_to_settle',function()
 local e,view,paper,actor=evidence_fixture();assert(e:cancel('test'));e:update_candidates()
 actor.mover.hadInput=true;assert(not e:is_interaction_available()and not e:interact())
 actor.mover.hadInput=false;actor.mover.loop=false;assert(not e:is_interaction_available())
 actor.mover.loop=true;actor.mover.fade=.5;assert(not e:is_interaction_available())
 actor.mover.fade=1;actor.mover.actualVelocity.x=.2;assert(not e:is_interaction_available())
 actor.mover.actualVelocity.x=0;assert(e:interact());assert(e:close())
end)
check('precommit_cancel_does_not_advance_or_leave_control_owned',function()
 local e,view=evidence_fixture();assert(e:request_interaction_exit(e.session));drain()
 assert(not e:is_recorded()and not e:is_confirmed()and not e:is_busy()and not view.shown and not manager.is_busy()and control.can_control_character())
end)
check('business_record_and_gaf_result_release_the_session_once',function()
 local e,view=evidence_fixture();key=true;e:update_interaction_session(.4,e.session);key=false
 assert(e:is_recorded()and e.revision==1 and e:is_busy());drain();e:update_interaction_session(.01,e.session)
 assert(e:is_confirmed()and not e:is_busy()and not view.shown and not manager.is_busy()and control.can_control_character())
 e:update_candidates();assert(not e:is_interaction_available()and e.revision==1);assert(e:close())
end)
check('postcommit_cancel_retains_the_business_fact',function()
 local e=evidence_fixture();assert(e:record(e.session));assert(e:request_interaction_exit(e.session));drain()
 assert(e:is_recorded()and not e:is_confirmed()and e.revision==1 and not e:is_busy())
end)
check('failed_committed_reading_requires_a_completed_retry',function()
 local e=evidence_fixture();assert(e:record(e.session))
 local a=actions[handleKey(e.session.handle)];queue={};a.state='Ended';a.reason='Failed';emit(a);drain()
 e:update_interaction_session(.1,e.session)
 assert(e:is_recorded()and not e:is_confirmed()and not e:is_busy()and e.revision==1)
 e:update_candidates();assert(e:interact());assert(e:record(e.session));drain()
 e:update_interaction_session(.1,e.session)
 assert(e:is_confirmed()and not e:is_busy()and e.revision==1);assert(e:close())
end)
check('gaf_completed_without_record_cannot_invent_evidence',function()
 local e=evidence_fixture();local a=actions[handleKey(e.session.handle)];a.state='Ended';a.reason='Completed';emit(a);drain()
 e:update_interaction_session(.1,e.session);assert(not e:is_recorded()and not e:is_busy())
end)
check('target_removal_cancels_uncommitted_reading',function()
 local e,view,paper=evidence_fixture();paper.valid=false;e:update_interaction_session(.1,e.session)
 assert(not e:is_recorded()and not manager.is_busy()and not view.shown)
end)
check('stale_read_callback_cannot_end_a_new_session',function()
 local e=evidence_fixture();local old=e.session;local callback=subscriptions[e.subscription].callback
 assert(e:cancel('test'));e:update_candidates();assert(e:interact());local current=e.session
 callback('ended',{handle=old.handle,correlation_id=old.revision,end_reason_name='Completed'})
 assert(current.ended==nil and e.session==current);assert(e:close())
end)
local Adapter=require('warehouse_action_adapter')
check('warehouse_action_requires_latch_and_return_and_deduplicates',function()
 local a=Adapter.new('player','set');assert(a:reset(4));assert(a:acquire(4,9,'switch'))
 assert(not a:is_complete());assert(a:latched(4,9));assert(a:latched(4,9));assert(not a:is_complete())
 assert(a:returned(4));drain();assert(a:is_complete());assert(a:returned(4));assert(a:release('scene_unload'))
end)
check('warehouse_reset_rejects_old_epoch_receipts',function()
 local a=Adapter.new('player','set');assert(a:reset(1));assert(a:acquire(1,2,'switch'));assert(a:reset(2));drain()
 assert(not a:latched(1,2)and not a:is_complete());assert(a:acquire(2,3,'switch'));assert(a:release('scene_unload'))
end)
check('warehouse_gaf_rejection_creates_no_success_fact',function()
 local a=Adapter.new('player','set');assert(a:reset(1));reject=true
 assert(not a:acquire(1,2,'switch')and a.session==nil);reject=false;assert(a:release('scene_unload'))
end)
check('warehouse_failed_result_is_distinct_from_completion',function()
 local a=Adapter.new('player','set');assert(a:reset(1));assert(a:acquire(1,2,'switch'))
 local action=actions[handleKey(a.session.handle)];action.state='Ended';action.reason='Failed';emit(action);drain()
 assert(a:has_failed_result()and not a:is_complete());assert(a:release('scene_unload'))
end)
check('project_stage_observer_retires_after_real_failed_action_result',function()
 -- 本合同只模拟引擎对象边界；照明/物理的实际效果由 FirstRooms 原生验收覆盖。
 vans.find_object=function()return nil end
 control.reset();control.begin_game()
 local actor={object=object('player',{x=30,y=0,z=-11}),motor={is_grounded=function()return true end}}
 local adapter=Adapter.new('player','set');assert(adapter:reset(1))
 local flow={epoch=1,state='Combat',entrySeen=true}
 local objectives=require('slice_objectives').new({actor=function()return actor end,flow=flow,actions=adapter,
  presentation={show_inspection=function()return true end},receipt=object('receipt',{x=1,y=.25,z=0}),
  door=object('door',{x=1,y=0,z=0}),ownerGuid='player',investigationSetGuid='set',
  switchTarget=function()return nil end,visible=function()return true end,canRetry=function()return true end})
 objectives:update(.01,{insideWarehouse=true},false);assert(objectives:snapshot().index==4)
 assert(adapter:acquire(1,7,'switch'));flow.committed=true
 local action=actions[handleKey(adapter.session.handle)];action.state='Ended';action.reason='Failed';emit(action);drain()
 objectives:update(.01,{insideWarehouse=true},false)
 assert(objectives:snapshot().status=='Failed'and objectives.stages.current==nil)
 local revision=objectives.stages.revision;emit(action);drain();assert(objectives.stages.revision==revision)
 assert(objectives:close());assert(adapter:release('scene_unload'))
end)
assert(next(subscriptions)==nil and next(sets)==nil,'Owned subscriptions or ActionSets leaked')
print('PASS objective contracts='..passed..' cancellations='..cancelCount)
