-- Same-project peripheral scene verification. Tour uses only ordinary movement/look.
-- Boundary cases explicitly place the CCT at documented setups, then use real W/SPACE.
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local control=require('leon_camera_control')
local D={__fields={gatePath={type='string',default=''},routeCase={type='string',default='tour'},layoutPath={type='string',default=''}}}
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
local function wrap(x)return(x+180)%360-180 end
local function dist(x,z)return math.sqrt(x*x+z*z)end
local function heading(x,z)return math.deg(math.atan(x,z))end
local function clamp(x,k)return math.max(-k,math.min(k,x))end
local tour={
 {n='workshop_service',x=11.4,z=1.65},{n='workshop_bin_and_litter',look={14.85,.6,.45}},
 {n='near_gate_clearance',x=17.1,z=1.65},{n='near_curb_detail',look={17.1,-.05,2.35}},
 {n='road_crossing',x=19.1,z=5.8},{n='far_sidewalk',x=19.1,z=10.85},
 {n='residential_walk',x=10.2,z=11},{n='residential_yard',look={15.65,1.2,15}},
 {n='far_west_walk',x=-1.8,z=11},{n='west_road_closure',look={-4,1.2,6}},
 {n='west_crossing',x=-1.8,z=1.6},{n='near_west_sidewalk',look={7,.15,1.6}},
 {n='near_walk',x=10.6,z=1.65},{n='near_mid_walk',x=17,z=1.65},
 {n='middle_crossing',x=19.1,z=5.8},{n='far_middle',x=21,z=10.9},
 {n='tool_shop',x=25.9,z=10.9},{n='tool_shop_frontage',look={25.95,1.3,15.7}},
 {n='cafe_west',x=30.7,z=10.9},{n='public_bin_and_litter',look={32.05,.6,12.35}},
 {n='cafe_front_walk',x=34.8,z=10.9},{n='cafe_clear_forecourt',look={35.2,1.1,13.2}},
 {n='cafe_bench',x=38.9,z=10.9},{n='bench_frontage',look={38.9,.6,12.25}},
 {n='hydrant',look={40.9,.55,10.1}},{n='far_east_walk',x=41.5,z=11},
 {n='east_road_closure',look={43.7,1.2,6}},
 {n='east_clear_crossing',x=42,z=11},{n='east_road_crossing',x=42,z=6.1},
 {n='east_crossing',x=39.8,z=6.1},{n='van_middle_ground',look={32.6,.8,3.72}},
 {n='near_east_sidewalk',x=38.5,z=1.6},{n='near_east_paving',look={29,.1,1.6}},
 {n='near_return',x=20.5,z=1.65},{n='gate_approach',x=19.1,z=1},
 {n='open_gate',x=19.1,z=-5.2},{n='yard_unchanged',x=23.5,z=-5.2},
 {n='warehouse_outside',x=23.5,z=-10.6},{n='warehouse_entry_only',look={29.5,1.3,-10.7}},
}
function D:log(event,msg)
 local a=self.case or(self.route and self.route[self.i or 0]);local p=self.p or{x=0,y=0,z=0};local c=self.c or{x=0,y=0,z=0}
 vans.log(('[StreetRebuildNative] %s case=%s step=%s t=%.3f p=%.4f,%.4f,%.4f grounded=%s camera=%.4f,%.4f,%.4f %s'):format(event,self.routeCase or'-',a and a.n or'-',self.t or 0,p.x,p.y,p.z,tostring(self.ground),c.x,c.y,c.z,msg or''))
end
function D:on_start()
 self.native=vans.input;self.i=0;self.t=0;self.menuAge=0;self.w=false;self.dx=0;self.dy=0;self.key=nil;self.audit=0;self.route=tour;self.layout=dofile(self.layoutPath)
 local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return k=='W'and s.w end,is_key_pressed=function(k)return k==s.key end,
 is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,
 get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START','awaiting actual WGC gate')
end
function D:next()
 self:log('ARRIVED');self.i=self.i+1;self.elapsed=0;self.stable=0;self.best=math.huge;self.progress=self.t;self.w=false
 if not self.route[self.i]then self.done=true;self:log('DONE','continuousTour=true noActorOrCameraPlacement=true warehouseGameplayNotTriggered=true');return end
 self:log('BEGIN')
end
function D:steer(yaw,pitch,dt)
 pitch=math.max(-35,math.min(40,pitch)) -- respect the unchanged Follow camera's authored pitch limits.
 local f=self.f;local hz=dist(f.x,f.z);local ey=wrap(yaw-heading(f.x,f.z));local ep=pitch+math.deg(math.atan(f.y,hz));local cap=math.min(8,150*dt)
 self.dx=-clamp(ey*.38,cap)/.12;self.dy=clamp(ep*.38,cap)/.12;return math.abs(ey),math.abs(ep)
end
function D:probe_paving()
 for _,a in ipairs(self.layout.paving)do
  local req={origin={x=a.x,y=.25,z=a.z},direction={x=0,y=-1,z=0},distance=1,collision_layer='Player',include_triggers=false,include_controllers=false}
  if a.ignoreName then req.ignored_transform_id=assert(vans.find_object(a.ignoreName)):get_transform_id()end
  local h=assert(vans.physics_query.raycast(req),'Paving hole '..a.n)
  assert(math.abs(h.position.y-a.y)<.035,'Wrong paving height '..a.n..' '..h.position.y)
  self:log('PAVING_SUPPORT',('name=%s x=%.3f z=%.3f y=%.6f owner=%s'):format(a.n,a.x,a.z,h.position.y,h.object_name))
 end
 self.probed=true
end
function D:boundary(dt)
 if not self.case then
  self.i=self.i+1;self.case=self.layout.boundaries[self.i]
  if not self.case then self.done=true;self:log('DONE','explicitBoundarySetup=true nativeJumpAndCCT=true warehouseGameplayNotTriggered=true');return end
  self.elapsed=0;self.stable=0;self.jumpDone=false;self.secondJumpDone=false;self.casePeak=-math.huge;self.jumpFrames=0
  self.cct:set_position({x=self.case.x,y=self.case.y,z=self.case.z});self.w=false;self:log('BOUNDARY_SETUP','explicit CCT placement; ground and gravity remain native');return
 end
 local a=self.case;self.elapsed=self.elapsed+dt
 assert(self.elapsed<16,'Boundary timeout '..a.n)
 local ey=self:steer(a.yaw,4,dt)
 if self.elapsed<.8 or ey>6 then return end
 self.w=true
 if self.elapsed>1.8 and not self.jumpDone then self.key='SPACE';self.jumpDone=true;self.jumpBase=self.p.y;self:log('JUMP_REQUEST')end
 if self.elapsed>3.5 and self.jumpDone and not self.secondJumpDone and self.ground then
  self.key='SPACE';self.secondJumpDone=true;self.secondJumpBase=self.p.y;self.secondJumpPeak=self.p.y;self:log('SECOND_JUMP_REQUEST','Test consecutive jump from any reachable barrier base or low fence')
 end
 self.casePeak=math.max(self.casePeak,self.p.y)
 if self.secondJumpDone then self.secondJumpPeak=math.max(self.secondJumpPeak,self.p.y)end
 if not self.ground then self.jumpFrames=self.jumpFrames+1 end
 local v=self.p[a.axis];assert(v*a.sign<=a.limit*a.sign+.08,'Escaped visible boundary '..a.n..' '..v)
 if self.elapsed>7.5 and self.ground then
  assert(self.jumpDone and self.casePeak>self.jumpBase+.15 and self.jumpFrames>2,'Native jump was not observed '..a.n)
  assert(self.secondJumpDone and self.secondJumpPeak>self.secondJumpBase+.15,'Second native jump was not observed '..a.n)
  assert(math.abs(v-a.limit)<a.tolerance,'Stopped unexpectedly far from boundary '..a.n..' '..v)
  self:log('BOUNDARY_PASS',('peak=%.5f limit=%.4f actual=%.5f'):format(self.casePeak,a.limit,v));self.case=nil;self.w=false
 end
end
function D:update(dt)
 self.key=nil;if self.done then return end;self.t=self.t+dt;self.w=false
 if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.menuAge=self.menuAge+dt;if self.menuAge>4 then self.key='ENTER'end end
  assert(self.i==0,'Unexpected gameplay/warehouse control change');assert(self.t<30,'Opening did not release');return
 end
 if not control.owner then return end
 self.cct=self.cct or assert(vans.find_object('SurvivalCharacter'):get_cct_comp());self.cam=self.cam or assert(vans.find_object('MainCamera'):get_camera_comp())
 self.p=self.cct:get_position();self.ground=self.cct:is_grounded();local c,ok=self.cam:get_resolved_view_position();local f,fok=self.cam:get_resolved_view_forward();if not ok or not fok then return end;self.c,self.f=c,f
 if not self.probed then self:probe_paving()end
 if self.t>=self.audit then self.audit=self.t+.5;self:log('SAMPLE')end
 if self.routeCase=='boundaries'then self:boundary(dt);return end
 if self.i==0 then self:next();return end
 self.elapsed=self.elapsed+dt;assert(self.elapsed<32,'Waypoint timeout '..self.route[self.i].n);local a=self.route[self.i]
 if a.look then
  local x,y,z=a.look[1]-c.x,a.look[2]-c.y,a.look[3]-c.z;local ey,ep=self:steer(heading(x,z),-math.deg(math.atan(y,dist(x,z))),dt)
  if ey<2.5 and ep<2.5 then self.stable=self.stable+dt;if self.stable>1.9 then self:next()end else self.stable=0 end;return
 end
 local x,z=a.x-self.p.x,a.z-self.p.z;local dd=dist(x,z)
 if dd<.38 and self.ground then self:next();return end
 local ey=self:steer(heading(x,z),4,dt);self.w=ey<8
 if dd<self.best-.06 then self.best=dd;self.progress=self.t end
 assert(self.t-self.progress<5,'Stalled '..a.n)
end
function D:on_update(dt)
 local ok,err=pcall(self.update,self,dt)
 if not ok then self.done=true;self.w=false;self:log('FAIL',tostring(err));error(err)end
end
function D:on_destroy()if vans.input==self.proxy then vans.input=self.native end;self:log('STOP','restored native input')end
return{Driver=D}
