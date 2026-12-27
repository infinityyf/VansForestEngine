-- 测试台和墙仅在独立副本存在。变频后的首帧属于复位等待，不计入采样。
local cases={}
local function series(hz)
    local function reset(s,check,wall)
        check.hz=hz
        s.yaw=-99
        s.cct:set_position({x=38.64,y=wall and 12.9215 or .9215,z=wall and 42 or 12.06})
        s.cct:initialize_contact_state(true)
        s.cct:seed_motion_velocity({x=0,y=0,z=0})
    end
    local function add(label,duration,keys,setup)
        cases[#cases+1]={label..hz,duration,keys or {},setup}
    end
    local w={W=true}
    add('reset',.7,nil,reset)
    add('jog',1.65,w)
    add('jogstop',1.4)
    add('reset2_',.45,nil,reset)
    add('dash',1.4,{W=true,LEFT_SHIFT=true})
    add('dashstop',1.65)
    add('reset3_',.45,nil,reset)
    add('fwd',1.55,w)
    add('reverse',1.15,{S=true})
    add('revstop',1.35)
    add('reset4_',.45,nil,function(s,c)reset(s,c,true)end)
    add('wall',1.65,w)
    add('wallstop',1.3)
    add('reset5_',.45,nil,reset)
    add('tap',.13,w)
    add('tapstop',.7)
end
series(60)
series(120)
return cases
