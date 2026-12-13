-- Explicit inspection cameras, current production lighting. No continuous-play claim.
local runtime=require('demohall_runtime')
local opening=require('street_opening')
local follow=require('camera_follow')
local D={__fields={gatePath={type='string',default=''},routeCase={type='string',default='appearance'},layoutPath={type='string',default=''}}}
local views={
 {n='current_b1_reception',p={13.85,1.66,-1.85},t={11.7,1.15,-4.8}},
 {n='current_b1_counter_contact',p={13.3,1.5,-2.8},t={11.5,.98,-4.4}},
 {n='current_b2_window',p={6.5,1.66,2.28},t={4.23,1.19,.38}},
 {n='current_b2_repair_interior',p={6.5,1.66,-3.55},t={3.9,1.05,-1.1}},
 {n='current_warehouse',p={26.5,1.66,-10.22},t={35,1.4,-10.7}},
 {n='current_warehouse_shelf_contact',p={33.0,1.5,-10.6},t={35.2,.7,-8.5}},
 {n='current_phone_ground',p={34.7,1.3,11.15},t={33.15,.25,13.7}},
 {n='current_station_bench',p={37.7,1.2,10.6},t={39.27,.5,12.37}},
}
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
function D:on_start()
 self.t=0;self.i=0;self.age=0;self.notified=false;self.native=vans.input;self.original=follow.update
 if self.routeCase=='details'then
  self.inspectionAfternoon=true
  views={views[1],views[2],views[3],views[4]}
 end
 local driver=self
 self.proxy=setmetatable({is_key_down=function()return false end,is_key_pressed=function(k)return driver.enter and k=='ENTER'end,is_key_released=function()return false end,get_mouse_delta=function()return 0,0 end,is_mouse_button_down=function()return false end,is_mouse_button_pressed=function()return false end,is_mouse_button_released=function()return false end},{__index=self.native})
 vans.input=self.proxy
 follow.update=function(state,sample,dt,query)
  local v=driver.active
  if not v then return driver.original(state,sample,dt,query)end
  local x,y,z=v.t[1]-v.p[1],v.t[2]-v.p[2],v.t[3]-v.p[3]
  return{x=v.p[1],y=v.p[2],z=v.p[3]},{x=math.deg(math.atan(y,math.sqrt(x*x+z*z))),y=math.deg(math.atan(z,x)),z=0}
 end
 vans.log('[StreetDetailNative] START explicitInspectionCamera=true noActorPlacement=true productionLightingUnchanged='..tostring(not self.inspectionAfternoon))
end
function D:on_update(dt)
 if self.done then return end
 self.enter=false;self.t=self.t+dt
 if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'and self.t>4 then self.enter=true end
  assert(self.i==0,'Unexpected gameplay ownership change during inspection');assert(self.t<40,'Opening did not release');return
 end
 if self.i==0 then
  if self.inspectionAfternoon then
   local state=require('slice_state');self.originalTimeOfDay=state.timeOfDay;state.timeOfDay='afternoon'
   require('slice_lighting').apply(state,true)
   vans.log('[StreetDetailNative] DIAGNOSTIC_PROFILE existingAfternoon=true productionLightingAppearanceAcceptance=false noSerializedLightingChange=true')
  end
  self.i=1;self.age=0;self.active=views[1]
 end
 self.age=self.age+dt
 if self.age>9 and not self.notified then
  self.notified=true
  local cam=vans.find_object('MainCamera'):get_camera_comp();local p,ok=cam:get_resolved_view_position();local f,fok=cam:get_resolved_view_forward()
  assert(ok and fok,'Inspection camera unresolved')
  vans.log(string.format('[StreetDetailNative] DETAIL_CAPTURE_READY step=%s camera=%.5f,%.5f,%.5f forward=%.5f,%.5f,%.5f explicitInspection=true lightingUnchanged=%s',views[self.i].n,p.x,p.y,p.z,f.x,f.y,f.z,tostring(not self.inspectionAfternoon)))
 end
 if self.age>11 then
  self.i=self.i+1;self.age=0;self.notified=false;self.active=views[self.i]
  if not self.active then self.done=true;follow.update=self.original;vans.log('[StreetDetailNative] DONE currentSceneInspectionComplete=true')end
 end
end
function D:on_destroy()
 follow.update=self.original
 if self.inspectionAfternoon then local state=require('slice_state');state.timeOfDay=self.originalTimeOfDay;require('slice_lighting').apply(state,true)end
 if vans.input==self.proxy then vans.input=self.native end
 vans.log('[StreetDetailNative] STOP restoredOriginalCameraAndInput=true')
end
return{Driver=D}
