-- Stage3 native fixture only. Initial spawn is in the generated scene.
-- No runtime player/CCT set_position, damage injection or contact callbacks.
local case=@CASE@
local timelines=@TIMELINES@
local shots=@SHOTS@
local runtime=require('demohall_runtime')
local context=require('leon_interactions')
local shared=require('leon_interaction_state')
local weapon=require('leon_survival_state')
local contactPhase=require('leon_warehouse_contact_data').phase
local manager=require('interaction_manager')
local original=require('forest_lua_behaviors')
local function json(v)
    if v==nil then return'null'end
    if type(v)=='boolean'then return v and'true'or'false'end
    if type(v)=='number'then return v==v and math.abs(v)<math.huge and tostring(v)or'null'end
    if type(v)=='string'then return'"'..v:gsub('\\','\\\\'):gsub('"','\\"'):gsub('\n','\\n'):gsub('\r','\\r'):gsub('\t','\\t')..'"'end
    local out={};for k,x in pairs(v)do out[#out+1]=json(tostring(k))..':'..json(x)end
    return'{'..table.concat(out,',')..'}'
end
local function log(kind,fields)
    local p=_G.__warehouseInteractionFixture
    fields=fields or{};fields.kind=kind;fields.case=case.id
    fields.fixtureFrame=p and p.frame or 0;fields.fixtureTime=p and p.clock or 0
    vans.log('[WarehouseInteraction] '..json(fields))
end
local function valid(o)return o and o:is_valid()end
local function position(o)return o:get_transform():get_position()end
local function distance(a,b)return math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2)end
local function bone(name)
    local p=_G.__warehouseInteractionFixture
    return p and p.player and p.player:get_anim_comp():get_bone_world_position(name)
end
local function pulse(d,key)d.pulseKey=key;log('input_pulse',{key=key,route='original player/interaction input readers'})end
local function fail(message)
    local p=_G.__warehouseInteractionFixture
    if p then p.failed=true end
    log('FAIL',{reason=message});error('WarehouseInteraction '..message)
end
local function check(value,message)if not value then fail(message)end;return value end
local D={__fields={hudAsset={type='asset',assetType='uiScreen'}}}
function D:shot(name)
    if self.shotName==name then return end
    if self.shotName then vans.timeline.stop(timelines[self.shotName])end
    self.shotName=name
    if name then check(vans.timeline.play(timelines[name],true),'observation Timeline failed '..name)end
    log('camera',{shot=name or'OriginalFollow',session=self.session and self.session.revision})
end
function D:on_start()
    self.player=check(vans.find_object('SurvivalCharacter'),'original player absent')
    self.guard=check(vans.find_object('RedGuard'),'original RedGuard absent')
    self.camera=check(vans.find_object('MainCamera'),'original camera absent')
    self.frame=0;self.clock=0;self.phase='boot';self.phaseTime=0;self.nativeInput=vans.input
    self.down={};self.acquired=0;self.contacts=0;self.releases=0;self.commits=0;self.routeCalls=0;self.completedSessions=0;self.feetMax=0
    _G.__warehouseInteractionFixture=self
    check(type(runtime.character_restricted)=='function','A restriction API not published')
    runtime.begin_game()
    local driver=self
    self.inputProxy=setmetatable({
        is_key_down=function(key)return not driver.failed and driver.down[key]==true end,
        is_key_pressed=function(key)return not driver.failed and driver.pulseKey==key end,
        is_key_released=function()return false end,
        is_mouse_button_down=function(key)return not driver.failed and key=='RIGHT'and driver.aimDown==true end,
        is_mouse_button_pressed=function()return false end,is_mouse_button_released=function()return false end,
        get_mouse_delta=function()return driver.mouseDX or 0,driver.mouseDY or 0 end,
    },{__index=self.nativeInput})
    vans.input=self.inputProxy
    for name,shot in pairs(shots)do
        local object=check(vans.find_object('WarehouseInteractionStage3_'..name),'camera anchor missing')
        local p,t=shot.position,shot.target;local dx,dy,dz=t[1]-p[1],t[2]-p[2],t[3]-p[3]
        -- Only observation camera anchors are authored here, never an actor.
        object:get_transform():set_rotation({x=math.deg(math.atan(dy,math.sqrt(dx*dx+dz*dz))),y=math.deg(math.atan(dz,dx)),z=0})
    end
    require('slice_lighting').reset()
    require('slice_lighting').apply({phase='hunt',timeOfDay='dusk'},true)
    self.shotSubscription=vans.action.subscribe_action_event(self.player:get_guid(),'Combat.Shot',function(_,ev)
        log('actual_shot',{event=tostring(ev and ev.event or'Combat.Shot')});fail('unexpected shot during isolated interaction case')
    end)
    log('fixture_started',{scope='isolated native interaction; scene initial conditions, no route/AI acceptance',expected=case.expect})
end
function D:configure()
    local d=self
    return context.configure_warehouse_switch({owner=self,
        can_begin=function()
            return runtime.is_gameplay_mode()and not runtime.character_restricted()and not weapon.weaponBusy
        end,
        on_acquired=function(target,s)
            check(not d.session,'overlapping interaction session')
            d.session=s;d.acquired=d.acquired+1;d.sessionCommitted=false;d.feetReference=nil;d.plantedReference=nil;d.holsterSeen=false
            log('acquired',{session=s.revision,phase=s.phase,armed=s.warehouse.armed,
                lampOn=s.warehouse.pistol.flashlightOn,scope='isolated fixture has no enemy/damage producer; not joint protection acceptance'})
            return true
        end,
        on_contact_started=function(target,s)
            d.contacts=d.contacts+1;d.feetReference={left=bone('foot_l'),right=bone('foot_r')}
            d.sessionFeetMax=0;d.contactRoot=position(d.player)
            log('contact_started',{session=s.revision,armed=s.warehouse.armed,actor=d.contactRoot,
                footLeft=d.feetReference.left,footRight=d.feetReference.right})
            if case.diagnosticContactSide then d:shot('Wide')end
            if d.completedSessions==1 then check(not s.warehouse.armed,'paired second F did not enter empty')end
        end,
        on_guard_opened=function(target,s)log('guard_opened',{session=s.revision,time=s.warehouse.time})end,
        on_recovery_started=function(target,s,facts)
            log('recovery_started',{session=s.revision,kind=facts.kind,duration=facts.duration,mayReleaseInput=facts.mayReleaseInput})
        end,
        on_pose_ready=function(target,s,facts)
            check(_G.__demohall_character_state.fullBodyActionActive,'movement owner already released before pose-ready marker')
            d.poseReadyFrame=d.frame;d.poseReadySession=s.revision
            log('pose_ready',{session=s.revision,kind=facts.kind,mayHandoffCamera=facts.mayHandoffCamera,
                remainingRestriction=facts.remainingCharacterRestriction,warehouseWeight=s.warehouse.currentWeight or 0})
            d:shot(nil)
        end,
        on_lever_contact=function(target,s,receipt)
            check(d.session==s and not d.sessionCommitted,'stale/duplicate LeverContact receipt')
            check(receipt.error<=.010,'hand contact error exceeds1cm')
            check(receipt.hand=='left'and receipt.marker=='LeverContact'and receipt.session==s.revision and not s.committed and not target.leverCommitted,'invalid preparation')
            d.prepared=s.revision;log('lever_prepared',receipt)
            return true
        end,
        on_lever_latched=function(target,s,receipt)
            check(d.session==s and not d.sessionCommitted and d.prepared==s.revision and receipt.session==s.revision,'stale stop')
            check(receipt.hand=='left'and receipt.marker=='LeverLatched'and receipt.atStop and receipt.continuous and receipt.samples>=2 and receipt.peakError<=.010 and math.abs(receipt.angle-receipt.stopAngle)<=.5,'invalid stop')
            log('lever_latched',receipt)
            d.sessionCommitted=true;d.commits=d.commits+1
            log('lever_receipt',{session=s.revision,time=receipt.time,error=receipt.error,actorGuid=receipt.actorGuid,targetGuid=receipt.targetGuid,
                persistentFactOwner='isolated fixture callback only; complete encounter integration remains OPEN'})
            return true
        end,
        on_released=function(target,s,cancelled,reason,facts)
            check(d.session==s,'release session mismatch')
            check(facts and facts.poseReady,'ending released before body pose was ready')
            d.releases=d.releases+1;d.session=nil;d.lastRelease={cancelled=cancelled,reason=reason or'',committed=s.committed==true,poseReady=true}
            if not cancelled and s.committed then d.completedSessions=d.completedSessions+1 end
            log('released',{session=s.revision,cancelled=cancelled,reason=reason or'',committed=s.committed==true,
                feetMax=d.sessionFeetMax or 0,pistolPhase=weapon.pistol and weapon.pistol.phase,lampOn=weapon.pistol and weapon.pistol.flashlightOn})
        end})
end
function D:stage(name)
    self.phase=name;self.phaseTime=0;self.down={};self.mouseDX=0;self.mouseDY=0;self.aimDown=false;log('stage',{name=name})
end
function D:finish_case()
    self.down={};self.pulseKey=nil
    check(not manager.is_busy()and not shared.session,'session left busy')
    check(not _G.__demohall_character_state.fullBodyActionActive,'full-body owner left busy')
    if case.expect=='success'then
        check(self.completedSessions==case.sessions and self.commits==case.sessions,'missing native completed session/receipt')
        check(self.routeCalls>=case.sessions,'F never traversed original activation/manager request')
        check(self.feetMax<=.02,'observed planted-foot excursion exceeds2cm; native review needed')
        check(weapon.pistol.phase==(case.handoffProbe and'Aiming'or'Holstered'),'unexpected final pistol pose after interaction/handoff probe')
        check(weapon.pistol.flashlightOn==case.lamp,'original flashlight state changed')
        if case.lamp then check(weapon.pistol.torchVisualEnabled==true,'held torch disappeared')end
    else check(self.commits==0,'rejected/blocked/cancelled case committed lever')end
    if case.handoffProbe then check(self.handoffDone,'normal/early-cancel return was not probed with actual movement/look/aim input')end
    log('CASE_RESULT',{functionalCandidate=true,naturalnessAccepted=false,acquired=self.acquired,contacts=self.contacts,commits=self.commits,
        completedSessions=self.completedSessions,routeCalls=self.routeCalls,feetMax=self.feetMax,entryFootAdjustmentM=self.entryFootAdjustment,
        poseReadySession=self.poseReadySession,handoffInputProbed=self.handoffDone==true,
        actor=position(self.player),pistol=weapon.pistol.phase,lampOn=weapon.pistol.flashlightOn,
        scope='native focused result awaits video review; not continuous gameplay acceptance'})
    self:stage('done')
end
function D:on_update(dt)
    self.frame=self.frame+1;self.clock=self.clock+math.max(0,dt);self.phaseTime=self.phaseTime+math.max(0,dt);self.pulseKey=nil
    if self.failed or self.phase=='done'then return end
    local pistol=weapon.pistol
    if self.phase=='boot'then
        if self.frame<4 or not pistol or not shared.actors.SurvivalCharacter then return end
        if not self.configured then self.configured=self:configure();if not self.configured then return end end
        if not vans.ui or not vans.ui.is_available()then check(self.phaseTime<8,'native RuntimeUI not available');return end
        self:shot(nil);log('fixture_ready',{waitingFor='WGC first captured frames gate; no input until ready',view='original TPS Follow'})
        self:stage('capture_gate')
    elseif self.phase=='capture_gate'then
        local path=os.getenv('FORESTENGINE_WAREHOUSE_CAPTURE_GATE')
        check(path and #path>0,'controlled recorder gate not supplied')
        local file=io.open(path,'rb')
        if file then file:close();self.recordedStart=self.clock;self:stage(case.expect=='entry_stop'and'entry_walk'or case.armed and'equip'or'prepared')
        else check(self.phaseTime<12,'WGC recorder never confirmed captured frames')end
    elseif self.phase=='entry_walk'then
        self.down={W=true,LEFT_ALT=true}
        if self.phaseTime>.45 then
            self.entryRequestPosition=position(self.player);self.down={}
            self:stage('entry_stopping')
            check(context.request_warehouse_entry_stop(self,{on_stopped=function(actor,facts)
                check(not facts.cancelled and facts.grounded and facts.blendComplete,'EntryWait did not settle')
                self.entryStopFacts=facts
                log('entry_stopped',{facts=facts,requestPosition=self.entryRequestPosition,owner='original LeonMove/CCT stopOnly'})
            end,on_cancelled=function(_,reason)fail('EntryWait cancelled '..tostring(reason))end}),'EntryWait request refused')
        end
    elseif self.phase=='entry_stopping'then
        if self.entryStopFacts and self.phaseTime>.5 then
            check(context.warehouse_entry_stop_ready(self),'EntryWait ready fact not retained')
            check(context.release_warehouse_entry_stop(self),'EntryWait own release refused')
            self.entryReleasePosition=position(self.player);self:stage('entry_resume')
        end
        check(self.phaseTime<5,'EntryWait original stop did not settle')
    elseif self.phase=='entry_resume'then
        self.down={S=true,LEFT_ALT=true};self.mouseDX=2
        if self.phaseTime>.4 then
            check(distance(position(self.player),self.entryReleasePosition)>.04,'EntryWait movement did not resume')
            log('entry_control_restored',{actor=position(self.player),movement='original S+Alt',view='original TPS Follow'})
            self:finish_case()
        end
    elseif self.phase=='equip'then
        if not self.equipSent then self.equipSent=true;pulse(self,'H')end
        if pistol.phase=='Equipped'and not weapon.weaponBusy and self.phaseTime>.5 then self:stage(case.lamp and'lamp'or'prepared')end
        check(self.phaseTime<5,'original H equip did not settle')
    elseif self.phase=='lamp'then
        if not self.lampSent then self.lampSent=true;pulse(self,'L')end
        if pistol.flashlightOn and(pistol.torchWeight or 0)>=.999 and pistol.torchVisualEnabled then self:stage('prepared')end
        check(self.phaseTime<4,'original L torch did not settle')
    elseif self.phase=='prepared'then
        if self.phaseTime<.65 then return end
        local selected=manager.select_nearest();local target=shared.warehouseTarget
        log('F_preflight',{actor=position(self.player),yaw=self.player:get_transform():get_rotation().y,selected=selected and selected.object:get_guid(),
            refusal=target and target.lastRefusal or'',pistol=pistol.phase,lampOn=pistol.flashlightOn})
        self.fPosition=position(self.player);self.fTime=self.clock;pulse(self,'F');self:stage('interaction')
    elseif self.phase=='interaction'then
        local s=self.session
        if not s and not self.lastRelease and case.expect=='success'and self.phaseTime>2 then
            local target=shared.warehouseTarget
            fail('F did not acquire: '..tostring(target and target.lastRefusal or'no target refusal'))
        end
        if s and s.phase=='Native'and case.cancelAtCommonTime and not self.cancelSent
            and s.warehouse.time+s.warehouse.offset>=case.cancelAtCommonTime then
            self.cancelSent=true;pulse(self,'ESCAPE')
            log('cancel_requested',{session=s.revision,commonTime=s.warehouse.time+s.warehouse.offset,route='original ESC -> interaction_manager.request_exit'})
        end
        if s and s.phase=='Native'and case.camera~='wide'then
            local t=s.warehouse.time+s.warehouse.offset
            if case.diagnosticContactSide then
                self:shot((t>=contactPhase.GuardContact-.54 and t<=contactPhase.ReactionEnd+.21
                    or t>=contactPhase.LeverContact-.14 and t<=contactPhase.LeverBottom+.11)and'Close'or'Wide')
            elseif t>=.65 then self:shot('Close')end
        end
        if self.lastRelease then
            if case.expect=='success'then
                check(not self.lastRelease.cancelled and self.lastRelease.committed,'production interactor cancelled: '..self.lastRelease.reason)
                if self.completedSessions<case.sessions then
                    self.lastRelease=nil;self:shot(nil);self:stage('walk_back')
                elseif case.handoffProbe then
                    self.handoffRoot=position(self.player);self:shot(nil);self:stage('handoff_move')
                else self:stage('result_hold')end
            elseif case.expect=='cancel_before_contact'then
                check(self.lastRelease.cancelled and not self.lastRelease.committed and self.lastRelease.poseReady,'precontact cancel did not recover')
                check(self.commits==0 and not shared.warehouseTarget.leverCommitted and (case.cancelAfterPress or not shared.warehouseTarget.guardOpened),'cancel crossed an irreversible contact')
                log('cancel_mechanical',{rotation=shared.warehouseTarget.leverObject:get_local_rotation(),prepared=self.prepared,committed=shared.warehouseTarget.leverCommitted})
                self.handoffRoot=position(self.player);self:shot(nil);self:stage('handoff_move')
            else self:stage('result_hold')end
        elseif case.expect~='success'and not s and self.phaseTime>3 then self:stage('result_hold')
        else check(self.phaseTime<14,'no native ending/refusal within expected window')end
    elseif self.phase=='walk_back'then
        -- Only ordinary original movement inputs move the player between the
        -- paired sessions. The reset below changes switch facts, not actors.
        if position(self.player).z< -12.38 then self.down={S=true,LEFT_ALT=true}
        else self.down={};self:stage('walk_back_settle')end
        check(self.phaseTime<5,'original S movement failed paired precondition')
    elseif self.phase=='walk_back_settle'then
        self.down={}
        local actor=shared.actors.SurvivalCharacter
        local velocity=self.motionVelocity or{x=0,y=0,z=0}
        if self.phaseTime>.5 and math.sqrt(velocity.x^2+velocity.z^2)<.08 and actor.mover.loop
            and(actor.mover.base=='Idle'or actor.mover.base=='HoldIdle')and actor.mover.fade>=.999 then
            check(pistol.phase=='Holstered'and pistol.flashlightOn and pistol.torchVisualEnabled,'empty/lamp-on precondition was not preserved by original owner')
            check(context.reset_warehouse_switch(self),'owner switch reset refused')
            log('paired_reset',{actor=position(self.player),actorMovedBy='original S+Alt only',pistol=pistol.phase,lampOn=pistol.flashlightOn})
            self:shot(nil);self:stage('prepared')
        end
        check(self.phaseTime<4,'paired original stop did not settle')
    elseif self.phase=='handoff_move'then
        self.down={S=true,LEFT_ALT=true}
        if not self.handoffMoveLogged then
            self.handoffMoveLogged=true
            log('handoff_first_input',{key='S+Alt',framesSincePoseReady=self.frame-self.poseReadyFrame,
                fullBody=_G.__demohall_character_state.fullBodyActionActive,sessionBusy=manager.is_busy()})
        end
        if self.phaseTime>.22 then
            check(distance(position(self.player),self.handoffRoot)>.015,'normal original movement did not resume')
            self.beforeLook=select(1,self.camera:get_camera_comp():get_resolved_view_forward())
            self:stage('handoff_look')
        end
    elseif self.phase=='handoff_look'then
        -- The original project keeps captureMouse=false: looking is RMB drag.
        self.aimDown=true;self.mouseDX=3
        if self.phaseTime>.25 then
            local forward,resolved=self.camera:get_camera_comp():get_resolved_view_forward()
            check(resolved and self.beforeLook and distance(forward,self.beforeLook)>.005,'original mouse observation did not resume')
            log('handoff_look',{forward=forward,previous=self.beforeLook})
            self:stage('handoff_draw')
        end
    elseif self.phase=='handoff_draw'then
        if not self.drawAfterRelease then self.drawAfterRelease=true;if pistol.phase=='Holstered'then pulse(self,'H')end end
        if pistol.phase=='Equipped'and not weapon.weaponBusy then self:stage('handoff_aim')end
        check(self.phaseTime<4,'original draw did not resume after pose-ready')
    elseif self.phase=='handoff_aim'then
        self.aimDown=true
        if pistol.phase=='Aiming'and self.phaseTime>.5 then
            self.handoffDone=true;log('handoff_aim',{phase=pistol.phase,actor=position(self.player),lampOn=pistol.flashlightOn})
            self:finish_case()
        end
        check(self.phaseTime<3,'original RMB aim did not resume')
    elseif self.phase=='result_hold'and self.phaseTime>1.2 then self:finish_case()end
end
function D:on_disable()
    if self.inputProxy and vans.input==self.inputProxy then vans.input=self.nativeInput end
    for _,id in pairs(timelines)do vans.timeline.stop(id)end
    if self.shotSubscription then vans.action.unsubscribe_action_event(self.shotSubscription)end
    log('fixture_disabled',{phase=self.phase,failed=self.failed==true})
    if _G.__warehouseInteractionFixture==self then _G.__warehouseInteractionFixture=nil end
end
-- Scoped native F test-request probe. The old DemoHall HUD GUID referenced by
-- ui_flow is not in this project. Keep the original on_update/activation and
-- normal manager/viewport gates; bypass only HUD creation/drawing here. This
-- does not accept the production SliceHUD/F route, which belongs to flow.
local Input={}
for key,value in pairs(original.DemoHallInteractionController)do Input[key]=value end
function Input:on_update(dt)
    local p=_G.__warehouseInteractionFixture
    if p and(p.pulseKey=='F'or p.pulseKey=='ESCAPE')then
        log('F_probe',{key=p.pulseKey,inputSeen=vans.input.is_key_pressed(p.pulseKey),
            gameplay=runtime.is_gameplay_mode(),fullBody=_G.__demohall_character_state.fullBodyActionActive,
            cameraComponent=self.cameraComponent~=nil,townArrival=require('town_arrival_cinematic').active()})
    end
    return original.DemoHallInteractionController.on_update(self,dt)
end
function Input:ensure_ui()return runtime.is_game_started()end
function Input:update_prompt()
    self.promptVisible=false
    if not runtime.is_gameplay_mode()or _G.__demohall_character_state.fullBodyActionActive then return false end
    local target=manager.select_nearest()
    if not target or not self.cameraComponent then return false end
    local anchor=target:get_world_anchor()
    if not anchor then return false end
    local viewport,visible=self.cameraComponent:world_to_viewport(anchor)
    local p=_G.__warehouseInteractionFixture
    if p and p.pulseKey=='F'then log('F_visibility',{visible=visible,viewport=viewport,anchor=anchor})end
    self.promptVisible=visible==true
    return false
end
function Input:activate_interaction()
    local p=_G.__warehouseInteractionFixture
    if p then p.routeCalls=p.routeCalls+1 end
    log('original_F_route',{key=vans.input.is_key_pressed('F'),owner='DemoHallInteractionController',selected=manager.get_selected()and manager.get_selected().object:get_guid()})
    local result=original.DemoHallInteractionController.activate_interaction(self)
    if not result then
        local motor=shared.actors.SurvivalCharacter.motor
        local cap=motor:get_capsule_state();local p0=position(shared.actors.SurvivalCharacter.object)
        local a=require('leon_warehouse_contact_data').anchors.stand
        local dx,dy,dz=a[1]-p0.x,a[2]-p0.y,a[3]-p0.z
        local length=math.sqrt(dx*dx+dy*dy+dz*dz)
        local hit=vans.physics_query.sweep_capsule({origin=cap.center,axis=cap.axis,direction={x=dx/length,y=dy/length,z=dz/length},distance=length,
            radius=cap.radius,half_height=math.max(0,cap.half_height-cap.radius),collision_layer=cap.collision_layer,ignored_transform_id=cap.transform_id,
            include_static=true,include_dynamic=true,include_triggers=false,include_controllers=true})
        log('approach_clearance',{center=cap.center,radius=cap.radius,halfHeight=cap.half_height,
            hit=hit~=nil,object=hit and hit.object_name,normal=hit and hit.normal,distance=hit and hit.distance,
            position=hit and hit.position,initialOverlap=hit and hit.initial_overlap})
    end
    local target=shared.warehouseTarget
    local c=_G.__demohall_character_state
    log('original_F_return',{accepted=result==true,refusal=target and target.lastRefusal,
        fullBody=c.fullBodyActionActive,upperBody=c.upperBodyAttackActive,
        weaponBusy=weapon.weaponBusy,quickTurn=weapon.quickTurnActive,
        entryStop=weapon.warehouseEntryStop~=nil,restricted=runtime.character_restricted(),
        sessionBusy=manager.is_busy(),grounded=shared.actors.SurvivalCharacter.motor:is_grounded()})
    return result
end
local Observer={__fields={}}
function Observer:on_movement_updated(event)
    local p=_G.__warehouseInteractionFixture;if not p or p.failed then return end
    p.motionVelocity=event.velocity
    if p.frame%6~=0 or self.lastMotionFrame==p.frame then return end
    self.lastMotionFrame=p.frame
    if p.phase=='interaction'or p.phase=='walk_back'or p.phase=='walk_back_settle'then
        log('CCT',{actor=position(p.player),velocity=event.velocity,rootMotion=event.animation_root_motion==true,
            session=p.session and p.session.revision})
    end
end
function Observer:on_update()
    local p=_G.__warehouseInteractionFixture;if not p then return end
    if not p.abortObserved then
        local path=os.getenv('FORESTENGINE_WAREHOUSE_ABORT')
        local file=path and io.open(path,'rb')
        if file then file:close();p.failed=true;p.down={};p.pulseKey=nil;p.abortObserved=true
            log('controlled_abort',{reason='runner detected native/recorder failure; input released'})
        end
        if p.failed and shared.session then manager.request_exit()end
    end
    if p.failed then return end
    if not p.session then
        if p.phase:match('^handoff')and p.frame%2==0 then
            log('handoff_bones',{actor=position(p.player),leftFoot=bone('foot_l'),rightFoot=bone('foot_r'),
                fullBody=_G.__demohall_character_state.fullBodyActionActive,pistol=weapon.pistol.phase,torchVisible=weapon.pistol.torchVisualEnabled})
        end
        return
    end
    local s=p.session;local w=s.warehouse
    if not w then return end
    if s.phase=='Native'and w.time>.35 and(w.currentWeight or 0)>=.999 and not w.releasing and p.feetReference then
        local left,right=bone('foot_l'),bone('foot_r')
        if left and right and p.feetReference.left and p.feetReference.right then
            if not p.plantedReference then
                p.entryFootAdjustment=math.max(distance(left,p.feetReference.left),distance(right,p.feetReference.right))
                p.plantedReference={left=left,right=right}
                log('planted_reference',{entryAdjustmentM=p.entryFootAdjustment,readTiming='full contact layer after entry blend; entry foot transition still needs native video review'})
            end
            local value=math.max(distance(left,p.plantedReference.left),distance(right,p.plantedReference.right))
            p.sessionFeetMax=math.max(p.sessionFeetMax or 0,value);p.feetMax=math.max(p.feetMax,value)
        end
    end
    if p.frame%6==0 then
        local lease=w.pistol.warehouseContact
        log('bones',{session=s.revision,phase=s.phase,approach=w.approachStep or'',requestTime=w.time,previousRequestTime=self.previousTime,
            readTiming='Lua pre-evaluation final-pose snapshot, not current-frame evaluation proof',actor=position(p.player),
            leftFoot=bone('foot_l'),rightFoot=bone('foot_r'),hand=bone('hand_r'),index02=bone('index_02_r'),index03=bone('index_03_r'),
            elbow=bone('lowerarm_r'),shoulder=bone('upperarm_r'),holsterError=lease and lease.holsterError,holsterAngle=lease and lease.holsterAngle,
            warehouseWeight=w.currentWeight,handWeight=w.currentReachWeight,releasing=w.releasing==true,poseReady=w.poseReady==true,
            flashlightOn=w.pistol.flashlightOn,torchVisible=w.pistol.torchVisualEnabled,feetMax=p.sessionFeetMax or 0})
    end
    if (s.phase=='Native' or s.phase=='Finishing') and self.previousTime then
        self.lastPose=w.time
        local a=p.player:get_anim_comp()
        local tr=p.player:get_transform()
        if true then
            self.skinTime=self.previousTime
            local values={}
            local function save(n)
                local b=a:get_bone_component_transform(n)
                if not b then return end
                local v,q=b.position,b.rotation
                values[n]=string.format('%.6f %.6f %.6f %.7f %.7f %.7f %.7f',v.x,v.y,v.z,q.x,q.y,q.z,q.w)
            end
            for _,n in ipairs({'pelvis','spine_01','spine_02','spine_03','spine_04','spine_05','neck_01','neck_02','head'})do save(n)end
            for _,n in ipairs({'clavicle','clavicle_out','clavicle_scap','upperarm','upperarm_twist_01','upperarm_twist_02','upperarm_bck','upperarm_fwd','upperarm_out','upperarm_in','lowerarm','lowerarm_twist_01','lowerarm_twist_02','lowerarm_fwd','lowerarm_bck','wrist_inner','wrist_outer','hand'})do save(n..'_l')end
            for _,n in ipairs({'thumb','index','middle','ring','pinky'})do
                if n~='thumb'then save(n..'_metacarpal_l')end
                for i=1,3 do save(n..'_0'..i..'_l')end
            end
            log('skin_pose',{t=self.previousTime+s.warehouse.offset,finishing=s.phase=='Finishing',guard=self.prevGuard,lever=self.prevLever,lamp=w.pistol.torchVisualEnabled,root=position(p.player),yaw=tr:get_rotation().y,values=values})
        end
        if p.frame%4==0 or w.pending then
        for _,side in ipairs({'r','l'})do
            local joints={}
            for _,n in ipairs({'clavicle','upperarm','lowerarm','hand','index_01','index_02','index_03','middle_01','middle_03','pinky_01','thumb_03'})do
                local k=n..'_'..side
                joints[n]={world=bone(k),component=a:get_bone_component_transform(k)}
            end
            if not self.gripCaptured then
                local names={'upperarm','lowerarm','hand','clavicle'}
                for _,finger in ipairs({'index','middle','ring','pinky','thumb'})do
                    for i=1,3 do names[#names+1]=finger..'_0'..i end
                end
                for _,n in ipairs(names)do
                    log('entry_joint',{joint=n..'_'..side,component=a:get_bone_component_transform(n..'_'..side)})
                end
                if side=='l'then self.gripCaptured=true end
            end
            log('final_pose',{side=side,t=self.previousTime,request=w.time,root=position(p.player),rotation=tr:get_rotation(),
                reach=w.currentReachWeight,layer=w.currentWeight,torch=w.pistol.torchWeight,lamp=w.pistol.torchVisualEnabled,phaseName=w.pistol.phase,joints=joints})
        end
        end
    end
    self.prevGuard=s.subject.object:get_local_rotation();self.prevLever=s.subject.leverObject:get_local_rotation()
    self.previousTime=w.time
end
return {Driver=D,ManagerFRequestProbe=Input,Observer=Observer}
