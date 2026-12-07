local function yes()return true end
local function noop()end
local function identity(_,p)return p end
local function component()
 return {enabled=true,is_enabled=function(self)return self.enabled end,set_enabled=function(self,x)self.enabled=x end}
end
local standing=tracks.enemy
for _,low in ipairs({false,true})do
for _,dt in ipairs({1/60,1/12,.29})do
 tracks.enemy=low and tracks.low or standing
 local objects={};local live;local now=0
 for _,name in ipairs({'enemy','RedGuard','WH_G2','MimicCoat','MimicThreads','MimicOutlet'})do
  local r,phys,motor=component(),component(),component()
  motor.collision=true;motor.clear_motion_intent=noop
  motor.is_collision_enabled=function(self)return self.collision end
  motor.set_collision_enabled=function(self,v)self.collision=v end
  local anim={at=0,next=0,play_slot=function()return 11 end,stop_slot=noop,set_float=noop,
   drive_slot=function(self,h,t)self.next=t;return true end,
   get_bone_world_position=function(self,k)
    local a=tracks[name];return a[math.min(#a,1+math.floor(self.at*60+.5))][k]
   end}
  objects[name]={is_valid=yes,get_guid=function()return name end,get_transform_id=function()return 1 end,
   get_transform=function()return{transform_point=identity,inverse_transform_point=identity}end,
   get_anim_comp=function()return anim end,get_render_comp=function()return r end,
   get_physics_comp=function()return phys end,get_cct_comp=function()return motor end}
 end
 vans={find_object=function(n)return objects[n]end,log=print,physics_query={sweep_sphere=noop},
  action={interrupt=function(_,name)if name=='Gameplay.LightGoesOn.Invert'then live=nil end end,
   query_actions=function()return live and {{handle=live,elapsed_seconds=now}}or{}end}}
 S.reset=4;S.activation=nil;S.phase=low and 'dormant' or 'hunt'
 local c={flowEpoch=5,enemy=objects.enemy,enemyGuid='enemy',set_attack_allowed=noop,request_settle=noop,
  stop_brace=noop,release=noop,pose=noop,phase=function(_,v)S.phase=v end,
  act=function()live={index=2,generation=3};return live end}
 local function advance(publish)
  now=now+dt
  if publish then for _,o in pairs(objects)do local a=o:get_anim_comp();a.at=a.next end end
  M.update(c);local r=M.read(c,5,6);assert(not r.failed);return r
 end
 assert(M.prepare(c,5)and not M.box(c,5,6,'other')and M.box(c,5,6,'RedGuard'))
 assert(not M.begin(c,5,6)and M.read(c,4,6).failed)
 for i=1,math.ceil(.6/dt)do assert(not advance(false).leadResponding)end
 assert(advance(true).leadResponding and not M.read(c,5,6).tension)
 assert(M.begin(c,5,6)and not M.begin(c,5,6))
 for i=1,math.ceil(1/dt)do assert(not advance(false).tension)end
 while now<11 and S.phase~='residue_alive'do advance(true)end
 local r=M.read(c,5,6);assert(S.phase=='residue_alive'and r.tension<r.coatSlip and r.coatSlip<r.silhouetteGone and r.silhouetteGone<r.wetSpread and r.wetSpread<r.firstTugSettled)
 assert(not c.enemy:get_physics_comp():is_enabled()and not c.enemy:get_cct_comp():is_collision_enabled()and not c.enemy:get_render_comp():is_enabled())
 M.clear(c);assert(M.read(c,5,6).failed and not S.mimicTransferred and c.enemy:get_physics_comp():is_enabled()and c.enemy:get_cct_comp():is_collision_enabled()and c.enemy:get_render_comp():is_enabled())
 print('offline decoded poses, stalled publication and reset OK',dt)
end
end
