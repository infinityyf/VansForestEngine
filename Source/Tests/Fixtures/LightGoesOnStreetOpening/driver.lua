local O=require('street_opening')
local S=require('slice_state')
local R=require('demohall_runtime')
local D={__fields={mode={type='string',default='survey'}}}
function D:on_start()
 self.t=0;self.next=0;self.native=vans.input
 self.cam=vans.find_object('MainCamera'):get_camera_comp()
 self.player=vans.find_object('SurvivalCharacter')
 local d=self
 vans.input=setmetatable({is_key_pressed=function(k)return d.key==k end,is_key_down=function(k)return d.down==k end,
 is_mouse_button_down=function(k)return k=='RIGHT' and d.look==true end,get_mouse_delta=function()return d.dx or 0,0 end},{__index=self.native})
 if self.mode=='west' then
  local compose=O.compose
  O.compose=function(...)
   local a,b=compose(...)
   if O.phase=='BootBlack' or O.phase=='Reveal' or O.phase=='Menu' then
    if O.phase=='BootBlack' then O.frames=12 end
    if O.phase=='Menu' and O.age>2 and O.age<4 then return {x=-5.7,y=2.85,z=1.48},{x=-13,y=13,z=0} end
    if O.phase=='Menu' and O.age>=4 and O.age<6 then return {x=-3.65,y=1.55,z=.32},{x=-5,y=24,z=0} end
    return {x=-4.45,y=2.12,z=.52},{x=-9,y=21,z=0}
   end
   if O.phase=='Approach' then
    local t=math.min(1,O.age/2.85);t=t*t*t*(10+t*(-15+6*t))
    a.x=a.x-14.1*(1-t)
   end
   return a,b
  end
 end
 if self.mode=='angles' then
  local compose=O.compose
  O.compose=function(...)
   local a,b=compose(...)
   if O.phase=='Menu' and O.age>2 and O.age<4 then return {x=8.4,y=2.85,z=1.48},{x=-13,y=13,z=0} end
   if O.phase=='Menu' and O.age>=4 and O.age<6 then return {x=10.45,y=1.55,z=.32},{x=-5,y=24,z=0} end
   return a,b
  end
 end
 vans.log('[StreetReview] start '..self.mode)
end
function D:on_update(dt)
 self.t=self.t+dt;self.key=nil
 local s=self.cam:get_camera_control_snapshot()
 local c=self.player:get_cct_comp();local p=c:get_capsule_state().center
 local w=S.warehouseRuntime
 if self.t>=self.next and s and s.completed then
  self.next=self.t+.25;local v=s.resolved;local a=v.position
  vans.log(string.format('[StreetReview] %.3f %s ready=%s grounded=%s cct=%.3f,%.3f,%.3f view=%.3f,%.3f,%.3f forward=%.3f,%.3f,%.3f fov=%.4f warehouse=%s combat=%s enemy=%s',self.t,tostring(O.phase),O.frames,tostring(c:is_grounded()),p.x,p.y,p.z,a.x,a.y,a.z,v.forward.x,v.forward.y,v.forward.z,v.fov,w and w.flow.state or '-',w and w.flow.combatSeconds or '-',tostring(S.phase)))
 end
 if O.phase=='Menu' and O.age>7 then self.key='ENTER' end
 if R.is_game_started() then self.down='W' end
end
function D:on_disable()vans.input=self.native end
return {Review=D}
