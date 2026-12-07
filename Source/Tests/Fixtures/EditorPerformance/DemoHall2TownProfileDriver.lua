-- 显式实验 fixture；经生产控制器/Leon 输入和生产对话运行，不保存场景。
return function(behaviors)
    if _G.__townProfileWrap then _G.__townProfileWrap(behaviors); return end
    local runtime = require('demohall_runtime')
    local scenario = assert(os.getenv('FORESTENGINE_TOWN_PROFILE_SCENARIO'))
    local triggerPath = assert(os.getenv('FORESTENGINE_TOWN_PROFILE_TRIGGER'))
    local active, triggered, elapsed, lastSample, poll = false, false, 0, -1, 0
    local phase,captureFrame,tickIndex='warmup',-1,0
    local rows={'tick,game_time_seconds,dt_seconds,capture_frame,phase,x,y,z,grounded,mode,dialogue_lease'}
    if scenario=='resume_paired_diagnostic' then
        rows[1]=rows[1]..',anim_state,anim_time_seconds,position_event,restore_target_x,restore_target_y,restore_target_z'
    end
    local flushed=false
    local player, start, residentId, entryOk, priorEntry, exited, warmupFacts, exitApproachFrames
    local previousLease,lastPlayerEntry,setupObserved=0,nil,false
    local nativeInput = vans.input
    local function report(message) vans.log('[TownProfile] '..scenario..' '..message) end
    local function distance(a,b)
        return math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2)
    end
    local function sample(label)
        local p=player:get_transform():get_position()
        report(string.format('%s elapsed=%.4f position=%.5f,%.5f,%.5f displacement=%.5f mode=%s lastEntrySucceeded=%s',
            label,elapsed,p.x,p.y,p.z,distance(p,start),runtime.get_mode(),tostring(entryOk)))
    end
    vans.input = setmetatable({
        is_key_down=function(key)
            if not active then return false end
            local moving=scenario=='walk_stable' or scenario=='jog_stable' or phase=='walk' or phase=='jog'
            if not moving or elapsed<5 then return false end
            local reverse=scenario=='multi_phase' and math.floor(captureFrame/64)%2==1 or scenario~='multi_phase' and math.floor((elapsed-5)/2)%2==1
            return (key=='W' and not reverse) or (key=='S' and reverse)
                or ((scenario=='walk_stable' or phase=='walk') and (key=='LEFT_ALT' or key=='ALT'))
        end,
        is_key_pressed=function() return false end,
        is_key_released=function() return false end,
        get_mouse_delta=function() return 0,0 end,
        is_mouse_button_down=function() return false end,
        is_mouse_button_pressed=function() return false end,
        is_mouse_button_released=function() return false end,
    }, {__index=nativeInput})
    local function setup(self)
        player=vans.find_object_by_guid('38dbe7af-653a-4aeb-bfa7-1ca72e2b972c')
        if not player or not player:is_valid() then return false end
        local ids=vans.crowd.find_nearby(575,57,240,500,64)
        local chosen
        for _,id in ipairs(ids) do
            local lease=vans.crowd.begin_interaction(id)
            if lease then
                local ok=vans.crowd.end_interaction(id,lease.token,lease.x,lease.y,lease.z,lease.heading_radians)
                if ok and (not chosen or math.abs(lease.speed_meters_per_second)<.001) then chosen=lease end
                if chosen and math.abs(chosen.speed_meters_per_second)<.001 then break end
            end
        end
        if not chosen then return false end
        residentId=chosen.id
        local tr,cct=player:get_transform(),player:get_cct_comp()
        cct:set_motion_intent({x=0,y=0,z=0},0,0,nil,false,5.5,16)
        cct:set_enabled(false)
        start={x=chosen.x+1.1,y=chosen.y+.05,z=chosen.z}
        tr:set_position(start);cct:sync_from_transform();cct:set_enabled(true)
        active=true
        setupObserved=true
        report(string.format('READY resident=%s residentPosition=%.5f,%.5f,%.5f residentSpeed=%.5f player=%.5f,%.5f,%.5f',
            residentId,chosen.x,chosen.y,chosen.z,chosen.speed_meters_per_second,start.x,start.y,start.z))
        return true
    end
    local function beginDialogue(self,label,probeOnly)
        local dialogue=self.crowdDialogue
        local p=player:get_transform():get_position()
        local cct,anim=player:get_cct_comp(),player:get_anim_comp()
        local cap=cct and cct:get_capsule_state()
        local candidate=dialogue and dialogue:select(player,self.cameraComponent,p)
        local rep,material,proxy
        if candidate then
            rep,material=vans.crowd.get_representation(candidate.residentId)
            local entries=require('proxies')[rep]
            local options=entries and entries.CrowdDialogueResident
            proxy=options and vans.find_object_by_guid(options[material])
        end
        local near,nearDistance,routeDistance,maxSpeed=vans.crowd.find_nearest(p.x,p.y,p.z,5,true)
        local pending
        if dialogue and debug and debug.getupvalue then
            for i=1,40 do
                local name,value=debug.getupvalue(dialogue.begin,i)
                if not name then break end
                if name=='pendingReturn' then pending=value~=nil;break end
            end
        end
        report('ENTRY_FACTS candidate='..tostring(candidate and candidate.residentId)..' near5='..tostring(near)
            ..' distance='..tostring(nearDistance)..' routeDistance='..tostring(routeDistance)..' maxSpeed='..tostring(maxSpeed)
            ..' dialogue='..tostring(dialogue~=nil)..' session='..tostring(dialogue and dialogue.session~=nil)
            ..' pendingReturn='..tostring(pending)..' busy='..tostring(require('interaction_manager').is_busy())
            ..' gameplay='..tostring(runtime.is_gameplay_mode())..' playerValid='..tostring(player:is_valid())
            ..' cctEnabled='..tostring(cct and cct:is_enabled())..' grounded='..tostring(cct and cct:is_grounded())
            ..' crouched='..tostring(cap and cap.crouched)..' prepared='..tostring(dialogue and dialogue.prepared)
            ..' animEnabled='..tostring(anim and anim:is_enabled())..' representation='..tostring(rep)..' material='..tostring(material)
            ..' proxyValid='..tostring(proxy and proxy:is_valid())..' proxyAnim='..tostring(proxy and proxy:get_anim_comp()~=nil)
            ..' proxyRender='..tostring(proxy and proxy:get_render_comp()~=nil))
        if probeOnly then return end
        entryOk=self.crowdDialogue and self.crowdDialogue:begin(player,self.cameraComponent)==true
        local s=self.crowdDialogue and self.crowdDialogue.session
        report(label..' success='..tostring(entryOk)..' lease='..tostring(s and s.lease and s.lease.id)
            ..' token='..tostring(s and s.lease and s.lease.token)..' proxy='..tostring(s and s.proxy and s.proxy:get_guid()))
        sample(label)
    end
    local function flush()
        if flushed then return end
        flushed=true
        local output=os.getenv('FORESTENGINE_TOWN_PROFILE_TELEMETRY')
        if output then
            local f=assert(io.open(output,'wb'));f:write(table.concat(rows,'\n')..'\n');f:close()
            report('TELEMETRY_SAVED rows='..tostring(#rows-1)..' path='..output)
        end
    end
    local function animationAPI(self,operation)
        local interaction=require('interaction_manager')
        assert(runtime.is_gameplay_mode() and not interaction.is_busy()
            and not (self.crowdDialogue and self.crowdDialogue.session),'Animation API pair requires idle Gameplay')
        local anim=assert(player:get_anim_comp())
        local beforeState,beforeTime=anim:get_playback_state(),anim:get_play_time()
        local beforePosition=player:get_transform():get_position()
        if operation=='pause' then anim:pause()
        elseif operation=='play' then anim:play()
        elseif operation=='resume' then anim:resume()
        else error('Unknown paired animation operation') end
        local afterPosition=player:get_transform():get_position()
        report(string.format('API_PAIR operation=%s captureFrame=%d gameTime=%.9f stateBefore=%s stateAfter=%s timeBefore=%.9f timeAfter=%.9f positionDelta=%.9f',
            operation,captureFrame,vans.time_seconds(),beforeState,anim:get_playback_state(),beforeTime,
            anim:get_play_time(),distance(beforePosition,afterPosition)))
    end
    local function changePhase(self,name)
        if name==phase then return end
        phase=name;report('PHASE name='..phase..' captureFrame='..captureFrame..' gameTime='..vans.time_seconds())
        if name=='dialogue_entry' or name=='dialogue_reentry' then beginDialogue(self,'MEASURE_ENTRY')
        elseif name=='dialogue_next' or name=='dialogue_next_again' then
            local s=self.crowdDialogue and self.crowdDialogue.session
            if s then self.crowdDialogue:advance(s);report('MEASURE_NEXT requested=true') else report('MEASURE_NEXT requested=false') end
        elseif name=='dialogue_exit' or name=='final_exit' then
            local s=self.crowdDialogue and self.crowdDialogue.session
            if s then self.crowdDialogue:request_interaction_exit(s);report('MEASURE_EXIT requested=true') else report('MEASURE_EXIT requested=false') end
        end
    end
    local function tick(self,dt)
        if runtime.is_game_started() then
            if not active and runtime.is_gameplay_mode() then setup(self) end
            if active then
                elapsed=elapsed+math.max(0,dt)
                if scenario=='exit_diagnostic' and not priorEntry then
                    if not exitApproachFrames and elapsed>=3 then setup(self);exitApproachFrames=0 end
                    if exitApproachFrames then
                        exitApproachFrames=exitApproachFrames+1
                        if exitApproachFrames>=8 then priorEntry=true;beginDialogue(self,'PREWARM_ENTRY') end
                    end
                end
                if scenario=='multi_phase' and elapsed>=1 and not warmupFacts then
                    warmupFacts=true;beginDialogue(self,'WARMUP_FACTS',true)
                end
                if scenario~='multi_phase' and scenario~='exit_diagnostic' and scenario~='resume_paired_diagnostic'
                    and elapsed-lastSample>=1 then sample('SAMPLE');lastSample=elapsed end
                if (scenario=='dialogue_steady' or scenario=='dialogue_exit' or scenario=='dialogue_reentry')
                    and elapsed>=4 and not priorEntry then
                    priorEntry=true;beginDialogue(self,'PREWARM_ENTRY')
                end
                if scenario=='dialogue_reentry' and elapsed>=8 and not exited then
                    exited=true
                    if self.crowdDialogue and self.crowdDialogue.session then
                        self.crowdDialogue:request_interaction_exit(self.crowdDialogue.session)
                    end
                    entryOk=false;report('PREWARM_EXIT requested=true')
                end
                if not triggered then
                    poll=poll+dt
                    if poll>=.02 then
                        poll=0
                        local f=io.open(triggerPath,'rb')
                        if f then
                            f:close();triggered=true;captureFrame=-1;sample('CAPTURE_TRIGGER')
                            if scenario=='dialogue_entry' or scenario=='dialogue_reentry' then beginDialogue(self,'MEASURE_ENTRY')
                            elseif scenario=='dialogue_exit' then
                                local s=self.crowdDialogue and self.crowdDialogue.session
                                if s then self.crowdDialogue:request_interaction_exit(s);report('MEASURE_EXIT requested=true')
                                else report('MEASURE_EXIT requested=false') end
                            end
                        end
                    end
                end
                if scenario=='multi_phase' and triggered then
                    captureFrame=captureFrame+1
                    -- 不占有居民；归还准备租约后留八帧给正常 CCT 落地，再走生产选择和 begin。
                    if captureFrame==856 or captureFrame==1496 then setup(self) end
                    local name=captureFrame<256 and 'idle' or captureFrame<512 and 'walk' or captureFrame<768 and 'jog'
                        or captureFrame<864 and 'settle' or captureFrame<1120 and 'dialogue_entry'
                        or captureFrame<1248 and 'dialogue_next' or captureFrame<1504 and 'dialogue_exit'
                        or captureFrame<1760 and 'dialogue_reentry' or 'final_exit'
                    changePhase(self,name)
                end
                if scenario=='exit_diagnostic' and triggered then
                    captureFrame=captureFrame+1
                    if captureFrame==344 then setup(self) end
                    local name=captureFrame<64 and 'dialogue_steady' or captureFrame<128 and 'dialogue_next'
                        or captureFrame<352 and 'dialogue_exit' or captureFrame<416 and 'dialogue_reentry'
                        or captureFrame<480 and 'dialogue_next_again' or 'final_exit'
                    changePhase(self,name)
                end
                if scenario=='resume_paired_diagnostic' and triggered then
                    captureFrame=captureFrame+1
                    if captureFrame==8 or captureFrame==40 then animationAPI(self,'pause') end
                    if captureFrame==16 or captureFrame==48 then animationAPI(self,'play');animationAPI(self,'pause') end
                    if captureFrame==24 or captureFrame==56 then animationAPI(self,'resume') end
                    if captureFrame==96 or captureFrame==344 then setup(self) end
                    local name=captureFrame<104 and 'idle_api_pair' or captureFrame<160 and 'dialogue_entry'
                        or captureFrame<224 and 'dialogue_next' or captureFrame<352 and 'dialogue_exit'
                        or captureFrame<416 and 'dialogue_reentry' or captureFrame<480 and 'dialogue_next_again' or 'final_exit'
                    changePhase(self,name)
                end
                tickIndex=tickIndex+1
                local p=player:get_transform():get_position()
                local cct=player:get_cct_comp()
                local s=self.crowdDialogue and self.crowdDialogue.session
                rows[#rows+1]=string.format('%d,%.9f,%.9f,%d,%s,%.6f,%.6f,%.6f,%s,%s,%s',tickIndex,
                    vans.time_seconds(),dt,captureFrame,phase,p.x,p.y,p.z,tostring(cct and cct:is_grounded()),
                    runtime.get_mode(),tostring(s and s.lease and s.lease.id or 0))
                if scenario=='resume_paired_diagnostic' then
                    local anim=player:get_anim_comp()
                    local lease=s and s.lease and s.lease.id or 0
                    local positionEvent=setupObserved and 'fixture_setup' or 'none'
                    if lease~=0 and s.playerEntry then
                        lastPlayerEntry={x=s.playerEntry.x,y=s.playerEntry.y,z=s.playerEntry.z}
                    elseif previousLease~=0 and lease==0 then
                        positionEvent='restore_player_observed'
                        report(string.format('RESTORE_OBSERVATION captureFrame=%d previousLease=%d position=%.6f,%.6f,%.6f targetEntry=%.6f,%.6f,%.6f distanceToEntry=%.9f mode=%s animState=%s playTime=%.9f',
                            captureFrame,previousLease,p.x,p.y,p.z,lastPlayerEntry.x,lastPlayerEntry.y,lastPlayerEntry.z,
                            distance(p,lastPlayerEntry),runtime.get_mode(),anim:get_playback_state(),anim:get_play_time()))
                    end
                    previousLease=lease
                    local target=lastPlayerEntry or {x=0,y=0,z=0}
                    rows[#rows]=rows[#rows]..string.format(',%s,%.9f,%s,%.6f,%.6f,%.6f',anim:get_playback_state(),
                        anim:get_play_time(),positionEvent,target.x,target.y,target.z)
                    setupObserved=false
                end
            end
        end
    end
    local function wrap(module)
        if os.getenv('FORESTENGINE_TOWN_PROFILE_SKIP_ARRIVAL')=='1' then
            local originalBegin=module.RuntimeStartGame.begin_game
            module.RuntimeStartGame.begin_game=function(self,action)
                self.playTownArrival=false
                report('ARRIVAL_SKIPPED for explicit gameplay profile')
                return originalBegin(self,action)
            end
        end
        local originalUpdate=module.DemoHallInteractionController.on_update
        module.DemoHallInteractionController.on_update=function(self,dt)
            tick(self,dt)
            return originalUpdate(self,dt)
        end
        local originalDisable=module.DemoHallInteractionController.on_disable
        module.DemoHallInteractionController.on_disable=function(self)
            flush()
            if originalDisable then return originalDisable(self) end
        end
    end
    _G.__townProfileWrap=wrap
    wrap(behaviors)
    report('INSTALLED production LeonMove input and CrowdDialogue begin; per-update memory telemetry, CSV on disable')
end
