local mod=require('_torch160')
local state=require('leon_survival_state')
local D=mod.Driver
local update=D.on_update
local function fmt(p)return string.format('%.6f,%.6f,%.6f',p.x,p.y,p.z)end
function D:on_update(dt)
 update(self,dt)
 if self.frame%120~=0 then return end
 local actor=vans.find_object('SurvivalCharacter')
 local visual=vans.find_object('Survival_LeftHandTorch_Visual')
 local spot=vans.find_object('Survival_Pistol_Flashlight')
 if not actor or not visual or not spot then return end
 local ap=actor:get_anim_comp()
 local vt=visual:get_transform()
 local a=vt:transform_point({x=0,y=0,z=0})
 local b=vt:transform_point({x=0,y=0,z=.172})
 local t=spot:get_transform()
 local p=t:transform_point({x=0,y=0,z=0})
 local q=t:transform_point({x=0,y=0,z=-1})
 local x,y,z=q.x-p.x,q.y-p.y,q.z-p.z
 local n=math.sqrt(x*x+y*y+z*z)
 local span=math.sqrt((b.x-a.x)^2+(b.y-a.y)^2+(b.z-a.z)^2)
 vans.log(string.format('[Torch175Geometry] update=%d lens=%s forward=%.6f,%.6f,%.6f span=%.6f handL=%s handR=%s weight=%.6f visible=%s',self.frame,fmt(p),x/n,y/n,z/n,span,fmt(ap:get_bone_world_position('hand_l')),fmt(ap:get_bone_world_position('hand_r')),state.pistol.torchWeight,tostring(visual:get_render_comp():is_enabled())))
end
return mod
