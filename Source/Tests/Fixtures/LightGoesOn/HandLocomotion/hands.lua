-- 只包装独立副本的输入和采样。渲染器使用第二台相机，不改角色使用的相机。
local sequence={
    {'idle',44,{},'L'}, {'jog',56,{W=true},'L'}, {'stop',42,{},'L'},
    {'equip',96,{H=true},'wide'}, {'ready',35,{},'R'},
    {'run',65,{W=true},'L'}, {'brake',48,{},'L'},
    {'aim',60,{aim=true},'R'}, {'fire',34,{aim=true,fire=true},'R'},
    {'recover',30,{aim=true},'R'}, {'reload',112,{R=true},'reload'},
    {'raise',52,{aim=true},'L'}, {'second',30,{aim=true,fire=true},'L'},
    {'lower',45,{},'R'}, {'holster',85,{H=true},'wide'}, {'rest',35,{},'R'}
}
local update=M.LeonMove.on_update
local onMove=M.LeonMove.on_movement_updated
local i,n,tick,keysNow=1,0,0,{}
local actor,event,view,stage
local v={capture=false,done=false}
_G.__sliceVerify=v
local function no()return false end
local proxy=setmetatable({
    is_key_down=function(key)return key=='W' and keysNow.W==true end,
    is_key_pressed=function(key)return n==1 and keysNow[key]==true end,
    is_key_released=no, is_mouse_button_released=no,
    is_mouse_button_down=function(key)return key=='RIGHT' and keysNow.aim==true end,
    is_mouse_button_pressed=function(key)return key=='LEFT' and keysNow.fire==true and n==1 end,
    get_mouse_delta=function()return 0,0 end
},{__index=vans.input})
function M.LeonMove:on_movement_updated(e) event=e;return onMove(self,e) end
function M.LeonMove:on_update(dt)
    _G.__sliceVerify=v
    tick=tick+1;actor=self;event=nil;vans.input=proxy
    local opening=require('street_opening')
    if tick>=46 and not runtime.is_game_started() and not vans.ui.is_available() then
        opening.phase='Gameplay';runtime.begin_game()
    end
    if opening.phase=='Menu' and opening.age>.12 then vans.ui.dispatch('ui.start_game',{source='fixture_action'}) end
    if stage or runtime.can_control_character() then
        if n>=sequence[i][2] then n=0;i=i+1 end
        local c=sequence[i]
        if c then
            stage=c[1];keysNow=c[3];view=c[4];n=n+1
            if keysNow.fire and n==1 then math.randomseed(4747+i) end
            v.capture=stage~='holster' and stage~='equip' and stage~='rest'
                and stage~='lower' or n%4==0
        else v.done=true;v.capture=false;keysNow={} end
    end
    assert(stage or tick<120,'failed to start character')
    return update(self,dt)
end
local function vec(p)
    if not p then return 'nan,nan,nan' end
    return ('%.7f,%.7f,%.7f'):format(p.x,p.y,p.z)
end
local function bone(name)return actor.anim:get_bone_world_position(name) end
local function bit(x)return x and 1 or 0 end
function v.capture_view()
    if not actor or not view then return nil end
    local left=view=='L'
    local p=bone(left and 'hand_l' or 'hand_r')
    if not p then return nil end
    local close=stage=='idle' or stage=='jog' or stage=='stop' or stage=='rest'
    local spread=view=='wide' or view=='reload'
    local distance=spread and 1.16 or close and .39 or stage=='run' and .49 or .64
    local x,y,z=-distance*.44,distance*.17,(left and 1 or -1)*distance
    if stage=='run' then x=-.36;y=.06 end
    if view=='reload' then z=-.95;x=-.60;y=.15 end
    local h=close and -.048 or stage=='run' and -.034 or -.003
    local lead=close and .01 or spread and .025 or .065
    return {p.x+x-lead,p.y+y+h,p.z+z,-math.deg(math.atan(y,math.sqrt(x*x+z*z))),math.deg(math.atan(-z,-x)),42}
end
local bones={'spine_03','pelvis','ik_hand_gun','ball_l','ball_r'}
for _,s in ipairs({'l','r'}) do
    for _,b in ipairs({'clavicle','upperarm','lowerarm','hand','ik_hand','weapon'}) do bones[#bones+1]=b..'_'..s end
    for _,b in ipairs({'thumb','index','middle','ring','pinky'}) do
        if b~='thumb' then bones[#bones+1]=b..'_metacarpal_'..s end
        for j=1,3 do bones[#bones+1]=b..'_0'..j..'_'..s end
    end
end
function v.observe_post_frame()
    if not stage or v.done then return true end
    local gun=assert(state.pistol)
    local wt=gun.weaponObject:get_transform()
    local cap=actor.cct:get_capsule_state()
    local layer=gun.nativeLayers
    local values={tick,stage,n,actor.base,gun.phase,state.weaponKey,gun.weaponClock,gun.shotEpoch or 0,
        bit(state.weaponBusy),bit(state.holding),layer.carryChoice,layer.shotVariant,
        layer.leftGrip or -1,layer.rightGrip or -1,bit(actor.cct:is_grounded()),cap.center.y-cap.half_height,
        vec((event or {}).velocity),vec(wt:get_position()),vec(wt:get_rotation())}
    vans.log('TRACE,'..table.concat(values,',')..',END')
    for _,name in ipairs(bones) do
        local pose=actor.anim:get_bone_component_transform(name)
        if pose then
            local q=pose.rotation
            vans.log('HAND,'..table.concat({tick,name,vec(bone(name)),q.x,q.y,q.z,q.w},',')..',END')
        end
    end
    return true
end
return M
