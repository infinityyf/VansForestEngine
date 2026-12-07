-- Isolated Editor rehearsal. Only input is simulated. Never send hit events.
local S=require('slice_state')
local D={}
local function pos(o)return o:get_transform():get_position()end
local function vec(v)return v and string.format('%.3f,%.3f,%.3f',v.x,v.y,v.z) or '-' end
function D:on_start()
 self.t=0;self.last=-1;self.native=vans.input;self.frame=0
 local d=self
 local function pulse(t)return d.last<t and d.t>=t end
 vans.input=setmetatable({
 is_key_pressed=function(k)return k=='F' and pulse(1) or k=='J' and pulse(5.5) or k=='K' and pulse(9.35) or k=='L' and pulse(.45) or k=='H' and pulse(13) or k=='X' and pulse(18)end,
 is_mouse_button_down=function(k)return k=='RIGHT' and d.t>14 and d.t<17 end,
 is_mouse_button_pressed=function(k)return k=='LEFT' and (pulse(15.3) or pulse(16.3))end,
 get_mouse_delta=function()return 0,0 end},{__index=self.native})
 self.follow=require('camera_follow');self.original=self.follow.update
 self.follow.update=function(...)
  local p,r=d.original(...)
  if r then d.roll=r.z end
  if S.enemy and S.player and d.t>14 and d.t<17 then
   local e,u=pos(S.enemy),pos(S.player)
   local c={x=u.x-.9,y=u.y+1.55,z=u.z+.5}
   return c,{x=math.deg(math.atan(e.y+1-c.y,math.sqrt((e.x-c.x)^2+(e.z-c.z)^2))),y=math.deg(math.atan(e.z-c.z,e.x-c.x)),z=d.roll or 0}
  end
  if d.side and S.enemy and S.player then
   local e,u=pos(S.enemy),pos(S.player)
   local x=(e.x+u.x)/2
   return {x=x-.22,y=1.64,z=-13.08},{x=-14,y=84,z=0}
  end
  return p,r
 end
end
function D:on_update(dt)
 self.frame=self.frame+1;self.last=self.t;self.t=self.t+dt
 if not S.enemy or self.frame%3~=0 then return end
 local a=S.enemy:get_anim_comp();local f=vans.find_object('HC_'..(S.attackHand or 'r')..'_1_Whole')
 local b=f:get_anim_comp()
 if S.phase=='attack' and S.attackHand=='l' and S.contact then
  local function point(i)return pos(vans.find_object('HC_Sleeve_'..i))end
  local row={string.format('[Coil] %.3f',S.attackTime),vec(point(4)),vec(point(7)),vec(point(10))}
  for i=0,60 do row[#row+1]=vec(b:get_bone_world_position(string.format('Fiber_%02d',i))) end
  vans.log(table.concat(row,' '))
 end
 vans.log(string.format('[PalmFrame] %d %.3f %s %s %.3f hp=%s roll=%.4f visible=%s enemy=%s player=%s head=%s foot=%s hand=%s root=%s mid=%s tip=%s arm=%s',self.frame,self.t,S.phase,S.attackHand or '-',S.attackTime or 0,tostring(vans.action.read_attribute(S.player:get_guid(),'Attribute.LightGoesOn.Health')),self.roll or 0,tostring(f:get_render_comp():is_enabled()),vec(pos(S.enemy)),vec(pos(S.player)),vec(a:get_bone_world_position('head')),vec(a:get_bone_world_position('ball_l')),vec(a:get_bone_world_position('hand_'..(S.attackHand or 'r'))),vec(b:get_bone_world_position('Fiber_00')),vec(b:get_bone_world_position('Fiber_30')),vec(b:get_bone_world_position('Fiber_60')),vec(pos(vans.find_object('HC_PlayerHurt')))))
end
function D:on_disable()vans.input=self.native;if self.follow then self.follow.update=self.original end end
return {Driver=D}
