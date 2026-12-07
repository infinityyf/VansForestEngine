-- CPU-only driver regression. Uses project camera input math and synthetic flat walls.
-- lua test_driver.lua <project Scripts directory>
local dir=arg[0]:match('^(.*[/\\])') or ''
package.path=assert(arg[1])..'/?.lua;'..package.path
local runtime=require('demohall_runtime')
local follow=require('camera_follow')
local control=require('leon_camera_control')
_G.__demohall_character_state={activeName='SurvivalCharacter'}
runtime.begin_game();control.install({})
local D=dofile(dir..'street341.lua').Driver
local function run(route,fps,fault,late)
 local native={};local logs={};local writes=0;local p={x=33,y=.94,z=-11}
 local cct={
  get_capsule_state=function()return {half_height=.9,radius=.35}end,
  set_position=function(_,q)writes=writes+1;p=q end,
  get_position=function()return p end,is_grounded=function()return true end}
 local yaw,pitch=270,4
 local function forward()
  local a,b=math.rad(yaw),math.rad(pitch)
  return {x=-math.sin(a)*math.cos(b),y=-math.sin(b),z=-math.cos(a)*math.cos(b)}
 end
 local cam={
  get_resolved_view_forward=function()return forward(),true end,
  get_resolved_view_position=function()
   local f=forward();local a=math.rad(yaw)
   return {x=p.x-2.4*f.x+.93*math.cos(a),y=p.y+.6-2.4*f.y,z=p.z-2.4*f.z-.93*math.sin(a)},true
  end}
 vans={input=native,log=function(l)logs[#logs+1]=l end,find_object=function(n)
  if n=='MainCamera' then return {get_camera_comp=function()return cam end}end
  assert(n=='SurvivalCharacter');return {get_cct_comp=function()return cct end}
 end}
 local s=setmetatable({routeCase=route,holdSeconds=.12},{__index=D});s:on_start()
 local dt=1/fps;local look={limitWeight=0}
 local pendingX,pendingY=0,0
 for i=1,450*fps do
  s:on_update(dt);if s.done then break end
  if fault=='disable' and i==fps then s:on_disable();break end
  if fault=='foreign' and i==fps then vans.input={};s:on_update(dt);break end
  local input=vans.input;assert(not input.is_mouse_button_down('RIGHT'))
  local w=input.is_key_down('W');local dx,dy=input.get_mouse_delta()
  if late then dx,pendingX= pendingX,dx;dy,pendingY=pendingY,dy end
  yaw,pitch=follow.update_look(look,yaw,pitch,dx,dy,.12,false,45,45,dt)
  if w and fault~='stall' then
   local a=math.rad(control.view_yaw(0))
   local x,z=p.x+3*dt*math.sin(a),p.z+3*dt*math.cos(a)
   p={x=math.max(-3.5,math.min(43.3,x)),y=.76,z=math.max(-15.5,math.min(fault=='escape' and 25 or 16.5,z))}
  end
 end
 s:on_destroy()
 assert(writes==1 and (vans.input==native)==(fault~='foreign'))
 local output=table.concat(logs,'\n')
 local expected=({stall='stalled_before_waypoint',disable='disabled_before_completion',foreign='lost_input_owner',escape='boundary_crossed'})[fault] or 'event=PASS'
 assert(output:find(expected,1,true),output:sub(-1400))
 if not fault then
  local _,edges=output:gsub('event=BLOCKED','');assert(edges==(route=='all' and 4 or 1))
  local _,views=output:gsub('event=LOOK_DONE','');assert(views==({all=34,north=8,east=8,west=9,rear=9})[route])
 end
 print(route,fps,fault or 'normal',late and 'delayed' or 'direct',expected)
end
for _,route in ipairs({'west','north','east','rear','all'})do run(route,60);run(route,24,nil,true)end
for _,fault in ipairs({'stall','escape','disable','foreign'})do run('north',60,fault)end
