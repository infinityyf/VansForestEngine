-- Native visual contract. All mutations use the published Script/Transform path.
local M={Driver={}}
local S=require('slice_state')
local lighting=require('slice_lighting')
local sequence={'settle','baseline','off','on','moved','radius','red','restored','occluder','occluder_restore','behind_camera','behind_off','blackout','relight','wall_spot_baseline','wall_spot_occluder','wall_spot_restore','afternoon','dusk','concept_window','concept_sink','concept_g2','concept_warehouse','concept_enemy_crouched','concept_enemy_standing','done'}
local function position(o,p)o:get_transform():set_position(p)end
function M.Driver:stage(name)
 self.name=name;self.clock=0;_G.__sliceLighting.stage=name
 _G.__sliceLighting.captureReady=false
 local c=self.light:get_point_light_comp()or self.light:get_spot_light_comp()
 if name=='off'or name=='behind_off'then c:set_intensity(0)
 elseif name=='on'then c:set_intensity(self.baseIntensity)
 elseif name=='moved'then position(self.light,{x=36.6,y=2.35,z=-11.6})
 elseif name=='radius'then c:set_radius(1.2)
 elseif name=='red'then c:set_radius(7);c:set_color({x=1,y=.04,z=.02})
 elseif name=='restored'then position(self.light,self.basePosition);self.light:get_transform():set_rotation(self.baseRotation);c:set_color({x=.78,y=.87,z=1})
 elseif name=='occluder'then position(self.occluder,{x=38.8,y=2.7,z=-10.8})
 elseif name=='occluder_restore'then position(self.occluder,{x=38.15,y=-10,z=-10.8})
 elseif name=='behind_camera'then
  position(self.light,{x=35,y=2.1,z=-11.5});c:set_intensity(12)
  if self.light:get_spot_light_comp()then
   local dx,dy,dz=4.65,-.3,.7;local length=math.sqrt(dx*dx+dy*dy+dz*dz)
   self.light:get_transform():set_rotation({x=math.deg(math.asin(dy/length)),y=math.deg(math.atan(-dx,-dz)),z=0})
  end
 elseif name=='blackout'then position(self.light,self.basePosition);self.light:get_transform():set_rotation(self.baseRotation);S.phase='blackout';S.clock=0;lighting.apply(S,true)
 elseif name=='relight'then S.phase='dormant';S.clock=0;lighting.apply(S,true)
 elseif name=='wall_spot_baseline'or name=='wall_spot_restore'then position(self.occluder,{x=38.15,y=-10,z=-10.8})
 elseif name=='wall_spot_occluder'then position(self.occluder,{x=31.85,y=1.65,z=-12.2})
 elseif name=='afternoon'then S.timeOfDay='afternoon';lighting.apply(S,true)
 elseif name=='dusk'then S.timeOfDay='dusk';lighting.apply(S,true)
 elseif name=='concept_window'then self.player:get_cct_comp():set_position({x=3,y=.94,z=1.2})
 elseif name=='concept_warehouse'then self.player:get_cct_comp():set_position({x=28.4,y=.94,z=-11.45})
 elseif name=='concept_enemy_standing'then vans.find_object('U01_FiberHost_TownJacket'):get_anim_comp():play_slot('town-activity','Idle',true,1,10,0,.25,.25)
 end
 vans.log('[SliceLighting] stage='..name..' intensity='..c:get_intensity()..' radius='..c:get_radius())
end
function M.Driver:on_start()
 self.light=assert(vans.find_object('U01_G2_WorkLight'));self.housing=assert(vans.find_object('U01_G2_WorkLight_Housing'))
 self.occluder=assert(vans.find_object('LightingTestOccluder'))
 self.player=assert(vans.find_object('SurvivalCharacter'));self.input=vans.input
 self.basePosition=self.light:get_transform():get_position()
 self.baseRotation=self.light:get_transform():get_rotation()
 local driver=self
 vans.input=setmetatable({
  is_key_down=function()return false end,
  is_key_pressed=function(key)
   if driver.name=='concept_window'then return key=='H'and driver.last<.3 and driver.clock>=.3 or key=='L'and driver.last<1.5 and driver.clock>=1.5 end
   return false
  end,
  is_key_released=function()return false end,get_mouse_delta=function()return 0,0 end,
  is_mouse_button_down=function(button)return button=='RIGHT'and (driver.name=='concept_window'or driver.name=='concept_warehouse')end,
  is_mouse_button_pressed=function()return false end,is_mouse_button_released=function()return false end,
 },{__index=self.input})
 self.follow=require('camera_follow');self.previous=self.follow.update
 self.follow.update=function()
  -- The behind-camera source is outside the frustum but must still illuminate G2.
  local p,t={x=36.8,y=1.65,z=-11.5},{x=39.65,y=1.65,z=-10.8}
  if self.name=='blackout'or self.name=='relight'then p={x=25.95,y=1.6,z=-10.45};t={x=33,y=1.6,z=-11.5}end
  if self.name:find('wall_spot_',1,true)==1 then p={x=30.2,y=2.5,z=-9.6};t={x=32,y=.2,z=-11.4}end
  if self.name=='afternoon'or self.name=='dusk'then p={x=13.85,y=1.66,z=-1.85};t={x=12.02,y=1.34,z=-4.21}end
  if self.name=='concept_window'then p={x=3.6,y=1.45,z=1.35};t={x=3.01,y=.86,z=-1.826}end
  if self.name=='concept_sink'then p={x=28.4,y=1.65,z=-11.45};t={x=30.25,y=1.1,z=-13.0}end
  if self.name=='concept_g2'then p={x=37.8,y=2,z=-12};t={x=39.65,y=1.9,z=-10.8}end
  if self.name=='concept_warehouse'then p={x=26.3,y=1.5,z=-10.9};t={x=39,y=1.35,z=-10.8}end
  if self.name=='concept_enemy_crouched'or self.name=='concept_enemy_standing'then p={x=35.5,y=1.15,z=-11.5};t={x=37.4,y=.9,z=-9.25}end
  local x,y,z=t.x-p.x,t.y-p.y,t.z-p.z
  -- Camera overrides must also publish the real control heading. Otherwise the
  -- Leon adapter keeps the original +X heading while a survey looks at the window.
  require('leon_camera_control').controlYaw=math.deg(math.atan(x,z))
  return p,{x=math.deg(math.atan(y,math.sqrt(x*x+z*z))),y=math.deg(math.atan(z,x)),z=0}
 end
 _G.__sliceLighting={stage='starting',done=false};self.index=1;S.timeOfDay='dusk';lighting.apply(S,true);self.baseIntensity=(self.light:get_point_light_comp()or self.light:get_spot_light_comp()):get_intensity();self:stage(sequence[1])
end
function M.Driver:on_update(dt)
 self.last=self.clock;self.clock=self.clock+math.min(dt,.1)
 local duration=(self.name=='concept_window'or self.name=='concept_warehouse')and 5 or 1.8
 _G.__sliceLighting.captureReady=self.clock>=duration-.25
 if self.name=='concept_window'and self.last<4 and self.clock>=4 then
  local torch=vans.find_object('Survival_Pistol_Flashlight'):get_transform();local p=torch:get_position();local q=torch:transform_point({x=0,y=0,z=-1})
  local ax,ay,az=q.x-p.x,q.y-p.y,q.z-p.z;local bx,by,bz=3.01-p.x,.8-p.y,-1.826-p.z
  local dot=(ax*bx+ay*by+az*bz)/math.sqrt((ax*ax+ay*ay+az*az)*(bx*bx+by*by+bz*bz))
  vans.log('[ConceptFrame] windowFlashlightToCoatDot='..dot..' controlYaw='..tostring(require('leon_camera_control').controlYaw))
 end
 if self.clock>duration then self.index=self.index+1;self:stage(sequence[self.index]);if self.name=='done'then _G.__sliceLighting.done=true end end
end
function M.Driver:on_destroy()self.follow.update=self.previous;vans.input=self.input;lighting.reset()end
return M
