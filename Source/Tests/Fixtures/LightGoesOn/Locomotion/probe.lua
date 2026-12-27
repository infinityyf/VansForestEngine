local update,moved=M.LeonMove.on_update,M.LeonMove.on_movement_updated
local k,frame,time={},0,0
local actor,evt,dt,pre,gpre
local check={stage='boot',done=false,metricsOnly=not captureFrames}
_G.__sliceVerify=check
local times = require('probe_cases')
local function vec(p) if not p then return 'nan,nan,nan' end return ('%.7f,%.7f,%.7f'):format(p.x,p.y,p.z) end
local function yes(x) return x and 1 or 0 end
local label,stageTime='boot',0
local caseId=1
local orig=vans.input
local function no()return false end
local proxy=setmetatable({is_key_down=function(key)return k[key]==true end,is_key_pressed=no,is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,get_mouse_delta=function()return 0,0 end},{__index=orig})
proxy.is_key_pressed=function(key)return key=='SPACE' and k.SPACE and stageTime==dt end
function M.LeonMove:on_movement_updated(e) evt=e;return moved(self,e) end
function M.LeonMove:on_update(d)
 _G.__sliceVerify=check;actor=self;frame=frame+1;dt=d;evt=nil;vans.input=proxy
 local O=require('street_opening')
 if frame>=46 and not runtime.is_game_started() and not vans.ui.is_available() then O.phase='Gameplay';runtime.begin_game() end
 if O.phase=='Menu' and O.age>.12 then vans.ui.dispatch('ui.start_game',{source='fixture_action'}) end
 if runtime.can_control_character() then
  local c=times[caseId]
  if stageTime>=c[2] then stageTime=0;caseId=caseId+1;c=times[caseId] end
  if c then
   if stageTime==0 and c[4] then c[4](self,check) end
   k=c[3];label=c[1];stageTime=stageTime+d;time=time+d
  else label="finished";check.done=true end
 end
 assert(frame<=120 or label~='boot','Gameplay never started')
 pre=self.cct:get_capsule_state().center; gpre=self.cct:is_grounded()
 check.stage=label
 check.capture=captureFrames and label~='boot' and not check.done and caseId<=22
 return update(self,d)
end
function check.observe_post_frame()
 check.readRow()
 return true
end
function check.readRow()
 if not actor then return true end
 local s=actor
 if label=='boot' and frame%20~=0 then return true end
 local cap=s.cct:get_capsule_state();local c=cap.center
 local cam=s.camera:get_camera_control_snapshot()
 local v=cam and cam.resolved or {}
 local e=evt or {}
 local function bone(name)return vec(s.anim:get_bone_world_position(name))end
 local h=vans.physics_query.raycast({origin={x=c.x,y=c.y+.12,z=c.z},direction={x=0,y=-1,z=0},distance=4,collision_layer='Player',include_static=true,include_dynamic=true,include_controllers=false,include_triggers=false})
 local row={frame,time,dt,label,stageTime,require('street_opening').phase or 'none',s.base,s.baseA,s.baseB,s.blend,s.timeA,s.phase,s.nativeFade,curve(s.nativeFade,s.fadeCurve),s.fadeSeconds,yes(s.oldLive and s.fade<1),yes(s.inertialTail),s.yaw,state.speed or 0,yes(state.moving),yes(s.airActive),s.landClock or -1,yes(e.animation_root_motion),yes(gpre),yes(s.cct:is_grounded()),e.simulation_steps or -1,vec(pre),vec(c),cap.half_height,c.y-cap.half_height,vec(s:get_transform():get_position()),vec(e.velocity),vec(e.motion_velocity),bone('root'),bone('pelvis'),bone('foot_l'),bone('foot_r'),bone('ball_l'),bone('ball_r'),bone('head'),vec(v.position),vec(v.forward),v.fov or 0,cam and cam.frame or -1,h and c.y+.12-h.distance or -99,h and h.object_name or 'none',s.anim:get_active_graph_set()}
 vans.log('LGOLOG,'..table.concat(row,',')..',FIN')
 return true
end
return M

