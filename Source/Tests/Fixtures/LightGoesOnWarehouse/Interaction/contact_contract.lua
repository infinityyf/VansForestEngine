-- CPU-only tests of actual candidate Lua. These mocks verify gates/receipts,
-- not engine pose sampling, CCT behavior or visual naturalness.
local root=assert(PACKAGE_CANDIDATE)
package.path=root..'/Scripts/?.lua;'..package.path
local restricted=false
package.preload.demohall_runtime=function()return{character_restricted=function()return restricted end}end
local data=require('leon_warehouse_contact_data')
local runtime=require('leon_warehouse_contact')
local passed=0
local function test(name,fn)fn();passed=passed+1;print('PASS '..name)end
local function v(a)return {x=a[1],y=a[2],z=a[3]}end
local function plus(a,b)return {x=a.x+b.x,y=a.y+b.y,z=a.z+b.z}end
local function make(armed,badContact)
    local position=v(data.anchors.stand)
    local actor={contactVelocity={x=0,y=0,z=0},mover={base='Idle',loop=true,fade=1}}
    actor.object={is_valid=function()return true end,get_guid=function()return'actor' end,get_name=function()return'SurvivalCharacter'end,
        get_transform=function()return{get_position=function()return position end,get_rotation=function()return{x=0,y=180,z=0}end}end}
    actor.motor={get_capsule_state=function()return{crouched=false}end,is_grounded=function()return true end}
    local t=0
    local function pad()
        local target=t+(armed and 0 or .45)<2 and plus(v(data.anchors.guardHingeWorld),v(data.anchors.guardRimLocal))
            or plus(v(data.anchors.leverHingeWorld),v(data.anchors.leverPadLocal))
        target.x=target.x+(badContact and .03 or 0);return target
    end
    actor.animation={set_float=function(_,key,value)if key=='LeonWarehouseTime'then t=value end end,set_int=function()end,set_vector3=function()end,set_quaternion=function()end,
        world_vector_to_component=function(_,x)return x end,
        world_quaternion_to_component=function(_,x)return x end,
        get_bone_world_position=function(_,name)
            local p=pad()
            if name=='index_03_r'then return{x=p.x-.018,y=p.y,z=p.z}end
            if name=='index_02_r'then return{x=p.x-.028,y=p.y,z=p.z}end
            if name=='hand_r'then return p end
            if name=='middle_01_r'then return p end
        end}
    local events={}
    local target={object={is_valid=function()return true end,get_guid=function()return'guard'end,set_local_rotation=function(_,x)events.guardAngle=x end},
        leverObject={is_valid=function()return true end,set_local_rotation=function(_,x)events.leverAngle=x end}}
    target.callbacks={can_begin=function()return true end,on_acquired=function()events.acquired=(events.acquired or 0)+1;return true end,
        on_lever_contact=function(_,s,receipt)assert(receipt.marker=='LeverContact');events.commit=(events.commit or 0)+1;return true end,
        on_released=function()events.released=(events.released or 0)+1 end}
    local pistol={phase=armed and'Equipped'or'Holstered',characterName='SurvivalCharacter',
        begin_warehouse_contact=function()return true end,commit_warehouse_holster=function()events.holster=(events.holster or 0)+1;return true end,
        end_warehouse_contact=function()end}
    local s={actor=actor,subject=target,definition=runtime.definition(armed),revision=17,start=position}
    return actor,target,pistol,s,events
end
test('no distant, moving, crouched or unsupported acquisition',function()
    local a,t,p=make(false)
    assert(runtime.eligible(a,t,p))
    a.contactVelocity.x=2;assert(not runtime.eligible(a,t,p));a.contactVelocity.x=0
    a.motor.get_capsule_state=function()return{crouched=true}end;assert(not runtime.eligible(a,t,p))
    a.motor.get_capsule_state=function()return{crouched=false}end;a.motor.is_grounded=function()return false end;assert(not runtime.eligible(a,t,p))
    a.motor.is_grounded=function()return true end
    a.object.get_transform=function()return{get_position=function()return{x=30,y=.04,z=-10}end,get_rotation=function()return{y=180}end}end
    assert(not runtime.eligible(a,t,p))
end)
test('no acquisition without flow protection callbacks',function()
    local a,t,p=make(false);t.callbacks=nil;assert(not runtime.eligible(a,t,p))
end)
test('original locomotion must finish its stop and turn blend',function()
    local a,t,p=make(false);a.mover.base='WalkEnd';a.mover.loop=false;assert(not runtime.ready_for_contact(a))
    a.mover.base='Idle';a.mover.loop=true;a.mover.fade=.6;assert(not runtime.ready_for_contact(a))
    a.mover.fade=1;assert(runtime.ready_for_contact(a))
end)
test('usable front approach region is wider than internal contact tolerance',function()
    local a,t,p=make(false);a.object:get_transform():get_position().z=-12.30
    assert(runtime.eligible(a,t,p));assert(not runtime.ready_for_contact(a))
    a.object:get_transform():get_position().z=-13.03;assert(not runtime.eligible(a,t,p))
end)
for _,armed in ipairs({true,false})do
    test((armed and'armed'or'empty')..' measured contacts precede persistent commit once',function()
        local a,t,p,s,e=make(armed);assert(runtime.start(s,p))
        local reached=false
        for frame=1,600 do
            local ok,reason=runtime.update(s,1/60);assert(ok,reason)
            if not s.warehouse.events.GuardContact then assert((e.guardAngle or 0)==0)end
            if not s.warehouse.events.LeverContact then assert(not e.commit);assert((e.leverAngle or 0)==0)end
            if reason=='finished'then reached=true;break end
        end
        assert(reached and s.committed and e.commit==1)
        assert((e.holster or 0)==(armed and 1 or 0))
        runtime.finish(s,false);assert(e.released==1)
        assert(not runtime.eligible(a,t,p))
    end)
end
test('wrong final bone contact times out without lever receipt',function()
    local a,t,p,s,e=make(false,true);assert(runtime.start(s,p))
    local failed=false
    for frame=1,200 do local ok=runtime.update(s,1/60);if not ok then failed=true;break end end
    assert(failed and not s.committed and not e.commit and (e.guardAngle or 0)==0)
    runtime.finish(s,true,'contact mismatch');assert(e.released==1)
end)
test('CCT displacement aborts before commit',function()
    local a,t,p,s,e=make(false);assert(runtime.start(s,p))
    a.object.get_transform=function()return{get_position=function()return{x=0,y=0,z=0}end}end
    assert(not runtime.update(s,1/60));assert(not e.commit)
end)
test('restriction blocks acquisition and aborts without releasing its owner',function()
    local a,t,p,s,e=make(false);restricted=true;assert(not runtime.eligible(a,t,p));restricted=false
    assert(runtime.start(s,p));restricted=true;assert(not runtime.update(s,1/60))
    runtime.finish(s,true,'restriction');assert(restricted and not e.commit);restricted=false
end)
-- Load the actual candidate controller with its actual source motion tables;
-- stub only unrelated engine/application services. No native process is run.
vans={log=function()end,find_object=function()return nil end}
_G.__demohall_character_state={activeName='SurvivalCharacter'}
package.loaded.leon_animation_data=dofile(PACKAGE_PROJECT..'/Scripts/leon_animation_data.lua')
package.loaded.leon_source_data=dofile(PACKAGE_PROJECT..'/Scripts/leon_source_data.lua')
package.preload.leon_survival_state=function()return{weaponBusy=false,ownsWeaponAction=false}end
local original_pistol={__fields={},holster=function(self)self:set_flashlight(false);self.phase='Holstered';self.actions.equipped=nil;return true end}
package.preload.forest_lua_behaviors=function()return{PlayerPistolController=original_pistol}end
for _,name in ipairs({'leon_interactions','interaction_manager','slice_state','camera_follow','vehicle_interaction','leon_native_layers'})do package.preload[name]=function()return{}end end
package.preload.leon_native_acting=function()return{new=function()return{}end}end
package.preload.leon_camera_control=function()return{install=function()end}end
local controller=dofile(root..'/Scripts/leon_survival_controller.lua')
local actual_atan=math.atan
if math.atan2 then math.atan=function(x,y)return y and math.atan2(x,y)or actual_atan(x)end end
test('one-step approach uses original turn/walk/end clips and motor intent',function()
    local position={x=30.98,y=.04,z=-12.30};local yaw=150;local command={speed=0,heading=180,facing=yaw}
    local velocity={x=0,y=0,z=0};local commands,rootFrames=0,0
    local animation={play=function()end,set_bool=function()end,set_float=function()end,set_int=function()end,
        save_pose_snapshot=function()return false end,set_trigger=function()end,
        set_root_motion_enabled=function(_,value)if value then rootFrames=rootFrames+1 end end}
    local cct={get_capsule_state=function()return{crouched=false,half_height=.9,radius=.3}end,is_grounded=function()return true end,
        set_motion_intent=function(_,direction,speed,heading,facing)
            commands=commands+1;command={speed=speed,heading=heading,facing=facing}
        end}
    local object={get_name=function()return'SurvivalCharacter'end,get_anim_comp=function()return animation end,get_cct_comp=function()return cct end}
    local transform={get_position=function()return position end,get_rotation=function()return{y=yaw}end}
    local mover=setmetatable({get_object=function()return object end,get_transform=function()return transform end}, {__index=controller.LeonMove})
    mover:on_start();mover.update_acting=function()end
    local s={warehouse={},approach=v(data.anchors.stand),facingYaw=180}
    local ready=false
    for frame=1,500 do
        mover.life=mover.life+1/60;mover.actualVelocity=velocity
        local ok,reason=mover:drive_warehouse_approach(s,1/60);assert(ok,reason)
        if reason=='ready'then ready=true;break end
        yaw=command.facing or yaw
        velocity={x=math.sin(math.rad(command.heading))*command.speed,y=0,z=math.cos(math.rad(command.heading))*command.speed}
        position.x=position.x+velocity.x/60;position.z=position.z+velocity.z/60
    end
    assert(ready and commands>20 and rootFrames>10)
    assert(math.abs(position.z-data.anchors.stand[3])<.055)
    assert(mover.base=='Idle'and math.abs(yaw-180)<6)
end)
local function pistol_instance(on,visible)
    local rendering={visible=visible};local a={set_float=function()end,set_int=function()end}
    local object={is_valid=function()return true end,get_anim_comp=function()return a end}
    local light={set_intensity=function(_,i)rendering.intensity=i end}
    local render={set_enabled=function(_,enabled)rendering.visible=enabled end}
    local p=setmetatable({get_object=function()return object end,actions={equipped=1},phase='Equipped',torchWeight=visible and 1 or 0,
        flashlightOn=on,torchVisualEnabled=visible,characterName='SurvivalCharacter',flashlightIntensity=5,
        flashlightObject={is_valid=function()return true end,get_spot_light_comp=function()return light end},
        flashlightVisualObject={is_valid=function()return true end,get_render_comp=function()return render end},
        cancel_pistol_action=function()end,set_pistol_phase=function(self,name)self.phase=name end}, {__index=controller.LeonPistol})
    return p,rendering
end
test('original Pistol lease keeps lit torch and never turns on an unlit one',function()
    local p,display=pistol_instance(true,true);local s={};assert(p:begin_warehouse_contact(s));p:present_warehouse_flashlight(p.warehouseContact)
    assert(display.intensity==5 and display.visible==true)
    local q,off=pistol_instance(false,false);assert(q:begin_warehouse_contact({}));q:present_warehouse_flashlight(q.warehouseContact)
    assert((off.intensity or 0)==0 and off.visible~=true)
end)
test('held flashlight survives an empty-entry contact release',function()
    local p,display=pistol_instance(true,true);p.phase='Holstered';local s={}
    assert(p:begin_warehouse_contact(s));p:end_warehouse_contact(s)
    assert(p.warehouseLampCarry and p.flashlightOn and display.visible==true)
end)
test('gun/reload receipt is not cancelled to acquire the contact lease',function()
    local p=pistol_instance(true,true);p.actions.shot=77;p.cancel_pistol_action=function()error('must not cancel shot')end
    assert(not p:begin_warehouse_contact({}))
    p.actions.shot=nil;p.actions.reload=88;assert(not p:begin_warehouse_contact({}))
end)
test('grab restriction gates input and preserves the existing torch owner',function()
    local p,display=pistol_instance(true,true);restricted=true
    p:update_pistol_input();p:update_flashlight(1/60)
    assert(display.visible==true and display.intensity==5 and p.restrictionTorch)
    assert(restricted);restricted=false
end)
test('post-contact original draw keeps the held lamp in its original owner',function()
    local R=require('demohall_runtime');R.is_gameplay_mode=function()return true end
    package.loaded.leon_interactions.is_busy=function()return false end
    local state=require('leon_survival_state');state.ownsWeaponAction=true;state.weaponBusy=true
    _G.__demohall_character_state.fullBodyActionActive=true
    local p,display=pistol_instance(true,true);p.phase='Drawing';p.warehouseLampCarry={lampVisible=true,flashlightOn=true}
    p:update_flashlight(1/60);assert(display.visible==true and display.intensity==5)
    state.ownsWeaponAction=false;state.weaponBusy=false;_G.__demohall_character_state.fullBodyActionActive=false
end)
local shared_instance={actors={},revision=0}
package.loaded.leon_interaction_state=shared_instance
package.loaded.leon_interaction_data={rootTracks={},actions={}}
package.loaded.interaction_manager={is_busy=function()return shared_instance.session~=nil end,begin_session=function()return true end,finish_session=function()end}
local owner_context=dofile(root..'/Scripts/leon_interactions.lua')
local function actual_owner_session()
    local a,t,p,s,e=make(false)
    local cap={crouched=false,center={x=30.98,y=.94,z=-12.72},axis={x=0,y=1,z=0},radius=.35,half_height=.9,walkable_floor_cosine=.707,collision_layer=1,transform_id=7}
    a.motor.get_capsule_state=function()return cap end
    a.motor.clear_motion_intent=function()return true end;a.motor.seed_motion_velocity=function()end
    a.motor.initialize_contact_state=function()end;a.motor.set_facing_yaw=function()end;a.motor.queue_move=function()end
    a.animation.set_root_motion_enabled=function()end
    a.mover.drive_warehouse_approach=function()return true,'ready'end
    shared_instance.actors.SurvivalCharacter=a;shared_instance.session=nil
    p.nativeLayers={shotActive=false,shotReturning=false};p.flashlightOn=false;p.torchWeight=0
    local state=require('leon_survival_state');state.pistol=p;state.weaponBusy=false;state.quickTurnActive=false
    _G.__demohall_character_state.fullBodyActionActive=false
    vans.physics_query={sweep_capsule=function()return nil end}
    t.callbacks.on_recovery_started=function()e.recovery=true end
    t.callbacks.on_pose_ready=function()
        assert(_G.__demohall_character_state.fullBodyActionActive,'owner unlocked before pose readiness')
        e.ready=true
    end
    t.callbacks.on_released=function(_,session,cancelled,reason,facts)
        assert(e.ready and facts.poseReady and not _G.__demohall_character_state.fullBodyActionActive)
        e.released=true;e.cancelled=cancelled
    end
    assert(owner_context.begin_warehouse_switch(t));local session=shared_instance.session
    owner_context.Actor.on_update(a,1/60);assert(session.phase=='Native')
    return a,session,e
end
test('original owner unlocks after authored-tail zero pose and readiness',function()
    local a,s,e=actual_owner_session()
    for frame=1,600 do
        owner_context.Actor.on_update(a,1/60)
        if not shared_instance.session then break end
        assert(_G.__demohall_character_state.fullBodyActionActive)
        owner_context.Actor.on_movement_updated(a,{velocity={x=0,y=0,z=0}})
    end
    assert(e.recovery and e.ready and e.released and not e.cancelled and not shared_instance.session)
end)
test('precontact cancel holds original session through recovery and movement callback',function()
    local a,s,e=actual_owner_session()
    for frame=1,60 do owner_context.Actor.on_update(a,1/60);if s.warehouse.time>=.5 then break end end
    assert(s.adapter:request_interaction_exit())
    assert(shared_instance.session==s and s.warehouse.cancelRecovery and not e.released)
    owner_context.Actor.on_movement_updated(a,{velocity={x=0,y=0,z=0}})
    assert(shared_instance.session==s,'generic Finishing movement callback ended warehouse recovery')
    for frame=1,120 do
        owner_context.Actor.on_update(a,1/60)
        if not shared_instance.session then break end
        assert(_G.__demohall_character_state.fullBodyActionActive)
    end
    assert(e.ready and e.released and e.cancelled and not shared_instance.session)
end)
test('EntryWait stop returns actual endpoint and owner-held settled pose',function()
    local a,t,p=make(false)
    local m=setmetatable(a.mover,{__index=controller.LeonMove})
    m.get_object=function()return a.object end;m.get_transform=function()return a.object:get_transform()end
    m.cct=a.motor;m.anim=a.animation;m.characterName='SurvivalCharacter';m.life=0;m.clock=0;m.phase=0
    m.base='Walk';m.baseA='Base_Idle';m.baseB='Base_Idle';m.blend=0;m.timeA=0;m.timeB=0;m.fade=1;m.nativeFade=1;m.fadeSeconds=.25;m.loop=true
    m.update_acting=function()end;m.actualVelocity={x=0,y=0,z=.3}
    a.motor.set_motion_intent=function()end
    a.animation.save_pose_snapshot=function()return false end;a.animation.set_trigger=function()end;a.animation.set_root_motion_enabled=function()end;a.animation.set_bool=function()end
    p.actions={};p.nativeLayers={shotActive=false,shotReturning=false}
    local state=require('leon_survival_state');state.pistol=p;state.weaponBusy=false;state.quickTurnActive=false
    _G.__demohall_character_state.fullBodyActionActive=false
    local owner={};local stopped,facts=0,nil
    assert(m:request_warehouse_entry_stop(owner,{on_stopped=function(_,value)stopped=stopped+1;facts=value end}))
    local original=a.object:get_transform():get_position().z
    m:drive_warehouse_entry_stop(1/60)
    -- Simulated physical braking endpoint changes outside the script. The
    -- bridge must report it, never walk back to its request-time position.
    a.object:get_transform():get_position().z=original+.11;m.actualVelocity={x=0,y=0,z=0}
    for frame=1,180 do m:drive_warehouse_entry_stop(1/60);if facts then break end end
    assert(facts and facts.noFixedStand and math.abs(facts.position.z-original-.11)<1e-6)
    assert(facts.blendComplete and m.base=='Idle'and state.warehouseEntryStop==owner)
    for frame=1,600 do m:drive_warehouse_entry_stop(1/60)end
    assert(stopped==1 and m.warehouseEntryStop and not m:release_warehouse_entry_stop({}))
    assert(m:release_warehouse_entry_stop(owner)and not state.warehouseEntryStop)
end)
CONTRACT_TOTAL=passed
print('CONTRACT_PASS '..passed..' CPU_MOCK_ONLY_NATIVE_OPEN')
