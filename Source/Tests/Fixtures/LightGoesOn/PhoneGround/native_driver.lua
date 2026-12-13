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
 {n='workshop_service',x=11.4,z=1.65},{n='approved_workshop_bin',look={14.85,.6,.45}},
 {n='utility_wear',x=15.8,z=1.65},{n='utility_spall_and_smear',look={16.25,-.004,1.1}},
 {n='access_wear',x=19.1,z=.15},{n='access_scuff_and_edge',look={19.15,-.025,1.8}},
 {n='middle_drain',x=23.7,z=1.42},{n='drain_shoulder_chips',look={23.5,-.02,2.32}},
 {n='street_warehouse_approach',x=28.4,z=1.4},{n='warehouse_exterior_patina',look={32.0,1.35,-.5}},
 {n='parking_wear',x=32.1,z=1.32},{n='parking_edge_spall',look={32.6,-.015,2.23}},
 {n='round_original_service_van',x=38,z=1.65},{n='clear_original_van_end',x=38,z=6.1},
 {n='wall_wide_approach',x=32.7,z=7.5},{n='warehouse_wall_street_context',look={32.7,1.45,-.5}},
 {n='east_road',x=38,z=6.1},{n='facilities_street_overview',look={37.6,1.15,12.1}},
 {n='finished_building_overview',look={36.5,2.9,17.0}},{n='far_crossing',x=37.8,z=10.6},
 {n='bus_stop_front',look={39.0,1.35,12.05}},
 {n='stop_sign_along_street',look={40.85,2.25,12.0}},
 {n='bench_front',x=39.271,z=10.6},{n='correct_bench_facing',look={39.271,.85,12.37}},
 {n='station_open_approach',x=39.271,z=11.43,tolerance=.10},{n='station_seating',look={39.271,.85,12.37}},
 {n='station_clear_return',x=39.271,z=10.6},
 {n='station_east_pass',x=42,z=8},{n='station_east_face_native',look={40.9067,2.55,12}},
 {n='original_pistol_for_dark_face',press='H',wait=2},{n='original_flashlight_on_sign',press='L',wait=.8},
 {n='station_east_face_original_flashlight',look={40.9067,2.55,12},aim=true},
 {n='original_flashlight_off_sign',press='L',wait=.8},{n='original_holster_after_sign',press='H',wait=1.6},
 {n='station_end_turn',x=41.8,z=12.9},
 {n='rear_maintenance_east',x=41.35,z=13.65},{n='rear_maintenance_center',x=39.271,z=13.65},
 {n='station_back_context',look={39.271,.85,12.37}},
 {n='rear_maintenance_door',x=36.535,z=13.65},{n='return_door_forecourt',x=36.535,z=10.6},
 {n='phone_approach',x=34.7,z=10.6},{n='telephone_front',look={34.7,1.25,12.18}},
 {n='telephone_header',look={34.7,2.12,12.18}},
 {n='phone_door_clearance',x=34.7,z=11.15},{n='phone_front_close',look={34.7,1.3,12.1}},
 {n='cafe_door_approach',x=36.536,z=10.6},{n='cafe_door_clear',x=36.536,z=14.95,tolerance=.14},{n='door_not_blocked',look={36.536,1.4,15.34}},
 {n='return_from_closed_shop_to_public_band',x=36.536,z=10.6},
 {n='window_inspection_approach',x=39.271,z=10.9},{n='original_pistol_for_window_detail',press='H',wait=2},{n='original_flashlight_on_windows',press='L',wait=.8},
 {n='original_window_left_flashlight',look={39.2801,1.589,14.695},aim=true},{n='original_window_right_flashlight',look={41.4249,1.577,14.695},aim=true},
 {n='original_flashlight_off_windows',press='L',wait=.8},{n='original_holster_after_windows',press='H',wait=1.6},
 {n='far_middle_drain',x=27.55,z=10.7},{n='far_drain_and_runoff',look={28,-.05,9.73}},
 {n='garden_wear',x=5,z=11.2},{n='garden_damp_and_chipped_edge',look={5.5,-.002,12.62}},
 {n='west_depth',x=-1.8,z=11},{n='approved_west_closure',look={-4,1.2,6}},
 {n='near_west_crossing',x=-1.8,z=1.65},{n='near_return',x=17,z=1.65},
 {n='gate_approach',x=19.1,z=1},{n='open_gate',x=19.1,z=-5.2},
 {n='yard_unchanged',x=23.5,z=-5.2},{n='warehouse_outside',x=23.5,z=-10.6},
 {n='warehouse_entry_only',look={29.5,1.3,-10.7}},
}
local wearTour={}
local giTour={{n='gi_round_van',x=38,z=1.65},{n='gi_public_crossing',x=38,z=6.1},{n='gi_backlit_facade_settled',look={36.5,2.9,17},capture=true,captureDelay=35,hold=40}}
local appearanceTour={
 {n='appearance_round_van',x=38,z=1.65},{n='appearance_crossing',x=38,z=6.1},
 {n='appearance_building_wide',look={36.5,2.9,17},capture=true},
 {n='appearance_middle_public_band',x=36.535,z=10.6},{n='appearance_upper_front',look={36.5,4.2,14.5},capture=true},
 {n='appearance_west_public_band',x=32.6,z=10.6},{n='appearance_west_wall',look={31.7,2.0,14.5},capture=true},
 {n='appearance_west_eave',look={31.7,4.9,14.5},capture=true},
 {n='appearance_left_window_approach',x=37.7,z=10.6},{n='appearance_left_window',look={39.2801,1.589,14.695},capture=true},
 {n='appearance_right_window_approach',x=41.7,z=10.6},{n='appearance_right_window',look={41.4249,1.577,14.695},capture=true},
 {n='appearance_side_end',x=42.8,z=12.9,tolerance=.12},{n='appearance_east_side',look={43.34,2.8,18},capture=true},
 {n='appearance_bench_east_approach',x=41.8,z=10.6},{n='appearance_bench_east_ground',look={39.271,.15,12.37},capture=true},
 {n='appearance_bench_front_approach',x=39.271,z=10.6},{n='appearance_bench_front_ground',look={39.271,.15,12.37},capture=true},
 {n='appearance_bench_west_approach',x=37.7,z=10.6},{n='appearance_bench_west_ground',look={39.271,.15,12.37},capture=true},
 {n='appearance_settled_street_view',x=38,z=6.1},{n='appearance_final_wide',look={36.5,2.9,17},capture=true,captureDelay=5,hold=8}
}
local detailTour={{n='detail_walk_around_van',x=38,z=1.65},{n='detail_public_crossing',x=38,z=10.6},{n='detail_east_end',x=42.8,z=10.6,tolerance=.12},{n='detail_east_face_position',x=42.8,z=12.5,tolerance=.12},{n='station_east_broadside_native',fixedYaw=-90,fixedPitch=-20},{n='detail_original_pistol',press='H',wait=2},{n='detail_original_light',press='L',wait=.8},{n='station_east_broadside_original_controls',fixedYaw=-90,fixedPitch=-22,aim=true},{n='detail_original_light_off',press='L',wait=.8},{n='detail_original_holster',press='H',wait=1.6}}
local patinaTour={{n='calibration_walk_near',x=23.7,z=1.42},{n='calibration_wall_approach',x=28.4,z=1.4},{n='warehouse_exterior_patina',look={32,1.35,-.5}},{n='calibration_bottom_stain',look={32,.24,-.5}},{n='calibration_around_van',x=38,z=1.65},{n='calibration_crossing',x=38,z=6.1},{n='finished_building_overview',look={36.5,2.9,17}},{n='calibration_station_approach',x=39.271,z=10.6},{n='station_front',look={36.5,1.5,14.5}}}
for i=1,12 do wearTour[#wearTour+1]=tour[i]end
for _,v in ipairs({{n='wear_crossing',x=37.8,z=6.1},{n='far_drain_approach',x=27.55,z=10.7},
 {n='far_drain_and_runoff',look={28,-.05,9.73}},{n='garden_wear',x=5,z=11.2},
 {n='garden_damp_and_chipped_edge',look={5.5,-.002,12.62}}})do wearTour[#wearTour+1]=v end

function D:log(event,msg)
 local a=self.case or(self.route and self.route[self.i or 0]);local p=self.p or{x=0,y=0,z=0};local c=self.c or{x=0,y=0,z=0}
 vans.log(('[StreetDetailNative] %s case=%s step=%s t=%.3f p=%.4f,%.4f,%.4f grounded=%s camera=%.4f,%.4f,%.4f %s'):format(event,self.routeCase or'-',a and a.n or'-',self.t or 0,p.x,p.y,p.z,tostring(self.ground),c.x,c.y,c.z,msg or''))
end
function D:on_start()
 self.native=vans.input;self.i=0;self.t=0;self.menuAge=0;self.w=false;self.dx=0;self.dy=0;self.key=nil;self.audit=0;self.route=self.routeCase=='wear'and wearTour or(self.routeCase=='patina'and patinaTour or(self.routeCase=='details'and detailTour or(self.routeCase=='appearance'and appearanceTour or(self.routeCase=='gi'and giTour or tour))));self.layout=dofile(self.layoutPath);if self.layout.accumulationRoute and(self.routeCase=='tour'or self.routeCase=='appearance')then self.route=self.layout.accumulationRoute end
 self.originalRouteCase=self.routeCase;local s=self;local no=function()return false end
 self.proxy=setmetatable({is_key_down=function(k)return(k=='W'and s.w)or(k=='LEFT_SHIFT'and s.sprint==true)end,is_key_pressed=function(k)return k==s.key end,
 is_key_released=no,is_mouse_button_down=function(b)return b=='RIGHT'and s.aim==true end,is_mouse_button_pressed=no,is_mouse_button_released=no,
 get_mouse_delta=function()local x,y=s.dx,s.dy;s.dx=0;s.dy=0;return x,y end},{__index=self.native})
 vans.input=self.proxy;self:log('START','awaiting actual WGC gate')
end
function D:next()
 self:log('ARRIVED');self.i=self.i+1;self.elapsed=0;self.stable=0;self.best=math.huge;self.progress=self.t;self.w=false;self.actionSent=false
 if not self.route[self.i]then
  self.done=true;local msg='continuousTour=true noActorOrCameraPlacement=true warehouseGameplayNotTriggered=true'
  if self.originalRouteCase=='facilities'then msg='focusedViewsAfterExplicitFacilitySetups=true warehouseGameplayNotTriggered=true'end
  if self.originalRouteCase=='patina'then msg='localMaterialCalibrationOnly=true noActorOrCameraPlacement=true warehouseGameplayNotTriggered=true'end
  if self.originalRouteCase=='details'or self.originalRouteCase=='appearance'or self.originalRouteCase=='gi'then msg='localNativeAppearanceObservation=true noActorOrCameraPlacement=true warehouseGameplayNotTriggered=true'end
  self:log('DONE',msg);return
 end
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
  self:log('PAVING_SUPPORT',('name=%s x=%.3f z=%.3f y=%.6f owner=%s'):format(a.n,a.x,a.z,h.position.y,h.object_name))
  assert(math.abs(h.position.y-a.y)<(a.tolerance or .035),'Wrong paving height '..a.n..' '..h.position.y..' owner='..h.object_name)
 end
 self.probed=true
end
function D:probe_facilities()
 local q=vans.physics_query
 assert(self.layout.facilityRays,'Final facility and building ray layout must be provided')
 for _,a in ipairs(self.layout.facilityRays)do
  local h=q.raycast({origin={x=a.origin[1],y=a.origin[2],z=a.origin[3]},direction={x=a.direction[1],y=a.direction[2],z=a.direction[3]},distance=a.distance,collision_layer='Player',include_triggers=false,include_controllers=false})
  if a.clear then assert(not h,'Invisible public obstruction '..a.n..' '..tostring(h and h.object_name))
  else
   assert(h,'Missing facility/building collision '..a.n)
   if a.expectedY then assert(math.abs(h.position.y-a.expectedY)<.025,'Wrong facility support '..a.n..' '..h.position.y)end
   if a.expectedZ then assert(math.abs(h.position.z-a.expectedZ)<.05,'Wrong visible wall/door contact '..a.n..' '..h.position.z)end
   if a.ownerContains then assert(h.object_name:find(a.ownerContains,1,true),'Wrong facility owner '..a.n..' '..h.object_name)end
  end
  self:log('FACILITY_ACCESS',a.n..' '..(h and('y='..h.position.y..' owner='..h.object_name)or'clear'))
 end
 self.facilityProbed=true
end
function D:facility_jump(dt)
 if not self.case then
  self.i=self.i+1;self.case=self.layout.facilityCases[self.i]
  if not self.case then
   self.sprint=false;self.w=false;self:log('FACILITY_CASES_DONE','explicitSetups=true actualJumpInput=true sprintFlagsSerializedAsLuaBooleans=true')
   if self.layout.facilityViews then self.routeCase='facility_views';self.route=self.layout.facilityViews;self.i=0;return end
   self.done=true;self:log('DONE','facilityBorrowCases=true explicitSetups=true actualJumpInput=true');return
  end
  self.elapsed=0;self.jumpDone=false;self.secondJumpDone=false;self.casePeak=-math.huge;self.jumpFrames=0;self.sprint=false
  self.cct:set_position({x=self.case.x,y=self.case.y,z=self.case.z});self:log('FACILITY_SETUP','Documented worst-case starting support; not a continuous walking claim');return
 end
 local a=self.case;self.elapsed=self.elapsed+dt;local ey=self:steer(a.yaw,4,dt)
 assert(self.elapsed<16,'Facility borrow timeout '..a.n)
 if not self.jumpDone then
  if self.elapsed>.9 and self.ground and ey<6 then
   if a.minSupportCenterY then assert(self.p.y>=a.minSupportCenterY,'Expected starting support not reached '..a.n)end
   if a.maxSupportCenterY then assert(self.p.y<=a.maxSupportCenterY,'Wrong starting support '..a.n)end
   self.key='SPACE';self.jumpDone=true;self.jumpBase=self.p.y;self:log('JUMP_REQUEST','sprint='..tostring(a.sprint==true))
  else return end
 end
 self.w=true;self.sprint=a.sprint==true;self.casePeak=math.max(self.casePeak,self.p.y)
 if not self.ground then self.jumpFrames=self.jumpFrames+1 end
 if self.elapsed>3.5 and self.ground and not self.secondJumpDone then self.key='SPACE';self.secondJumpDone=true;self.secondJumpBase=self.p.y;self.secondJumpPeak=self.p.y;self:log('SECOND_JUMP_REQUEST')end
 if self.secondJumpDone then self.secondJumpPeak=math.max(self.secondJumpPeak,self.p.y)end
 assert(self.p.y<a.maxCenterY,'Reached a prohibited facility stepping height '..a.n)
 assert(self.p.x>-4 and self.p.x<43.7 and self.p.z<16.5,'Escaped approved street region via facility')
 if self.elapsed>6.5 and self.ground then
  assert(self.casePeak>self.jumpBase+.15 and self.jumpFrames>2,'First real jump not observed')
  assert(self.secondJumpDone and self.secondJumpPeak>self.secondJumpBase+.15,'Second real jump not observed')
  self:log('FACILITY_BORROW_PASS',('peakCctCenter=%.5f limit=%.5f'):format(self.casePeak,a.maxCenterY));self.case=nil;self.w=false;self.sprint=false
 end
end
function D:borrow_chain(a,dt)
 local v=self.p[a.axis]*a.sign
 if not a.internalDivider then assert(v<=a.limit*a.sign+.08,'Escaped visible outer boundary through running borrow chain '..a.n)end
 assert(self.p.x>-4 and self.p.x<43.7 and self.p.z>=-11.53 and self.p.z<16.5,'Left the permitted outdoor union')
 local speed=0
 if self.chainLast then speed=dist(self.p.x-self.chainLast.x,self.p.z-self.chainLast.z)/math.max(.0001,self.t-self.chainLast.t)end
 self.chainLast={x=self.p.x,z=self.p.z,t=self.t}
 if self.elapsed<.8 then return end
 self.w=true;self.sprint=true
 if not self.chainFirst and v>=a.firstJumpAlong and self.ground then
  assert(speed>2,'Running approach was not established '..a.n)
  self.key='SPACE';self.chainFirst=true;self.jumpBase=self.p.y;self.casePeak=self.p.y;self.jumpFrames=0
  self:log('CHAIN_FIRST_JUMP',('actualHorizontalSpeed=%.5f ordinaryW=true shift=true'):format(speed))
 end
 if self.chainFirst then
  self.casePeak=math.max(self.casePeak,self.p.y)
  if not self.ground then self.jumpFrames=self.jumpFrames+1 end
  if self.ground and self.p.y>1.3 and not self.chainLanded then
   local support=nil
   for _,o in ipairs({{0,0},{.24,0},{-.24,0},{0,.24},{0,-.24}})do
    local h=vans.physics_query.raycast({origin={x=self.p.x+o[1],y=self.p.y,z=self.p.z+o[2]},direction={x=0,y=-1,z=0},distance=1.3,collision_layer='Player',include_triggers=false,include_controllers=false})
    if h and h.object_name:find('LowDeliveryCrates',1,true)then support=h;break end
   end
   if support then self.chainLanded=true;self:log('CHAIN_TOP_GROUNDED',('actualHorizontalSpeed=%.5f supportY=%.6f owner=%s capsuleFootprintRays=true'):format(speed,support.position.y,support.object_name))end
  end
  if self.chainLanded and not self.chainSecond and self.ground and v>=a.secondJumpAlong then
   assert(speed>2,'Borrow second jump lost horizontal momentum '..a.n)
   self.key='SPACE';self.chainSecond=true;self.secondJumpBase=self.p.y;self.secondJumpPeak=self.p.y
   self:log('CHAIN_SECOND_JUMP',('actualHorizontalSpeed=%.5f groundedBeforeJump=true'):format(speed))
  end
 end
 if self.chainSecond then self.secondJumpPeak=math.max(self.secondJumpPeak,self.p.y)end
 if (self.elapsed>8.5 or(a.internalDivider and self.chainSecond and self.secondJumpPeak>self.secondJumpBase+.15 and self.elapsed>4))and self.ground and(not a.internalDivider or self.p.y<1.3)then
  assert(self.chainFirst and self.chainLanded and self.chainSecond,'Running borrow chain did not traverse actual crate top '..a.n)
  assert(self.casePeak>self.jumpBase+.15 and self.jumpFrames>2 and self.secondJumpPeak>self.secondJumpBase+.15,'Actual two jumps not observed '..a.n)
  if not a.internalDivider then assert(math.abs(self.p[a.axis]-(a.expectedStop or a.limit))<(a.stopTolerance or a.tolerance),'Unexpected early obstruction '..a.n)end
  self:log(a.internalDivider and'INTERNAL_TRAVERSAL_PASS'or'BOUNDARY_PASS',('runningBorrowChain=true crossedInternalDivider=%s firstPeak=%.5f secondPeak=%.5f actual=%.5f'):format(tostring(a.internalDivider==true and self.p[a.axis]*a.sign>a.limit*a.sign),self.casePeak,self.secondJumpPeak,self.p[a.axis]))
  self.case=nil;self.w=false;self.sprint=false
 end
end
function D:boundary(dt)
 if not self.case then
  self.i=self.i+1;self.case=self.layout.boundaries[self.i]
  if not self.case then self.done=true;self:log('DONE','explicitBoundarySetup=true nativeJumpAndCCT=true warehouseGameplayNotTriggered=true');return end
  self.elapsed=0;self.stable=0;self.jumpDone=false;self.secondJumpDone=false;self.casePeak=-math.huge;self.jumpFrames=0;self.chainFirst=false;self.chainLanded=false;self.chainSecond=false;self.chainLast=nil
  self.cct:set_position({x=self.case.x,y=self.case.y,z=self.case.z});self.w=false;self:log('BOUNDARY_SETUP','explicit CCT placement; ground and gravity remain native');return
 end
 local a=self.case;self.elapsed=self.elapsed+dt
 assert(self.elapsed<16,'Boundary timeout '..a.n)
 local ey=self:steer(a.yaw,4,dt);self.sprint=a.sprint==true
 if self.elapsed<.8 or ey>6 then return end
 if a.chain then self:borrow_chain(a,dt);return end
 if not self.jumpDone then
  self.w=false
  if self.elapsed>1.0 and self.ground then
   if a.minSupportCenterY and self.p.y<a.minSupportCenterY then
    assert(a.optionalTop,'Expected borrow support was not reached '..a.n)
    self:log('TOP_UNAVAILABLE_NATIVE_GROUNDED_ON_LOWER_SURFACE','No artificial support or box substitute; actualLowerCenterY='..self.p.y)
   end
   self.key='SPACE';self.jumpDone=true;self.jumpBase=self.p.y
   self:log('JUMP_REQUEST','stationaryActualGroundedSupport=true sprint='..tostring(a.sprint==true))
  else return end
 end
 self.w=true
 if self.elapsed>3.5 and self.jumpDone and not self.secondJumpDone and self.ground then
  self.key='SPACE';self.secondJumpDone=true;self.secondJumpBase=self.p.y;self.secondJumpPeak=self.p.y;self:log('SECOND_JUMP_REQUEST','Test consecutive jump from any reachable barrier base or low fence')
 end
 self.casePeak=math.max(self.casePeak,self.p.y)
 if self.secondJumpDone then self.secondJumpPeak=math.max(self.secondJumpPeak,self.p.y)end
 if not self.ground then self.jumpFrames=self.jumpFrames+1 end
 local v=self.p[a.axis]
 if not a.internalDivider then assert(v*a.sign<=a.limit*a.sign+.08,'Escaped visible outer boundary '..a.n..' '..v)end
 assert(self.p.x>-4 and self.p.x<43.7 and self.p.z>=-11.53 and self.p.z<16.5,'Left the permitted outdoor union')
 if (self.elapsed>7.5 or(a.internalDivider and self.secondJumpDone and self.secondJumpPeak>self.secondJumpBase+.15 and self.elapsed>4))and self.ground and(not a.internalDivider or self.p.y<1.3)then
  assert(self.jumpDone and self.casePeak>self.jumpBase+.15 and self.jumpFrames>2,'Native jump was not observed '..a.n)
  assert(self.secondJumpDone and self.secondJumpPeak>self.secondJumpBase+.15,'Second native jump was not observed '..a.n)
  if not a.internalDivider then assert(math.abs(v-(a.expectedStop or a.limit))<(a.stopTolerance or a.tolerance),'Stopped unexpectedly far from expected source obstacle '..a.n..' '..v)end
  self:log(a.internalDivider and'INTERNAL_TRAVERSAL_PASS'or'BOUNDARY_PASS',('crossedInternalDivider=%s peak=%.5f limit=%.4f actual=%.5f'):format(tostring(a.internalDivider==true and v*a.sign>a.limit*a.sign),self.casePeak,a.limit,v));self.case=nil;self.w=false;self.sprint=false
 end
end
function D:update(dt)
 self.key=nil;self.aim=false;if self.done then return end;self.t=self.t+dt;self.w=false
 if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.menuAge=self.menuAge+dt;if self.menuAge>4 then self.key='ENTER'end end
  assert(self.i==0,'Unexpected gameplay/warehouse control change');assert(self.t<30,'Opening did not release');return
 end
 if not control.owner then return end
 self.cct=self.cct or assert(vans.find_object('SurvivalCharacter'):get_cct_comp());self.cam=self.cam or assert(vans.find_object('MainCamera'):get_camera_comp())
 self.p=self.cct:get_position();self.ground=self.cct:is_grounded();local c,ok=self.cam:get_resolved_view_position();local f,fok=self.cam:get_resolved_view_forward();if not ok or not fok then return end;self.c,self.f=c,f
 if not self.probed then self:probe_paving()end
 if self.routeCase~='wear'and not self.facilityProbed then self:probe_facilities()end
 if self.t>=self.audit then self.audit=self.t+.5;self:log('SAMPLE')end
 if self.routeCase=='boundaries'then self:boundary(dt);return end
 if self.routeCase=='facilities'then self:facility_jump(dt);return end
 if self.i==0 then self:next();return end
 self.elapsed=self.elapsed+dt;local a=self.route[self.i];assert(self.elapsed<32+(a.hold or 0),'Waypoint timeout '..a.n)
 if a.waitPistolReady then
  self.aim=false;local s=require('leon_survival_state');local p=s.pistol
  if p and p.phase=='Equipped'and not s.weaponBusy then self:log('PISTOL_READY','Original draw action completed; no state writes');self:next()end;return
 end
 if a.press then
  if not self.actionSent then self.key=a.press;self.actionSent=true;self:log('ORIGINAL_CONTROL_INPUT',a.press)end
  if self.elapsed>(a.wait or 1.2)then
   if a.expectFlashlight~=nil then local p=assert(require('leon_survival_state').pistol);assert(p.flashlightOn==a.expectFlashlight,'Original L input was not accepted');self:log('FLASHLIGHT_STATE_CONFIRMED','on='..tostring(p.flashlightOn))end
   self:next()
  end;return
 end
 if a.fixedYaw then
  self.aim=a.aim==true;local ey,ep=self:steer(a.fixedYaw,a.fixedPitch or 0,dt)
  if ey<2.5 and ep<2.5 then self.stable=self.stable+dt;if self.stable>1 and not self.detailNotified then self:log('DETAIL_CAPTURE_READY',a.n);self.detailNotified=true end;if self.stable>2.5 then self.detailNotified=false;self:next()end else self.stable=0 end;return
 end
 if a.look then
  self.aim=a.aim==true
  local x,y,z=a.look[1]-c.x,a.look[2]-c.y,a.look[3]-c.z;local ey,ep=self:steer(heading(x,z),-math.deg(math.atan(y,dist(x,z))),dt)
  -- A target inside the shoulder radius has no exact orbit/look-at solution.
  -- Use actor-relative yaw for nearby surface inspection; it stays in the real camera frustum.
  local px,pz=a.look[1]-self.p.x,a.look[3]-self.p.z
  if dist(px,pz)<3.2 and not a.exactLook then
   -- Nearby ground targets can sit inside the shoulder orbit, especially when
   -- the real camera is shortened by a fence. Use stable ordinary look input;
   -- never move the Actor/camera or require an impossible orbit/look-at solve.
   local inspectPitch=a.look[2]<.45 and 32 or math.max(-25,math.min(30,math.deg(math.atan(c.y-a.look[2],dist(px,pz)+2))))
   ey,ep=self:steer(heading(px,pz),inspectPitch,dt)
  end
  if ey<2.5 and ep<2.5 then self.stable=self.stable+dt;if a.capture and self.stable>(a.captureDelay or 1) and not self.detailNotified then
   if a.flashlightProof then local p=assert(require('leon_survival_state').pistol);assert(p.flashlightOn and p.torchVisualEnabled and(p.torchIntensity or 0)>0 and(p.torchWeight or 0)>.999,'Original flashlight is not visibly active');self:log('ORIGINAL_FLASHLIGHT_VISIBLE','actualControllerIntensity='..p.torchIntensity..' poseWeight='..p.torchWeight..' visualEnabled='..tostring(p.torchVisualEnabled))end
   self:log('DETAIL_CAPTURE_READY',a.n);self.detailNotified=true
  end;if self.stable>(a.hold or 2.5) then self.detailNotified=false;self:next()end else self.stable=0 end;return
 end
 local x,z=a.x-self.p.x,a.z-self.p.z;local dd=dist(x,z)
 if dd<(a.tolerance or .38)and self.ground then self:next();return end
 local ey=self:steer(heading(x,z),4,dt);self.w=ey<8
 if dd<self.best-.06 then self.best=dd;self.progress=self.t end
 assert(self.t-self.progress<5,'Stalled '..a.n)
end
function D:on_update(dt)
 local ok,err=pcall(self.update,self,dt)
 if not ok then self.done=true;self.w=false;self:log('FAIL',tostring(err));error(err)end
end
function D:on_destroy()if vans.input==self.proxy then vans.input=self.native end;self:log('STOP','restored native input')end
-- Diagnostic lens is transient, separate from ordinary Native01 evidence.
local oldUpdate,oldNext,oldDestroy=D.update,D.next,D.on_destroy
function D:update(dt)
 local a=self.route and self.route[self.i or 0]
 if a and a.fov and self.cam and not self.savedInspectionFov then
  self.savedInspectionFov=self.cam:get_fov();self.cam:set_fov(a.fov);self:log('INSPECTION_LENS','temporary='..a.fov..' original='..self.savedInspectionFov)
 end
 return oldUpdate(self,dt)
end
function D:next()
 if self.savedInspectionFov then self.cam:set_fov(self.savedInspectionFov);self:log('RESTORED_LENS','fov='..self.cam:get_fov());self.savedInspectionFov=nil end
 return oldNext(self)
end
function D:on_destroy()
 if self.savedInspectionFov and self.cam then self.cam:set_fov(self.savedInspectionFov)end
 return oldDestroy(self)
end
local baseLog=D.log
function D:log(event,msg)
 baseLog(self,event,msg)
 if event=='DETAIL_CAPTURE_READY' and self.cam then
  for _,p in ipairs({{'wallet',33.62,.018,12.67},{'pencil',33.61,.004,12.91},{'dustpan',32.95,.07,14.005},{'broom',32.91,.8,14.35}})do
   local v,ok=self.cam:world_to_viewport({x=p[2],y=p[3],z=p[4]});baseLog(self,'PROP_PROJECTION',p[1]..' '..v.x..','..v.y..','..v.z..' inFrustum='..tostring(ok)..' lens='..self.cam:get_fov())
  end
 end
end
return{Driver=D}
