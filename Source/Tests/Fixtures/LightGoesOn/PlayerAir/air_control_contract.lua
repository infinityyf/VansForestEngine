-- Exercise the actual LeonMove methods; no copied state-machine implementation.
local root=arg[1] or 'D:/WorkSpace/ForestEngine/LightGoesOnSliceDemoProject'
local names={'forest_lua_behaviors','leon_animation_data','demohall_runtime','interaction_manager','leon_interactions',
 'camera_follow','vehicle_interaction','leon_survival_state','slice_state','leon_native_layers','leon_source_data',
 'leon_native_acting','leon_camera_control'}
for _,name in ipairs(names)do package.loaded[name]={}end
package.loaded.forest_lua_behaviors={PlayerPistolController={__fields={}}}
_G.__demohall_character_state={}
local Move=assert(loadfile(root..'/Scripts/leon_survival_controller.lua'))().LeonMove
local checks=0
local function expect(value,message)assert(value,message);checks=checks+1 end
local function actor()
 local a={values={}};function a:set_int(k,v)self.values[k]=v end;function a:set_float(k,v)self.values[k]=v end
 local c={y=.9};function c:get_position()return{x=0,y=self.y,z=0}end
 local m=setmetatable({anim=a,cct=c},{__index=Move});m:reset_air_state();return m
end
local function tick(m,dt,g,y,vy,gait)
 m.cct.y=y;m:on_movement_updated{velocity={x=1,y=vy,z=0},motion_velocity={x=1,y=vy,z=0}}
 m:update_air_pose(dt,g,gait or 1)
end
for _,fps in ipairs{30,60,120}do
 local dt=1/fps
 local m=actor();for i=1,fps*10 do tick(m,dt,true,.9,0)end
 expect(m.airClock==0 and m.anim.values.LeonAir==0,'ground time must not count as air')
 tick(m,dt,false,.895,-.1);tick(m,dt,true,.9,0)
 expect(m.anim.values.LeonAir==0 and m.landClock==nil,'one-frame support loss must not land')
 for _,height in ipairs{.02,.05,.10,.20}do
  m=actor();tick(m,dt,true,.9,0)
  local frames=math.ceil(math.sqrt(2*height/16)/dt)
  for i=1,frames do
   local t=i*dt;tick(m,dt,false,.9-math.min(height,8*t*t),-16*t)
   expect(m.anim.values.LeonAir==0,'small drop must preserve locomotion at '..fps..' Hz height '..height)
  end
  tick(m,dt,true,.9-height,0)
  expect(m.anim.values.LeonAir==0 and m.landClock==nil,'small drop must not produce landing')
 end
 m=actor();tick(m,dt,true,.9,0)
 for i=1,math.ceil(.30/dt)do local t=i*dt;tick(m,dt,false,.9-8*t*t,-16*t)end
 expect(m.airActive and m.anim.values.AnimState==304,'real fall must enter Fall')
 tick(m,dt,true,.1,0,1)
 expect(m.anim.values.LeonAir==1 and m.anim.values.AnimState==306,'fall must use current walking landing')
 for i=1,math.ceil(.25/dt)do tick(m,dt,true,.1,0)end
 expect(m.anim.values.LeonAir==0,'landing must release to locomotion')
 m=actor();tick(m,dt,true,.9,0);m.jumpRequestIndex=2;m:on_jump()
 expect(m.anim.values.LeonAir==1 and m.anim.values.AnimState==302,'accepted jump must immediately start')
 local steps=math.floor(.20/dt)
 for i=1,steps do local t=i*dt;tick(m,dt,false,.9+5.5*t-8*t*t,5.5-16*t,2)end
 expect(m.anim.values.AnimState==302,'jump must not switch to Fall while ascending')
 tick(m,dt,false,1.8,-.2,2)
 expect(m.anim.values.AnimState==304,'descending jump must enter Fall')
 tick(m,dt,true,.9,0,0)
 expect(m.anim.values.AnimState==305,'stopped landing must not reuse run jump type')
 m:reset_air_state();tick(m,dt,true,.9,0)
 expect(m.anim.values.LeonAir==0 and not m.airActive,'checkpoint/external reset must clear air')
 m.jumpRequestIndex=3;tick(m,dt,true,.9,0)
 expect(m.anim.values.LeonAir==0,'unaccepted jump request must not start animation')
 m=actor();for i=1,math.ceil(.30/dt)do tick(m,dt,false,.9,0)end
 expect(m.airActive,'prolonged support loss must not be hidden indefinitely')
end
print('PASS PlayerAir contract checks='..checks..' fps=30,60,120')
