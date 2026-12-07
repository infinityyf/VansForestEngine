-- 仅机位/灯光/已有动作预演。没有命中注入，不代表精修动作验收。
local D={__fields={switchOnly={type='bool',default=false},photoMode={type='bool',default=false}}}
local S=require('slice_state')
local profile=require('slice_lighting_profile')
local ids=@TIMELINES@
local shots={@SHOTS@}
local warehouse={'Dusk_U01_SensorLight_Entry','Dusk_U01_SensorLight_NW','U01_G2_WorkLight','U01_NW_Bulkhead_UpperLobe288','U01_NW_Bulkhead_WallLobe293','StorageSouth_CeilingLight','StorageNorth_CeilingLight'}
local function object(n)return assert(vans.find_object(n),n)end
function D:lights(value)
 for _,n in ipairs(warehouse)do
  local o=object(n);local c=o:get_spot_light_comp()or o:get_point_light_comp()
  c:set_intensity(profile.lights[n][2]*value)
  for _,em in ipairs(profile.emitters[n]or{})do object(em):get_render_comp():set_enabled(value>0)end
 end
 local red=object('Dusk_U01_RedSwitch_Glow'):get_point_light_comp()
 red:set_intensity(self.red and (.24+.16*math.sin(self.t*math.pi*2))or 0)
 -- 预演保持旧护盖透光件关闭，避免把整块盖子当指示灯。
 for _,n in ipairs(profile.emitters.Dusk_U01_RedSwitch_Glow)do object(n):get_render_comp():set_enabled(false)end
end
function D:on_start()
 self.t=0;self.frame=0;self.phase='warmup';self.native=vans.input
 local driver=self
 vans.input=setmetatable({is_key_down=function()return false end,is_key_pressed=function(k)return k=='F'and driver.fireRise or k=='Q'and driver.turnHero or k=='H'and driver.equip or k=='L'and driver.torch end,is_mouse_button_down=function()return false end,is_mouse_button_pressed=function()return false end,get_mouse_delta=function()return 0,0 end},{__index=self.native})
 for _,c in ipairs(shots)do local tr=object(c.name):get_transform();tr:set_position(c.p);tr:set_rotation(c.r)end
 self:lights(0)
 object('U01_FiberHost_TownJacket'):get_cct_comp():set_enabled(false)
 -- 预演初始摆姿；不是玩家入场运动的实现，也不作为停步动作验收。
 object('SurvivalCharacter'):get_cct_comp():set_motion_intent({x=0,y=0,z=0},0,0,self.switchOnly and 180 or 270,false,5.5,16,true)
 vans.log('[WarehouseSequence] fixture_started; initial blocking only, no route acceptance')
end
function D:on_update(dt)
 self.frame=self.frame+1;self.fireRise=false;self.turnHero=false
 self.equip=self.frame==30;self.torch=self.frame==170
 if self.equip or self.torch then vans.log('[WarehouseSequence] Existing equipment input '..(self.equip and 'H'or'L')..'; equipped previs variant')end
 if self.frame<300 then self:lights(self.switchOnly and 1 or 0);return end
 if self.photoMode then
  local shot
  if self.switchOnly then shot=self.frame<600 and 'H1'or self.frame<900 and 'E1'or'E2'
  else shot=self.frame<600 and 'I1'or'I2'end
  if shot~=self.photo then
   if self.photo then vans.timeline.stop(ids['Photo_'..self.photo])end
   self.photo=shot;assert(vans.timeline.play(ids['Photo_'..shot],true));vans.log('[WarehouseSequencePhoto] '..shot..' frame='..self.frame)
   if shot=='I2' then self.fireRise=true;self.turnHero=true end
  end
  self.red=shot=='H1';self.t=self.t+dt;self:lights(shot=='I1'and 0 or 1)
  if self.frame%100==0 then
   local p=object('SurvivalCharacter'):get_transform():get_position();local r=object('SurvivalCharacter'):get_transform():get_rotation()
   local c,ok=object('MainCamera'):get_camera_comp():get_resolved_view_position()
   vans.log(string.format('[WarehouseSequencePhotoPose] %s frame=%d actor=%.4f,%.4f,%.4f yaw=%.3f camera=%.4f,%.4f,%.4f resolved=%s',shot,self.frame,p.x,p.y,p.z,r.y,c.x,c.y,c.z,tostring(ok)))
  end
  return
 end
 self.t=self.t+dt
 if self.phase=='warmup'then
  if self.switchOnly then assert(vans.timeline.play(ids.Hint,true));self.phase='hint';self.red=true
  else assert(vans.timeline.play(ids.Entry,true));self.phase='entry'end
  self.t=0;vans.log('[WarehouseSequence] '..self.phase..' PLAY')
 end
 local light=1
 if self.phase=='entry'then
  local state,tick=vans.timeline.state(ids.Entry);local t=tick/60000
  if t>=1.35 and not self.turned then self.turned=true;self.turnHero=true;vans.log('[WarehouseSequence] Existing Q turn input; previs pose bridge only')end
  light=t<2.25 and 0 or t<2.38 and .18 or t<2.59 and 0 or t<2.82 and .52 or t<3.02 and .06 or 1
  if t>=3.1 and not self.rose then self.rose=true;self.fireRise=true;vans.log('[WarehouseSequence] Rise input F; stable lights')end
  if state~='Playing'and t>=7.7 then self.phase='game';self.t=0;vans.log('[WarehouseSequence] Entry STOP; gameplay view restored')end
 elseif self.phase=='game'and self.t>1.2 then
  assert(vans.timeline.play(ids.Hint,true));self.phase='hint';self.t=0;self.red=true;vans.log('[WarehouseSequence] H1 PLAY')
 elseif self.phase=='hint'and self.t>2.5 then
  assert(vans.timeline.play(ids.Ending,true));self.phase='ending';self.t=0;vans.log('[WarehouseSequence] E1 E2 PLAY; static contact framing only')
 elseif self.phase=='ending'and self.t>4.4 then self.phase='done';vans.log('[WarehouseSequence] DONE')end
 self:lights(light)
 if self.frame%4==0 then
  local camera=object('MainCamera'):get_camera_comp();local p,ok=camera:get_resolved_view_position();local f=camera:get_resolved_view_forward()
  vans.log(string.format('[WarehouseSequenceFrame] frame=%d dt=%.6f phase=%s clock=%.4f camera=%s,%s,%s resolved=%s forward=%s,%s,%s light=%.3f enemy=%s',self.frame,dt,self.phase,self.t,p.x,p.y,p.z,tostring(ok),f.x,f.y,f.z,light,S.phase))
 end
end
function D:on_disable()
 vans.input=self.native
 for _,id in pairs(ids)do vans.timeline.stop(id)end
 vans.log('[WarehouseSequence] fixture disabled normally')
end
return {Driver=D}
