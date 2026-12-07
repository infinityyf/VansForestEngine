-- 原生 Play 单次瞄准诊断：只提供生产 H/RMB/W/S 输入，不直接设置武器或动画状态。
return function(behaviors)
    if _G.__mountainProfileWrap then _G.__mountainProfileWrap(behaviors); return end
    local runtime = require('demohall_runtime')
    local survival = require('leon_survival_state')
    local leonCamera = require('leon_camera_control')
    local triggerPath = assert(os.getenv('FORESTENGINE_MOUNTAIN_PROFILE_TRIGGER'))
    local telemetryPath = assert(os.getenv('FORESTENGINE_MOUNTAIN_PROFILE_TELEMETRY'))
    local spawnSpec = os.getenv('FORESTENGINE_MOUNTAIN_PROFILE_SPAWN')
    local cameraYaw = tonumber(os.getenv('FORESTENGINE_MOUNTAIN_PROFILE_YAW'))
    local nativeInput = vans.input
    local player, elapsed, poll, captureFrame, tickIndex = nil, 0, 0, -1, 0
    local phase, active, triggered, flushed = 'warmup', false, false, false
    local equipInputConsumed, ready, lastPistolPhase = false, false, nil
    local rows = {'tick,game_time_seconds,dt_seconds,capture_frame,phase,x,y,z,grounded,mode,rmb_requested,h_consumed,equipped,holding,pistol_phase,aim_held,weapon_key,pistol_aim_weight,actor_yaw,control_yaw,pistol_aim_owner_guid'}
    local function report(message) vans.log('[MountainProfile] '..message) end
    local function aiming()
        return active and (phase=='aim_idle' or phase=='aim_walk' or phase=='aim_idle_after')
    end
    vans.input = setmetatable({
        is_key_down=function(key)
            if not active or phase~='aim_walk' then return false end
            local reverse=math.floor((captureFrame%384)/96)%2==1
            return (key=='W' and not reverse) or (key=='S' and reverse)
                or key=='LEFT_ALT' or key=='ALT'
        end,
        is_key_pressed=function(key)
            local pistol=survival.pistol
            -- 在真正读取 H 的生产控制器里仅消费一次，避免按帧重复触发装备/收枪。
            if key=='H' and active and not triggered and elapsed>=1 and not equipInputConsumed
                and pistol and pistol.inputReady and pistol.phase=='Holstered'
                and runtime.is_gameplay_mode() then
                equipInputConsumed=true
                report('INPUT H consumed_once=true controller_phase='..tostring(pistol.phase))
                return true
            end
            return false
        end,
        is_key_released=function() return false end,
        get_mouse_delta=function() return 0,0 end,
        is_mouse_button_down=function(button) return button=='RIGHT' and aiming() end,
        is_mouse_button_pressed=function() return false end,
        is_mouse_button_released=function() return false end,
    }, {__index=nativeInput})
    local function flush()
        if flushed then return end
        flushed=true
        local f=assert(io.open(telemetryPath,'wb'));f:write(table.concat(rows,'\n')..'\n');f:close()
        report('TELEMETRY_SAVED rows='..tostring(#rows-1))
    end
    local function tick(self,dt)
        if not runtime.is_game_started() then return end
        if not active then
            player=vans.find_object_by_guid('38dbe7af-653a-4aeb-bfa7-1ca72e2b972c')
            if not player or not player:is_valid() then return end
            if spawnSpec then
                local x,y,z=spawnSpec:match('([^,]+),([^,]+),([^,]+)')
                x,y,z=assert(tonumber(x)),assert(tonumber(y)),assert(tonumber(z))
                local hit=assert(vans.physics_query.raycast({origin={x=x,y=y+8,z=z},
                    direction={x=0,y=-1,z=0},distance=16,collision_layer='Player',
                    include_static=true,include_dynamic=false,include_controllers=false,include_triggers=false}),
                    'Mountain road ground ray missed')
                assert(hit.normal.y>.8 and math.abs(hit.position.y-y)<2,'Mountain road ground height/normal mismatch')
                local cct=assert(player:get_cct_comp())
                cct:set_motion_intent({x=0,y=0,z=0},0,0,nil,false,5.5,16)
                cct:set_enabled(false)
                player:get_transform():set_position({x=x,y=hit.position.y+.08,z=z})
                cct:sync_from_transform();cct:set_enabled(true)
                report(string.format('GROUND ray_position=%.6f,%.6f,%.6f normal=%.6f,%.6f,%.6f',
                    hit.position.x,hit.position.y,hit.position.z,hit.normal.x,hit.normal.y,hit.normal.z))
            end
            active=true
        end
        elapsed=elapsed+math.max(0,dt)
        local pistol=survival.pistol
        local pistolPhase=pistol and pistol.phase or 'unavailable'
        if pistolPhase~=lastPistolPhase then
            lastPistolPhase=pistolPhase
            report('PISTOL phase='..tostring(pistolPhase)..' equipped='..tostring(survival.equipped)
                ..' holding='..tostring(survival.holding)..' aimHeld='..tostring(pistol and pistol.aimHeld)
                ..' weaponKey='..tostring(pistol and pistol.weaponKey))
        end
        -- READY 只在真实 H 装备结果出现后发布；runner 仍同时等待正常 Profiler warmup。
        if not ready and equipInputConsumed and survival.equipped and pistolPhase=='Equipped'
            and not survival.weaponBusy and elapsed>=3 then
            ready=true
            local p=player:get_transform():get_position()
            report(string.format('READY scene_position=%.6f,%.6f,%.6f explicit_spawn=%s diagnostic=aim equipped=true controller_phase=Equipped',
                p.x,p.y,p.z,tostring(spawnSpec~=nil)))
        end
        if ready and not triggered then
            poll=poll+dt
            if poll>=.02 then
                poll=0
                local f=io.open(triggerPath,'rb')
                if f then f:close();triggered=true;captureFrame=-1;report('CAPTURE_TRIGGER') end
            end
        end
        if triggered then
            captureFrame=captureFrame+1
            local nextPhase=captureFrame<384 and 'normal_idle_equipped' or captureFrame<768 and 'aim_idle'
                or captureFrame<1152 and 'aim_walk' or 'aim_idle_after'
            if phase~=nextPhase then
                phase=nextPhase
                report('PHASE name='..phase..' captureFrame='..captureFrame..' gameTime='..vans.time_seconds())
            end
        end
        tickIndex=tickIndex+1
        local p=player:get_transform():get_position()
        local cct=player:get_cct_comp()
        local rotation=player:get_transform():get_rotation()
        local character=_G.__demohall_character_state or {}
        -- 下列状态是本回调时可读的生产结果，可能相对本回调刚切换的输入落后一帧。
        rows[#rows+1]=string.format('%d,%.9f,%.9f,%d,%s,%.6f,%.6f,%.6f,%s,%s,%s,%s,%s,%s,%s,%s,%s,%.6f,%.6f,%.6f,%s',
            tickIndex,vans.time_seconds(),dt,captureFrame,phase,p.x,p.y,p.z,
            tostring(cct and cct:is_grounded()),runtime.get_mode(),tostring(aiming()),tostring(equipInputConsumed),
            tostring(survival.equipped),tostring(survival.holding),tostring(pistolPhase),
            tostring(pistol and pistol.aimHeld),tostring(pistol and pistol.weaponKey),
            tonumber(pistol and pistol.pistolAimWeight) or 0,tonumber(rotation and rotation.y) or 0,
            leonCamera.view_yaw(0),tostring(character.pistolAimOwnerGuid or ''))
    end
    local function wrap(module)
        local originalCameraStart=module.CameraFollow.on_start
        module.CameraFollow.on_start=function(self)
            if cameraYaw then self.yaw=cameraYaw end
            return originalCameraStart(self)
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
    _G.__mountainProfileWrap=wrap
    wrap(behaviors)
    report('INSTALLED single aim diagnostic; production H/RIGHT/W/S; normal_idle_equipped/aim_idle/aim_walk/aim_idle_after 384 frames each; original quality; not code A/B')
end
