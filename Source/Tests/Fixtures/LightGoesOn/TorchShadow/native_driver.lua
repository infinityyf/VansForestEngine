-- Bounded B1/B2 shadow fixture. Original H/L/RMB and mouse input; explicit CCT setup.
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local control=require('leon_camera_control')
local D={__fields={gatePath={type='string',default=''},routeCase={type='string',default='appearance'},layoutPath={type='string',default=''}}}
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
local function wrap(x)return(x+180)%360-180 end
local function dist(x,z)return math.sqrt(x*x+z*z)end
local function heading(x,z)return math.deg(math.atan(x,z))end
local function clamp(x,k)return math.max(-k,math.min(k,x))end
function D:log(event,msg)
 local a=self.route and self.route[self.i or 0];local p=self.p or{x=0,y=0,z=0};local c=self.c or{x=0,y=0,z=0}
 vans.log(('[StreetDetailNative] %s case=appearance step=%s t=%.3f p=%.4f,%.4f,%.4f grounded=%s camera=%.4f,%.4f,%.4f %s'):format(event,a and a.n or'-',self.t or 0,p.x,p.y,p.z,tostring(self.ground),c.x,c.y,c.z,msg or''))
end
function D:on_start()
 self.layout=dofile(self.layoutPath);self.route=assert(self.layout.accumulationRoute)
 self.native=vans.input;self.i=0;self.t=0;self.menuAge=0;self.dx=0;self.dy=0;self.aim=false;self.key=nil
 local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=no,is_key_pressed=function(k)return k==s.key end,is_key_released=no,
 is_mouse_button_down=function(b)return b=='RIGHT'and s.aim end,is_mouse_button_pressed=no,is_mouse_button_released=no,
 get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START','awaiting actual WGC; explicit room setup, not continuous traversal')
end
function D:restore_lens()
 if self.savedInspectionFov and self.cam then self.cam:set_fov(self.savedInspectionFov);self:log('RESTORED_LENS','fov='..self.savedInspectionFov);self.savedInspectionFov=nil end
end
function D:next()
 self:restore_lens();self:log('ARRIVED');self.i=self.i+1;self.elapsed=0;self.stable=0;self.actionSent=false;self.notified=false;self.setupSent=false
 if not self.route[self.i]then self.done=true;self:log('DONE','explicitRoomInspection=true noControllerPoseOrIntensityWrite=true warehouseGameplayNotTriggered=true');return end
 self:log('BEGIN')
end
function D:steer(yaw,pitch,dt)
 pitch=math.max(-35,math.min(40,pitch));local f=self.f
 local ey=wrap(yaw-heading(f.x,f.z));local ep=pitch+math.deg(math.atan(f.y,dist(f.x,f.z)));local cap=math.min(8,150*dt)
 self.dx=-clamp(ey*.38,cap)/.12;self.dy=clamp(ep*.38,cap)/.12;return math.abs(ey),math.abs(ep)
end
function D:capture(a)
 if a.flashlightProof then
  local p=assert(require('leon_survival_state').pistol)
  assert(p.flashlightOn and p.torchVisualEnabled and(p.torchIntensity or 0)>0 and(p.torchWeight or 0)>.999,'Original flashlight is not visibly active')
  self:log('ORIGINAL_FLASHLIGHT_VISIBLE','actualControllerIntensity='..p.torchIntensity)
 end
 if a.offscreenCup then
  local b=self.layout.cupBounds;local left,right,bottom,top=true,true,true,true;local outside=0
  for i=1,2 do for j=1,2 do for k=1,2 do
   local v,inside=self.cam:world_to_viewport({x=b[i][1],y=b[j][2],z=b[k][3]})
   if not inside then outside=outside+1 end
   left=left and v.x<0;right=right and v.x>1;bottom=bottom and v.y<0;top=top and v.y>1
   self:log('CUP_BOUND_PROJECTION',string.format('corner=%d%d%d uv=%.8f,%.8f depth=%.8f inside=%s',i,j,k,v.x,v.y,v.z,tostring(inside)))
  end end end
  self:log('CUP_OFFSCREEN_PROOF',string.format('outsideCorners=%d coherentClipPlane=%s lens=%.3f',outside,tostring(left or right or bottom or top),self.cam:get_fov()))
  assert(outside==8 and(left or right or bottom or top),'Cup has not fully left the viewport')
 end
 self:log('DETAIL_CAPTURE_READY',a.n)
end
function D:update(dt)
 self.key=nil;self.aim=false;if self.done then return end;self.t=self.t+dt
 local a=self.route[self.i]
 if a and a.fov and self.cam and not self.savedInspectionFov then
  self.savedInspectionFov=self.cam:get_fov();self.cam:set_fov(a.fov);self:log('INSPECTION_LENS','temporary='..a.fov..' original='..self.savedInspectionFov)
 end
 if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.menuAge=self.menuAge+dt;if self.menuAge>4 then self.key='ENTER'end end
  assert(self.i==0 and self.t<35,'Unexpected gameplay ownership change');return
 end
 if not control.owner then return end
 self.cct=self.cct or assert(vans.find_object('SurvivalCharacter'):get_cct_comp());self.cam=self.cam or assert(vans.find_object('MainCamera'):get_camera_comp())
 self.p=self.cct:get_position();self.ground=self.cct:is_grounded()
 local c,ok=self.cam:get_resolved_view_position();local f,fok=self.cam:get_resolved_view_forward();if not ok or not fok then return end;self.c,self.f=c,f
 if self.t>=(self.nextTorchAudit or 0)then
  self.nextTorchAudit=self.t+.25;local p=require('leon_survival_state').pistol
  if p and p.flashlightOn and p.flashlightObject then
   local tr=p.flashlightObject:get_transform();local p0=tr:transform_point({x=0,y=0,z=0});local p1=tr:transform_point({x=0,y=0,z=-1})
   vans.log(string.format('[TorchShadow] actualLight t=%.5f p=%.8f,%.8f,%.8f axis=%.8f,%.8f,%.8f I=%.5f',self.t,p0.x,p0.y,p0.z,p1.x-p0.x,p1.y-p0.y,p1.z-p0.z,p.torchIntensity or 0))
  end
 end
 if self.i==0 then self:next();return end
 self.elapsed=self.elapsed+dt;a=self.route[self.i];assert(self.elapsed<32+(a.hold or 0),'Waypoint timeout '..a.n)
 if a.setup then
  if not self.setupSent then self.cct:set_position({x=a.setup[1],y=a.setup[2],z=a.setup[3]});self.setupSent=true;self:log('EXPLICIT_ROOM_SETUP','Native CCT, real support and gravity')end
  if self.elapsed>1.5 and self.ground then self:next()end;return
 end
 if a.waitPistolReady then
  local s=require('leon_survival_state');local p=s.pistol
  if p and p.phase=='Equipped'and not s.weaponBusy then self:log('PISTOL_READY','Original draw completed');self:next()end;return
 end
 if a.press then
  if not self.actionSent then self.key=a.press;self.actionSent=true;self:log('ORIGINAL_CONTROL_INPUT',a.press)end
  if self.elapsed>(a.wait or 1.2)then
   if a.expectFlashlight~=nil then assert(require('leon_survival_state').pistol.flashlightOn==a.expectFlashlight,'Original L input was not accepted')end
   self:next()
  end;return
 end
 assert(a.fixedYaw,'Unsupported torch inspection step')
 self.aim=a.aim==true;local ey,ep=self:steer(a.fixedYaw,a.fixedPitch or 0,dt)
 if ey<2.5 and ep<2.5 then
  self.stable=self.stable+dt
  if self.stable>(a.captureDelay or 1)and not self.notified then self:capture(a);self.notified=true end
  if self.stable>(a.hold or 2.5)then self:next()end
 else self.stable=0 end
end
function D:on_update(dt)
 local ok,err=pcall(self.update,self,dt)
 if not ok then self.done=true;self:log('FAIL',tostring(err));error(err)end
end
function D:on_destroy()
 self:restore_lens();if vans.input==self.proxy then vans.input=self.native end;self:log('STOP','restored native input')
end
return{Driver=D}
