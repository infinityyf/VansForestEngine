-- Temporary Play fixture. Attach Driver after LeonMove, enable CameraFollow.captureMouse.
-- The only pose write is the initial CCT placement. All subsequent commands are W and mouse.
local runtime=require('demohall_runtime')
local control=require('leon_camera_control')
local D={__fields={
 routeCase={type='string',default='west'},scan360={type='bool',default=true},
 scanVertical={type='bool',default=false},probeJump={type='bool',default=false},
 holdSeconds={type='float',default=1.2,min=.1,max=15},
 sensitivity={type='float',default=.12,min=.01,max=1},
 westX={type='float',default=-3.5},eastX={type='float',default=43.3},
 northZ={type='float',default=12.2},rearZ={type='float',default=-11.05},
 edgeTolerance={type='float',default=1.35,min=.2,max=4},
}}
local function finite(x)return type(x)=='number' and x==x and math.abs(x)<math.huge end
local function valid(v)return v and finite(v.x) and finite(v.y) and finite(v.z) end
local function fmt(v)return valid(v) and ('%.4f,%.4f,%.4f'):format(v.x,v.y,v.z) or '-' end
local function dist(x,z)return math.sqrt(x*x+z*z) end
local function clamp(x,k)return math.max(-k,math.min(k,x)) end
local function wrap(x)return (x+180)%360-180 end
local function heading(x,z)return math.deg(math.atan(x,z)) end
local function plan(s)
 local a={}
 local function go(n,x,z)table.insert(a,{name=n,x=x,z=z})end
 local function look(n,yaw,pitch)table.insert(a,{name=n,look=true,yaw=yaw,pitch=pitch or 4})end
 local function edge(n,x,z,yaw,axis,sign)
  table.insert(a,{name=n,x=x,z=z,yaw=yaw,axis=axis,sign=sign})
  for i=0,(s.scan360 and 7 or 0) do
   look(n..'_view'..i,yaw+i*45)
   if s.scanVertical then look(n..'_up'..i,yaw+i*45,-22);look(n..'_down'..i,yaw+i*45,32)end
  end
 end
 local function use(n)return s.routeCase=='all' or s.routeCase==n end
 if use('row') then
  go('user_position',14,5);look('user_opposite',0,4)
  go('west_row',0,5);look('west_opposite',0,4)
  go('middle_row',28,5);look('middle_opposite',0,4)
  go('east_row',42,5);look('east_opposite',0,4)
 end
 if use('west') then
  go('window',6.5,3);look('window_inside');go('west_approach',-1,8)
  edge('west',s.westX,8,-90,'x',-1);go('west_return',6,8)
 end
 if use('north') then
  go('north_approach',10,8);edge('north',10,s.northZ,0,'z',1);go('north_return',10,8)
 end
 if use('east') then
  go('street',25,8);go('east_approach',39,8);edge('east',s.eastX,8,90,'x',1);go('east_return',25,8)
 end
 if use('rear') then
  go('passage',19.1,5);go('side_gate',19.1,-5.3);go('yard',23.5,-5.3)
  go('warehouse',23.5,-10.6);look('entry',90)
  go('warehouse_inside',27.8,-10.6);look('warehouse_inside_view',90)
  go('warehouse_outside',23.5,-10.6)
  edge('rear',23.5,s.rearZ,180,'z',-1)
  go('yard_return',23.5,-5.3);go('gate_return',19.1,-5.3)
  go('passage_return',19.1,5);go('street_return',23.5,8)
 end
 assert(#a>0,'unknown routeCase');return a
end
local function log(s,event,msg)
 local step=s.route and s.route[s.i]
 vans.log(('[Street341] event=%s case=%s step=%s index=%d frame=%d t=%.3f CCT=%s grounded=%s C=%s F=%s W=%s wReads=%d mouseReads=%d %s'):
 format(event,s.routeCase or '-',step and step.name or '-',s.i or 0,s.frame or 0,s.t or 0,
 fmt(s.p),tostring(s.ground),fmt(s.c),fmt(s.f),tostring(s.w),s.wReads or 0,s.mouseReads or 0,msg or ''))
end
local function neutral(s)s.w=false;s.dx=0;s.dy=0 end
local function release(s)
 if s.released then return end
 s.released=true;neutral(s)
 local owned=s.mask~=nil and vans.input==s.mask
 if owned then vans.input=s.native end
 log(s,'RELEASE','owned='..tostring(owned)..' restored='..tostring(vans.input==s.native))
end
local function finish(s,event,msg)
 if s.done then return end
 s.done=true;log(s,event,msg);release(s)
end
function D:on_disable()finish(self,'ABORT','disabled_before_completion')end
D.on_destroy=D.on_disable
local function no()return false end
local function install(s)
 s.native=assert(vans.input)
 local mt=getmetatable(s.native);assert(not (mt and mt.__index),'foreign input shim')
 s.mask=setmetatable({
  is_key_down=function(k)
   if k=='W' and s.w then s.wReads=s.wReads+1;return true end
   return false
  end,
  is_key_pressed=function(k)
   if k=='SPACE' and s.jumpOffer then s.jumpOffer=false;s.jumpReads=(s.jumpReads or 0)+1;log(s,'JUMP_CONSUMED');return true end
   return false
  end,is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,
  get_mouse_delta=function()
   local x,y=s.dx,s.dy;s.dx=0;s.dy=0;s.mouseReads=s.mouseReads+1;return x,y
  end
 },{__index=s.native})
 vans.input=s.mask
end
local function nextStep(s,event)
 log(s,event);neutral(s);s.i=s.i+1;s.elapsed=0;s.stable=0;s.best=math.huge;s.progress=s.t
 s.anchor=nil;s.holding=false;s.edgeStarted=false
 s.jumpAttempted=false;s.jumpOffer=false;s.jumpPeak=nil
 if not s.route[s.i] then finish(s,'PASS','route_only=true visualAcceptance=false')
 else log(s,'BEGIN') end
end
function D:on_start()
 for k,v in pairs(D.__fields)do if self[k]==nil then self[k]=v.default end end
 self.t=0;self.frame=0;self.i=0;self.audit=0;self.wReads=0;self.mouseReads=0
 self.done=false;self.released=false;self.placed=false;self.air=0;self.mask=nil;neutral(self)
 self.route=plan(self);install(self);log(self,'INSTALL')
end
local function steer(s,yaw,pitch,dt)
 local f=s.f;local horizontal=dist(f.x,f.z);assert(horizontal>.01,'vertical camera')
 local dyaw=wrap(yaw-heading(f.x,f.z))
 local dpitch=pitch+math.deg(math.atan(f.y,horizontal))
 -- Resolved view may be one camera phase behind. Limit feedback gain and angular velocity.
 local cap=math.min(10,180*dt)
 s.dx=-clamp(dyaw*.42,cap)/s.sensitivity;s.dy=clamp(dpitch*.42,cap)/s.sensitivity
 return math.abs(dyaw),math.abs(dpitch)
end
local function update(s,dt)
 assert(vans.input==s.mask,'lost_input_owner')
 assert(finite(dt) and dt>=0,'invalid_dt')
 s.t=s.t+dt;s.frame=s.frame+1
 if s.t>420 then error('route_timeout')end
 if not s.placed then
  if s.t>12 then error('startup_timeout '..tostring(runtime.get_mode()))end
  if not runtime.can_control_character() or not runtime.can_control_camera() or not control.owner then return end
  local player=assert(vans.find_object('SurvivalCharacter'))
  s.cct=assert(player:get_cct_comp());s.camera=assert(vans.find_object('MainCamera'):get_camera_comp())
  local capsule=assert(s.cct:get_capsule_state())
  assert(math.abs(capsule.half_height-.9)<.005 and math.abs(capsule.radius-.35)<.005,'unexpected_capsule')
  s.placed=true;s.placedAt=s.t;s.cct:set_position({x=29,y=.76,z=5})
  log(s,'SPAWN','requested=29,.76,5');return
 end
 local c,cp=s.camera:get_resolved_view_position();local f,fp=s.camera:get_resolved_view_forward()
 s.p=s.cct:get_position();s.ground=s.cct:is_grounded();s.c=cp and c or nil;s.f=fp and f or nil
 if s.t>=s.audit then log(s,'SAMPLE');s.audit=math.floor(s.t)+1 end
 assert(valid(s.p),'invalid_CCT')
 if s.i==0 then
  if s.t-s.placedAt>8 then error('settle_timeout check captureMouse, camera owner and grounding')end
  if s.t-s.placedAt<.45 or not s.ground or not valid(s.c) or not valid(s.f) or s.mouseReads==0 then return end
  assert(dist(s.p.x-29,s.p.z-5)<.4 and math.abs(s.p.y-.76)<.25,'spawn_mismatch')
  nextStep(s,'READY');return
 end
 assert(valid(s.c) and valid(s.f),'unresolved_camera')
 assert(runtime.can_control_character() and runtime.can_control_camera(),'gameplay_control_lost')
 s.air=s.ground and 0 or s.air+dt
 assert(s.air<1 and s.p.y>-.2 and s.p.y<2.5,'lost_ground')
 local a=s.route[s.i];s.elapsed=s.elapsed+dt
 assert(s.elapsed<45+s.holdSeconds,'step_timeout')
 local p=s.p;local wasW=s.w;neutral(s)
 if a.look then
  local yaw,pitch=a.yaw,a.pitch
  if not yaw then
   -- Aim through the workshop window at the original survey's interior sightline.
   local x,y,z=4.23-c.x,1.19-c.y,.38-c.z
   yaw=heading(x,z);pitch=-math.deg(math.atan(y,dist(x,z)))
  end
  local ey,ep=steer(s,yaw,pitch,dt)
  if ey<2 and ep<2 and s.ground then
   s.stable=s.stable+dt
   if s.stable>=.35 and not s.holding then s.holding=true;log(s,'LOOK_BEGIN',('yaw=%.2f pitch=%.2f'):format(yaw,pitch))end
   if s.stable>=.35+s.holdSeconds then nextStep(s,'LOOK_DONE')end
  else
   if s.holding then log(s,'LOOK_INTERRUPTED')end
   s.stable=0;s.holding=false
  end
  return
 end
 local x,z=a.x-p.x,a.z-p.z;local distance=dist(x,z)
 if not a.axis and distance<.62 and s.ground then nextStep(s,'ARRIVED');return end
 local ey=steer(s,a.yaw or heading(x,z),4,dt)
 s.w=ey<10
 if a.axis then
  if s.jumpAttempted then s.jumpPeak=math.max(s.jumpPeak or p.y,p.y)end
  local forward=(p[a.axis]-a[a.axis])*a.sign
  local lateral=math.abs(a.axis=='x' and z or x)
  assert(forward<s.edgeTolerance,'boundary_crossed')
  assert(lateral<1.8,'edge_lateral_drift')
  if not s.w or not wasW or not s.ground or not s.anchor or dist(p.x-s.anchor.x,p.z-s.anchor.z)>.07 then
   s.anchor={x=p.x,z=p.z};s.blockAt=s.t;s.blockReads=s.wReads
  elseif s.t-s.blockAt>=1.2 then
   assert(s.wReads>s.blockReads+2,'W_not_consumed')
   assert(math.abs(forward)<=s.edgeTolerance,'blocked_before_boundary')
   if s.probeJump and not s.jumpAttempted then
    s.jumpAttempted=true;s.jumpOffer=true;s.jumpBase=p.y;s.jumpPeak=p.y;s.jumpAt=s.t
    log(s,'JUMP_REQUEST','existing_SPACE_binding=true');return
   end
   if s.probeJump then
    if s.t-s.jumpAt<2 then return end
    assert((s.jumpReads or 0)>0 and s.jumpPeak>s.jumpBase+.1,'jump_not_observed')
    log(s,'JUMP_BLOCKED',('peak=%.3f base=%.3f'):format(s.jumpPeak,s.jumpBase))
   end
   log(s,'BLOCKED',('offset=%.3f lateral=%.3f duration=%.3f'):format(forward,lateral,s.t-s.blockAt))
   nextStep(s,'EDGE_DONE')
  end
 else
  if distance<s.best-.08 then s.best=distance;s.progress=s.t end
  assert(s.t-s.progress<4,'stalled_before_waypoint')
 end
end
function D:on_update(dt)
 if self.done then return end
 local ok,err=pcall(update,self,dt)
 if not ok then finish(self,'FAIL',tostring(err))end
end
return {Driver=D}
