-- Independent lens for shoe close-ups. Movement and aim keep the normal player camera.
-- LeonMove and LeonPistol share the cached require() result.
times={table.unpack(times)}
if not captureFrames then
    local press=proxy.is_key_pressed
    proxy.is_key_pressed=function(key)
        return key=='LEFT_CONTROL' and k[key] and stageTime==dt or press(key)
    end
    local function reset(s)
        s.yaw=-99
        s.cct:set_position({x=38.64,y=.9215,z=12.06})
        s.cct:initialize_contact_state(true)
        s.cct:seed_motion_velocity({x=0,y=0,z=0})
    end
    times[#times+1]={'resetLow',.55,{},reset}
    times[#times+1]={'crouch',.75,{LEFT_CONTROL=true}}
    times[#times+1]={'lowWalk',2.25,{W=true}}
    times[#times+1]={'lowStop',1.1,{}}
    times[#times+1]={'rise',.95,{LEFT_CONTROL=true}}
else
    for j=#times,17,-1 do times[j]=nil end
    function check.capture_view()
        if not actor then return nil end
        local p=actor:get_transform():get_position()
        local x,z=1.55,0.59
        if caseId>=5 and caseId<8 then x,z=.27,1.6 end
        if caseId>=8 and caseId<14 then x,z=1.32,-1.02 end
        local h=.33
        return {p.x+x,p.y+h+.30,p.z+z,-math.deg(math.atan(h,math.sqrt(x*x+z*z))),math.deg(math.atan(-z,-x)),36}
    end
end
local observe=check.observe_post_frame
function check.observe_post_frame()
    observe()
    if not actor or label=='boot' then return true end
    if captureFrames then
        check.capture=(label=='jog' or label=='jogstop' or label=='alt' or label=='altup'
            or label=='shift' or label=='holdshift' or label=='fwd' or label=='right' or label=='rightstop')
    end
    local a=actor.anim
    local row={frame,vec(a:world_vector_to_component({x=0,y=1,z=0})),vec(a:world_vector_to_component({x=1,y=0,z=0}))}
    for _,side in ipairs({'l','r'})do
        local name='foot_'..side
        local q=a:get_bone_component_transform(name).rotation
        row[#row+1]=table.concat({q.x,q.y,q.z,q.w},',')
        row[#row+1]=vec(a:get_bone_component_position(name))
        row[#row+1]=vec(a:get_bone_world_position('calf_'..side))
        row[#row+1]=vec(a:get_bone_world_position('thigh_'..side))
    end
    vans.log('SOLE,'..table.concat(row,',')..',END')
    local pose={frame}
    for _,side in ipairs({'l','r'})do
        for _,base in ipairs({'foot','ball','ankle_fwd','ankle_bck','calf_twist_01','calf_twist_02'})do
            local bone=base..'_'..side
            local q=a:get_bone_component_transform(bone).rotation
            pose[#pose+1]=vec(a:get_bone_world_position(bone))
            pose[#pose+1]=table.concat({q.x,q.y,q.z,q.w},',')
        end
    end
    vans.log('SHOE,'..table.concat(pose,',')..',END')
    return true
end
return M
