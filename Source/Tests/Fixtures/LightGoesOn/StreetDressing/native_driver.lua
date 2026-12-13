-- Same official project; continuous ordinary movement and look input, no actor or camera placement.
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local control=require('leon_camera_control')
local D={__fields={gatePath={type='string',default=''}}}
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
local function wrap(x)return(x+180)%360-180 end
local function dist(x,z)return math.sqrt(x*x+z*z)end
local function heading(x,z)return math.deg(math.atan(x,z))end
local function clamp(x,k)return math.max(-k,math.min(k,x))end
local route={
 {n='workshop_approach',x=11.8,z=1.5},
 {n='workshop_bin',look={14.85,.75,.88}},
 {n='gate_front_clearance',x=17,z=1.55},
 {n='street_center',x=18.3,z=5.9},
 {n='sedan_threequarter',look={12.2,.65,8.25}},
 {n='opposite_crossing',x=18.3,z=10.5},
 {n='tool_frontage',x=21.3,z=10.55},
 {n='opposite_walk',x=28,z=10.55},
 {n='cafe_approach',x=34.8,z=10.55},
 {n='cafe_bin',look={32.05,.65,11.92}},
 {n='newsbox',look={35.25,.65,11.85}},
 {n='cafe_walk',x=38.8,z=10.55},
 {n='bench',look={38.9,.55,11.92}},
 {n='street_depth_west',look={12,1.1,6}},
 {n='east_crossing',x=40.5,z=6.15},
 {n='van_approach',x=36.5,z=6.15},
 {n='van_threequarter',look={32.6,.8,3.72}},
 {n='van_contact',x=32.6,z=3.72,block=true},
 {n='van_release',x=32.6,z=6.2},
 {n='van_roadside',x=30.3,z=6.15},
 {n='clear_street_return',x=19.1,z=5.4},
 {n='open_gate',x=19.1,z=-5.2},
 {n='yard',x=23.5,z=-5.2},
 {n='warehouse_door',x=23.5,z=-10.6},
 {n='warehouse_entry_view',look={29.5,1.3,-10.7}},
 {n='warehouse_threshold',x=26.5,z=-10.6},
}
function D:log(event,msg)
 local a=route[self.i or 0];local p=self.p or{x=0,y=0,z=0};local c=self.c or{x=0,y=0,z=0}
 vans.log(('[StreetDressingNative] %s step=%s t=%.3f p=%.4f,%.4f,%.4f grounded=%s camera=%.4f,%.4f,%.4f %s'):format(event,a and a.n or'-',self.t or 0,p.x,p.y,p.z,tostring(self.ground),c.x,c.y,c.z,msg or''))
end
function D:on_start()
 self.native=vans.input;self.i=0;self.t=0;self.menuAge=0;self.w=false;self.dx=0;self.dy=0;self.key=nil;self.audit=0
 local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return k=='W'and s.w end,is_key_pressed=function(k)return k==s.key end,
 is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,
 get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START','awaiting native capture')
end
function D:next()
 self:log('ARRIVED');self.i=self.i+1;self.elapsed=0;self.stable=0;self.best=math.huge;self.progress=self.t;self.w=false
 if not route[self.i]then self.done=true;self:log('DONE','continuousRoute=true noTeleport=true');return end
 self:log('BEGIN')
end
function D:steer(yaw,pitch,dt)
 local f=self.f;local hz=dist(f.x,f.z);local ey=wrap(yaw-heading(f.x,f.z));local ep=pitch+math.deg(math.atan(f.y,hz))
 local cap=math.min(8,150*dt)
 self.dx=-clamp(ey*.38,cap)/.12;self.dy=clamp(ep*.38,cap)/.12
 return math.abs(ey),math.abs(ep)
end
function D:probe_props()
 self.props={}
 local definitions={
  {'OppositeResidentSedan',-89,-1.0529946,0,-2.61149,1.0529946,1.4785382,2.61149},
  {'EastServiceVan',91,-1.1364919,0,-2.4819715,1.1364919,1.9282521,2.4819715},
  {'CafeBench',180,-1.1101854,0,-.4383612,1.1101854,1.0520791,.4383612},
  {'CafeNewsBox',180,-.226627,0,-.242649,.226627,1.127703,.242649},
  {'CafePublicBin',176,-.2700195,-.0004883,-.230957,.2709961,1.084961,.1899414},
  {'WorkshopBin',-8,-.3466797,-.0009766,-.3730469,.3466797,1.2143553,.368164},
 }
 for _,d in ipairs(definitions)do
  local o=assert(vans.find_object('StreetDressing/'..d[1]));local p=o:get_transform():get_position();local tid=o:get_transform_id()
  local req={origin={x=p.x,y=3,z=p.z},direction={x=0,y=-1,z=0},distance=5,collision_layer='Camera',include_triggers=false,include_controllers=false}
  local hit=assert(vans.physics_query.raycast(req),'Missing prop collision '..d[1]);assert(hit.transform_id==tid,'Wrong collision owner '..d[1]..' '..tostring(hit.object_name))
  req.ignored_transform_id=tid
  local ground=assert(vans.physics_query.raycast(req),'Missing support '..d[1]);local gap=p.y+d[4]-ground.position.y
  assert(math.abs(gap)<.022,'Ground contact gap '..d[1]..' '..gap)
  self:log('PROP_PROBE',('name=%s collider=%s ground=%.6f bottom=%.6f gap=%.6f'):format(d[1],hit.object_name,ground.position.y,p.y+d[4],gap))
  if d[1]=='OppositeResidentSedan'or d[1]=='EastServiceVan'then
   for _,lx in ipairs({-.85,.85})do for _,lz in ipairs({-1.65,1.65})do
    local a=math.rad(d[2]);req.origin.x=p.x+math.cos(a)*lx+math.sin(a)*lz;req.origin.z=p.z-math.sin(a)*lx+math.cos(a)*lz
    local h=assert(vans.physics_query.raycast(req));assert(math.abs(h.position.y-p.y)<.022,'Wheel support gap')
    self:log('WHEEL_GROUND',('name=%s x=%.5f z=%.5f ground=%.6f wheelBottom=%.6f'):format(d[1],req.origin.x,req.origin.z,h.position.y,p.y))
   end end
  end
  self.props[#self.props+1]={d=d,p=p}
 end
end
function D:check_camera()
 for _,item in ipairs(self.props or{})do
  local d,p=item.d,item.p;local a=math.rad(d[2]);local dx,dz=self.c.x-p.x,self.c.z-p.z
  local x,y,z=math.cos(a)*dx-math.sin(a)*dz,self.c.y-p.y,math.sin(a)*dx+math.cos(a)*dz
  assert(not(x>d[3]+.015 and x<d[6]-.015 and y>d[4]+.015 and y<d[7]-.015 and z>d[5]+.015 and z<d[8]-.015),'Resolved camera inside '..d[1])
 end
end
function D:on_update(dt)
 self.key=nil;if self.done then return end
 self.t=self.t+dt;self.w=false
 if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.menuAge=self.menuAge+dt;if self.menuAge>4 then self.key='ENTER'end end
  if self.i>0 then
   if self.i==#route then self.done=true;self:log('DONE','nativeWarehouseTrigger=true continuousRoute=true noTeleport=true');return end
   error('Unexpected control loss during street tour')
  end
  assert(self.t<30,'Opening did not release');return
 end
 if not control.owner then return end
 self.cct=self.cct or assert(vans.find_object('SurvivalCharacter'):get_cct_comp())
 self.cam=self.cam or assert(vans.find_object('MainCamera'):get_camera_comp())
 self.p=self.cct:get_position();self.ground=self.cct:is_grounded()
 local c,ok=self.cam:get_resolved_view_position();local f,fok=self.cam:get_resolved_view_forward();if not ok or not fok then return end
 self.c,self.f=c,f
 if not self.props then self:probe_props()end
 self:check_camera()
 if self.t>=self.audit then self.audit=self.t+.5;self:log('SAMPLE')end
 if self.i==0 then self:next();return end
 self.elapsed=self.elapsed+dt;assert(self.elapsed<28,'Waypoint timeout '..route[self.i].n)
 local a=route[self.i]
 if a.look then
  local x,y,z=a.look[1]-c.x,a.look[2]-c.y,a.look[3]-c.z
  local ey,ep=self:steer(heading(x,z),-math.deg(math.atan(y,dist(x,z))),dt)
  if ey<2.5 and ep<2.5 then self.stable=self.stable+dt;if self.stable>2.2 then self:next()end else self.stable=0 end
  return
 end
 local x,z=a.x-self.p.x,a.z-self.p.z;local dd=dist(x,z)
 if a.block then
  local ey=self:steer(heading(x,z),4,dt);self.w=ey<8
  if self.w and self.ground and self.lastBlockPos and dist(self.p.x-self.lastBlockPos.x,self.p.z-self.lastBlockPos.z)<.015 then self.stable=self.stable+dt else self.stable=0 end
  self.lastBlockPos={x=self.p.x,z=self.p.z}
  if self.stable>1.1 then assert(self.p.z>4.8 and self.p.z<5.8 and math.abs(self.p.x-32.6)<.6,'Unexpected van contact');self:log('CCT_BLOCKED','real W contact with parked van');self:next()end
  return
 end
 if dd<.38 and self.ground then self:next();return end
 local ey=self:steer(heading(x,z),4,dt);self.w=ey<8
 if dd<self.best-.06 then self.best=dd;self.progress=self.t end
 assert(self.t-self.progress<5,'Stalled '..a.n)
end
function D:on_destroy()if vans.input==self.proxy then vans.input=self.native end;self:log('STOP','restored original input')end
return{Driver=D}
