-- Explicit QA only. The Python harness temporarily loads this before returning behaviors.
return function(behaviors,geometry)
    if _G.__crowdRuntimeQAWrap then _G.__crowdRuntimeQAWrap(behaviors);return end
    local beginGame=behaviors.RuntimeStartGame.begin_game
    behaviors.RuntimeStartGame.begin_game=function(self,action)
        self.playTownArrival=false
        return beginGame(self,action)
    end
    local runtime=require('demohall_runtime')
    local activities=require('crowd_town_activities')
    local animationRoles={}
    for role,aliases in pairs(require('crowd_animation_variants')) do
        for _,alias in ipairs(aliases) do animationRoles[alias]=role end
    end
    local mode=assert(os.getenv('FORESTENGINE_CROWD_QA_RUN_MODE'))
    local path=assert(os.getenv('FORESTENGINE_CROWD_QA_EVIDENCE'))
    local seconds=assert(tonumber(os.getenv('FORESTENGINE_CROWD_QA_SECONDS')))
    local timing=mode=='timing_enabled' or mode=='timing_disabled'
    local exerciseDialogue=os.getenv('FORESTENGINE_CROWD_QA_DIALOGUE')=='1'
    local groundSearch=tonumber(os.getenv('FORESTENGINE_CROWD_QA_GROUND_SEARCH')) or 20
    local dialogueJobs,dialogueAttempt,dialogueNextProbe={},nil,0
    local debugDialogue,queryHits=nil,{}
    assert(timing or mode=='geometry' or mode=='activities' or mode=='safe_exit','Unknown Crowd QA mode')
    local visits={}
    for token in assert(os.getenv('FORESTENGINE_CROWD_QA_VISITS')):gmatch('[^;]+') do
        local fields={};for value in token:gmatch('[^,]+') do fields[#fields+1]=assert(tonumber(value)) end
        assert(#fields==4,'Expected visit time and XYZ')
        visits[#visits+1]={at=fields[1],x=fields[2],y=fields[3],z=fields[4]}
    end
    assert(#visits>0 and visits[1].at==0,'Crowd QA requires an initial real-player location')
    local routeSeconds=tonumber(os.getenv('FORESTENGINE_CROWD_QA_ROUTE_SECONDS')) or 0
    local player,cameraComponent,visitIndex,lastFollowPosition
    local probeIndex=1
    local nativeInput=vans.input
    -- Same explicit empty-input technique as TownProfile; movement still uses the production CCT.
    vans.input=setmetatable({is_key_down=function()return false end,is_key_pressed=function()return false end,
        is_key_released=function()return false end,get_mouse_delta=function()return 0,0 end,
        is_mouse_button_down=function()return false end,is_mouse_button_pressed=function()return false end,
        is_mouse_button_released=function()return false end},{__index=nativeInput})
    local previousDisabled=_G.__demohall_crowd_population_disabled
    _G.__demohall_crowd_population_disabled=mode=='timing_disabled'
    local elapsed,age,summaryAge,started,finished=0,0,0,false,false
    local prior,coverage,safe={}, {}, {}
    local stream=assert(io.open(path,'wb'))
    local function quote(value)
        return '"'..value:gsub('[%z\1-\31\\"]',function(c)
            if c=='\\' then return '\\\\' elseif c=='"' then return '\\"' end
            return string.format('\\u%04x',string.byte(c))
        end)..'"'
    end
    local function json(value,depth)
        depth=depth or 0;assert(depth<24,'QA JSON nesting exceeds bound')
        local kind=type(value)
        if kind=='nil' then return 'null' elseif kind=='boolean' then return tostring(value)
        elseif kind=='number' then assert(value==value and math.abs(value)<math.huge);return string.format('%.17g',value)
        elseif kind=='string' then return quote(value) end
        assert(kind=='table','Unsupported QA JSON value '..kind)
        local count,maximum,array=0,0,true
        for key in pairs(value) do
            count=count+1
            if type(key)~='number' or key<1 or key%1~=0 then array=false else maximum=math.max(maximum,key) end
        end
        array=array and count>0 and count==maximum
        local output={}
        if array then for i=1,count do output[#output+1]=json(value[i],depth+1) end;return '['..table.concat(output,',')..']' end
        local keys={};for key in pairs(value) do assert(type(key)=='string');keys[#keys+1]=key end;table.sort(keys)
        for _,key in ipairs(keys) do output[#output+1]=quote(key)..':'..json(value[key],depth+1) end
        return '{'..table.concat(output,',')..'}'
    end
    local function emit(kind,data)
        if not stream then return end
        local row={kind=kind,runMode=mode,elapsedGameSeconds=elapsed,gameTimeSeconds=vans.time_seconds(),data=data}
        assert(stream:write(json(row)..'\n'));stream:flush()
    end
    if exerciseDialogue then
        assert(#visits>=3,'Dialogue QA requires three held station visits')
        for _,name in ipairs({'sweep_capsule','sweep_sphere'}) do
            local nativeQuery=vans.physics_query[name]
            if type(nativeQuery)=='function' then
                vans.physics_query[name]=function(request)
                    local hit=nativeQuery(request)
                    local session=debugDialogue and debugDialogue.session
                    local pending=debugDialogue and debugDialogue.pendingBegin
                    local id=session and session.residentId or pending and pending.id
                    if stream and hit and id and (queryHits[id] or 0)<24 then
                        queryHits[id]=(queryHits[id] or 0)+1
                        emit('dialogue_query_blocked',{id=id,query=name,origin=request.origin,axis=request.axis,
                            radius=request.radius,halfHeight=request.half_height,direction=request.direction,
                            distance=request.distance,hitPosition=hit.position,hitNormal=hit.normal,
                            object=hit.object_name,transformId=hit.transform_id})
                    end
                    return hit
                end
            end
        end
    end
    local function diagnostics()
        local value,error=vans.crowd.get_diagnostics();assert(value,error);return value
    end
    local function hit_name(hit)
        if not hit then return nil end
        if hit.object and hit.object:is_valid() then return hit.object:get_name() end
        return hit.object_name
    end
    local function probe_sites_once()
        -- QA observation only: never changes an authored target/root height or the collision scene.
        local config=require('crowd_population_data')
        local names={};for key in pairs(config.sites) do names[#names+1]=key end;table.sort(names)
        for _,key in ipairs(names) do
            local site=config.sites[key]
            local points=site.slots or {site.target}
            for slot,point in ipairs(points) do
                local hit=vans.physics_query.raycast({origin={x=point.x,y=point.y+2,z=point.z},
                    direction={x=0,y=-1,z=0},distance=10,collision_layer='Player',include_static=true,
                    include_dynamic=false,include_controllers=false,include_triggers=false})
                emit('site_surface_probe',{site=key,activity=site.kind,slot=site.slots and slot or nil,
                    configuredRoot=point,entityGuid=site.entityGuid,propGuid=site.propGuid,seatHeight=site.seatHeight,
                    hit=hit~=nil,surfacePosition=hit and hit.position,surfaceNormal=hit and hit.normal,
                    surfaceObject=hit and hit.object_name,surfaceTransformId=hit and hit.transform_id,
                    configuredRootToSurfaceY=hit and point.y-hit.position.y,
                    scope='First static Player-collision surface below root+2m; furniture may be hit instead of terrain. No height correction applied.'})
            end
        end
        if geometry then
            local checked,blocked,seatContacts=0,{},{}
            for _,route in ipairs(geometry.routes) do
                local points=route.points
                local segments=#points-(route.closed and 0 or 1)
                for index=1,segments do
                    local a,b=points[index],points[index%#points+1]
                    local x,y,z=b[1]-a[1],b[2]-a[2],b[3]-a[3]
                    local length=math.sqrt(x*x+y*y+z*z)
                    local request={
                        origin={x=a[1],y=a[2]+.98,z=a[3]},axis={x=0,y=1,z=0},
                        radius=route.halfWidth,half_height=.9,direction={x=x/length,y=y/length,z=z/length},
                        distance=length,collision_layer='Player',include_static=true,include_dynamic=false,
                        include_controllers=false,include_triggers=false}
                    local hit=vans.physics_query.sweep_capsule(request)
                    local site=config.sites[route.name:match('^walk%.activity%.(.+)$')]
                    if hit and site and site.kind=='sit' and site.entityGuid and index==segments and hit.distance>=length-.25 then
                        local seat=vans.find_object_by_guid(site.entityGuid)
                        if seat and seat:is_valid() and seat:get_transform_id()==hit.transform_id then
                            -- Only the calibrated last25cm of SitEnter may touch its own bench.
                            -- All other static bodies remain in the native query.
                            seatContacts[#seatContacts+1]={route=route.name,transformId=hit.transform_id,distance=hit.distance,segmentLength=length}
                            request.ignored_transform_id=hit.transform_id
                            hit=vans.physics_query.sweep_capsule(request)
                        end
                    end
                    checked=checked+1
                    if hit then blocked[#blocked+1]={route=route.name,segment=index,object=hit_name(hit),transformId=hit.transform_id,
                        position=hit.position,normal=hit.normal,distance=hit.distance,start=a,finish=b} end
                end
            end
            emit('native_geometry',{segments=checked,blocked=blocked,blockedCount=#blocked,intentionalSeatContacts=seatContacts,
                scope='Actual scene static Player-collision sweep; full corridor radius,1.8m height,+0.08m ground skin. Diagnostic run only.'})
            if geometry.candidates then
                local output={}
                for _,route in ipairs(geometry.candidates) do
                    local points,valid={},true
                    for _,p in ipairs(route.points) do
                        local hit=vans.physics_query.raycast({origin={x=p[1],y=p[2]+.4,z=p[3]},
                            direction={x=0,y=-1,z=0},distance=.8,collision_layer='Player',include_static=true,
                            include_dynamic=false,include_controllers=false,include_triggers=false})
                        if not hit or hit.normal.y<.85 then valid=false;break end
                        points[#points+1]={p[1],hit.position.y+.001,p[3]}
                    end
                    local blocker
                    if valid then
                        for i=1,#points-1 do
                            local a,b=points[i],points[i+1]
                            local x,y,z=b[1]-a[1],b[2]-a[2],b[3]-a[3]
                            local length=math.sqrt(x*x+y*y+z*z)
                            blocker=vans.physics_query.sweep_capsule({origin={x=a[1],y=a[2]+.98,z=a[3]},
                                axis={x=0,y=1,z=0},radius=route.halfWidth,half_height=.9,
                                direction={x=x/length,y=y/length,z=z/length},distance=length,
                                collision_layer='Player',include_static=true,include_dynamic=false,
                                include_controllers=false,include_triggers=false})
                            if blocker then break end
                        end
                    end
                    output[#output+1]={name=route.name,clear=valid and blocker==nil,
                        points=valid and points or nil,object=hit_name(blocker),
                        transformId=blocker and blocker.transform_id,position=blocker and blocker.position,
                        normal=blocker and blocker.normal,distance=blocker and blocker.distance}
                end
                emit('native_candidates',{results=output,scope='Authoring candidates only; no production positions changed'})
            end
        end
    end
    local function camera_facts()
        -- Shutdown may clear Scene objects before the last script disable callback.
        -- Do not dereference an expired object/component or a missing Transform.
        local playerPosition,playerAvailable
        if player and player:is_valid() then
            local playerTransform=player:get_transform()
            if playerTransform then playerPosition=playerTransform:get_position();playerAvailable=true end
        end
        local position,resolved
        local cameraAvailable=cameraComponent~=nil and cameraComponent:is_valid()
        if cameraAvailable then
            local value,available=cameraComponent:get_resolved_view_position()
            if available then position=value;resolved=true end
        end
        return {player=playerPosition,playerAvailable=playerAvailable==true,followBasePosition=lastFollowPosition,
            followBaseSamplePoint='Cached last CameraFollow update; not a shutdown live-object read',
            cameraComponentAvailable=cameraAvailable==true,
            resolvedPosition=position,resolvedAvailable=resolved==true,requestedViewpoint=visitIndex and visits[visitIndex],
            resolvedSamplePoint='Last completed Gameplay camera arbitration; before Editor render-only automation override'}
    end
    local function place_player(self)
        if exerciseDialogue and not runtime.is_gameplay_mode() then return end
        if not runtime.is_game_started() then return end
        cameraComponent=self.cameraComponent
        if not player then player=vans.find_object_by_guid('38dbe7af-653a-4aeb-bfa7-1ca72e2b972c') end
        if not player or not player:is_valid() then return end
        local time=routeSeconds>0 and elapsed%routeSeconds or 0
        local index=1;for i,visit in ipairs(visits) do if time>=visit.at then index=i end end
        if exerciseDialogue then
            index=1
            for i,job in ipairs({'cashier','office','reception'}) do
                index=i
                if not dialogueJobs[job] then break end
            end
        end
        if index==visitIndex then return end
        local visit=visits[index]
        local height=math.min(8,groundSearch)
        local hit=assert(vans.physics_query.raycast({origin={x=visit.x,y=visit.y+height,z=visit.z},
            direction={x=0,y=-1,z=0},distance=groundSearch*2,collision_layer='Player',include_static=true,
            include_dynamic=false,include_controllers=false,include_triggers=false}),'Crowd QA player ground ray missed')
        assert(hit.normal.y>.5 and math.abs(hit.position.y-visit.y)<groundSearch,'Crowd QA ground height/normal mismatch')
        local cct=assert(player:get_cct_comp())
        cct:set_motion_intent({x=0,y=0,z=0},0,0,nil,false,5.5,16)
        cct:set_enabled(false)
        player:get_transform():set_position({x=visit.x,y=hit.position.y+.08,z=visit.z})
        cct:sync_from_transform();cct:set_enabled(true)
        visitIndex=index
        emit('player_placed',{visit=index,viewpoint=visit,ground=hit.position,player=player:get_transform():get_position(),
            phase='CameraScripts before production CameraFollow, after this frame CCT flush'})
        vans.log('[CrowdRuntimeQA] '..mode..' PLAYER_PLACED visit='..tostring(index))
    end
    local function warmup_probe()
        local generation,count=vans.crowd.get_population()
        local ids={};for id=1,count do ids[#ids+1]=id end
        local motion,reason=vans.crowd.read_motion(ids);assert(motion,reason)
        local active=0;for _,status in ipairs(motion) do if status.active then active=active+1 end end
        emit('warmup_probe',{index=probeIndex,generation=generation,activeCount=active,nativeMotion=motion,
            camera=camera_facts(),nativeDiagnostics=diagnostics()})
        vans.log('[CrowdRuntimeQA] '..mode..' WARMUP_PROBE index='..tostring(probeIndex)..' active='..tostring(active))
        probeIndex=probeIndex+1
    end
    local function observe()
        local snapshot=activities.get_debug_snapshot(256)
        if not snapshot then return false end
        local ids={};for _,r in ipairs(snapshot.residents) do ids[#ids+1]=r.id end
        local motion,me=vans.crowd.read_motion(ids);assert(motion,me)
        local playback,pe=vans.crowd.read_playback(ids);assert(playback,pe)
        local motions,players={},{}
        for _,v in ipairs(motion) do motions[v.id]=v end
        for _,v in ipairs(playback) do players[v.id]=v end
        for _,r in ipairs(snapshot.residents) do
            local m,p=assert(motions[r.id]),assert(players[r.id])
            local key=table.concat({r.purpose or '',r.phase or '',p.animation,p.state,tostring(p.sequence),m.state,tostring(m.controlled)},'|')
            if prior[r.id]~=key then
                emit('resident_change',{resident=r,nativeMotion=m,nativePlayback=p,previous=prior[r.id]})
                prior[r.id]=key
            end
            local observed
            if r.kind=='bus' and r.phase=='bus_wait' and animationRoles[p.animation]=='wait' and p.state=='playing' then observed='bus'
            elseif r.kind=='sit' and r.phase=='sit_loop' and animationRoles[p.animation]=='sit' and p.state=='playing' then observed='sit'
            elseif r.kind=='sweep' and r.phase=='sweeping' and animationRoles[p.animation]=='sweep' and p.state=='playing' then observed='sweep'
            elseif r.kind=='chat' and r.phase=='chatting' and (animationRoles[p.animation]=='talk' or animationRoles[p.animation]=='listen') and p.state=='playing' then observed='chat'
            elseif r.kind=='work' and r.phase=='working' and p.state=='playing' then observed=r.job
            elseif r.kind=='jog' and m.active and m.speed_meters_per_second>=2.2 and p.animation=='Run' then observed='jog' end
            if observed and not coverage[observed] then
                coverage[observed]={id=r.id,at=elapsed,animation=p.animation};emit('activity_observed',{activity=observed,resident=r,nativeMotion=m,nativePlayback=p})
            end
            if mode=='safe_exit' then
                if not safe[r.kind] and (r.phase=='sit_loop' or r.phase=='sweeping') then
                    safe[r.kind]={id=r.id,requestedAt=elapsed,initialAnimation=p.animation,initialPhase=p.normalized_time}
                    local ready,reason=activities.prepare_interaction(r.id)
                    emit('safe_exit_requested',{activity=r.kind,id=r.id,ready=ready,reason=reason,nativePlayback=p})
                end
                local request=safe[r.kind]
                if request and request.id==r.id and not request.readyAt then
                    if p.animation=='SitExit' then request.observedExitAnimation=true end
                    local ready,reason=activities.prepare_interaction(r.id)
                    if ready then
                        request.readyAt=elapsed;request.state=p.state;request.animation=p.animation
                        request.passed=p.state=='stopped' and (r.kind~='sit' or request.observedExitAnimation==true)
                        emit('safe_exit_ready',{activity=r.kind,result=request,resident=r,nativePlayback=p})
                        activities.cancel_interaction(r.id)
                        emit('safe_exit_cancelled',{activity=r.kind,id=r.id})
                    elseif elapsed-request.requestedAt>15 and not request.timeoutReported then
                        request.timeoutReported=true;emit('safe_exit_pending',{activity=r.kind,reason=reason,result=request,nativePlayback=p})
                    end
                end
            end
        end
        if summaryAge>=3 then
            summaryAge=0
            emit('snapshot',{project=snapshot,nativeMotion=motion,nativePlayback=playback,nativeDiagnostics=diagnostics(),camera=camera_facts()})
        end
        return true
    end
    local function finish(reason)
        if finished then return end;finished=true
        emit('complete',{reason=reason,coverage=coverage,safeExit=safe,project=activities.get_stats(),nativeDiagnostics=diagnostics(),camera=camera_facts()})
        vans.log('[CrowdRuntimeQA] '..mode..' COMPLETE gameSeconds='..tostring(elapsed))
    end
    local function tick(dt)
        if finished or not runtime.is_game_started() or dt<=0 then return end
        elapsed=elapsed+dt;age=age+dt;summaryAge=summaryAge+dt
        if not started then
            local d=diagnostics()
            if d.resident_count==0 then return end
            if not timing and not activities.get_stats() then return end
            if not timing then probe_sites_once() end
            started=true;emit('ready',{nativeDiagnostics=d,project=activities.get_stats(),populationDisabled=mode=='timing_disabled'})
            vans.log('[CrowdRuntimeQA] '..mode..' READY residents='..tostring(d.resident_count))
        end
        if mode=='geometry' then finish('geometry_queries_complete');return end
        if timing and ((probeIndex==1 and elapsed>=2) or (probeIndex==2 and elapsed>=25)) then warmup_probe() end
        if not timing and age>=.5 then age=0;observe() end
        if not timing and elapsed>=seconds then finish('requested_game_duration') end
    end
    local wrapped=setmetatable({},{__mode='k'})
    local function exercise_dialogue(self,dt)
        if not exerciseDialogue or not started or finished or not player then return end
        local dialogue=self.crowdDialogue
        if not dialogue then return end
        local session=dialogue.session
        if session then
            if not dialogueAttempt then dialogueAttempt={id=session.residentId,job=session.job,advanceAt=elapsed+6} end
            local slot=session.proxy:get_anim_comp():get_slot_status(session.bodyHandle)
            if dialogueAttempt.alias~=session.bodyAlias and slot.clipName==session.bodyAlias and slot.playbackTime>.2 and slot.weight>0 then
                dialogueAttempt.alias=session.bodyAlias
                emit('dialogue_body',{id=session.residentId,job=session.job,alias=session.bodyAlias,index=session.index,
                    proxyPlaying=session.proxy:get_anim_comp():get_playback_state(),slot=slot,finishing=session.finishing==true})
            end
            if elapsed>=dialogueAttempt.advanceAt and not session.finishing then
                if dialogue:advance(session) then dialogueAttempt.advanceAt=elapsed+6 end
            end
        elseif dialogueAttempt then
            local snapshot=activities.get_debug_snapshot(256)
            for _,r in ipairs(snapshot and snapshot.residents or {}) do
                if r.id==dialogueAttempt.id and not r.controlled and r.phase=='working' then
                    dialogueJobs[dialogueAttempt.job]=true
                    emit('dialogue_returned_to_work',{job=dialogueAttempt.job,resident=r})
                    dialogueAttempt=nil;dialogueNextProbe=elapsed+2;break
                end
            end
        elseif elapsed>=dialogueNextProbe and runtime.is_gameplay_mode() then
            dialogueNextProbe=elapsed+1
            local snapshot=activities.get_debug_snapshot(256);local pos=player:get_transform():get_position()
            for _,r in ipairs(snapshot and snapshot.residents or {}) do
                local m=r.motion
                if r.job and not dialogueJobs[r.job] and m and m.active and r.phase=='working' and
                    (m.x-pos.x)^2+(m.z-pos.z)^2<3.8 then
                    -- Select a real nearby resident explicitly; Action, lease,
                    -- placement, slots, timelines and return use production code.
                    dialogue.preparedCandidate={residentId=r.id}
                    local ok=dialogue:begin(player,cameraComponent)
                    emit('dialogue_begin_attempt',{id=r.id,job=r.job,accepted=ok})
                    break
                end
            end
        end
    end
    local function wrap(module)
        if wrapped[module] then return end;wrapped[module]=true
        local follow=assert(module.CameraFollow)
        local followUpdate=assert(follow.on_update)
        follow.on_update=function(self,dt)
            -- CCT is already flushed here; sync prevents an old controller pose from undoing the teleport.
            place_player(self)
            local result=followUpdate(self,dt)
            if runtime.is_game_started() then lastFollowPosition=self:get_transform():get_position() end
            return result
        end
        local controller=assert(module.DemoHallInteractionController)
        local update=assert(controller.on_update)
        controller.on_update=function(self,dt)
            debugDialogue=self.crowdDialogue
            local result=update(self,dt);tick(dt);exercise_dialogue(self,dt);return result
        end
        local disable=controller.on_disable
        controller.on_disable=function(self)
            if not finished then finish('controller_disabled') end
            if disable then return disable(self) end
        end
        local town=assert(module.TownActivities)
        local townDisable=town.on_disable
        town.on_disable=function(self)
            if not finished then finish('town_controller_disabled') end
            if townDisable then townDisable(self) end
            emit('project_disabled',{nativeDiagnostics=diagnostics(),project=activities.get_stats()})
            _G.__demohall_crowd_population_disabled=previousDisabled
            vans.input=nativeInput
            if stream then stream:close();stream=nil end
        end
    end
    _G.__crowdRuntimeQAWrap=wrap;wrap(behaviors)
    emit('installed',{populationDisabled=mode=='timing_disabled',sampleSeconds=timing and 0 or .5,
        note=timing and 'Startup/shutdown plus two warmup-only motion probes at2/25game seconds; native default stable profiler owns timing' or
            'Project cache and immediate native status are both recorded; cached phases may lag native by a poll interval'})
end
