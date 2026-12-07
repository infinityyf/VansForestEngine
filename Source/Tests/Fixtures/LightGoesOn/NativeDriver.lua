-- 验证专用：合成按键走现有 Leon/Combat 链；传送只用于隔离检查点，不冒充连续通关。
local M={Driver={}}
local S=require('slice_state')
local SURVEY={
    survey_overview={{x=19.5,y=28.5,z=24.5},{x=19,y=0,z=-6},'survey_workshop'},
    survey_workshop={{x=13.85,y=1.66,z=-1.85},{x=12.02,y=1.34,z=-4.21},'survey_window'},
    survey_window={{x=6.5,y=1.66,z=2.28},{x=4.23,y=1.19,z=.38},'survey_warehouse'},
    survey_warehouse={{x=24.95,y=1.54,z=-10.22},{x=35,y=1.4,z=-10.7},'survey_switch'},
    survey_switch={{x=28.8,y=1.7,z=-11.7},{x=30.25,y=1.65,z=-13.2},'survey_sink'},
    survey_sink={{x=28.9,y=1.35,z=-11.8},{x=30.25,y=.75,z=-13.0},'survey_g2'},
    survey_g2={{x=37.8,y=2.0,z=-12.0},{x=39.65,y=1.9,z=-10.8},'survey_jacket'},
}
local function pulse(t,last,at)return last<at and t>=at end
local function valid(o)return o and o:is_valid()end
function M.Driver:stage(name)
    self.name=name;self.clock=0;self.last=-1
    _G.__sliceVerify.stage=name
    vans.log('[SliceVerify] stage='..name..' gamePhase='..S.phase)
end
function M.Driver:teleport(p)
    local c=self.player:get_cct_comp();c:set_motion_intent({x=0,y=0,z=0},0,0,nil,false,5.5,16)
    c:set_position({x=p.x,y=p.y+.9,z=p.z})
end
function M.Driver:on_start()
    self.player=vans.find_object('SurvivalCharacter');self.enemy=vans.find_object('U01_FiberHost_TownJacket')
    self.root=vans.find_object('G2_RootBundle_HitTarget');self.nativeInput=vans.input
    local weapon=vans.find_object('Survival_Pistol9mm')
    assert(weapon:get_render_comp():is_enabled()and weapon:get_anim_comp():is_enabled(),'Migrated pistol display/animation must be active without the old character selector')
    self.follow=require('camera_follow');self.originalCamera=self.follow.update
    _G.__sliceVerify={stage='warmup',done=false,phases={},walkDistance=0,bodyShots=0,rootShots=0}
    self:stage('survey_overview');self.time=0
    local driver=self
    vans.input=setmetatable({
        is_key_down=function(key)return driver.name=='walk'and key=='W'end,
        is_key_pressed=function(key)
            local t,last,name=driver.clock,driver.last,driver.name
            if key=='H'then return (name=='walk'or name=='survey_jacket')and pulse(t,last,.3)or name=='survey_return'and pulse(t,last,.1)end
            if key=='L'then return (name=='walk'or name=='survey_jacket')and pulse(t,last,2)end
            if key=='F'then
                return name=='escape'and (pulse(t,last,.3)or pulse(t,last,.65)or pulse(t,last,1))
                    or name=='switch'and pulse(t,last,.25)or name=='stop'and pulse(t,last,.25)
            end
            return key=='X'and name=='reset'and pulse(t,last,.25)
        end,
        is_key_released=function()return false end,get_mouse_delta=function()return 0,0 end,
        is_mouse_button_down=function(key)return key=='RIGHT'and (driver.name=='bodyshot'or driver.name=='rootshot'or driver.name=='survey_jacket')end,
        is_mouse_button_pressed=function(key)
            return key=='LEFT'and (driver.name=='bodyshot'or driver.name=='rootshot')and
                (pulse(driver.clock,driver.last,1.4)or pulse(driver.clock,driver.last,2.2)or pulse(driver.clock,driver.last,3))
        end,
        is_mouse_button_released=function()return false end,
    },{__index=self.nativeInput})
    self.follow.update=function(state,sample,dt,query)
        local name=driver.name
        if name=='survey_jacket'then
            local camera,target={x=4.7,y=1.6,z=1.0},{x=3.2,y=1.0,z=-1.9}
            local x,y,z=target.x-camera.x,target.y-camera.y,target.z-camera.z
            return camera,{x=math.deg(math.atan(y,math.sqrt(x*x+z*z))),y=math.deg(math.atan(z,x)),z=0}
        end
        if SURVEY[name]then
            local camera,target=SURVEY[name][1],SURVEY[name][2];local x,y,z=target.x-camera.x,target.y-camera.y,target.z-camera.z
            return camera,{x=math.deg(math.atan(y,math.sqrt(x*x+z*z))),y=math.deg(math.atan(z,x)),z=0}
        end
        if name=='warmup'or name=='walk'then sample.yaw=270;sample.pitch=5;return driver.originalCamera(state,sample,dt,query)end
        local p=driver.player:get_transform():get_position();local target
        if name=='rootshot'then target={x=38.5,y=.28,z=-10.25}
        elseif name=='bodyshot'then local e=driver.enemy:get_transform():get_position();target={x=e.x,y=e.y+1,z=e.z}
        else target={x=36.7,y=.9,z=-9.6}end
        local dx,dz=target.x-p.x,target.z-p.z;local length=math.max(.01,math.sqrt(dx*dx+dz*dz));dx,dz=dx/length,dz/length
        local camera=(name=='bodyshot'or name=='rootshot')and {x=p.x-dx*.9+dz*.5,y=p.y+1.55,z=p.z-dz*.9-dx*.5}or{x=34.5,y=2.1,z=-12.8}
        if name=='escape'and S.arm then
            target=S.arm;local ax,az=target.x-p.x,target.z-p.z;local al=math.max(.01,math.sqrt(ax*ax+az*az))
            camera={x=target.x+ax/al*1.2,y=target.y+.45,z=target.z+az/al*1.2}
        end
        if name=='switch'or name=='invert'or name=='residue'or name=='stop'or name=='stopped'then camera={x=29,y=2.2,z=-11.4};target={x=35.5,y=.8,z=-10.2}end
        local x,y,z=target.x-camera.x,target.y-camera.y,target.z-camera.z
        return camera,{x=math.deg(math.atan(y,math.sqrt(x*x+z*z))),y=math.deg(math.atan(z,x)),z=0}
    end
    self.sub=vans.action.subscribe_action_event(self.player:get_guid(),'Combat.Shot',function(_,event)
        local impact=event.payload and event.payload.surfaceImpact
        if impact then
            local p=impact.position or{};vans.log('[SliceVerify] actualShot component='..tostring(impact.componentGuid)..' pos='..table.concat(p,','))
            if self.name=='bodyshot'then _G.__sliceVerify.bodyShots=_G.__sliceVerify.bodyShots+1 end
            if self.name=='rootshot'then _G.__sliceVerify.rootShots=_G.__sliceVerify.rootShots+1 end
        end
    end)
end
function M.Driver:on_update(dt)
    self.last=self.clock;self.clock=self.clock+math.min(math.max(dt,0),.1);self.time=self.time+dt
    local result=_G.__sliceVerify;result.phases[S.phase]=true;result.time=self.time
    local t=self.clock
    if SURVEY[self.name]and t>1.6 then
        local next=SURVEY[self.name][3];if next=='survey_jacket'then self:teleport({x=4.0,y=.04,z=1.1})end
        self:stage(next)
    elseif self.name=='survey_jacket'and t>5 then self:stage('survey_return')
    elseif self.name=='survey_return'and t>2 then self:teleport({x=24.1,y=.04,z=-10.45});self:stage('warmup')
    elseif self.name=='warmup'and t>=1 then self.start=self.player:get_transform():get_position();self:stage('walk')
    elseif self.name=='walk'and t>=3 then
        local p=self.player:get_transform():get_position();result.walkDistance=math.sqrt((p.x-self.start.x)^2+(p.z-self.start.z)^2)
        vans.log('[SliceVerify] actualWalkMeters='..result.walkDistance)
        self:teleport({x=37.3,y=.04,z=-11.2});self:stage('encounter')
    elseif self.name=='encounter'and S.phase=='wrap'then self:stage('inspect_wrap')
    elseif self.name=='inspect_wrap'and t>.5 then
        for i=0,24 do local b=vans.find_object('MainFiber'):get_anim_comp():get_bone_world_position(string.format('DEF_Fiber_%02d',i));if b then vans.log(string.format('[SliceWrapBone] %d %.5f %.5f %.5f',i,b.x,b.y,b.z))end end
        for i=3,9 do local b=vans.find_object('SleevePath_'..i):get_transform():get_position();vans.log(string.format('[SliceWrapTarget] %d %.5f %.5f %.5f',i,b.x,b.y,b.z))end
        self:stage('escape')
    elseif self.name=='encounter'and t>12 then error('Encounter did not reach live wrap')
    elseif self.name=='escape'and S.phase=='escape'then self:teleport({x=35.3,y=.04,z=-11.8});self:stage('bodyshot')
    elseif self.name=='bodyshot'and S.phase=='body_recoil'then self:teleport({x=37.8,y=.04,z=-12});self:stage('rootshot')
    elseif self.name=='bodyshot'and t>6 then error('Existing pistol did not cause a body recoil')
    elseif self.name=='rootshot'and S.phase=='root_sever'then self:teleport({x=30.25,y=.04,z=-12.25});self:stage('switch')
    elseif self.name=='rootshot'and t>6 then error('Existing pistol did not sever the G2 root')
    elseif self.name=='switch'and S.phase=='invert'then self:stage('invert')
    elseif self.name=='switch'and t>3 then error('Real F interaction did not invert in the sever window')
    elseif self.name=='invert'and S.phase=='residue_alive'then self:stage('residue')
    elseif self.name=='residue'and t>4 then self:stage('stop')
    elseif self.name=='stop'and S.phase=='main_stopped'then self:stage('stopped')
    elseif self.name=='stopped'and t>2 then self:stage('reset')
    elseif self.name=='reset'and t>1 and S.phase=='dormant'then result.done=true;self:stage('done')end
end
function M.Driver:on_destroy()
    vans.input=self.nativeInput
    if self.follow then self.follow.update=self.originalCamera end
    if self.sub then vans.action.unsubscribe_action_event(self.sub)end
end
return M
